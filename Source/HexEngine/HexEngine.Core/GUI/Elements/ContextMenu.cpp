
#include "ContextMenu.hpp"
#include "../GuiRenderer.hpp"
#include "../UIManager.hpp"
#include "UiDraw.hpp"
#include <algorithm>

namespace HexEngine
{
	ContextMenu::ContextMenu(Element* parent, const Point& position, const Point& size) :
		Element(parent, position, size)
	{
		_triangle = ITexture2D::Create("EngineData.Textures/UI/triangle.png");

		_root = new ContextRoot;
		_root->open = true;
	}

	ContextMenu::~ContextMenu()
	{
		DeleteItems(_root);

		SAFE_DELETE(_root);
	}

	void ContextMenu::DeleteItems(ContextRoot* root)
	{
		for (auto& item : root->items)
		{
			if (item->submenu != nullptr)
			{
				DeleteItems(item->submenu);
				delete item->submenu;
			}

			delete item;
		}
	}

	namespace
	{
		constexpr int32_t kRowHeight = 22;
		constexpr int32_t kDividerHeight = 9;
		constexpr int32_t kPanelPadY = 4;
		constexpr int32_t kTextPadX = 10;
		constexpr int32_t kShortcutGap = 24;
		constexpr int32_t kSubmenuArrowSpace = 16;
		constexpr int32_t kMinWidth = 120;
		constexpr auto kFont = Style::FontSize::Tiny;

		bool IsDivider(const ContextItem* item)
		{
			return item->name == L"-";
		}

		int32_t ItemHeight(const ContextItem* item)
		{
			return IsDivider(item) ? kDividerHeight : kRowHeight;
		}

		void SplitShortcut(const std::wstring& name, std::wstring& label, std::wstring& shortcut)
		{
			const size_t tab = name.find(L'\t');
			label = tab == std::wstring::npos ? name : name.substr(0, tab);
			shortcut = tab == std::wstring::npos ? L"" : name.substr(tab + 1);
		}
	}

	void ContextMenu::AddItem(ContextItem* item, ContextRoot* parent)
	{
		ContextRoot* root = parent ? parent : _root;

		if (root)
		{
			root->items.push_back(item);
			item->root = root;

			if (IsDivider(item))
				return;

			auto* font = g_pEnv->GetUIManager().GetRenderer()->_style.font.get();
			std::wstring label, shortcut;
			SplitShortcut(item->name, label, shortcut);

			int32_t width = 0, height = 0;
			font->MeasureText((int32_t)kFont, label, width, height);
			int32_t total = kTextPadX + width + kTextPadX;
			if (!shortcut.empty())
			{
				int32_t shortcutW = 0;
				font->MeasureText((int32_t)kFont, shortcut, shortcutW, height);
				total += kShortcutGap + shortcutW;
			}

			if (total > root->largestWidth)
				root->largestWidth = total;
		}
	}

	int32_t ContextMenu::GetRootWidth(const ContextRoot* root) const
	{
		int32_t width = std::max(kMinWidth, root->largestWidth);
		for (const auto* item : root->items)
		{
			if (item->submenu != nullptr)
			{
				width += kSubmenuArrowSpace;
				break;
			}
		}

		// A drop-down sizes its menu to the value box (DropDown::Render).
		if (root == _root && _size.x > width)
			width = _size.x;
		return width;
	}

	int32_t ContextMenu::GetRootHeight(const ContextRoot* root)
	{
		int32_t height = kPanelPadY * 2;
		for (const auto* item : root->items)
			height += ItemHeight(item);
		return height;
	}

	Point ContextMenu::GetContextSize()
	{
		return Point(GetRootWidth(_root), GetRootHeight(_root));
	}

	void ContextMenu::AddItems(const std::vector<ContextItem*>& items, ContextRoot* parent)
	{
		ContextRoot * root = parent ? parent : _root;

		for (auto& item : items)
			AddItem(item, root);
	}

