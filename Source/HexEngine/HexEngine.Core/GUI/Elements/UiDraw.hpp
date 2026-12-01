
#pragma once

#include "Palette.hpp"
#include "../GuiRenderer.hpp"
#include <algorithm>

// Shared drawing recipes so popups, menus, lists and dialogs read as one UI.
namespace HexEngine::UiDraw
{
	/** Soft drop shadow under a floating surface (popups, menus, dialogs). Draw before the surface. */
	inline void DropShadow(GuiRenderer* renderer, int32_t x, int32_t y, int32_t w, int32_t h)
	{
		renderer->FillQuad(x - 1, y + 1, w + 3, h + 4, Palette::WithAlpha(Palette::Void, 0.22f));
		renderer->FillQuad(x + 1, y + 3, w + 1, h + 2, Palette::WithAlpha(Palette::Void, 0.38f));
	}

	/** List / menu row state: selected = teal fill + cyan bar on the left; hovered = faint lift. */
	inline void RowHighlight(GuiRenderer* renderer, int32_t x, int32_t y, int32_t w, int32_t h, bool selected, bool hovered)
	{
		if (selected)
		{
			renderer->FillQuad(x, y, w, h, Palette::Selection);
			renderer->FillQuad(x, y, 2, h, Palette::Accent);
		}
		else if (hovered)
		{
			renderer->FillQuad(x, y, w, h, Palette::WithAlpha(Palette::TextPrimary, 0.07f));
		}
	}

	/** Floating surface: shadow, body, soft frame. */
	inline void FloatingPanel(GuiRenderer* renderer, int32_t x, int32_t y, int32_t w, int32_t h, const math::Color& body = Palette::Surface3)
	{
		DropShadow(renderer, x, y, w, h);
		renderer->FillQuad(x, y, w, h, body);
		renderer->Frame(x, y, w, h, 1, Palette::Line);
	}

	/** Right-pointing (open = false) or down-pointing (open = true) chevron, about `size` px. */
	inline void Chevron(GuiRenderer* renderer, int32_t cx, int32_t cy, int32_t size, bool open, const math::Color& colour)
	{
		const int32_t a = std::max(2, size / 2);
		for (int32_t t = 0; t < 2; ++t)	// 2 px stroke
		{
			if (open)
			{
				renderer->Line(cx - a, cy - a / 2 + t, cx, cy + a / 2 + t, colour);
				renderer->Line(cx, cy + a / 2 + t, cx + a, cy - a / 2 + t, colour);
			}
			else
			{
				renderer->Line(cx - a / 2 + t, cy - a, cx + a / 2 + t, cy, colour);
				renderer->Line(cx + a / 2 + t, cy, cx - a / 2 + t, cy + a, colour);
			}
		}
	}
}
