
#include "MenuBar.hpp"
#include "../GuiRenderer.hpp"
#include "UiDraw.hpp"
#include <algorithm>

namespace HexEngine
{
	const int32_t MenuItemHeight = 22;

	MenuBar::MenuBar(Element* parent, const Point& position, const Point& size) :
		Element(parent, position, size)
	{
	}

	MenuBar::~MenuBar()
	{
		// recursively remove all menu items starting at the root
		for (auto& child : _rootItems)
			RemoveMenuItem(child);
	}

	void MenuBar::AddRootItem(RootItem* item)
	{
		item->idx = (int32_t)_rootItems.size();
		_rootItems.push_back(item);
	}

	void MenuBar::AddSubItem(RootItem* parent, Item* item)
	{
		item->parent = parent;
		item->idx = (int32_t)parent->items.size();
		parent->items.push_back(item);
	}

	void MenuBar::RemoveMenuItem(Item* item)
	{
		for (auto& child : item->items)
		{
			RemoveMenuItem(child);
		}

		SAFE_DELETE(item);
	}

	namespace
	{
		constexpr int32_t kRootPadX = 10;		// text inset inside a root item's hover pill
		constexpr int32_t kRootStartX = 8;
		constexpr int32_t kRootSpacing = 2;
		constexpr int32_t kRootPillInsetY = 3;
		constexpr int32_t kMenuPadY = 4;
		constexpr int32_t kMenuTextPadX = 12;
		constexpr int32_t kMenuShortcutGap = 28;
		constexpr int32_t kMenuMinWidth = 180;
		constexpr int32_t kDividerHeight = 9;
		constexpr auto kFont = Style::FontSize::Tiny;

		bool IsDivider(const MenuBar::Item* item)
		{
			return item->name == L"-";
		}

		void SplitShortcut(const std::wstring& name, std::wstring& label, std::wstring& shortcut)
		{
			const size_t tab = name.find(L'\t');
			label = tab == std::wstring::npos ? name : name.substr(0, tab);
			shortcut = tab == std::wstring::npos ? L"" : name.substr(tab + 1);
		}
	}

	void MenuBar::Render(GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		// Flat bar with a soft bottom edge.
		renderer->FillQuad(_position.x, _position.y, _size.x, _size.y, renderer->_style.win_back);
		renderer->FillQuad(_position.x, _position.y + _size.y - 1, _size.x, 1, Palette::Line);

		RenderRootItems(renderer, _position.x, _position.y, w, h);
	}

	void MenuBar::RenderRootItems(GuiRenderer* renderer, int32_t x, int32_t y, uint32_t w, uint32_t h)
	{
		x += kRootStartX;

		_rootHoverIdx = -1;

		const bool anyOpen = IsOpen();
		int32_t idx = 0;
		Item* openItem = nullptr;
		int32_t openX = 0;

		for (auto& item : _rootItems)
		{
			Point textSize;
			renderer->_style.font->MeasureText((int32_t)kFont, item->name, textSize.x, textSize.y);

			const int32_t pillW = textSize.x + kRootPadX * 2;
			const int32_t pillY = y + kRootPillInsetY;
			const int32_t pillH = _size.y - kRootPillInsetY * 2;
			const bool hovered = IsMouseOver(Point(x, y), Point(pillW, _size.y));

			if (hovered)
			{
				_rootHoverIdx = idx;

				// With a menu open, moving across the bar switches menus.
				if (anyOpen && !item->isOpen)
				{
					for (auto& other : _rootItems)
						other->isOpen = false;
					item->isOpen = true;
				}
			}

			if (item->isOpen)
				renderer->FillQuad(x, pillY, pillW, pillH, Palette::Selection);
			else if (hovered)
				renderer->FillQuad(x, pillY, pillW, pillH, Palette::WithAlpha(Palette::TextPrimary, 0.07f));

			renderer->PrintText(renderer->_style.font.get(), (uint8_t)kFont, x + kRootPadX, y + _size.y / 2,
				item->isOpen || hovered ? Palette::TextBright : renderer->_style.text_regular, FontAlign::CentreUD, item->name);

			if (item->isOpen)
			{
				openItem = item;
				openX = x;
			}

			x += pillW + kRootSpacing;
			idx++;
		}

		// Drawn after the bar so it sits over the remaining root items.
		if (openItem != nullptr)
			RenderSubMenu(openItem, renderer, openX, y + _size.y);
		else
			_openMenuSize = Point(0, 0);
	}

