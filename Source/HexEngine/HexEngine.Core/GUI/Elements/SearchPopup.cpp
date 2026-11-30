
#include "SearchPopup.hpp"
#include "LineEdit.hpp"
#include "Palette.hpp"
#include "../GuiRenderer.hpp"
#include "../UIManager.hpp"
#include <algorithm>
#include <cwctype>

namespace HexEngine
{
	namespace
	{
		constexpr int32_t kPad = 6;				// inner padding
		constexpr int32_t kFieldHeight = 22;		// search box
		constexpr int32_t kGap = 5;				// field -> list -> footer
		constexpr int32_t kRowHeight = 22;
		constexpr int32_t kTextInset = 9;			// row text from the list's left edge
		constexpr int32_t kMaxRows = 14;
		constexpr int32_t kMinRowsBeforeFlip = 5;	// fewer rows than this below the anchor: try above
		constexpr int32_t kFooterHeight = 16;
		constexpr int32_t kAnchorGap = 2;
		constexpr int32_t kScreenMargin = 8;
		constexpr int32_t kMinWidth = 240;
		constexpr int32_t kScrollbarWidth = 4;
		constexpr int32_t kWheelRows = 3;
		constexpr auto kFont = Style::FontSize::Tiny;

		std::wstring ToLower(const std::wstring& text)
		{
			std::wstring lowered = text;
			std::transform(lowered.begin(), lowered.end(), lowered.begin(),
				[](wchar_t c) { return (wchar_t)std::towlower(c); });
			return lowered;
		}

		std::vector<std::wstring> Tokenise(const std::wstring& text)
		{
			std::vector<std::wstring> tokens;
			std::wstring current;
			for (wchar_t c : text)
			{
				if (std::iswspace(c))
				{
					if (!current.empty())
						tokens.push_back(ToLower(current));
					current.clear();
				}
				else
				{
					current.push_back(c);
				}
			}
			if (!current.empty())
				tokens.push_back(ToLower(current));
			return tokens;
		}

		// Height of everything except the list rows.
		constexpr int32_t ChromeHeight()
		{
			return kPad + kFieldHeight + kGap + kGap + kFooterHeight + kPad / 2;
		}
	}

	// The search box. It keeps keyboard focus (so the editor treats keys as
	// typing and its hotkeys stay quiet) and hands navigation keys to the popup
	// before LineEdit would eat them (Enter clears LineEdit focus).
	class SearchPopup::SearchField final : public LineEdit
	{
	public:
		SearchField(SearchPopup* owner, const Point& position, const Point& size) :
			LineEdit(owner, position, size, L""),
			_owner(owner)
		{}

		virtual bool OnInputEvent(InputEvent event, InputData* data) override
		{
			if (_hasInputFocus)
			{
				if (event == InputEvent::KeyDown && _owner->HandleNavigationKey(data->KeyDown.key))
					return true;

				// Their KeyDown already acted; don't type them.
				if (event == InputEvent::Char && (data->Char.ch == VK_RETURN || data->Char.ch == VK_ESCAPE || data->Char.ch == VK_TAB))
					return true;
			}

			return LineEdit::OnInputEvent(event, data);
		}

	private:
		SearchPopup* _owner = nullptr;
	};

	SearchPopup* SearchPopup::Show(Element* anchor, std::vector<Item> items, const std::wstring& placeholder, const std::wstring& emptyText, OnClosedFn onClosed)
	{
		auto& ui = g_pEnv->GetUIManager();
		auto* popup = new SearchPopup(ui.GetRootElement(), anchor, std::move(items), placeholder, emptyText, std::move(onClosed));
		ui.SetInputFocus(popup->_field);
		return popup;
	}

	SearchPopup::SearchPopup(Element* parent, Element* anchor, std::vector<Item> items, const std::wstring& placeholder, const std::wstring& emptyText, OnClosedFn onClosed) :
		Element(parent, Point(0, 0), Point(std::max(kMinWidth, anchor != nullptr ? anchor->GetSize().x : kMinWidth), 100)),
		_anchor(anchor),
		_items(std::move(items)),
		_placeholder(placeholder),
		_emptyText(emptyText),
		_onClosed(std::move(onClosed))
	{
		std::stable_sort(_items.begin(), _items.end(), [](const Item& a, const Item& b)
		{
			return ToLower(a.label) < ToLower(b.label);
		});

		_field = new SearchField(this, Point(kPad, kPad), Point(_size.x - kPad * 2, kFieldHeight));
		_field->SetIcon(ITexture2D::Create("EngineData.Textures/UI/magnifying_glass.png"), Palette::TextMuted);
		_field->SetDoesCallbackWaitForReturn(false);
		_field->SetOnInputFn([this](LineEdit*, const std::wstring& value) { ApplyFilter(value); });

		ApplyFilter(L"");
		UpdateLayout();
	}

