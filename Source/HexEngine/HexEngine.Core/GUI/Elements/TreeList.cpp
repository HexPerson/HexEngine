
#include "TreeList.hpp"
#include <algorithm>
#include "../GuiRenderer.hpp"
#include "../../Environment/IEnvironment.hpp"
#include "../../Graphics/IGraphicsDevice.hpp"
#include "../../Environment/LogFile.hpp"
#include "../../Input/CommandManager.hpp"
#include "../../Input/Console.hpp"
#include "../UIManager.hpp"
#include "UiDraw.hpp"

namespace HexEngine
{
	

	TreeList::TreeList(Element* parent, const Point& position, const Point& size) :
		ScrollView(parent, position, size)
	{
	}

	TreeList::~TreeList()
	{
		for (auto& item : _items)
		{
			SAFE_DELETE(item);
		}
	}

	/*void TreeList::CreateRenderTarget()
	{
		SAFE_DELETE(_renderTarget);

		_renderTarget = g_pEnv->_graphicsDevice->CreateTexture2D(
			_size.x, _size.y,
			DXGI_FORMAT_R8G8B8A8_UNORM,
			1,
			D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
			0,
			1,
			0,
			D3D11_RTV_DIMENSION_TEXTURE2D,
			D3D11_UAV_DIMENSION_UNKNOWN,
			D3D11_SRV_DIMENSION_TEXTURE2D);

		if (!_renderTarget)
		{
			LOG_CRIT("Failed to create render target for TreeList");
			return;
		}

		_renderTarget->SetDebugName("TreeList");
	}*/

	void TreeList::Render(GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		ScrollView::Render(renderer, w, h);

		auto pos = GetAbsolutePosition();

		SetManualContentHeight(std::max(_size.y, CountVisibleRows(_items) * TreeListLineHeight));

		if (_isCapturing)
		{
			_hoveredItem = nullptr;
			_dragTarget = nullptr;

			int32_t y = GetAbsolutePosition().y - (int32_t)std::round(GetScrollOffset());		
			UpdateHovering(renderer, _items, y);

			Point drawPos(pos.x, pos.y - (int32_t)std::round(GetScrollOffset()));
			int32_t c = -1;

			{
				std::unique_lock lock(_lock);
				_renderCount = 0;
				RenderItems(renderer, drawPos, pos, _items, c);
			}

			if (_draggedItem != nullptr)
			{
				int32_t mx, my;
				g_pEnv->_inputSystem->GetMousePosition(mx, my);
				Point hoverPos(mx, my);
				RenderItem(renderer, hoverPos, Point(mx, my), _draggedItem, nullptr, c);
			}
		}

		if (IsMouseOver(true) == false)
			_hoveredItem = nullptr;
	}

	void TreeList::UpdateHovering(GuiRenderer* renderer, const std::vector<ListNode*>& items, int32_t& y)
	{
		auto pos = GetAbsolutePosition();
		
		//pos += GetPosition();

		std::unique_lock lock(_lock);

		for (auto& item : items)
		{
			if (item->_parent != nullptr && item->_parent->_isOpen == false)
				continue;

			Point highlightPos(pos.x, y);
			Point highlightSize(_size.x, TreeListLineHeight);

			if (highlightPos.y + highlightSize.y >= pos.y && highlightPos.y <= pos.y + _size.y)
			{
				if (IsMouseOver(highlightPos, highlightSize))
				{
					_hoveredItem = item;
					if (_draggedItem != nullptr && item != _draggedItem)
					{
						_dragTarget = item;
					}
				}
			}			

			if (_lastHoveredItem != _hoveredItem)
			{
				//_redrawRenderTarget = true;
				//_canvas.Redraw();
				_lastHoveredItem = _hoveredItem;

				//CON_ECHO("Hovered item changed");
			}

			y += item->GetHeight();

			if (item->_child && item->_isOpen)
			{
				UpdateHovering(renderer, item->_items, y);
			}
		}
	}