	void MenuBar::RenderSubMenu(Item* item, GuiRenderer* renderer, int32_t x, int32_t y)
	{
		auto* font = renderer->_style.font.get();

		int32_t h = kMenuPadY * 2;
		int32_t w = kMenuMinWidth;

		for (auto& child : item->items)
		{
			if (IsDivider(child))
			{
				h += kDividerHeight;
				continue;
			}

			std::wstring label, shortcut;
			SplitShortcut(child->name, label, shortcut);

			int32_t labelW = 0, shortcutW = 0, th = 0;
			font->MeasureText((int32_t)kFont, label, labelW, th);
			if (!shortcut.empty())
				font->MeasureText((int32_t)kFont, shortcut, shortcutW, th);

			w = std::max(w, kMenuTextPadX * 2 + labelW + (shortcut.empty() ? 0 : kMenuShortcutGap + shortcutW));
			h += MenuItemHeight;
		}

		_openMenuPos = Point(x, y);
		_openMenuSize = Point(w, h);

		UiDraw::FloatingPanel(renderer, x, y, w, h, renderer->_style.context_back);

		int32_t rowY = y + kMenuPadY;
		item->hoverIdx = -1;

		for (auto& child : item->items)
		{
			if (IsDivider(child))
			{
				renderer->FillQuad(x + kMenuTextPadX, rowY + kDividerHeight / 2, w - kMenuTextPadX * 2, 1, Palette::Line);
				rowY += kDividerHeight;
				continue;
			}

			const bool hovered = IsMouseOver(x + 1, rowY, w - 2, MenuItemHeight);
			if (hovered && child->parent)
				child->parent->hoverIdx = child->idx;

			UiDraw::RowHighlight(renderer, x + 1, rowY, w - 2, MenuItemHeight, hovered, false);

			std::wstring label, shortcut;
			SplitShortcut(child->name, label, shortcut);

			const int32_t textY = rowY + MenuItemHeight / 2;
			renderer->PrintText(font, (uint8_t)kFont, x + kMenuTextPadX, textY,
				hovered ? Palette::TextBright : renderer->_style.text_regular, FontAlign::CentreUD, label);
			if (!shortcut.empty())
				renderer->PrintText(font, (uint8_t)kFont, x + w - kMenuTextPadX, textY, Palette::TextFaint, FontAlign::Right | FontAlign::CentreUD, shortcut);

			rowY += MenuItemHeight;
		}
	}

	bool MenuBar::OnInputEvent(InputEvent event, InputData* data)
	{
		if (_rootHoverIdx != -1)
		{
			if (event == InputEvent::MouseDown && data->MouseDown.button == VK_LBUTTON)
			{
				BringToFront();

				// Open the target
				auto& rootItem = _rootItems[_rootHoverIdx];

				// Close all menus
				for (auto& item : _rootItems)
				{
					if(item != rootItem)
						item->isOpen = false;
				}
				

				rootItem->isOpen = !rootItem->isOpen;

				return true;
			}
		}
		else
		{
			bool ret = true;
			for (auto& item : _rootItems)
			{
				if (CheckForSubItemInput(item, event, data) == false)
					ret = false;
				else
				{
					ret = true;
					break;
				}
			}

			// A click away from the open drop-down closes it; one on its
			// padding or a divider is ours but does nothing.
			if (!ret && event == InputEvent::MouseDown && IsOpen())
			{
				if (_openMenuSize.x > 0 && IsMouseOver(_openMenuPos, _openMenuSize))
					return true;
				CloseAllMenus();
			}

			return ret;
		}

		return false;
	}
	
	bool MenuBar::CheckForSubItemInput(Item * item, InputEvent event, InputData* data)
	{
		bool ret = false;

		if (item->parent && item->parent->hoverIdx == item->idx && event == InputEvent::MouseDown && data->MouseDown.button == VK_LBUTTON)
		{
			if (item->action)
				item->action(item);

			item->parent->hoverIdx = -1;
			CloseAllMenus();
			return true;
		}

		for (auto& child : item->items)
		{
			if (CheckForSubItemInput(child, event, data) == false)
				ret = false;
			else
			{
				ret = true;
				break;
			}
		}

		return ret;
	}

	void MenuBar::CloseAllMenus()
	{
		for (auto& item : _rootItems)
		{
			item->isOpen = false;
			item->hoverIdx = -1;	// no stale hover can fire an action later
		}

		_rootHoverIdx = -1;
	}

	bool MenuBar::IsOpen() const
	{
		for (auto& item : _rootItems)
		{
			if (item->isOpen)
				return true;
		}
		return false;
	}
}