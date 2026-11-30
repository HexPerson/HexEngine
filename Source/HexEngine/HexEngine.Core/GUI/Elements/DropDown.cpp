
#include "DropDown.hpp"
#include <algorithm>

namespace HexEngine
{
	DropDown::DropDown(Element* parent, const Point& position, const Point& size, const std::wstring& label) :
		LineEdit(parent, position, size, label)
	{
		_context = new ContextMenu(this, Point(0, size.y), Point(size.x, -1));
		_context->_onClicked = std::bind(&DropDown::OnSelectedItem, this, std::placeholders::_1);

		_context->Disable();

		_arrowIcon = ITexture2D::Create("EngineData.Textures/UI/triangle.png");
	}

	DropDown::~DropDown()
	{
	}

	ContextMenu* DropDown::GetContextMenu() const
	{
		return _context;
	}

	void DropDown::OnSelectedItem(ContextItem* item)
	{
		SetValue(item->name);
		_context->Disable();
		_canvas.Redraw();
	}

	void DropDown::Render(GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		LineEdit::Render(renderer, w, h);

		// Keep the menu under the value box: the label column and width can
		// change after construction (ComponentWidget aligns and stretches rows).
		const std::wstring label = GetLabelText();
		const int32_t column = label.empty() ? 0 : (_labelMinSize > 0 ? _labelMinSize : GetLabelWidth() + 20);
		if (column != _contextColumn || _size.x != _contextWidth)
		{
			_context->SetPosition(Point(column, _size.y));
			_context->SetSize(Point(std::max(20, _size.x - column), _context->GetSize().y));

			_contextColumn = column;
			_contextWidth = _size.x;
		}

		const int32_t iconSize = _size.y - 4;

		renderer->FillTexturedQuad(
			_arrowIcon.get(),
			GetAbsolutePosition().x + _size.x - iconSize,
			GetAbsolutePosition().y + (_size.y / 2) - iconSize / 2,
			iconSize, iconSize,
			math::Color(1, 1, 1, 1));
	}

	bool DropDown::OnInputEvent(InputEvent event, InputData* data)
	{
		if (event == InputEvent::MouseDown && data->MouseDown.button == VK_LBUTTON)
		{
			if (_context->IsEnabled() && !_context->IsMouseOver(true))
				_context->Disable();
			else if (IsMouseOver(true))
			{
				_context->BringToFront();
				_context->Enable();
				return true;
			}			
		}
		return LineEdit::OnInputEvent(event, data);		
	}
}