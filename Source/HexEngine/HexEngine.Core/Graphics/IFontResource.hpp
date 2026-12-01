

#pragma once

#include "../FileSystem/IResource.hpp"
#include "../FileSystem/ResourceSystem.hpp"
#include "UIInstance.hpp"

namespace HexEngine
{
	/**
	 * @brief When a font builds the signed-distance channel its text effects read.
	 *
	 * Plain text only needs the coverage bitmap. Outline, glow and soft shadows are
	 * computed per draw in the text shader from a signed distance field (SDF) stored
	 * next to the coverage in the glyph atlas. The SDF depends only on the glyph
	 * shapes, never on effect settings, so one field serves every effect and every
	 * draw call can use different effect parameters.
	 */
	enum class FontDistanceFieldMode : uint8_t
	{
		OnFirstUse,	///< Built the first time a draw asks for an effect at that size (default; no load cost).
		AtLoad,		///< Built while the font loads (no first-use hitch).
		Never		///< Never built: outline/glow/soft shadow are skipped, hard shadows still work.
	};

	/** @brief Font import/build options used by the font importer plugin. */
	struct FontImportOptions : ResourceLoadOptions
	{
		/** Default Latin/extended punctuation range. */
		static inline std::vector<std::pair<uint32_t, uint32_t>> EnglishCharacterSets = { { 0x20, 0x7E }, {0xA1, 0xAF} };
		/** Default simplified Chinese unicode range. */
		static inline std::vector<std::pair<uint32_t, uint32_t>> SimplifiedChineseCharacterSets = { { 0x4E00, 0x9FFF} };

		/**
		 * @brief Appends a unicode range set to import.
		 * @param set Inclusive unicode ranges in the form {start, end}.
		 */
		void AddCharacterSet(const std::vector<std::pair<uint32_t, uint32_t>>& set)
		{
			charRanges.insert(charRanges.end(), set.begin(), set.end());
		}

		/** Requested pixel font sizes to bake. */
		std::vector<uint8_t> sizes;
		/** Target DPI used during glyph rasterization. */
		uint32_t dpi = 72;
		/** Enables antialiasing during glyph rasterization. */
		bool antialias = true;
		/** Unicode ranges to include in the baked atlas. */
		std::vector<std::pair<uint32_t, uint32_t>> charRanges;
		/** When the signed-distance channel used by text effects is built. */
		FontDistanceFieldMode distanceField = FontDistanceFieldMode::OnFirstUse;
		/**
		 * Distance-field range in pixels (2..32), which is also the empty padding kept
		 * around every glyph in the atlas. Outline thickness + glow radius (or + shadow
		 * softness) can reach at most spread - 1 px. 0 picks about a third of the font
		 * size (minimum 4).
		 */
		uint8_t distanceFieldSpread = 0;
	};

	/** @brief Glyph metrics and atlas placement for a single character at one size. */
	struct GlyphDesc
	{
		int32_t offsetX;		///< Left edge of the atlas cell relative to the pen x.
		int32_t offsetY;		///< Top edge of the atlas cell relative to the top of the line.
		int32_t width;			///< Atlas cell width: coverage bitmap plus padding on both sides (0 for blank glyphs).
		int32_t height;			///< Atlas cell height: coverage bitmap plus padding on both sides (0 for blank glyphs).
		int32_t innerWidth;		///< Coverage bitmap width.
		int32_t innerHeight;	///< Coverage bitmap height.
		int32_t padding;		///< Empty texels kept around the bitmap on every side (the distance-field spread).
		int32_t totalHeight;	///< Line height of the font at this size.
		int32_t advanceX;		///< Horizontal advance in 26.6 fixed point.
		int32_t advanceY;		///< Vertical advance in 26.6 fixed point.
		wchar_t ch;
		RECT atlasRect;			///< Cell rectangle in atlas texels.
		float uv0[2];			///< Cell top-left in atlas UV.
		float uv1[2];			///< Cell bottom-right in atlas UV.
		int32_t baseline;		///< Distance from the top of the line to the baseline.
	};

	/** @brief Text alignment flags used by UI text rendering helpers. */
	enum FontAlign : uint8_t
	{
		None,
		CentreLR = HEX_BITSET(0),
		CentreUD = HEX_BITSET(1),
		Right	 = HEX_BITSET(2)
	};

	/** @brief Effects a text draw can enable. Each active layer is one instanced draw of the whole string. */
	enum class TextEffectFlags : uint8_t
	{
		None = 0,
		Shadow = HEX_BITSET(0),		///< Drop shadow (hard, or blurred with shadowSoftness > 0).
		Outline = HEX_BITSET(1),	///< Outline of outlineThickness px around the glyphs.
		Glow = HEX_BITSET(2),		///< Halo fading out over glowRadius px.
		Gradient = HEX_BITSET(3)	///< Vertical fill gradient: draw colour at the top of the line, gradientColour at the bottom.
	};

