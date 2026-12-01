
#include "FreeTypeFont.hpp"

namespace
{
	enum class AtlasChannel
	{
		Coverage,	// R and A
		Distance	// G
	};

	// Copies one 8-bit FreeType bitmap into a glyph's atlas cell, clipped to the cell.
	// dstX/dstY are the bitmap's top-left inside the cell.
	void BlitGlyphChannel(std::vector<uint32_t>& pixels, uint32_t atlasSize, const GlyphDescFT& glyph, const FT_Bitmap& bitmap, int32_t dstX, int32_t dstY, AtlasChannel channel)
	{
		if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY || bitmap.buffer == nullptr || bitmap.pitch < 0)
			return;

		for (int32_t y = 0; y < static_cast<int32_t>(bitmap.rows); ++y)
		{
			const int32_t cellY = dstY + y;
			if (cellY < 0 || cellY >= glyph.height)
				continue;

			const uint8_t* src = bitmap.buffer + static_cast<size_t>(y) * static_cast<size_t>(bitmap.pitch);
			uint32_t* dst = pixels.data() + static_cast<size_t>(glyph.atlasRect.top + cellY) * atlasSize + glyph.atlasRect.left;

			for (int32_t x = 0; x < static_cast<int32_t>(bitmap.width); ++x)
			{
				const int32_t cellX = dstX + x;
				if (cellX < 0 || cellX >= glyph.width)
					continue;

				const uint32_t value = src[x];
				uint32_t& texel = dst[cellX];

				if (channel == AtlasChannel::Distance)
					texel = (texel & 0xFFFF00FFu) | (value << 8);
				else
					texel = (texel & 0x0000FF00u) | value | (value << 24);
			}
		}
	}
}

FreeTypeFont::FreeTypeFont()
{}

void FreeTypeFont::Destroy()
{
	std::lock_guard<std::recursive_mutex> lock(g_freeTypeLock);

	for (auto& set : _sizedGlyphs)
	{
		auto& glyphSet = set.second;

		SAFE_DELETE(glyphSet.atlas);
		SAFE_DELETE(glyphSet.instance);

		FT_Done_Face(set.second.face);
	}

	_sizedGlyphs.clear();
}

bool FreeTypeFont::HasFontSize(int32_t size)
{
	return _sizedGlyphs.find(size) != _sizedGlyphs.end();
}

HexEngine::GlyphDesc* FreeTypeFont::GetGlyphFromChar(int32_t size, wchar_t ch)
{
	auto set = _sizedGlyphs.find(size);
	if (set == _sizedGlyphs.end())
		return nullptr;

	for (auto&& glyph : set->second.glyphs)
	{
		if (glyph.ch == ch)
			return &glyph;
	}

	return nullptr;
}

HexEngine::ITexture2D* FreeTypeFont::GetAtlas(int32_t size)
{
	auto set = _sizedGlyphs.find(size);
	if (set == _sizedGlyphs.end())
		return nullptr;

	return set->second.atlas;
}

void FreeTypeFont::MeasureText(int32_t fontSize, const std::string& text, int32_t& width, int32_t& height)
{
	MeasureText(fontSize, std::wstring(text.begin(), text.end()), width, height);
}

void FreeTypeFont::MeasureText(int32_t fontSize, const std::wstring& text, int32_t& width, int32_t& height)
{
	width = 0;
	height = 0;

	auto atlas = _sizedGlyphs.find(fontSize);
	if (atlas == _sizedGlyphs.end())
		return;

	const auto& glyphSet = atlas->second;
	const int32_t lineHeight = glyphSet.lineHeight > 0 ? glyphSet.lineHeight : glyphSet.baseLine;

	int32_t largestWidth = 0;
	int32_t currentWidth = 0;
	height = lineHeight;

	for (auto ch : text)
	{
		if (ch == '\n')
		{
			if (currentWidth > largestWidth)
				largestWidth = currentWidth;

			currentWidth = 0;
			height += lineHeight;
			continue;
		}

		for (const auto& glyph : glyphSet.glyphs)
		{
			if (glyph.ch == ch)
			{
				currentWidth += (glyph.advanceX >> 6);
				break;
			}
		}
	}

	if (currentWidth > largestWidth)
		largestWidth = currentWidth;

	width = largestWidth;
}

int32_t FreeTypeFont::GetKerning(int32_t size, wchar_t first, wchar_t second)
{
	auto set = _sizedGlyphs.find(size);
	if (set == _sizedGlyphs.end() || set->second.face == nullptr)
		return 0;

	std::lock_guard<std::recursive_mutex> lock(g_freeTypeLock);

	int32_t kerning = 0;
	auto face = set->second.face;

	if (FT_HAS_KERNING(face))
	{
		FT_Vector delta;
		FT_UInt prev_index = FT_Get_Char_Index(face, first);
		FT_UInt glyph_index = FT_Get_Char_Index(face, second);
		FT_Get_Kerning(face, prev_index, glyph_index, FT_KERNING_DEFAULT, &delta);

		kerning = delta.x >> 6;
	}

	return kerning;
}