	ContextRoot* ContextMenu::CreateSubMenu(ContextItem* root)
	{
		if (root->submenu == nullptr)
			root->submenu = new ContextRoot;

		return root->submenu;
	}

	void ContextMenu::Render(GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		auto pos = GetAbsolutePosition();

		_hovering = nullptr;
		_mouseOverPanel = false;

		RenderRoot(_root, renderer, pos.x, pos.y);
	}

	void ContextMenu::RenderRoot(ContextRoot* root, GuiRenderer* renderer, int32_t x, int32_t y)
	{
		const int32_t width = GetRootWidth(root);
		const int32_t height = GetRootHeight(root);

		if (IsMouseOver(x, y, width, height))
			_mouseOverPanel = true;

		UiDraw::FloatingPanel(renderer, x, y, width, height, renderer->_style.context_back);

		auto* font = renderer->_style.font.get();
		int32_t rowY = y + kPanelPadY;

		for (auto& item : root->items)
		{
			const int32_t itemH = ItemHeight(item);

			if (IsDivider(item))
			{
				renderer->FillQuad(x + kTextPadX, rowY + itemH / 2, width - kTextPadX * 2, 1, Palette::Line);
				rowY += itemH;
				continue;
			}

			const bool hovered = IsMouseOver(x + 1, rowY, width - 2, itemH);
			const bool submenuOpen = item->submenu != nullptr && item->submenu->open;
			if (hovered)
			{
				_didInitialHover = true;
				_hovering = item;
			}

			UiDraw::RowHighlight(renderer, x + 1, rowY, width - 2, itemH, hovered, submenuOpen && !hovered);

			std::wstring label, shortcut;
			SplitShortcut(item->name, label, shortcut);

			const int32_t textY = rowY + itemH / 2;
			renderer->PrintText(font, (uint8_t)kFont, x + kTextPadX, textY,
				hovered ? Palette::TextBright : renderer->_style.text_regular, FontAlign::CentreUD, label);

			if (!shortcut.empty())
			{
				const int32_t shortcutRight = x + width - kTextPadX - (item->submenu != nullptr ? kSubmenuArrowSpace : 0);
				renderer->PrintText(font, (uint8_t)kFont, shortcutRight, textY, Palette::TextFaint, FontAlign::Right | FontAlign::CentreUD, shortcut);
			}

			if (item->submenu != nullptr)
			{
				UiDraw::Chevron(renderer, x + width - kTextPadX - 2, textY, 6, false, hovered || submenuOpen ? Palette::TextBright : Palette::TextMuted);

				if (submenuOpen)
				{
					// Line the submenu's first row up with this one.
					RenderRoot(item->submenu, renderer, x + width - 2, rowY - kPanelPadY);
				}
			}

			rowY += itemH;
		}
	}

	bool ContextMenu::OnInputEvent(InputEvent event, InputData* data)
	{
		if (event == InputEvent::MouseDown && IsInputEnabled() && _hovering != nullptr)
		{
			if (_hovering->submenu != nullptr)
			{
				_hovering->submenu->open = !_hovering->submenu->open;
				return true;
			}
			else
			{
				if (_hovering->clickFn)
					_hovering->clickFn(_hovering->name);
			}

			if (_onClicked)
				_onClicked(_hovering);

			_didInitialHover = false;

			Disable();

			return true;
		}
		else if (_hovering == nullptr)
		{
			// Close once the mouse has been on the menu and leaves it (padding
			// and dividers count as "on" it), or on a click elsewhere.
			const bool clickedOutside = event == InputEvent::MouseDown && !_mouseOverPanel;
			if ((_didInitialHover && !_mouseOverPanel) || (clickedOutside && _didInitialHover))
			{
				Disable();
				_didInitialHover = false;
				return false;
			}

			// A click on the menu's padding or a divider does nothing, but is ours.
			if (event == InputEvent::MouseDown && _mouseOverPanel)
				return true;
		}

		return false;
	}
}
