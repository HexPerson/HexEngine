
#include "TabItem.hpp"
#include "../GuiRenderer.hpp"
#include "TabView.hpp"
#include "../UIManager.hpp"
#include <algorithm>

namespace HexEngine
{
	namespace
	{
		constexpr int32_t kTabPaddingX = 12;		// space either side of the label
		constexpr int32_t kAccentHeight = 2;		// cyan bar along the top of the active tab
		constexpr int32_t kCloseSize = 14;			// close glyph hover box
		constexpr int32_t kCloseGapLeft = 6;		// label -> close box
		constexpr int32_t kCloseGapRight = 5;		// close box -> tab edge
		constexpr int32_t kCloseHitWidth = kCloseSize + kCloseGapRight + 3;
		constexpr int32_t kSeparatorInset = 6;		// vertical inset of the divider between idle tabs
		constexpr auto kLabelFont = Style::FontSize::Tiny;

		void DrawCloseGlyph(GuiRenderer* renderer, int32_t boxX, int32_t boxY, const math::Color& colour)
		{
			// A crisp 'x': two 2px diagonals, centred in the hover box.
			constexpr int32_t arm = 3;
			const int32_t cx = boxX + kCloseSize / 2;
			const int32_t cy = boxY + kCloseSize / 2;
			for (int32_t t = 0; t < 2; ++t)
			{
				renderer->Line(cx - arm + t, cy - arm, cx + arm + 1 + t, cy + arm + 1, colour);
				renderer->Line(cx + arm + t, cy - arm, cx - arm - 1 + t, cy + arm + 1, colour);
			}
		}
	}

	TabItem::TabItem(TabView* parent, const Point& position, const Point& size, const std::wstring& label) :
		Element(parent, position, size),
		_label(label)
	{}

	bool TabItem::IsNextTabSelected() const
	{
		auto* view = dynamic_cast<TabView*>(GetParent());
		if (view == nullptr)
			return false;

		const auto& tabs = view->GetTabs();
		for (size_t i = 0; i + 1 < tabs.size(); ++i)
		{
			if (tabs[i] == this)
				return tabs[i + 1]->IsSelected();
		}

		// Last tab: no divider after it either.
		return true;
	}

	void TabItem::Render(GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		const auto& pos = GetAbsolutePosition();

		// The tab visual only covers the header, not the whole tab view.
		const int32_t tabWidth = GetTabWidth();
		const int32_t tabHeight = renderer->_style.tab_height;

		const bool hovered = IsMouseOverClipped(pos.x, pos.y, tabWidth, tabHeight);
		const bool closeHovered = _closable && IsMouseOverCloseButton();
		const bool nextSelected = IsNextTabSelected();
		if (hovered != _hovered || closeHovered != _closeHovered || nextSelected != _nextSelected)
		{
			_hovered = hovered;
			_closeHovered = closeHovered;
			_nextSelected = nextSelected;
			_canvas.Redraw();
		}

		if (_canvas.BeginDraw(renderer, (uint32_t)tabWidth, (uint32_t)tabHeight))
		{
			const auto& style = renderer->_style;
			const int32_t textY = tabHeight / 2 + (_selected ? 1 : 0);

			math::Color labelColour;
			if (_selected)
			{
				// Active: body-coloured, so it reads as the top of the panel
				// below (it covers the strip's bottom line), with side borders
				// and an accent bar.
				renderer->FillQuad(0, 0, tabWidth, tabHeight, style.tabview_back);
				renderer->FillQuad(0, 0, 1, tabHeight, style.tabview_border);
				renderer->FillQuad(tabWidth - 1, 0, 1, tabHeight, style.tabview_border);
				renderer->FillQuad(0, 0, tabWidth, kAccentHeight, style.tabview_tab_highlight);
				labelColour = style.tabview_text_highlight;
			}
			else
			{
				// Idle: part of the strip; hover lifts it slightly.
				renderer->FillQuad(0, 0, tabWidth, tabHeight, hovered ? style.tabview_back : style.tabview_tab_back);
				renderer->FillQuad(0, tabHeight - 1, tabWidth, 1, style.tabview_border);

				// Divider to the next idle tab (the active tab draws its own edge).
				if (!hovered && !_nextSelected)
					renderer->FillQuad(tabWidth - 1, kSeparatorInset, 1, std::max(1, tabHeight - kSeparatorInset * 2), style.tabview_border);

				labelColour = hovered ? Palette::TextPrimary : Palette::TextMuted;
			}

			renderer->PrintText(style.font.get(), (uint8_t)kLabelFont, kTabPaddingX, textY, labelColour, FontAlign::CentreUD, _label);

			if (_closable)
			{
				const int32_t boxX = tabWidth - kCloseGapRight - kCloseSize;
				const int32_t boxY = (tabHeight - kCloseSize) / 2 + (_selected ? 1 : 0);

				math::Color glyph = Palette::TextFaint;
				if (_closeHovered)
				{
					renderer->FillQuad(boxX, boxY, kCloseSize, kCloseSize, Palette::Surface5);
					glyph = Palette::TextBright;
				}
				else if (_selected || hovered)
				{
					glyph = Palette::TextMuted;
				}

				DrawCloseGlyph(renderer, boxX, boxY, glyph);
			}

			_canvas.EndDraw(renderer);
		}

		_canvas.Present(renderer, pos.x, pos.y, tabWidth, tabHeight);
	}