	/*void TreeList::SetOnSelectItem(OnSelectItem cb)
	{
		_onSelect = cb;
	}*/

	bool TreeList::OnInputEvent(InputEvent event, InputData* data)
	{
		if (ScrollView::OnInputEvent(event, data))
		{
			return true;
		}

		if (event == InputEvent::KeyDown && IsInputFocus())
		{
			std::vector<ListNode*> visibleItems;
			CollectVisibleItems(_items, visibleItems);
			if (visibleItems.empty())
				return false;

			auto findVisibleIndex = [&](ListNode* item) -> int32_t
			{
				for (int32_t i = 0; i < (int32_t)visibleItems.size(); ++i)
				{
					if (visibleItems[i] == item)
						return i;
				}
				return -1;
			};

			auto ensureSelection = [&]() -> int32_t
			{
				int32_t selectedIndex = findVisibleIndex(_selectedItem);
				if (selectedIndex == -1)
				{
					if (_hoveredItem != nullptr)
					{
						selectedIndex = findVisibleIndex(_hoveredItem);
					}

					if (selectedIndex == -1)
						selectedIndex = 0;

					SetSelectedItem(visibleItems[selectedIndex], true);
				}

				return selectedIndex;
			};

			switch (data->KeyDown.key)
			{
			case VK_UP:
			{
				const int32_t selectedIndex = ensureSelection();
				const int32_t targetIndex = std::max(0, selectedIndex - 1);
				SetSelectedItem(visibleItems[targetIndex], true);
				return true;
			}
			case VK_DOWN:
			{
				const int32_t selectedIndex = ensureSelection();
				const int32_t targetIndex = std::min((int32_t)visibleItems.size() - 1, selectedIndex + 1);
				SetSelectedItem(visibleItems[targetIndex], true);
				return true;
			}
			case VK_LEFT:
			{
				ensureSelection();
				if (_selectedItem != nullptr)
				{
					if (_selectedItem->HasChildren() && _selectedItem->IsOpen())
					{
						_selectedItem->SetOpen(false);
						SetManualContentHeight(std::max(_size.y, CountVisibleRows(_items) * TreeListLineHeight));
						_canvas.Redraw();
					}
					else if (_selectedItem->GetParent() != nullptr)
					{
						SetSelectedItem(_selectedItem->GetParent(), true);
					}
				}
				return true;
			}
			case VK_RIGHT:
			{
				ensureSelection();
				if (_selectedItem != nullptr)
				{
					if (_selectedItem->HasChildren() && !_selectedItem->IsOpen())
					{
						_selectedItem->SetOpen(true);
						SetManualContentHeight(std::max(_size.y, CountVisibleRows(_items) * TreeListLineHeight));
						_canvas.Redraw();
					}
					else if (_selectedItem->HasChildren())
					{
						const auto& children = _selectedItem->GetChildren();
						if (!children.empty() && children.front() != nullptr)
						{
							SetSelectedItem(children.front(), true);
						}
					}
				}
				return true;
			}
			case VK_RETURN:
			{
				ensureSelection();
				if (_selectedItem != nullptr)
				{
					_selectedItem->OnClick(VK_LBUTTON, 0, 0);
					_canvas.Redraw();
					return true;
				}
				break;
			}
			}
		}

		if (event == InputEvent::MouseDoubleClick && data->MouseDown.button == VK_LBUTTON &&
			IsMouseOver(true) && _hoveredItem != nullptr && _hoveredItem->_child != nullptr)
		{
			_hoveredItem->_isOpen = !_hoveredItem->_isOpen;
			SetManualContentHeight(std::max(_size.y, CountVisibleRows(_items) * TreeListLineHeight));
			_canvas.Redraw();
			return true;
		}

		if (event == InputEvent::MouseDown)
		{
			if (IsMouseOver(true))
			{
				if (data->MouseDown.button == VK_LBUTTON)
				{
					g_pEnv->GetUIManager().SetInputFocus(this);
					_isDragging = true;
					_dragStart = Point(data->MouseDown.xpos, data->MouseDown.ypos);
					_dragSource = _hoveredItem;
				}
				else if(data->MouseDown.button == VK_RBUTTON)
				{
					if (_hoveredItem != nullptr)
					{
						_hoveredItem->OnClick(VK_RBUTTON, data->MouseDown.xpos, data->MouseDown.ypos);
					}
				}
			}
		}
		else if (event == InputEvent::MouseUp)
		{
			if (data->MouseUp.button == VK_LBUTTON)
			{
				const bool isMouseOver = IsMouseOver(true);
				const bool hadDraggedItem = _draggedItem != nullptr;
				bool handledDrop = false;

				if (_draggedItem && _dragTarget && _isDragging)
				{
					_draggedItem->OnDragAndDrop(_dragTarget);
					handledDrop = true;
				}

				if (isMouseOver && !hadDraggedItem && _hoveredItem != nullptr)
				{
					SetSelectedItem(_hoveredItem, false);

					// Only the chevron expands / collapses (double-click does too),
					// so selecting a parent doesn't fold its children away.
					if (_hoveredItem->_child != nullptr)
					{
						int32_t depth = 0;
						for (ListNode* p = _hoveredItem->_parent; p != nullptr; p = p->_parent)
							++depth;
						const int32_t chevronX = GetAbsolutePosition().x + depth * TreeListIndent;
						if (data->MouseUp.xpos >= chevronX && data->MouseUp.xpos < chevronX + TreeListChevronWidth)
							_hoveredItem->_isOpen = !_hoveredItem->_isOpen;
					}
					_hoveredItem->OnClick(VK_LBUTTON, data->MouseUp.xpos, data->MouseUp.ypos);

					SetManualContentHeight(std::max(_size.y, CountVisibleRows(_items) * TreeListLineHeight));
					_canvas.Redraw();
				}

				ResetDragState();

				if (handledDrop)
					return true;
			}
		}
		else if (event == InputEvent::MouseMove)
		{
			if (_isDragging && _draggedItem == nullptr && _dragSource != nullptr)
			{
				auto dx = data->MouseMove.x - _dragStart.x;
				auto dy = data->MouseMove.y - _dragStart.y;

				if (abs(dx) >= 5 || abs(dy) >= 5)
				{
					_draggedItem = _dragSource;
				}
			}

			if (IsMouseOver(true))
			{
				_canvas.Redraw();
			}
		}

		if (event == InputEvent::MouseDown || event == InputEvent::MouseUp)
		{
			_canvas.Redraw();
		}

		return false;
	}

#if 0
	ListNode* TreeList::AddItem(const std::wstring& label, ITexture2D* icons[2], void* objectPtr)
	{
		std::unique_lock lock(_lock);

		if (auto exist = FindItemByLabelParented(label); exist != nullptr)
			return exist;

		bool openByDefault = _items.size() == 0;

		_items.push_back(new ListNode{
			label,
			icons ? icons[0] : nullptr,
			icons ? icons[1] : nullptr,
			ITexture2D::Create("EngineData.Textures/UI/triangle.png"),
			nullptr,
			nullptr,
			openByDefault,
			{}, 
			objectPtr });

		_numItems++;

		return _items.at(_items.size() - 1);
	}