	SearchPopup::~SearchPopup()
	{
		if (!_closed)
		{
			_closed = true;
			if (_onClosed)
				_onClosed();
		}
	}

	void SearchPopup::Close()
	{
		if (_closed)
			return;

		_closed = true;
		DeleteMe();

		auto onClosed = std::move(_onClosed);
		_onClosed = nullptr;
		if (onClosed)
			onClosed();
	}

	void SearchPopup::UpdateLayout()
	{
		// Fixed height for the popup's lifetime (sized for the full list), so
		// it doesn't jump around while filtering.
		auto& ui = g_pEnv->GetUIManager();
		const int32_t screenW = (int32_t)ui.GetWidth();
		const int32_t screenH = (int32_t)ui.GetHeight();

		const Point parentAbs = _parent != nullptr ? _parent->GetAbsolutePosition() : Point(0, 0);
		const Point anchorAbs = _anchor != nullptr ? _anchor->GetAbsolutePosition() : parentAbs;
		const int32_t anchorH = _anchor != nullptr ? _anchor->GetSize().y : 0;

		const int32_t wantedRows = std::clamp((int32_t)_items.size(), 1, kMaxRows);
		const int32_t belowY = anchorAbs.y + anchorH + kAnchorGap;
		const int32_t rowsBelow = (screenH - kScreenMargin - belowY - ChromeHeight()) / kRowHeight;
		const int32_t rowsAbove = (anchorAbs.y - kAnchorGap - kScreenMargin - ChromeHeight()) / kRowHeight;

		const bool openBelow = rowsBelow >= std::min(wantedRows, kMinRowsBeforeFlip) || rowsBelow >= rowsAbove;
		_visibleRows = std::max(1, std::min(wantedRows, openBelow ? rowsBelow : rowsAbove));

		const int32_t height = ChromeHeight() + _visibleRows * kRowHeight;
		const int32_t y = openBelow ? belowY : anchorAbs.y - kAnchorGap - height;
		const int32_t x = std::clamp(anchorAbs.x, kScreenMargin, std::max(kScreenMargin, screenW - kScreenMargin - _size.x));

		_size.y = height;
		_position = Point(x, y) - parentAbs;
	}

	void SearchPopup::ApplyFilter(const std::wstring& text)
	{
		const auto tokens = Tokenise(text);
		_firstToken = tokens.empty() ? L"" : tokens.front();

		_filtered.clear();
		for (int32_t i = 0; i < (int32_t)_items.size(); ++i)
		{
			const std::wstring label = ToLower(_items[i].label);
			const bool matches = std::all_of(tokens.begin(), tokens.end(),
				[&](const std::wstring& token) { return label.find(token) != std::wstring::npos; });
			if (matches)
				_filtered.push_back(i);
		}

		_scrollRow = 0;
		_highlighted = -1;
		for (int32_t i = 0; i < (int32_t)_filtered.size(); ++i)
		{
			if (_items[_filtered[i]].enabled)
			{
				_highlighted = i;
				break;
			}
		}
		EnsureHighlightVisible();
	}

	int32_t SearchPopup::GetListTop() const
	{
		return kPad + kFieldHeight + kGap;
	}

	int32_t SearchPopup::GetListHeight() const
	{
		return _visibleRows * kRowHeight;
	}

	void SearchPopup::MoveHighlight(int32_t delta)
	{
		const int32_t count = (int32_t)_filtered.size();
		if (count == 0 || delta == 0)
			return;

		const int32_t dir = delta > 0 ? 1 : -1;
		const int32_t start = _highlighted < 0 ? (dir > 0 ? -1 : count) : _highlighted;
		int32_t target = std::clamp(start + delta, 0, count - 1);

		// Land on a pickable row: keep going the same way, else back the other way.
		int32_t found = -1;
		for (int32_t i = target; i >= 0 && i < count; i += dir)
		{
			if (_items[_filtered[i]].enabled) { found = i; break; }
		}
		if (found < 0)
		{
			for (int32_t i = target; i >= 0 && i < count; i -= dir)
			{
				if (_items[_filtered[i]].enabled) { found = i; break; }
			}
		}

		if (found >= 0)
		{
			_highlighted = found;
			EnsureHighlightVisible();
		}
	}

	void SearchPopup::EnsureHighlightVisible()
	{
		if (_highlighted < 0 || _visibleRows <= 0)
			return;

		if (_highlighted < _scrollRow)
			_scrollRow = _highlighted;
		else if (_highlighted >= _scrollRow + _visibleRows)
			_scrollRow = _highlighted - _visibleRows + 1;
	}

