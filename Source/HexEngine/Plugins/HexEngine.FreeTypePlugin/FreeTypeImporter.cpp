#include "FreeTypeImporter.hpp"

#include <algorithm>
#include <unordered_set>

namespace
{
	// Smallest square atlas (doubling from 128) that shelf-packs every non-blank glyph
	// cell, tallest first, with a 1-texel gap. Fills atlasRect/uv0/uv1; returns 0 if
	// the glyphs do not fit in 16384^2.
	uint32_t PackGlyphCells(std::vector<GlyphDescFT>& glyphs)
	{
		std::vector<size_t> order;
		order.reserve(glyphs.size());

		for (size_t i = 0; i < glyphs.size(); ++i)
		{
			if (glyphs[i].width > 0 && glyphs[i].height > 0)
				order.push_back(i);
		}

		std::stable_sort(order.begin(), order.end(), [&glyphs](size_t a, size_t b)
		{
			return glyphs[a].height > glyphs[b].height;
		});

		const int32_t Gap = 1;

		for (uint32_t atlasSize = 128; atlasSize <= 16384; atlasSize *= 2)
		{
			const int32_t limit = static_cast<int32_t>(atlasSize);
			int32_t x = 0;
			int32_t y = 0;
			int32_t rowHeight = 0;
			bool fits = true;

			for (size_t index : order)
			{
				auto& glyph = glyphs[index];

				if (glyph.width > limit)
				{
					fits = false;
					break;
				}

				if (x + glyph.width > limit)
				{
					x = 0;
					y += rowHeight + Gap;
					rowHeight = 0;
				}

				if (y + glyph.height > limit)
				{
					fits = false;
					break;
				}

				glyph.atlasRect.left = x;
				glyph.atlasRect.top = y;
				glyph.atlasRect.right = x + glyph.width;
				glyph.atlasRect.bottom = y + glyph.height;

				x += glyph.width + Gap;
				rowHeight = std::max(rowHeight, glyph.height);
			}

			if (!fits)
				continue;

			const float invSize = 1.0f / static_cast<float>(atlasSize);

			for (auto& glyph : glyphs)
			{
				if (glyph.width <= 0 || glyph.height <= 0)
				{
					glyph.atlasRect = {};
					glyph.uv0[0] = glyph.uv0[1] = glyph.uv1[0] = glyph.uv1[1] = 0.0f;
					continue;
				}

				glyph.uv0[0] = static_cast<float>(glyph.atlasRect.left) * invSize;
				glyph.uv0[1] = static_cast<float>(glyph.atlasRect.top) * invSize;
				glyph.uv1[0] = static_cast<float>(glyph.atlasRect.right) * invSize;
				glyph.uv1[1] = static_cast<float>(glyph.atlasRect.bottom) * invSize;
			}

			return atlasSize;
		}

		return 0;
	}

	int32_t ResolveDistanceFieldSpread(int32_t size, const HexEngine::FontImportOptions* options)
	{
		// FreeType accepts 2..32. Auto: about a third of the font size, at least 4 px,
		// which leaves room for a couple of px of outline plus a glow on small UI text.
		if (options->distanceFieldSpread > 0)
			return std::clamp(static_cast<int32_t>(options->distanceFieldSpread), 2, 32);

		return std::clamp((size + 2) / 3, 4, 32);
	}
}

bool FreeTypeImporter::Create()
{
	HexEngine::g_pEnv->GetResourceSystem().RegisterResourceLoader(this);

	std::lock_guard<std::recursive_mutex> lock(g_freeTypeLock);

	auto error = FT_Init_FreeType(&_library);

	if (error)
	{
		LOG_CRIT("Failed to initialize FreeType font engine. Code: %d", error);
		return false;
	}

	return true;
}

void FreeTypeImporter::Destroy()
{
	HexEngine::g_pEnv->GetResourceSystem().UnregisterResourceLoader(this);

	std::lock_guard<std::recursive_mutex> lock(g_freeTypeLock);

	FT_Done_FreeType(_library);
	_library = nullptr;
}