	ListNode* TreeList::AddItem(ListNode* parent, const std::wstring& label, ITexture2D* icons[2], void* objectPtr)
	{
		std::unique_lock lock(_lock);

		if (auto exist = FindItemByLabelParented(label, parent); exist != nullptr)
			return exist;

		if (parent)
		{
			auto item = new ListNode{
				label,
				icons ? icons[0] : nullptr,
				icons ? icons[1] : nullptr,
				ITexture2D::Create("EngineData.Textures/UI/triangle.png"),
				nullptr,
				parent,
				false,
				{},
				objectPtr };

			parent->_items.push_back(item);
			parent->_child = item;

			_numItems++;

			return item;
		}
		else
			return AddItem(label, icons);
	}
#endif

	void TreeList::Repaint()
	{
		_canvas.Redraw();
	}

	void TreeList::AddNode(ListNode* node, ListNode* parent, bool repaintImmediately)
	{
		std::unique_lock lock(_lock);

		// don't add it if it already exists (same id already attached under
		// `parent`, or anywhere for a root add - the old recursive search's rule)
		//
		if (auto it = _nodesById.find(node->_id); it != _nodesById.end())
		{
			if (parent == nullptr || IsUnder(it->second, parent))
				return;
		}

		if (parent)
		{
			parent->_items.push_back(node);
			parent->_child = node;

			node->_parent = parent;

			_numItems++;
		}
		else
		{
			_items.push_back(node);
			_numItems++;
		}

		IndexSubtree(node);

		if(repaintImmediately)
			_canvas.Redraw();

		// Counting every visible row here made each add O(tree); Render recounts
		// once per frame anyway, and ScrollToItem refreshes it on demand.
		_contentHeightDirty = true;

		_currentNodeId++;
	}