	void SearchPopup::PickHighlighted()
	{
		if (_highlighted < 0 || _highlighted >= (int32_t)_filtered.size())
			return;

		const Item& item = _items[_filtered[_highlighted]];
		if (!item.enabled)
			return;

		// Close first: picking may rebuild the UI that opened us.
		auto onPick = item.onPick;
		Close();
		if (onPick)
			onPick();
	}

	bool SearchPopup::HandleNavigationKey(int32_t key)
	{
		const int32_t count = (int32_t)_filtered.size();
		switch (key)
		{
		case VK_UP:		MoveHighlight(-1); return true;
		case VK_DOWN:	MoveHighlight(1); return true;
		case VK_PRIOR:	MoveHighlight(-std::max(1, _visibleRows - 1)); return true;
		case VK_NEXT:	MoveHighlight(std::max(1, _visibleRows - 1)); return true;
		case VK_HOME:	MoveHighlight(-count); return true;
		case VK_END:	MoveHighlight(count); return true;
		case VK_RETURN:	PickHighlighted(); return true;
		case VK_ESCAPE:	Close(); return true;
		default:		return false;
		}
	}

	int32_t SearchPopup::RowAt(int32_t mouseX, int32_t mouseY) const
	{
		const Point pos = GetAbsolutePosition();
		const int32_t listX = pos.x + kPad;
		const int32_t listW = _size.x - kPad * 2;
		const int32_t listY = pos.y + GetListTop();

		if (mouseX < listX || mouseX >= listX + listW || mouseY < listY || mouseY >= listY + GetListHeight())
			return -1;

		const int32_t index = _scrollRow + (mouseY - listY) / kRowHeight;
		return index < (int32_t)_filtered.size() ? index : -1;
	}

	void SearchPopup::Render(GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		(void)w;
		(void)h;

		const Point pos = GetAbsolutePosition();
		const auto& style = renderer->_style;
		IFontResource* font = style.font.get();
		const uint8_t fontSize = (uint8_t)kFont;

		// Drop shadow, body, frame.
		renderer->FillQuad(pos.x + 3, pos.y + 4, _size.x, _size.y, Palette::WithAlpha(Palette::Void, 0.45f));
		renderer->FillQuad(pos.x, pos.y, _size.x, _size.y, Palette::Surface3);
		renderer->Frame(pos.x, pos.y, _size.x, _size.y, 1, Palette::Line);

		// List well.
		const int32_t listX = pos.x + kPad;
		const int32_t listW = _size.x - kPad * 2;
		const int32_t listY = pos.y + GetListTop();
		const int32_t listH = GetListHeight();
		const int32_t total = (int32_t)_filtered.size();
		const bool scrollable = total > _visibleRows;
		const int32_t rowW = listW - (scrollable ? kScrollbarWidth + 2 : 0);

		renderer->FillQuad(listX, listY, listW, listH, Palette::Surface1);
		renderer->Frame(listX, listY, listW, listH, 1, Palette::Void);

		if (total == 0)
		{
			renderer->PrintText(font, fontSize, listX + listW / 2, listY + std::min(listH, kRowHeight * 2) / 2,
				Palette::TextMuted, FontAlign::CentreLR | FontAlign::CentreUD, _emptyText);
		}

		for (int32_t r = 0; r < _visibleRows; ++r)
		{
			const int32_t index = _scrollRow + r;
			if (index >= total)
				break;

			const Item& item = _items[_filtered[index]];
			const int32_t rowY = listY + r * kRowHeight;
			const int32_t textY = rowY + kRowHeight / 2;
			const bool highlighted = index == _highlighted;

			if (highlighted)
			{
				renderer->FillQuad(listX + 1, rowY, rowW - 1, kRowHeight, Palette::Selection);
				renderer->FillQuad(listX + 1, rowY, 2, kRowHeight, Palette::Accent);
			}

			const math::Color textColour = !item.enabled ? Palette::TextFaint
				: highlighted ? Palette::TextBright
				: Palette::TextPrimary;

			int32_t textX = listX + kTextInset;

			// Show which part matched the first search word.
			size_t matchAt = std::wstring::npos;
			if (item.enabled && !_firstToken.empty())
				matchAt = ToLower(item.label).find(_firstToken);

			if (matchAt == std::wstring::npos)
			{
				renderer->PrintText(font, fontSize, textX, textY, textColour, FontAlign::CentreUD, item.label);
			}
			else
			{
				const std::wstring before = item.label.substr(0, matchAt);
				const std::wstring match = item.label.substr(matchAt, _firstToken.size());
				const std::wstring after = item.label.substr(matchAt + _firstToken.size());
				int32_t partW = 0, partH = 0;

				if (!before.empty())
				{
					renderer->PrintText(font, fontSize, textX, textY, textColour, FontAlign::CentreUD, before);
					font->MeasureText(fontSize, before, partW, partH);
					textX += partW;
				}

				renderer->PrintText(font, fontSize, textX, textY, Palette::AccentBright, FontAlign::CentreUD, match);
				font->MeasureText(fontSize, match, partW, partH);
				textX += partW;

				if (!after.empty())
					renderer->PrintText(font, fontSize, textX, textY, textColour, FontAlign::CentreUD, after);
			}

			if (!item.detail.empty())
			{
				renderer->PrintText(font, fontSize, listX + rowW - kTextInset, textY,
					Palette::TextFaint, FontAlign::Right | FontAlign::CentreUD, item.detail);
			}
		}

		if (scrollable)
		{
			const int32_t trackX = listX + listW - kScrollbarWidth - 2;
			const int32_t thumbH = std::max(14, listH * _visibleRows / total);
			const int32_t maxScroll = std::max(1, total - _visibleRows);
			const int32_t thumbY = listY + (listH - thumbH) * _scrollRow / maxScroll;
			renderer->FillQuad(trackX, listY + 1, kScrollbarWidth, listH - 2, Palette::Surface0);
			renderer->FillQuad(trackX, thumbY + 1, kScrollbarWidth, std::max(1, thumbH - 2), Palette::Surface5);
		}

		// Footer: result count and key hints.
		const int32_t footerY = listY + listH + kGap + kFooterHeight / 2;
		renderer->PrintText(font, fontSize, listX + 2, footerY, Palette::TextFaint, FontAlign::CentreUD,
			std::format(L"{} of {}", total, _items.size()));
		renderer->PrintText(font, fontSize, listX + listW - 2, footerY, Palette::TextFaint, FontAlign::Right | FontAlign::CentreUD,
			L"Enter to select, Esc to close");
	}

