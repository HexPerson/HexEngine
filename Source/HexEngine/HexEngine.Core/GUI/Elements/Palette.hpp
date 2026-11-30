#pragma once

#include "../../Required.hpp"

// HexEngine UI palette.
//
// Derived from the brand art (Launcher/media: emblem, wordmark, intro stills):
// a deep navy backdrop, an electric cyan gradient, a teal shadow facet and a
// cool near-white. Everything the editor and the core GUI draw should come
// from here (directly, or through Style::CreateDefaultStyle) rather than from
// ad-hoc RGB literals, so the look can be tuned in one place.
//
// Surfaces form a navy ramp from darkest (Void) to lightest (Surface5); higher
// numbers sit "closer" to the viewer (raised controls, hover states).

namespace HexEngine::Palette
{
	constexpr math::Color Rgb(int r, int g, int b, int a = 255)
	{
		return math::Color(r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f);
	}

	constexpr math::Color WithAlpha(const math::Color& c, float alpha)
	{
		return math::Color(c.x, c.y, c.z, alpha);
	}

	// --- Brand (sampled from the logo art) ---------------------------------
	inline constexpr math::Color BrandAbyss		= Rgb(7, 12, 19);		// #070C13 backdrop
	inline constexpr math::Color BrandCyan		= Rgb(18, 232, 248);	// #12E8F8 gradient top / wordmark
	inline constexpr math::Color BrandCyanDeep	= Rgb(0, 196, 224);		// #00C4E0 gradient bottom
	inline constexpr math::Color BrandTeal		= Rgb(18, 108, 124);	// #126C7C emblem shadow facet
	inline constexpr math::Color BrandFrost		= Rgb(244, 247, 250);	// #F4F7FA letterforms

	// --- Surfaces (navy ramp) -----------------------------------------------
	inline constexpr math::Color Void			= Rgb(4, 7, 11);		// hard outlines, frames
	inline constexpr math::Color Surface0		= Rgb(10, 16, 24);		// sunken: text fields, tracks, wells
	inline constexpr math::Color Surface1		= Rgb(14, 22, 32);		// panels, lists, tab bodies
	inline constexpr math::Color Surface2		= Rgb(18, 28, 40);		// window / dock background
	inline constexpr math::Color Surface3		= Rgb(24, 37, 52);		// raised: buttons, title bars, widgets
	inline constexpr math::Color Surface4		= Rgb(31, 47, 65);		// raised + hovered, popups
	inline constexpr math::Color Surface5		= Rgb(40, 60, 82);		// strongest neutral fill
	inline constexpr math::Color Line			= Rgb(36, 52, 70);		// soft separators and frames
	inline constexpr math::Color Selection		= Rgb(20, 62, 78);		// teal-tinted selected row / track

	// --- Text ---------------------------------------------------------------
	inline constexpr math::Color TextPrimary	= Rgb(218, 228, 238);
	inline constexpr math::Color TextBright		= BrandFrost;
	inline constexpr math::Color TextMuted		= Rgb(128, 146, 166);	// secondary lines, icons
	inline constexpr math::Color TextFaint		= Rgb(88, 104, 122);	// prefixes, placeholders
	inline constexpr math::Color TextOnAccent	= BrandAbyss;			// text on cyan / axis fills

	// --- Accent -------------------------------------------------------------
	inline constexpr math::Color Accent			= BrandCyanDeep;		// fills that carry dark text
	inline constexpr math::Color AccentBright	= BrandCyan;			// highlighted text, focus rings
	inline constexpr math::Color AccentStrong	= Rgb(0, 128, 156);		// fills that carry light text
	inline constexpr math::Color AccentMuted	= BrandTeal;
	inline constexpr math::Color AccentSoft		= WithAlpha(BrandCyan, 0.16f);		// marquee / drop overlays
	inline constexpr math::Color AccentFrame	= WithAlpha(BrandCyanDeep, 0.9f);	// overlay outlines

	// --- Semantic -----------------------------------------------------------
	inline constexpr math::Color Success		= Rgb(38, 204, 140);
	inline constexpr math::Color SuccessStrong	= Rgb(22, 150, 100);
	inline constexpr math::Color SuccessDeep	= Rgb(20, 110, 80);
	inline constexpr math::Color SuccessSurface	= Rgb(16, 48, 42);
	inline constexpr math::Color SuccessBorder	= Rgb(46, 150, 112);
	inline constexpr math::Color SuccessText	= Rgb(150, 240, 204);

	inline constexpr math::Color Warning		= Rgb(245, 182, 66);
	inline constexpr math::Color WarningDeep	= Rgb(196, 130, 36);
	inline constexpr math::Color Orange			= Rgb(240, 128, 56);

	inline constexpr math::Color Danger			= Rgb(240, 82, 92);
	inline constexpr math::Color DangerDeep		= Rgb(206, 40, 56);

	// --- Axes (X red, Y green, Z blue; Z leans toward the brand cyan) --------
	inline constexpr math::Color AxisX			= Rgb(240, 84, 96);
	inline constexpr math::Color AxisY			= Rgb(108, 214, 104);
	inline constexpr math::Color AxisZ			= Rgb(40, 150, 245);
}