	void TreeList::IndexSubtree(ListNode* node)
	{
		if (node == nullptr)
			return;
		_nodesById[node->_id] = node;
		auto& bucket = _nodesByObject[node->_objectPtr];
		if (std::find(bucket.begin(), bucket.end(), node) == bucket.end())
			bucket.push_back(node);
		for (auto* child : node->_items)
			IndexSubtree(child);
	}

	void TreeList::UnindexSubtree(ListNode* node)
	{
		if (node == nullptr)
			return;
		for (auto* child : node->_items)
			UnindexSubtree(child);
		if (auto it = _nodesById.find(node->_id); it != _nodesById.end() && it->second == node)
			_nodesById.erase(it);
		if (auto it = _nodesByObject.find(node->_objectPtr); it != _nodesByObject.end())
		{
			auto& bucket = it->second;
			bucket.erase(std::remove(bucket.begin(), bucket.end(), node), bucket.end());
			if (bucket.empty())
				_nodesByObject.erase(it);
		}
	}

	bool TreeList::IsUnder(const ListNode* node, const ListNode* ancestor) const
	{
		for (const ListNode* p = node != nullptr ? node->_parent : nullptr; p != nullptr; p = p->_parent)
		{
			if (p == ancestor)
				return true;
		}
		return false;
	}

	void TreeList::UpdateContentHeightIfDirty()
	{
		if (!_contentHeightDirty)
			return;
		_contentHeightDirty = false;
		SetManualContentHeight(std::max(_size.y, CountVisibleRows(_items) * TreeListLineHeight));
	}

	void TreeList::OnNodeObjectPtrChanged(ListNode* node, void* previousObjectPtr)
	{
		std::unique_lock lock(_lock);
		if (node == nullptr || _nodesById.find(node->_id) == _nodesById.end())
			return; // not attached yet - AddNode indexes it with the current pointer
		if (auto it = _nodesByObject.find(previousObjectPtr); it != _nodesByObject.end())
		{
			auto& bucket = it->second;
			bucket.erase(std::remove(bucket.begin(), bucket.end(), node), bucket.end());
			if (bucket.empty())
				_nodesByObject.erase(it);
		}
		_nodesByObject[node->_objectPtr].push_back(node);
	}

	ListNode* TreeList::FindItemByLabel(const std::wstring& label)
	{
		std::unique_lock lock(_lock);

		for (auto& item : _items)
		{
			if (item->_label == label)
				return item;
		}
		return nullptr;
	}