	bool TabItem::OnInputEvent(InputEvent event, InputData* data)
	{	
		if (_closable && event == InputEvent::MouseDown && data->MouseDown.button == VK_LBUTTON && IsMouseOverCloseButton())
		{
			if (!_onClose || _onClose())
				((TabView*)GetParent())->RemoveTab(this);
			return true;
		}

		if (event == InputEvent::MouseDown && data->MouseDown.button == VK_LBUTTON &&
			IsMouseOver(GetAbsolutePosition(), Point(GetTabWidth(), g_pEnv->GetUIManager().GetRenderer()->_style.tab_height)))
		{
			((TabView*)GetParent())->SetActiveTab(this);			
			return true;
		}

		return Element::OnInputEvent(event, data);
	}

	void TabItem::SetSelected(bool selected)
	{
		const bool changed = _selected != selected;
		_selected = selected;

		for (auto& child : _children)
		{
			if (selected)
				child->EnableRecursive();
			else
				child->DisableRecursive();
		}

		_canvas.Redraw();

		if (changed && _onSelectedChanged)
			_onSelectedChanged(selected);
	}

	void TabItem::SetClosable(bool closable, OnCloseFn onClose)
	{
		_closable = closable;
		_onClose = std::move(onClose);
		_tabWidth = 0;	// the header grows by the close button
		_canvas.Redraw();
		if (auto* view = dynamic_cast<TabView*>(GetParent()); view != nullptr)
			view->Relayout();
	}

	bool TabItem::IsMouseOverCloseButton() const
	{
		const auto pos = GetAbsolutePosition();
		const int32_t width = const_cast<TabItem*>(this)->GetTabWidth();
		return IsMouseOverClipped(pos.x + width - kCloseHitWidth, pos.y, kCloseHitWidth, g_pEnv->GetUIManager().GetRenderer()->_style.tab_height);
	}

	int32_t TabItem::GetTabWidth()
	{
		if (_tabWidth == 0)
		{
			int32_t width, height;
			g_pEnv->GetUIManager().GetRenderer()->_style.font->MeasureText((int32_t)kLabelFont, _label, width, height);

			_tabWidth = _closable
				? kTabPaddingX + width + kCloseGapLeft + kCloseSize + kCloseGapRight
				: kTabPaddingX + width + kTabPaddingX;
		}

		return _tabWidth;
	}
}