std::shared_ptr<HexEngine::IResource> FreeTypeImporter::LoadResourceFromFile(const fs::path& absolutePath, HexEngine::FileSystem* fileSystem, const HexEngine::ResourceLoadOptions* options /*= nullptr*/)
{
	const HexEngine::FontImportOptions* importOptions = reinterpret_cast<const HexEngine::FontImportOptions*>(options);

	if (importOptions == nullptr)
	{
		LOG_CRIT("Font '%s' was loaded without FontImportOptions", absolutePath.string().c_str());
		return nullptr;
	}

	std::shared_ptr<FreeTypeFont> font = std::shared_ptr<FreeTypeFont>(new FreeTypeFont, HexEngine::ResourceDeleter());

	font->_face = absolutePath.filename().string();
	font->_library = _library;
	font->_distanceFieldMode = importOptions->distanceField;

	std::lock_guard<std::recursive_mutex> lock(g_freeTypeLock);

	for (auto size : importOptions->sizes)
	{
		FT_Face face = nullptr;

		auto error = FT_New_Face(_library,
			absolutePath.string().c_str(),
			0,
			&face);

		if (error != 0 || face == nullptr)
		{
			LOG_CRIT("FT_New_Face failed for '%s' (code %d)", absolutePath.string().c_str(), error);
			font.reset();
			return nullptr;
		}

		if (LoadFontInternal(font, face, size, importOptions) == false)
		{
			LOG_CRIT("Failed to import font '%s'", absolutePath.string().c_str());
			font.reset();
			return nullptr;
		}
	}

	return font;
}

std::shared_ptr<HexEngine::IResource> FreeTypeImporter::LoadResourceFromMemory(const std::vector<uint8_t>& data, const fs::path& relativePath, HexEngine::FileSystem* fileSystem, const HexEngine::ResourceLoadOptions* options)
{
	const HexEngine::FontImportOptions* importOptions = reinterpret_cast<const HexEngine::FontImportOptions*>(options);

	if (importOptions == nullptr)
	{
		LOG_CRIT("Font '%s' was loaded without FontImportOptions", relativePath.string().c_str());
		return nullptr;
	}

	std::shared_ptr<FreeTypeFont> font = std::shared_ptr<FreeTypeFont>(new FreeTypeFont, HexEngine::ResourceDeleter());

	font->_face = relativePath.filename().string();
	font->_library = _library;
	font->_distanceFieldMode = importOptions->distanceField;

	// FreeType does not copy memory fonts: the faces read glyph outlines from this
	// buffer for as long as they live (kerning and the on-demand distance field),
	// so the font keeps its own copy rather than pointing at the caller's data.
	font->_fontData = data;

	std::lock_guard<std::recursive_mutex> lock(g_freeTypeLock);

	for (auto size : importOptions->sizes)
	{
		FT_Face face = nullptr;

		auto error = FT_New_Memory_Face(
			_library,
			font->_fontData.data(),
			static_cast<FT_Long>(font->_fontData.size()),
			0,
			&face);

		if (error != 0 || face == nullptr)
		{
			LOG_CRIT("FT_New_Memory_Face failed for '%s' (code %d)", relativePath.string().c_str(), error);
			font.reset();
			return nullptr;
		}

		if (LoadFontInternal(font, face, size, importOptions) == false)
		{
			LOG_CRIT("Failed to import font '%s'", relativePath.string().c_str());
			font.reset();
			return nullptr;
		}
	}
	return font;
}

