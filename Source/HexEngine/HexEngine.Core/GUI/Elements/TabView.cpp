
#include "TabView.hpp"
#include "../GuiRenderer.hpp"

namespace HexEngine
{
	TabView::TabView(Element* parent, const Point& position, const Point& size) :
		Element(parent, position, size)
	{}

	TabItem* TabView::AddTab(const std::wstring& label)
	{
		TabItem* item = new TabItem(this, Point(_currentOffset, 0), this->GetSize(), label);

		_items.push_back(item);

		// if we had no entries, set the active selection to slot 0
		if (_currentIndex == -1)
		{
			item->SetSelected(true);
			_currentIndex = 0;
			_selectedTab = item;
		}

		_currentOffset += item->GetTabWidth();

		return item;
	}

	void TabView::Render(GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		const auto& pos = GetAbsolutePosition();
		const auto& style = renderer->_style;
		const int32_t header = style.tab_height;

		// Header strip: a sunken band the idle tabs sit in. Empty space to the
		// right of the last tab shares the strip colour.
		renderer->FillQuad(pos.x, pos.y, _size.x, header, style.tabview_tab_back);

		// Body. Its frame starts on the strip's last row, so the strip gets a
		// bottom edge; the active tab paints over that row and opens into the body.
		renderer->FillQuad(pos.x, pos.y + header, _size.x, _size.y - header, style.tabview_back);
		renderer->Frame(pos.x, pos.y + header - 1, _size.x, _size.y - header + 1, 1, style.tabview_border);
	}

	int32_t TabView::GetCurrentTabIndex() const
	{
		return _currentIndex;
	}

	void TabView::SetActiveTab(int32_t idx)
	{
		SetActiveTab(_items.at(idx));
	}

	void TabView::RemoveTab(TabItem* item)
	{
		auto it = std::find(_items.begin(), _items.end(), item);
		if (it == _items.end())
			return;

		const int32_t removedIndex = (int32_t)(it - _items.begin());
		const bool wasActive = (item == _selectedTab) || removedIndex == _currentIndex;

		// Hide its content now (deletion is deferred to the end of the frame).
		item->SetSelected(false);
		_items.erase(it);
		if (_selectedTab == item)
			_selectedTab = nullptr;
		item->DeleteMe();

		Relayout();

		if (_items.empty())
		{
			_currentIndex = -1;
			_selectedTab = nullptr;
			return;
		}

		if (wasActive)
		{
			SetActiveTab(_items[std::max(0, removedIndex - 1)]);
		}
		else
		{
			const auto selected = std::find(_items.begin(), _items.end(), _selectedTab);
			_currentIndex = selected != _items.end() ? (int32_t)(selected - _items.begin()) : 0;
		}
	}

	void TabView::Relayout()
	{
		// Tab content sits at -tabX inside its tab (so it lines up with the view's left
		// edge), so moving a tab moves its content back the other way.
		int32_t x = 0;
		for (auto* tab : _items)
		{
			const int32_t oldX = tab->GetPosition().x;
			if (oldX != x)
			{
				tab->SetPosition(Point(x, tab->GetPosition().y));
				for (auto* child : tab->GetChildren())
					child->SetPosition(child->GetPosition() + Point(oldX - x, 0));
			}
			x += tab->GetTabWidth();
		}
		_currentOffset = x;
	}

	void TabView::SetActiveTab(TabItem* item)
	{
		int32_t idx = 0;
		for (auto& tab : _items)
		{
			if (tab == item)
			{
				_selectedTab = tab;
				tab->SetSelected(true);
				_currentIndex = idx;
			}
			else
			{
				tab->SetSelected(false);
			}

			++idx;
		}
	}
}