	ListNode* TreeList::FindItemByLabelParented(const std::wstring& label, ListNode* parent)
	{
		std::unique_lock lock(_lock);

		for (auto& item : parent ? parent->_items : _items)
		{
			if (item->_label == label)
				return item;

			if (item->_child)
			{
				if (auto itemFound = FindItemByLabelParented(label, item); itemFound != nullptr)
					return itemFound;
			}
		}
		return nullptr;
	}

	ListNode* TreeList::FindItemById(int32_t id)
	{
		std::unique_lock lock(_lock);

		for (auto& item : _items)
		{
			if (item->_id == id)
				return item;
		}
		return nullptr;
	}

	ListNode* TreeList::FindItemByIdParented(int32_t id, ListNode* parent)
	{
		std::unique_lock lock(_lock);

		for (auto& item : parent ? parent->_items : _items)
		{
			if (item->_id == id)
				return item;

			if (item->_child)
			{
				if (auto itemFound = FindItemByIdParented(id, item); itemFound != nullptr)
					return itemFound;
			}
		}
		return nullptr;
	}

	const std::vector<ListNode*>& TreeList::GetRootItems() const
	{
		return _items;
	}

	void TreeList::SetSelectedItem(ListNode* item, bool scrollIntoView)
	{
		std::unique_lock lock(_lock);
		_selectedItem = item;
		if (scrollIntoView && item != nullptr)
		{
			ScrollToItem(item, 24);
		}
		_canvas.Redraw();
	}

	ListNode* TreeList::GetSelectedItem() const
	{
		return _selectedItem;
	}

	void TreeList::AddToMultiSelection(ListNode* item)
	{
		if (item == nullptr)
			return;
		std::unique_lock lock(_lock);
		_multiSelection.insert(item);
		_canvas.Redraw();
	}

	void TreeList::RemoveFromMultiSelection(ListNode* item)
	{
		if (item == nullptr)
			return;
		std::unique_lock lock(_lock);
		_multiSelection.erase(item);
		_canvas.Redraw();
	}

	void TreeList::ClearMultiSelection()
	{
		std::unique_lock lock(_lock);
		if (_multiSelection.empty())
			return;
		_multiSelection.clear();
		_canvas.Redraw();
	}

	bool TreeList::IsInMultiSelection(ListNode* item) const
	{
		return _multiSelection.count(item) > 0;
	}

	bool TreeList::ScrollToItem(ListNode* item, int32_t padding)
	{
		if (item == nullptr)
			return false;

		UpdateContentHeightIfDirty();

		padding = std::max(0, padding);

		int32_t targetRow = -1;
		int32_t currentRow = 0;

		std::function<void(const std::vector<ListNode*>&)> findRowRecursive;
		findRowRecursive = [&](const std::vector<ListNode*>& items)
		{
			for (auto* node : items)
			{
				if (node == nullptr)
					continue;

				if (targetRow != -1)
					return;

				const int32_t thisRow = currentRow++;
				if (node == item)
				{
					targetRow = thisRow;
					return;
				}

				if (node->HasChildren() && node->IsOpen())
				{
					findRowRecursive(node->GetChildren());
				}
			}
		};

		findRowRecursive(_items);

		if (targetRow == -1)
			return false;

		const int32_t rowTop = targetRow * TreeListLineHeight;
		const int32_t rowBottom = rowTop + TreeListLineHeight;
		const int32_t viewportTop = (int32_t)std::round(GetScrollOffset());
		const int32_t viewportBottom = viewportTop + _size.y;

		if (rowTop < viewportTop + padding)
		{
			SetScrollOffset((float)std::max(0, rowTop - padding));
		}
		else if (rowBottom > viewportBottom - padding)
		{
			const int32_t targetOffset = rowBottom - _size.y + padding;
			SetScrollOffset((float)std::max(0, targetOffset));
		}

		return true;
	}

