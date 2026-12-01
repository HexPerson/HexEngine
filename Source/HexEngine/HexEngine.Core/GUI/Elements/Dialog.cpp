
#include "Dialog.hpp"
#include "../../FileSystem/ResourceSystem.hpp"
#include "../GuiRenderer.hpp"
#include "../UIManager.hpp"
#include "UiDraw.hpp"

namespace HexEngine
{
	Dialog::Dialog(Element* parent, const Point& position, const Point& size, const std::wstring& title, CallbackFn callback) :
		Element(parent, position, size),
		_title(title),
		_callback(callback)
	{
	}

	Dialog::~Dialog()
	{
	}	

	void Dialog::Render(GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		// handle dragging
		// 
		if (_beingDragged)
		{
			g_pEnv->_inputSystem->GetMousePosition(_position.x, _position.y);

			_position.x -= _dragStart.x;
			_position.y -= _dragStart.y;
		}

		const int32_t titleH = renderer->_style.win_title_height;

		// Floating window: soft shadow, body, title bar, soft frame.
		UiDraw::DropShadow(renderer, _position.x, _position.y, _size.x, _size.y);
		renderer->FillQuad(_position.x, _position.y, _size.x, _size.y, renderer->_style.win_back);
		renderer->FillQuad(_position.x, _position.y, _size.x, titleH, renderer->_style.win_title_colour1);
		renderer->FillQuad(_position.x, _position.y + titleH - 1, _size.x, 1, Palette::WithAlpha(Palette::Void, 0.7f));
		renderer->Frame(_position.x, _position.y, _size.x, _size.y, 1, Palette::Line);

		renderer->PrintText(renderer->_style.font.get(), (uint8_t)Style::FontSize::Tiny, _position.x + 12, _position.y + titleH / 2,
			Palette::TextBright, FontAlign::CentreUD, _title);

		// Close button: hit rect as before (OnInputEvent), drawn as an 'x' that
		// gets a red tile under the mouse.
		const int32_t closeButtonSize = (int32_t)((float)titleH * 0.5f);
		const int32_t closeX = _position.x + _size.x - (closeButtonSize + 8);
		const int32_t closeY = _position.y + (titleH / 2) - (closeButtonSize / 2) - 1;
		_hoveringCloseButton = IsMouseOver(closeX, closeY, closeButtonSize, closeButtonSize);

		const int32_t tile = closeButtonSize + 8;
		const int32_t tileX = closeX + closeButtonSize / 2 - tile / 2;
		const int32_t tileY = _position.y + (titleH - tile) / 2;
		if (_hoveringCloseButton)
			renderer->FillQuad(tileX, tileY, tile, tile, Palette::DangerDeep);

		const math::Color glyph = _hoveringCloseButton ? Palette::TextBright : Palette::TextMuted;
		const int32_t cx = tileX + tile / 2;
		const int32_t cy = tileY + tile / 2;
		constexpr int32_t arm = 4;
		for (int32_t t = 0; t < 2; ++t)
		{
			renderer->Line(cx - arm + t, cy - arm, cx + arm + 1 + t, cy + arm + 1, glyph);
			renderer->Line(cx + arm + t, cy - arm, cx - arm - 1 + t, cy + arm + 1, glyph);
		}
	}

	Point Dialog::GetAbsolutePosition() const
	{
		auto pos = GetPosition();

		// add in the title bar
		pos.y += g_pEnv->GetUIManager().GetRenderer()->_style.win_title_height;

		if (Element* parent = GetParent(); parent != nullptr)
		{
			pos += parent->GetAbsolutePosition();
		}

		return pos;
	}

	bool Dialog::OnInputEvent(InputEvent event, InputData* data)
	{
		if (event == InputEvent::MouseDown)
		{
			if (data->MouseDown.button == VK_LBUTTON && IsMouseOver())
			{
				if(_hoveringCloseButton)
				{
					DeleteMe();
					return true;
				}

				if (IsMouseOver(_position.x, _position.y, _size.x, g_pEnv->GetUIManager().GetRenderer()->_style.win_title_height))
				{
					_dragStart.x = data->MouseDown.xpos - _position.x;
					_dragStart.y = data->MouseDown.ypos - _position.y;
					_beingDragged = true;
				}

				BringToFront();
				return true;
			}
		}
		else if (event == InputEvent::MouseUp)
		{
			if (data->MouseDown.button == VK_LBUTTON && _beingDragged)
			{
				_beingDragged = false;
				return true;
			}
		}
		return false;
	}
}