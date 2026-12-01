#pragma once

#include <HexEngine.Core/HexEngine.hpp>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MODULE_H

#include <mutex>

/**
 * FreeType's library object is not thread-safe, and the distance-field build
 * can run on the render thread while another font loads elsewhere. Every
 * FT_Library / FT_Face call in this plugin takes this lock.
 */
inline std::recursive_mutex g_freeTypeLock;

struct GlyphDescFT : HexEngine::GlyphDesc
{
	FT_UInt glyphIndex = 0;
};

class FreeTypeFont : public HexEngine::IFontResource
{
public:
	struct SizedAtlas
	{
		int32_t baseLine = 0;
		int32_t lineHeight = 0;
		FT_Face face = 0;
		FT_Int32 loadFlags = 0;
		/** Distance-field spread in px; also the empty padding around every glyph cell. */
		int32_t spread = 0;
		uint32_t atlasSize = 0;
		bool hasDistanceField = false;
		bool distanceFieldFailed = false;
		HexEngine::ITexture2D* atlas = nullptr;
		std::vector<GlyphDescFT> glyphs;
		HexEngine::IVertexBuffer* vbuffer = nullptr;
		HexEngine::IIndexBuffer* ibuffer = nullptr;
		HexEngine::UIInstance* instance = nullptr;
	};
	FreeTypeFont();

	virtual void Destroy() override;

	virtual bool HasFontSize(int32_t size) override;

	virtual HexEngine::GlyphDesc* GetGlyphFromChar(int32_t size, wchar_t ch) override;

	virtual HexEngine::ITexture2D* GetAtlas(int32_t size) override;

	virtual void MeasureText(int32_t fontSize, const std::string& text, int32_t& width, int32_t& height) override;

	virtual void MeasureText(int32_t fontSize, const std::wstring& text, int32_t& width, int32_t& height) override;

	virtual int32_t GetKerning(int32_t size, wchar_t first, wchar_t second) override;

	virtual bool EnsureDistanceField(int32_t size) override;

	virtual int32_t GetDistanceFieldSpread(int32_t size) const override;

	virtual void CreateInstanceBuffer(int32_t size) override;

	virtual bool HasInstanceBuffer(int32_t size) const override;

	virtual HexEngine::UIInstance* GetInstanceBuffer(int32_t size) const override;

	/**
	 * Renders every glyph of a size into a fresh RGBA8 atlas texture. Coverage goes
	 * to R and A; with withDistanceField the signed distance (128 = edge, higher =
	 * inside, 0 = spread px or more outside) goes to G. Glyph placement must already
	 * be packed (atlasRect / atlasSize).
	 */
	static HexEngine::ITexture2D* RenderAtlas(FT_Library library, SizedAtlas& set, bool withDistanceField);

public:
	std::unordered_map<int32_t, SizedAtlas> _sizedGlyphs;
	std::string _face;
	FT_Library _library = nullptr;
	HexEngine::FontDistanceFieldMode _distanceFieldMode = HexEngine::FontDistanceFieldMode::OnFirstUse;
	/** Font file bytes for memory-loaded faces: FreeType reads glyphs from this for as long as the faces live. */
	std::vector<uint8_t> _fontData;
};