	ListNode* TreeList::FindItemByObjectPtr(void* objectPtr, ListNode* parent)
	{
		std::unique_lock lock(_lock);

		auto it = _nodesByObject.find(objectPtr);
		if (it == _nodesByObject.end())
			return nullptr;
		for (auto* node : it->second)
		{
			if (parent == nullptr || IsUnder(node, parent))
				return node;
		}
		return nullptr;
	}

	void TreeList::RemoveItem(const std::wstring& label)
	{
		std::unique_lock lock(_lock);

		for (auto& item : _items)
		{
			if (item->_label == label)
			{
				auto it = std::remove(_items.begin(), _items.end(), item);
				if (it != _items.end())
				{
					UnindexSubtree(*it);
					delete* it;
					_items.erase(it);
				}
				if (_hoveredItem == item)
					_hoveredItem = nullptr;

				return;
			}

			if (item->_child)
			{
				RemoveItem(item->_child, label);
			}
		}
	}

	void TreeList::RemoveItem(ListNode* item, const std::wstring& label)
	{
		std::unique_lock lock(_lock);

		for (auto& item : item->_items)
		{
			if (item->_label == label)
			{
				auto it = std::remove(_items.begin(), _items.end(), item);
				if (it != _items.end())
				{
					UnindexSubtree(*it);
					delete* it;
					_items.erase(it);
				}

				if (_hoveredItem == item)
					_hoveredItem = nullptr;

				return;
			}

			if (item->_child)
			{
				RemoveItem(item->_child, label);
			}
		}
	}

	void TreeList::Clear()
	{
		std::unique_lock lock(_lock);

		_hoveredItem = nullptr;
		_selectedItem = nullptr;
		ResetDragState();

		for (auto& item : _items)
		{
			ClearItem(item);
			delete item;
		}
		_items.clear();
		_nodesById.clear();
		_nodesByObject.clear();
		_contentHeightDirty = false;
		SetManualContentHeight(_size.y);
		_canvas.Redraw();
	}

	void TreeList::ResetDragState()
	{
		_isDragging = false;
		_dragSource = nullptr;
		_draggedItem = nullptr;
		_dragTarget = nullptr;
	}

	void TreeList::ClearItem(ListNode* item)
	{
		std::unique_lock lock(_lock);

		for (auto& child : item->_items)
		{
			ClearItem(child);
			UnindexSubtree(child);
			delete child;
		}
		item->_items.clear();
		item->_child = nullptr;
	}

	int32_t TreeList::GetCurrentNodeId() const
	{
		return _currentNodeId;
	}

	void TreeList::RenderItems(GuiRenderer* renderer, Point& position, const Point& absolutePos, const std::vector<ListNode*>& items, int32_t& c)
	{
		Point itemPos = position;
		Point itemSize(_size.x, TreeListLineHeight);

		ListNode* parent = nullptr;

		int32_t i = 0;
		for (auto& item : items)
		{
			

			// check that the parent is open
			if (item->_parent != nullptr)
			{
				if (item->_parent->_isOpen == false)
					continue;
			}

			/*if (IsMouseOver(Point(absolutePos.x, position.y), itemSize))
			{
				if (_draggedItem)
					_dragTarget = item;
				else
					_hoveredItem = item;
			}*/

			if (RenderItem(renderer, position, absolutePos, item, parent, c))
				position.y += TreeListLineHeight;

			if (item->_items.size() > 0 )
			{
				if (item->_isOpen)
				{
					const int32_t guideX = position.x + TreeListChevronWidth / 2;
					const int32_t guideTop = position.y;

					position.x += TreeListIndent;

					RenderItems(renderer, position, absolutePos, item->_items, c);

					position.x -= TreeListIndent;

					// Nesting guide under the open parent's chevron, down to its last child row.
					const int32_t guideBottom = position.y - TreeListLineHeight / 2;
					if (guideBottom > guideTop)
						renderer->FillQuad(guideX, guideTop, 1, guideBottom - guideTop, Palette::WithAlpha(Palette::Line, 0.9f));
				}

				

				//position.y += TreeListLineHeight;// *item->items.size();
				//highlightPos.y += TreeListLineHeight;// *item->items.size();
			}

			i++;
		}
	}