bool FreeTypeImporter::LoadFontInternal(std::shared_ptr<FreeTypeFont>& font, FT_Face face, int32_t size, const HexEngine::FontImportOptions* importOptions)
{
	std::lock_guard<std::recursive_mutex> lock(g_freeTypeLock);

	if (font->_sizedGlyphs.find(size) != font->_sizedGlyphs.end())
	{
		// Size listed twice in the options: the first one already owns a face.
		FT_Done_Face(face);
		return true;
	}

	if (FT_Select_Charmap(face, FT_ENCODING_UNICODE) != 0)
	{
		FT_Done_Face(face);
		return false;
	}

	FT_Set_Pixel_Sizes(face, 0, size);

	FT_Int32 loadFlags = FT_LOAD_TARGET_NORMAL;

	if (!importOptions->antialias)
		loadFlags = FT_LOAD_TARGET_LIGHT | FT_LOAD_NO_AUTOHINT;

	int32_t baseline = static_cast<int32_t>(face->size->metrics.ascender >> 6);
	int32_t descender = static_cast<int32_t>(std::abs(face->size->metrics.descender >> 6));
	int32_t lineHeight = static_cast<int32_t>(face->size->metrics.height >> 6);

	if (lineHeight < baseline + descender)
		lineHeight = baseline + descender;

	if (lineHeight <= 0)
		lineHeight = size;

	if (baseline <= 0)
		baseline = lineHeight;

	// Every glyph cell keeps 'spread' empty texels around the coverage bitmap, even
	// before the distance field exists, so building the field later (on the first
	// draw that asks for an effect) only refills the texture and never moves glyphs.
	const int32_t spread = ResolveDistanceFieldSpread(size, importOptions);

	std::vector<GlyphDescFT> glyphs;
	std::unordered_set<uint32_t> seen;

	for (auto& charRange : importOptions->charRanges)
	{
		for (uint64_t ch = charRange.first; ch <= charRange.second; ++ch)
		{
			if (!seen.insert(static_cast<uint32_t>(ch)).second)
				continue;

			FT_UInt glyphIndex = FT_Get_Char_Index(face, static_cast<FT_ULong>(ch));
			if (glyphIndex == 0)
				continue;

			if (FT_Load_Glyph(face, glyphIndex, loadFlags) != 0)
				continue;

			FT_GlyphSlot slot = face->glyph;

			if (FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL) != 0)
				continue;

			GlyphDescFT desc = {};
			desc.ch = static_cast<wchar_t>(ch);
			desc.glyphIndex = glyphIndex;
			desc.innerWidth = static_cast<int32_t>(slot->bitmap.width);
			desc.innerHeight = static_cast<int32_t>(slot->bitmap.rows);
			desc.padding = spread;

			const bool blank = desc.innerWidth <= 0 || desc.innerHeight <= 0;
			desc.width = blank ? 0 : desc.innerWidth + 2 * spread;
			desc.height = blank ? 0 : desc.innerHeight + 2 * spread;
			desc.offsetX = slot->bitmap_left - spread;
			desc.offsetY = baseline - slot->bitmap_top - spread;

			desc.advanceX = slot->advance.x;
			desc.advanceY = slot->advance.y;
			desc.baseline = baseline;
			desc.totalHeight = lineHeight;

			glyphs.push_back(desc);
		}
	}

	const uint32_t atlasSize = PackGlyphCells(glyphs);

	if (atlasSize == 0)
	{
		LOG_CRIT("Font '%s' size %d: glyphs do not fit in a 16384x16384 atlas", font->_face.c_str(), size);
		FT_Done_Face(face);
		return false;
	}

	FreeTypeFont::SizedAtlas sizedAtlas;
	sizedAtlas.face = face;
	sizedAtlas.loadFlags = loadFlags;
	sizedAtlas.spread = spread;
	sizedAtlas.atlasSize = atlasSize;
	sizedAtlas.baseLine = baseline;
	sizedAtlas.lineHeight = lineHeight;
	sizedAtlas.glyphs = std::move(glyphs);

	HexEngine::ITexture2D* atlas = nullptr;

	if (importOptions->distanceField == HexEngine::FontDistanceFieldMode::AtLoad)
	{
		atlas = FreeTypeFont::RenderAtlas(_library, sizedAtlas, true);
		sizedAtlas.hasDistanceField = atlas != nullptr;
		sizedAtlas.distanceFieldFailed = atlas == nullptr;
	}

	if (atlas == nullptr)
		atlas = FreeTypeFont::RenderAtlas(_library, sizedAtlas, false);

	if (!atlas)
	{
		// Ownership of the face only transfers to the font below.
		FT_Done_Face(face);
		return false;
	}

	sizedAtlas.atlas = atlas;

	font->_sizedGlyphs.insert({ size, std::move(sizedAtlas) });

	font->CreateInstanceBuffer(size);

	return true;
}

void FreeTypeImporter::UnloadResource(HexEngine::IResource* resource)
{
	SAFE_DELETE(resource);
}

std::vector<std::string> FreeTypeImporter::GetSupportedResourceExtensions()
{
	return { ".ttf", ".otf", ".ttc"};
}

std::wstring FreeTypeImporter::GetResourceDirectory() const
{
	return L"Fonts";
}
