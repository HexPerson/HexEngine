
#include "ListNode.hpp"
#include "TreeList.hpp"
#include "../GuiRenderer.hpp"
#include "UiDraw.hpp"

namespace HexEngine
{
	ListNode::ListNode(TreeList* list, const std::wstring& label, const std::vector<ITexture2D*>& icons, void* userData) :
		_list(list),
		_label(label),
		_icons(icons),
		_objectPtr(userData)
	{
		_arrowIcon = ITexture2D::Create("EngineData.Textures/UI/triangle.png");

		_id = list->GetCurrentNodeId();
	}

	const std::wstring&	ListNode::GetLabel() const
	{ 
		return _label;
	}

	int32_t ListNode::GetHeight() const
	{
		return TreeListLineHeight;
	}

	void ListNode::Render(GuiRenderer* renderer, const Point& position, const Point& size)
	{
		// [chevron][icon] label  badge
		const int32_t centreY = position.y + TreeListLineHeight / 2;
		const bool selected = _list != nullptr &&
			(_list->GetSelectedItem() == this || _list->GetMultiSelection().count(this) > 0);

		if (_child)
			UiDraw::Chevron(renderer, position.x + TreeListChevronWidth / 2, centreY, 6, _isOpen, selected ? Palette::TextPrimary : Palette::TextMuted);

		const int32_t iconX = position.x + TreeListChevronWidth + 2;
		if (auto* icon = GetIcon(); icon != nullptr)
			renderer->FillTexturedQuad(icon, iconX, position.y + 2, 16, 16, math::Color(1, 1, 1, 1));

		const int32_t labelX = iconX + 16 + 6;
		renderer->PrintText(renderer->_style.font.get(), (uint8_t)Style::FontSize::Tiny, labelX, centreY,
			selected ? Palette::TextBright : renderer->_style.text_regular, FontAlign::CentreUD, GetLabel());

		if (!_badge.empty())
		{
			int32_t labelWidth = 0, labelHeight = 0;
			renderer->_style.font->MeasureText((uint8_t)Style::FontSize::Tiny, GetLabel(), labelWidth, labelHeight);
			renderer->PrintText(renderer->_style.font.get(), (uint8_t)Style::FontSize::Tiny, labelX + labelWidth + 8, centreY, _badgeColour, FontAlign::CentreUD, _badge);
		}
	}

	void ListNode::SetBadge(const std::wstring& badge, const math::Color& colour)
	{
		_badge = badge;
		_badgeColour = colour;
	}

	void ListNode::OnClick(int32_t button, int32_t x, int32_t y)
	{
		if (_onClick)
		{
			_onClick(this, button);
		}
	}

	void ListNode::OnDragAndDrop(ListNode* target)
	{
		if (_onDragAndDrop)
		{
			_onDragAndDrop(this, target);
		}
	}

	ITexture2D* ListNode::GetIcon() const
	{
		return _icons.at(_iconId);
	}

	void* ListNode::GetObjectPtr() const
	{
		return _objectPtr;
	}

	bool ListNode::IsOpen() const
	{
		return _isOpen;
	}

	void ListNode::SetOpen(bool open)
	{
		_isOpen = open;
	}

	bool ListNode::HasChildren() const
	{
		return _child != nullptr;
	}

	const std::vector<ListNode*>& ListNode::GetChildren() const
	{
		return _items;
	}

	void ListNode::SetIcon(uint32_t iconId)
	{
		_iconId = iconId;
	}

	ListNode* ListNode::GetParent() const
	{
		return _parent;
	}

	void ListNode::SetLabel(const std::wstring& label)
	{
		_label = label;
	}

	void ListNode::SetObjectPtr(void* objectPtr)
	{
		void* previous = _objectPtr;
		_objectPtr = objectPtr;
		if (_list != nullptr && previous != objectPtr)
			_list->OnNodeObjectPtrChanged(this, previous);
	}

	void SceneListNode::OnClick(int32_t button, int32_t x, int32_t y)
	{
		if (button == VK_RBUTTON)
		{
			//ContextMenu* ctx = new ContextMenu(_list, Point(x, y).RelativeTo(_list->GetAbsolutePosition()));

			//ctx->AddItem({ L"Load Scene", nullptr/*std::bind(&EntityList::DuplicateEntity, this, entity)*/ });
			//ctx->AddItem({ L"Save as prefab...", nullptr/*std::bind(&EntityList::SaveAsPrefab, this, entity, g_pEnv->_fileSystem)*/ });
		}

		ListNode::OnClick(button, x, y);
	}
}