	bool TreeList::RenderItem(GuiRenderer* renderer, Point& position, const Point& absolutePos, ListNode* item, ListNode* parent, int32_t& c)
	{
		 if (position.y + TreeListLineHeight < absolutePos.y - TreeListLineHeight)
			return true;

		if (position.y > absolutePos.y + _size.y)
			return false;

		// Full-width row states: selected = teal + cyan edge, hovered = faint
		// lift, drop target while dragging = cyan outline.
		const bool selected = _selectedItem == item || _multiSelection.count(item) > 0;
		const bool hovered = _hoveredItem == item && _draggedItem == nullptr;
		const int32_t rowW = _size.x - 10;	// leave the scrollbar gutter clear
		UiDraw::RowHighlight(renderer, absolutePos.x, position.y, rowW, item->GetHeight(), selected, hovered);
		if (_draggedItem != nullptr && _dragTarget == item && item != _draggedItem)
			renderer->Frame(absolutePos.x, position.y, rowW, item->GetHeight(), 1, Palette::AccentFrame);

		item->Render(renderer, position, Point(_size.x, TreeListLineHeight));

		/*if (item->_child)
		{
			renderer->PushFillTexturedQuad(item->_arrowIcon, _position.x + _size.x - TreeListLineHeight, absolutePos.y, TreeListLineHeight, TreeListLineHeight, Palette::TextMuted, item->_isOpen ? 0.0f : 90.0f);

			if (item->_isOpen)
			{
				if (item->_openIcon)
					renderer->PushFillTexturedQuad(item->_openIcon, position.x + 4, position.y + 1, 16, 16, math::Color(1, 1, 1, 1));
			}
			else if (item->_isOpen == false)
			{
				if (item->_closeIcon)
					renderer->PushFillTexturedQuad(item->_closeIcon, position.x + 4, position.y + 1, 16, 16, math::Color(1, 1, 1, 1));
			}
		}
		else
		{
			if (item->_openIcon)
				renderer->PushFillTexturedQuad(item->_openIcon, position.x + 4, position.y + 1, 16, 16, math::Color(1, 1, 1, 1));
		}

		renderer->PushPrintText(renderer->_style.font, (uint8_t)Style::FontSize::Tiny, position.x + 24, position.y + TreeListLineHeight / 2, renderer->_style.text_regular, FontAlign::CentreUD, item->_label);*/


		//pos.y += lineHeight;
		//rectPos.y += lineHeight;

		//if (item->child != nullptr && item->isOpen)
		//	pos.x += 20;
		//else// if(i == _items.size() - 1)
		//	pos.x -= 20;

		//i++;

		_renderCount++;

		return true;
	}

	int32_t TreeList::CountVisibleRows(const std::vector<ListNode*>& items)
	{
		std::unique_lock lock(_lock);

		int32_t rows = 0;

		for (auto* item : items)
		{
			if (item == nullptr)
				continue;

			++rows;

			if (item->_child && item->_isOpen)
			{
				rows += CountVisibleRows(item->_items);
			}
		}

		return rows;
	}

	void TreeList::CollectVisibleItems(const std::vector<ListNode*>& items, std::vector<ListNode*>& outItems)
	{
		std::unique_lock lock(_lock);
		CollectVisibleItemsRecursive(items, outItems);
	}

	void TreeList::CollectVisibleItemsRecursive(const std::vector<ListNode*>& items, std::vector<ListNode*>& outItems) const
	{
		for (auto* item : items)
		{
			if (item == nullptr)
				continue;

			outItems.push_back(item);

			if (item->_child && item->_isOpen)
			{
				CollectVisibleItemsRecursive(item->_items, outItems);
			}
		}
	}
}
