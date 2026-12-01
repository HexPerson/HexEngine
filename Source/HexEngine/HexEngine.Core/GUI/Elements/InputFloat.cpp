#include "InputFloat.hpp"
#include "../GuiRenderer.hpp"
#include <algorithm>
#include <cmath>

namespace HexEngine
{
	InputFloat::InputFloat(Element* parent, const Point& position, const Point& size, const std::wstring& label, float* value, float min, float max, float scale, int32_t decimalPlaces) :
		LineEdit(parent, position, size, label),
		_value(value),
		_min(min),
		_max(max),
		_scale(scale),
		_decimalPlaces(std::clamp(decimalPlaces, 0, 6))
	{
		if (_value != nullptr)
		{
			*_value = std::clamp(*_value, _min, _max);
			SetValue(FormatValue(*_value));
		}
	}

	std::wstring InputFloat::FormatValue(float value) const
	{
		// Always the same number of decimals: std::to_wstring gave "1.234000"
		// after a drag while the field opened as "1.234".
		return std::format(L"{:.{}f}", value, _decimalPlaces);
	}

	void InputFloat::Render(GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		LineEdit::Render(renderer, w, h);

		if (_dragging || _hovering)
			SetCursor(LoadCursor(nullptr, IDC_SIZEWE));
	}

	void InputFloat::SetOnDrag(OnDrag fn)
	{
		_onDrag = fn;
	}

	bool InputFloat::OnInputEvent(InputEvent event, InputData* data)
	{
		if (event == InputEvent::MouseDown && data->MouseDown.button == VK_LBUTTON && _hovering)
		{
			if (_startDrag == -1)
			{
				_startDrag = data->MouseDown.xpos;
				_dragging = false;
			}
		}
		else if (event == InputEvent::MouseMove && _startDrag != -1)
		{
			int32_t mouseX = 0;
			if (data->MouseMove.absolute)
			{
				mouseX = static_cast<int32_t>(std::round(data->MouseMove.x));
			}
			else
			{
				int32_t mouseY = 0;
				g_pEnv->_inputSystem->GetMousePosition(mouseX, mouseY);
			}

			const int32_t delta = mouseX - _startDrag;

			// A click with a pixel of jitter must not nudge the value: scrubbing
			// starts only after 3 px of movement.
			if (!_dragging && std::abs(delta) < 3)
				return LineEdit::OnInputEvent(event, data);

			if (delta != 0)
			{
				_dragging = true;
				SetHasInputFocus(false);

				if (_value != nullptr)
				{
					const float lastValue = *_value;
					*_value = std::clamp(*_value + static_cast<float>(delta) * _scale, _min, _max);
					SetValue(FormatValue(*_value));

					if (_onDrag && lastValue != *_value)
					{
						_onDrag(*_value, _min, _max);
					}

					_canvas.Redraw();
				}

				_startDrag = mouseX;
			}
		}
		else if (event == InputEvent::MouseUp && data->MouseUp.button == VK_LBUTTON && _startDrag != -1)
		{
			_dragging = false;
			_startDrag = -1;
		}

		LineEdit::OnInputEvent(event, data);

		if ((event == InputEvent::Char && data->Char.ch == VK_RETURN ||
			event == InputEvent::KeyDown && data->KeyDown.key == VK_RETURN) && IsInputFocus())
		{
			CommitTextValue();
			SetHasInputFocus(false);
			return true;
		}

		return false;
	}

	void InputFloat::CommitTextValue()
	{
		if (_value == nullptr)
		{
			return;
		}

		const std::wstring value = GetValue();
		if (value.empty())
		{
			return;
		}

		// wcstof, not std::stof: stof throws on text like "abc" or "-".
		std::wstring text = value;
		std::replace(text.begin(), text.end(), L',', L'.');
		wchar_t* end = nullptr;
		const float parsed = std::wcstof(text.c_str(), &end);
		if (end == text.c_str() || !std::isfinite(parsed))
		{
			SetValue(FormatValue(*_value));	// unparsable: put the old value back
			return;
		}

		const float lastValue = *_value;
		*_value = std::clamp(parsed, _min, _max);
		SetValue(FormatValue(*_value));

		if (_onDrag && lastValue != *_value)
		{
			_onDrag(*_value, _min, _max);
		}
	}
}