	void SearchPopup::PostRenderChildren(GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		(void)w;
		(void)h;

		// Placeholder in the empty search box, after its magnifying glass.
		if (_field != nullptr && _field->GetValue().empty())
		{
			const Point fieldPos = _field->GetAbsolutePosition();
			const int32_t textX = fieldPos.x + 4 + (kFieldHeight - 3) + 4 + 2;
			renderer->PrintText(renderer->_style.font.get(), (uint8_t)kFont, textX, fieldPos.y + kFieldHeight / 2,
				Palette::TextFaint, FontAlign::CentreUD, _placeholder);
		}
	}

	bool SearchPopup::OnInputEvent(InputEvent event, InputData* data)
	{
		if (_closed)
			return false;

		const Point pos = GetAbsolutePosition();

		switch (event)
		{
		case InputEvent::MouseMove:
		{
			int32_t mx = 0, my = 0;
			g_pEnv->_inputSystem->GetMousePosition(mx, my);
			if (const int32_t row = RowAt(mx, my); row >= 0 && _items[_filtered[row]].enabled)
				_highlighted = row;
			return false;
		}

		case InputEvent::MouseWheel:
		{
			if (!IsMouseOver(true))
				return false;

			const int32_t maxScroll = std::max(0, (int32_t)_filtered.size() - _visibleRows);
			const int32_t step = data->MouseWheel.delta > 0.0f ? -kWheelRows : kWheelRows;
			_scrollRow = std::clamp(_scrollRow + step, 0, maxScroll);
			return true;
		}

		case InputEvent::MouseDown:
		case InputEvent::MouseDoubleClick:
		{
			const int32_t mx = data->MouseDown.xpos;
			const int32_t my = data->MouseDown.ypos;

			if (IsMouseOver(pos.x, pos.y, _size.x, _size.y))
			{
				if (const int32_t row = RowAt(mx, my); row >= 0)
				{
					_highlighted = row;
					PickHighlighted();
					return true;
				}

				// Anywhere else inside: keep typing in the search box.
				g_pEnv->GetUIManager().SetInputFocus(_field);
				return true;
			}

			// A click on the anchor (the button that opened us) just closes;
			// swallowing it stops the button reopening the popup straight away.
			if (_anchor != nullptr && IsMouseOver(_anchor->GetAbsolutePosition(), _anchor->GetSize()))
			{
				Close();
				return true;
			}

			Close();
			return false;
		}

		case InputEvent::KeyDown:
			// Navigate even if the box lost focus, and swallow every other key
			// while open so editor shortcuts (Delete removing the entity, ...)
			// don't fire underneath.
			HandleNavigationKey(data->KeyDown.key);
			return true;

		case InputEvent::Char:
			// Typing with the box unfocused: put focus back and type into it.
			g_pEnv->GetUIManager().SetInputFocus(_field);
			return _field->OnInputEvent(event, data);

		default:
			return false;
		}
	}
}