HexEngine::ITexture2D* FreeTypeFont::RenderAtlas(FT_Library library, SizedAtlas& set, bool withDistanceField)
{
	std::lock_guard<std::recursive_mutex> lock(g_freeTypeLock);

	if (library == nullptr || set.face == nullptr || set.atlasSize == 0)
		return nullptr;

	if (withDistanceField)
	{
		// The distance field is generated from the coverage bitmap ('bsdf' renderer):
		// about 4x faster than the outline-based 'sdf' renderer for the same result at
		// these sizes. The spread is a library-wide module property, so set it per size.
		FT_Int spread = set.spread;
		if (FT_Property_Set(library, "bsdf", "spread", &spread) != 0)
		{
			LOG_WARN("FreeType: could not set the distance-field spread to %d; text effects are unavailable for this font size", set.spread);
			return nullptr;
		}
	}

	const uint32_t atlasSize = set.atlasSize;
	std::vector<uint32_t> pixels(static_cast<size_t>(atlasSize) * atlasSize, 0u);

	for (auto& glyph : set.glyphs)
	{
		if (glyph.width <= 0 || glyph.height <= 0)
			continue;

		if (FT_Load_Glyph(set.face, glyph.glyphIndex, set.loadFlags) != 0)
			continue;

		FT_GlyphSlot slot = set.face->glyph;

		if (FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL) != 0)
			continue;

		const int32_t coverageLeft = slot->bitmap_left;
		const int32_t coverageTop = slot->bitmap_top;

		BlitGlyphChannel(pixels, atlasSize, glyph, slot->bitmap, glyph.padding, glyph.padding, AtlasChannel::Coverage);

		if (withDistanceField)
		{
			// Rendering an already-rendered (bitmap) slot in SDF mode builds the field
			// from that coverage; the result is the bitmap grown by 'spread' on every side.
			if (FT_Render_Glyph(slot, FT_RENDER_MODE_SDF) == 0)
			{
				const int32_t dstX = glyph.padding + (slot->bitmap_left - coverageLeft);
				const int32_t dstY = glyph.padding + (coverageTop - slot->bitmap_top);

				BlitGlyphChannel(pixels, atlasSize, glyph, slot->bitmap, dstX, dstY, AtlasChannel::Distance);
			}
		}
	}

	D3D11_SUBRESOURCE_DATA initialData;
	initialData.pSysMem = pixels.data();
	initialData.SysMemPitch = atlasSize * 4;
	initialData.SysMemSlicePitch = 0;

	return HexEngine::g_pEnv->_graphicsDevice->CreateTexture2D(
		atlasSize,
		atlasSize,
		DXGI_FORMAT_R8G8B8A8_UNORM,
		1,
		D3D11_BIND_SHADER_RESOURCE,
		0,
		1,
		0,
		&initialData,
		(D3D11_CPU_ACCESS_FLAG)0,
		D3D11_RTV_DIMENSION_UNKNOWN,
		D3D11_UAV_DIMENSION_UNKNOWN,
		D3D11_SRV_DIMENSION_TEXTURE2D);
}

bool FreeTypeFont::EnsureDistanceField(int32_t size)
{
	auto it = _sizedGlyphs.find(size);
	if (it == _sizedGlyphs.end())
		return false;

	auto& set = it->second;

	if (set.hasDistanceField)
		return true;

	if (set.distanceFieldFailed || _distanceFieldMode == HexEngine::FontDistanceFieldMode::Never)
		return false;

	// Same glyph layout as the coverage-only atlas (cells were padded for the field at
	// load), so glyph descriptors stay valid; only the texture is replaced.
	auto atlas = RenderAtlas(_library, set, true);

	if (atlas == nullptr)
	{
		set.distanceFieldFailed = true;
		LOG_WARN("Font '%s' size %d: failed to build the distance field; outline/glow/soft shadow are skipped", _face.c_str(), size);
		return false;
	}

	SAFE_DELETE(set.atlas);
	set.atlas = atlas;
	set.hasDistanceField = true;

	return true;
}

int32_t FreeTypeFont::GetDistanceFieldSpread(int32_t size) const
{
	auto it = _sizedGlyphs.find(size);
	if (it == _sizedGlyphs.end() || !it->second.hasDistanceField)
		return 0;

	return it->second.spread;
}

void FreeTypeFont::CreateInstanceBuffer(int32_t size)
{
	auto atlas = _sizedGlyphs.find(size);

	if (atlas == _sizedGlyphs.end())
		return;

	if (atlas->second.instance != nullptr)
		return;

	atlas->second.instance = new HexEngine::UIInstance;
}

bool FreeTypeFont::HasInstanceBuffer(int32_t size) const
{
	return false;
}

HexEngine::UIInstance* FreeTypeFont::GetInstanceBuffer(int32_t size) const
{
	auto atlas = _sizedGlyphs.find(size);

	if (atlas == _sizedGlyphs.end())
		return nullptr;

	return atlas->second.instance;
}