	/**
	 * @brief Per-draw text effect parameters.
	 *
	 * Everything here is read per draw call by the text shader, so any font can be
	 * drawn with any settings at any time; nothing is baked per effect. Distances are
	 * screen pixels at the baked font size. Outline thickness + glow radius (or
	 * + shadow softness) are clamped to the font's distance-field spread - 1
	 * (see FontImportOptions::distanceFieldSpread).
	 */
	struct TextEffectSettings
	{
		TextEffectFlags flags = TextEffectFlags::None;
		math::Color shadowColour = math::Color(0.0f, 0.0f, 0.0f, 0.75f);
		float shadowOffsetX = 1.0f;
		float shadowOffsetY = 1.0f;
		/** Shadow blur in px. 0 = hard shadow matching the glyph silhouette exactly. */
		float shadowSoftness = 0.0f;
		math::Color outlineColour = math::Color(0.0f, 0.0f, 0.0f, 1.0f);
		float outlineThickness = 1.0f;
		/** Glow colour; alpha is the glow's opacity right at the glyph (or outline) edge. */
		math::Color glowColour = math::Color(1.0f, 0.0f, 0.0f, 0.6f);
		float glowRadius = 2.0f;
		/** Bottom colour of the fill when TextEffectFlags::Gradient is set (the draw colour is the top). */
		math::Color gradientColour = math::Color(1.0f, 1.0f, 1.0f, 1.0f);

		bool HasEffects() const
		{
			return flags != TextEffectFlags::None;
		}

		bool Has(TextEffectFlags flag) const
		{
			return (static_cast<uint8_t>(flags) & static_cast<uint8_t>(flag)) != 0;
		}

		static TextEffectSettings Shadow()
		{
			TextEffectSettings shadow;
			shadow.flags = TextEffectFlags::Shadow;
			shadow.shadowOffsetX = shadow.shadowOffsetY = 2.0f;
			return shadow;
		}

		static TextEffectSettings SoftShadow(float softness = 2.0f)
		{
			TextEffectSettings shadow = Shadow();
			shadow.shadowSoftness = softness;
			return shadow;
		}

		static TextEffectSettings Outline(const math::Color& colour = math::Color(0.0f, 0.0f, 0.0f, 1.0f), float thickness = 1.0f)
		{
			TextEffectSettings outline;
			outline.flags = TextEffectFlags::Outline;
			outline.outlineColour = colour;
			outline.outlineThickness = thickness;
			return outline;
		}

		static TextEffectSettings Glow()
		{
			TextEffectSettings glow;
			glow.flags = TextEffectFlags::Glow;
			glow.glowRadius = 3.0f;
			return glow;
		}
	};

	DEFINE_ENUM_FLAG_OPERATORS(FontAlign);
	DEFINE_ENUM_FLAG_OPERATORS(TextEffectFlags);

	/** @brief Font resource abstraction used by UI and text rendering systems. */
	class HEX_API IFontResource : public IResource
	{
	public:
		/**
		 * @brief Checks whether a baked atlas exists for the requested size.
		 * @param size Font size in pixels.
		 * @return True if this size is available.
		 */
		virtual bool HasFontSize(int32_t size) { return false; }

		/**
		 * @brief Returns glyph metrics/atlas data for a character at the given size.
		 * @param size Font size in pixels.
		 * @param ch Unicode character.
		 */
		virtual GlyphDesc* GetGlyphFromChar(int32_t size, wchar_t ch) = 0;

		/**
		 * @brief Returns the texture atlas that stores glyph bitmaps for a size.
		 * @param size Font size in pixels.
		 */
		virtual ITexture2D* GetAtlas(int32_t size) = 0;

		/**
		 * @brief Measures the pixel bounds of an ASCII/UTF-8 string.
		 * @param fontSize Font size in pixels.
		 * @param text Input text.
		 * @param width Output width in pixels.
		 * @param height Output height in pixels.
		 */
		virtual void MeasureText(int32_t fontSize, const std::string& text, int32_t& width, int32_t& height) = 0;

		/**
		 * @brief Measures the pixel bounds of a wide-character string.
		 * @param fontSize Font size in pixels.
		 * @param text Input text.
		 * @param width Output width in pixels.
		 * @param height Output height in pixels.
		 */
		virtual void MeasureText(int32_t fontSize, const std::wstring& text, int32_t& width, int32_t& height) = 0;

		/**
		 * @brief Returns horizontal kerning offset between two glyphs.
		 * @param size Font size in pixels.
		 * @param first Left character.
		 * @param second Right character.
		 */
		virtual int32_t GetKerning(int32_t size, wchar_t first, wchar_t second) = 0;

		/**
		 * @brief Makes sure the signed-distance channel exists for a size, building it on first use.
		 *
		 * Building replaces the size's atlas texture and glyph data stays valid, but call
		 * this before GetAtlas() for the draw that needs the field.
		 * @return True if the atlas for this size now carries a distance field.
		 */
		virtual bool EnsureDistanceField(int32_t size) { return false; }

		/** @brief Distance-field spread in px for a size, or 0 if no distance field has been built. */
		virtual int32_t GetDistanceFieldSpread(int32_t size) const { return 0; }

		/** @brief Allocates per-instance UI draw data for the given font size. */
		virtual void CreateInstanceBuffer(int32_t size) = 0;

		/** @brief Checks whether an instance buffer already exists for this size. */
		virtual bool HasInstanceBuffer(int32_t size) const = 0;

		/** @brief Returns the UI instance buffer used to submit glyph quads for this size. */
		virtual UIInstance* GetInstanceBuffer(int32_t size) const = 0;

		/**
		 * @brief Loads/creates a font resource.
		 * @param path Source font path.
		 * @param options Optional import options.
		 */
		static std::shared_ptr<IFontResource> Create(const fs::path& path, FontImportOptions* options);
	};
}
