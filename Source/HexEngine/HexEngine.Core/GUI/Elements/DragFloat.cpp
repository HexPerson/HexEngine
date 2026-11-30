
#include "DragFloat.hpp"
#include "../GuiRenderer.hpp"
#include "../UIManager.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace HexEngine
{
	namespace
	{
		constexpr int32_t kMinFieldWidth = 48;		// value box never narrower than this
		constexpr int32_t kFieldPadding = 8;		// text inset on each side of the value box
		constexpr int32_t kTrackGap = 8;			// space between value box and track
		constexpr int32_t kMinTrackWidth = 60;		// narrower than this and the track is dropped
		constexpr float   kMaxTrackSteps = 2000.0f;	// more scale-steps than this: no track (e.g. +-10000)
		constexpr int32_t kThumbSize = 10;
		constexpr int32_t kRailHeight = 4;
		constexpr int32_t kScrubThreshold = 3;		// px of movement before a press becomes a scrub
		constexpr size_t  kMaxEditChars = 32;
		constexpr float   kFineFactor = 0.1f;		// Shift while scrubbing

		bool IsPrimaryMouseDown()
		{
			// GetAsyncKeyState reports physical buttons; follow the user's
			// swap setting so the check matches the logical VK_LBUTTON events.
			const int button = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
			return (GetAsyncKeyState(button) & 0x8000) != 0;
		}

		bool IsFineModifierDown()
		{
			return (GetKeyState(VK_SHIFT) & 0x8000) != 0;
		}

		bool IsNumericChar(wchar_t ch)
		{
			return (ch >= L'0' && ch <= L'9') || ch == L'.' || ch == L',' || ch == L'-' || ch == L'+' || ch == L'e' || ch == L'E';
		}

		bool IsEditKey(int32_t key)
		{
			return (key >= '0' && key <= '9')
				|| (key >= VK_NUMPAD0 && key <= VK_NUMPAD9)
				|| key == VK_BACK || key == VK_DELETE
				|| key == VK_OEM_MINUS || key == VK_OEM_PLUS || key == VK_OEM_PERIOD || key == VK_OEM_COMMA
				|| key == VK_SUBTRACT || key == VK_ADD || key == VK_DECIMAL
				|| key == 'E';
		}

		// 10px "rounded" square out of three quads (the renderer has no circles).
		void FillRoundedSquare(GuiRenderer* renderer, int32_t x, int32_t y, int32_t size, const math::Color& colour)
		{
			renderer->FillQuad(x + 2, y, size - 4, size, colour);
			renderer->FillQuad(x + 1, y + 1, size - 2, size - 2, colour);
			renderer->FillQuad(x, y + 2, size, size - 4, colour);
		}
	}

	DragFloat::DragFloat(Element* parent, const Point& position, const Point& size, const std::wstring& label, float* value, float min, float max, float scale, int32_t decimalPlaces) :
		LineEdit(parent, position, size, label),
		_value(value),
		_min(min),
		_max(max),
		_scale(scale),
		_lastValue(value ? *value : 0.0f),
		_decimalPlaces(decimalPlaces)
	{
		if (_value != nullptr)
		{
			*_value = std::clamp(*_value, _min, _max);
			_lastValue = *_value;
		}
		SetValue(FormatValue(_lastValue));
	}

	std::wstring DragFloat::FormatValue(float value) const
	{
		switch (_decimalPlaces)
		{
		case 0:	return std::format(L"{:.0f}", value);
		case 1:	return std::format(L"{:.1f}", value);
		case 2:	return std::format(L"{:.2f}", value);
		case 3:	return std::format(L"{:.3f}", value);
		case 4:	return std::format(L"{:.4f}", value);
		case 5:	return std::format(L"{:.5f}", value);
		case 6:	return std::format(L"{:.6f}", value);
		default:return std::format(L"{:f}", value);
		}
	}

	void DragFloat::ApplyValue(float value, bool invokeCallback)
	{
		if (_value == nullptr)
			return;

		const float clamped = std::clamp(value, _min, _max);
		const bool changed = std::abs(_lastValue - clamped) > 1e-6f;

		*_value = clamped;
		_lastValue = clamped;
		SetValue(FormatValue(clamped));

		if (changed && invokeCallback && _onDrag)
		{
			_onDrag(clamped, _min, _max);
		}
	}

	void DragFloat::ApplyTrackPosition(const Layout& layout, int32_t mouseX)
	{
		const float t = std::clamp(static_cast<float>(mouseX - layout.railX) / static_cast<float>(std::max(1, layout.railW)), 0.0f, 1.0f);
		float value = _min + t * (_max - _min);

		// Land on the field's step grid so track picks give tidy values;
		// Shift places freely.
		if (_scale > 0.0f && !IsFineModifierDown())
			value = _min + std::round((value - _min) / _scale) * _scale;

		ApplyValue(value, true);
	}

	DragFloat::Layout DragFloat::ComputeLayout(GuiRenderer* renderer) const
	{
		Layout layout;

		const auto position = GetAbsolutePosition();
		const std::wstring label = GetLabelText();

		int32_t labelWidth = 0;
		if (renderer != nullptr && !label.empty())
		{
			int32_t labelHeight = 0;
			renderer->_style.font->MeasureText((uint8_t)Style::FontSize::Tiny, label, labelWidth, labelHeight);
		}

		int32_t labelColumn = _labelMinSize > 0 ? _labelMinSize : (labelWidth + 20);
		if (label.empty())
			labelColumn = 0;

		layout.rowX = position.x + labelColumn;
		layout.rowY = position.y;
		layout.rowH = _size.y;
		const int32_t rowW = std::max(24, _size.x - labelColumn);

		// Size the value box to the widest value it can show, so the number
		// never has to be clipped and boxes in a column of similar fields line up.
		if (_valueTextWidth < 0 && renderer != nullptr)
		{
			int32_t minW = 0, maxW = 0, th = 0;
			renderer->_style.font->MeasureText((uint8_t)Style::FontSize::Tiny, FormatValue(_min), minW, th);
			renderer->_style.font->MeasureText((uint8_t)Style::FontSize::Tiny, FormatValue(_max), maxW, th);
			_valueTextWidth = std::max(minW, maxW);
		}

		const int32_t fieldW = std::min(rowW, std::max(kMinFieldWidth, std::max(0, _valueTextWidth) + kFieldPadding * 2));
		const int32_t trackSpace = rowW - fieldW - kTrackGap;
		const float steps = _scale > 0.0f ? (_max - _min) / _scale : std::numeric_limits<float>::max();

		layout.hasTrack = steps <= kMaxTrackSteps && trackSpace >= kMinTrackWidth;
		layout.fieldX = layout.rowX;
		layout.fieldW = layout.hasTrack ? fieldW : rowW;

		if (layout.hasTrack)
		{
			const int32_t trackX = layout.fieldX + layout.fieldW + kTrackGap;
			layout.railX = trackX + kThumbSize / 2;
			layout.railW = std::max(1, trackSpace - kThumbSize);
		}

		return layout;
	}

	void DragFloat::BeginEdit()
	{
		_editing = true;
		_replaceOnType = true;
		_editText = FormatValue(_lastValue);
		g_pEnv->GetUIManager().SetInputFocus(this);
		_canvas.Redraw();
	}

	void DragFloat::EndEdit(bool commit)
	{
		if (!_editing)
			return;

		_editing = false;
		_replaceOnType = false;

		if (commit)
		{
			std::wstring text = _editText;
			std::replace(text.begin(), text.end(), L',', L'.');

			wchar_t* end = nullptr;
			const float parsed = std::wcstof(text.c_str(), &end);
			if (!text.empty() && end != text.c_str() && end != nullptr && *end == L'\0' && std::isfinite(parsed))
			{
				ApplyValue(parsed, true);
				NotifyInputCommitted();
			}
		}

		_editText.clear();
		SetValue(FormatValue(_lastValue));
		SetHasInputFocus(false);
		_canvas.Redraw();
	}

	void DragFloat::EndPress()
	{
		_press = Press::None;
		_scrubbing = false;
		_canvas.Redraw();
	}

	int32_t DragFloat::MouseXFromEvent(InputEvent event, InputData* data)
	{
		if (event == InputEvent::MouseMove && data->MouseMove.absolute)
			return static_cast<int32_t>(std::round(data->MouseMove.x));

		if (event == InputEvent::MouseDown || event == InputEvent::MouseDoubleClick)
			return data->MouseDown.xpos;

		int32_t mouseX = 0, mouseY = 0;
		g_pEnv->_inputSystem->GetMousePosition(mouseX, mouseY);
		return mouseX;
	}

	void DragFloat::Render(GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		(void)w;
		(void)h;

		// Pick up changes made to the bound value from elsewhere.
		if (_value != nullptr && _press == Press::None && !_editing && std::abs(_lastValue - *_value) > 1e-6f)
		{
			_lastValue = std::clamp(*_value, _min, _max);
			SetValue(FormatValue(_lastValue));
		}

		// Another element took focus while we were typing: keep what was typed.
		if (_editing && !_hasInputFocus)
			EndEdit(true);

		const auto position = GetAbsolutePosition();
		const Layout layout = ComputeLayout(renderer);
		const int32_t trackHitX = layout.railX - kThumbSize / 2;
		const int32_t trackHitW = layout.railW + kThumbSize;

		// Clipped hit-tests: inside a ScrollView the widget must not react
		// (or repaint as hovered) when it is scrolled out of the viewport.
		_fieldHovered = IsMouseOverClipped(layout.fieldX, layout.rowY, layout.fieldW, layout.rowH);
		_trackHovered = layout.hasTrack && IsMouseOverClipped(trackHitX, layout.rowY, trackHitW, layout.rowH);
		_hovering = _fieldHovered || _trackHovered;

		// Input propagation stops at the first element that handles an event,
		// so the mouse-down / mouse-up we'd normally react to can be consumed
		// elsewhere. Read the real button state to never get stuck:
		//  - clicking anywhere outside the box while typing commits;
		//  - a press whose release we never saw ends.
		const bool mouseDown = IsPrimaryMouseDown();
		if (_editing && !_fieldHovered && mouseDown)
			EndEdit(true);
		if (_press != Press::None && !mouseDown)
			EndPress();

		const bool scrubbing = _press == Press::Field && _scrubbing;
		const bool trackActive = _trackHovered || _press == Press::Track;

		// Canvas cache: redraw only when something drawn below changes.
		const uint32_t stateKey =
			(_fieldHovered ? 1u : 0u) |
			(_trackHovered ? 2u : 0u) |
			(_press == Press::Field ? 4u : 0u) |
			(_press == Press::Track ? 8u : 0u) |
			(scrubbing ? 16u : 0u) |
			(_editing ? 32u : 0u) |
			(_replaceOnType ? 64u : 0u) |
			(layout.hasTrack ? 128u : 0u);
		const std::wstring& currentText = _editing ? _editText : GetValue();
		if (stateKey != _lastRenderStateKey || currentText != _lastRenderedText || _lastValue != _lastRenderedValue)
		{
			_lastRenderStateKey = stateKey;
			_lastRenderedText = currentText;
			_lastRenderedValue = _lastValue;
			_canvas.Redraw();
		}

		auto updateCursor = [this]()
		{
			LPCTSTR cursor = nullptr;
			if (_editing && _fieldHovered)
				cursor = IDC_IBEAM;
			else if (_press == Press::Field || (_fieldHovered && !_editing))
				cursor = IDC_SIZEWE;
			else if (_press == Press::Track || _trackHovered)
				cursor = IDC_HAND;

			// Only touch the cursor while we own it, so idle fields don't
			// fight other widgets' cursors every frame.
			if (cursor != nullptr)
			{
				SetCursor(LoadCursor(nullptr, cursor));
				_ownsCursor = true;
			}
			else if (_ownsCursor)
			{
				SetCursor(LoadCursor(nullptr, IDC_ARROW));
				_ownsCursor = false;
			}
		};

		// Origin-offset capture (same idiom as ScrollView): the draw code
		// below keeps its absolute window coordinates, the viewport shift
		// lands the element's origin on canvas texel (0,0).
		if (!_canvas.BeginDraw(renderer, (uint32_t)_size.x, (uint32_t)_size.y, position.x, position.y))
		{
			_canvas.Present(renderer, position.x, position.y, _size.x, _size.y);
			updateCursor();
			return;
		}

		const std::wstring label = GetLabelText();
		const int32_t centreY = layout.rowY + layout.rowH / 2;
		const uint8_t fontSize = (uint8_t)Style::FontSize::Tiny;
		IFontResource* font = renderer->_style.font.get();

		// --- Label -------------------------------------------------------
		if (!label.empty())
		{
			const bool active = _hovering || _editing || _press != Press::None;
			renderer->PrintText(font, fontSize, position.x, centreY,
				active ? renderer->_style.text_highlight : renderer->_style.text_regular,
				FontAlign::CentreUD, label);
		}

		// --- Value box ---------------------------------------------------
		const math::Color fieldBack = (!_editing && (_fieldHovered || scrubbing))
			? Palette::Surface4
			: renderer->_style.lineedit_back;
		const math::Color fieldBorder = _editing ? Palette::AccentBright
			: scrubbing ? Palette::Accent
			: _fieldHovered ? Palette::Surface5
			: Palette::Line;
		renderer->FillQuad(layout.fieldX, layout.rowY, layout.fieldW, layout.rowH, fieldBack);
		renderer->Frame(layout.fieldX, layout.rowY, layout.fieldW, layout.rowH, 1, fieldBorder);

		const int32_t fieldCentreX = layout.fieldX + layout.fieldW / 2;
		const int32_t textRoom = std::max(8, layout.fieldW - 10);

		if (_editing)
		{
			// Typing happens at the end, so keep the tail visible.
			std::wstring shown = _editText;
			int32_t textW = 0, textH = 0;
			while (!shown.empty())
			{
				font->MeasureText(fontSize, shown, textW, textH);
				if (textW <= textRoom)
					break;
				shown.erase(shown.begin());
			}
			if (shown.empty())
				textW = 0;

			if (_replaceOnType && textW > 0)
				renderer->FillQuad(fieldCentreX - textW / 2 - 2, layout.rowY + 3, textW + 4, std::max(1, layout.rowH - 6), Palette::Selection);

			if (!shown.empty())
				renderer->PrintText(font, fontSize, fieldCentreX, centreY, Palette::TextBright, FontAlign::CentreLR | FontAlign::CentreUD, shown);

			if (!_replaceOnType)
				renderer->FillQuad(fieldCentreX + textW / 2 + 1, layout.rowY + 4, 1, std::max(1, layout.rowH - 8), Palette::TextPrimary);
		}
		else
		{
			const std::wstring& text = GetValue();
			int32_t textW = 0, textH = 0;
			font->MeasureText(fontSize, text, textW, textH);

			renderer->PrintText(font, fontSize, fieldCentreX, centreY,
				scrubbing ? Palette::AccentBright : renderer->_style.text_regular,
				FontAlign::CentreLR | FontAlign::CentreUD, text);

			// Scrub affordance: small < > marks at the box edges, when they fit.
			constexpr int32_t kChevron = 3;
			if ((_fieldHovered || scrubbing) && layout.fieldW >= textW + 4 * (kChevron + 4))
			{
				const math::Color chevron = scrubbing ? Palette::Accent : Palette::TextFaint;
				const int32_t lx = layout.fieldX + 4;
				const int32_t rx = layout.fieldX + layout.fieldW - 5;
				renderer->Line(lx + kChevron, centreY - kChevron, lx, centreY, chevron);
				renderer->Line(lx, centreY, lx + kChevron, centreY + kChevron, chevron);
				renderer->Line(rx - kChevron, centreY - kChevron, rx, centreY, chevron);
				renderer->Line(rx, centreY, rx - kChevron, centreY + kChevron, chevron);
			}
		}

		// --- Track -------------------------------------------------------
		if (layout.hasTrack)
		{
			const float range = std::max(1e-6f, _max - _min);
			const float t = std::clamp((_lastValue - _min) / range, 0.0f, 1.0f);
			const int32_t thumbCentreX = layout.railX + static_cast<int32_t>(std::round(t * static_cast<float>(layout.railW)));
			const int32_t railY = centreY - kRailHeight / 2;

			renderer->FillQuad(layout.railX, railY, layout.railW, kRailHeight, Palette::Selection);
			renderer->FillQuad(layout.railX, railY, thumbCentreX - layout.railX, kRailHeight,
				trackActive ? Palette::Accent : Palette::AccentStrong);

			const int32_t thumbSize = std::min(kThumbSize, std::max(4, layout.rowH - 4));
			const int32_t thumbX = thumbCentreX - thumbSize / 2;
			const int32_t thumbY = centreY - thumbSize / 2;

			// 1px ring: cyan while the track is live, else a dark outline that
			// separates the thumb from the fill.
			FillRoundedSquare(renderer, thumbX - 1, thumbY - 1, thumbSize + 2, trackActive ? Palette::Accent : Palette::Surface0);
			FillRoundedSquare(renderer, thumbX, thumbY, thumbSize,
				_press == Press::Track ? Palette::AccentBright
				: _trackHovered ? Palette::TextBright
				: Palette::TextPrimary);
		}

		_canvas.EndDraw(renderer);
		_canvas.Present(renderer, position.x, position.y, _size.x, _size.y);
		updateCursor();
	}

	void DragFloat::SetOnDrag(OnDrag fn)
	{
		_onDrag = fn;
	}

	bool DragFloat::OnInputEvent(InputEvent event, InputData* data)
	{
		if (Element::OnInputEvent(event, data))
			return true;

		GuiRenderer* renderer = g_pEnv->GetUIManager().GetRenderer();

		switch (event)
		{
		case InputEvent::MouseDown:
		{
			if (data->MouseDown.button != VK_LBUTTON)
				return false;

			if (_editing)
			{
				if (_fieldHovered)
					return true;	// clicking inside the box keeps typing
				EndEdit(true);
			}

			if (!IsInputEnabled())
				return false;

			if (_fieldHovered)
			{
				// Undecided until the mouse moves (scrub) or is released (type).
				_press = Press::Field;
				_scrubbing = false;
				_pressX = data->MouseDown.xpos;
				_lastMouseX = data->MouseDown.xpos;
				_canvas.Redraw();
				return true;
			}

			if (_trackHovered)
			{
				_press = Press::Track;
				ApplyTrackPosition(ComputeLayout(renderer), data->MouseDown.xpos);
				_canvas.Redraw();
				return true;
			}

			return false;
		}

		case InputEvent::MouseDoubleClick:
		{
			if (data->MouseDown.button != VK_LBUTTON)
				return false;

			// The second click of a double-click arrives instead of a
			// MouseDown: on the box it lands in the edit the first click
			// opened; on the track it is just another placement.
			if (_fieldHovered)
				return true;

			if (_trackHovered && IsInputEnabled())
			{
				_press = Press::Track;
				ApplyTrackPosition(ComputeLayout(renderer), data->MouseDown.xpos);
				_canvas.Redraw();
				return true;
			}

			return false;
		}

		case InputEvent::MouseMove:
		{
			if (_press == Press::None)
				return false;

			const int32_t mouseX = MouseXFromEvent(event, data);

			if (_press == Press::Track)
			{
				ApplyTrackPosition(ComputeLayout(renderer), mouseX);
				return true;
			}

			// Press::Field
			if (!_scrubbing)
			{
				if (std::abs(mouseX - _pressX) < kScrubThreshold)
					return true;

				// Start scrubbing from here so crossing the threshold doesn't jump.
				_scrubbing = true;
				_lastMouseX = mouseX;
				_canvas.Redraw();
				return true;
			}

			const int32_t dx = mouseX - _lastMouseX;
			if (dx != 0)
			{
				float step = _scale > 0.0f ? _scale : (_max - _min) / 200.0f;
				if (IsFineModifierDown())
					step *= kFineFactor;

				ApplyValue(_lastValue + static_cast<float>(dx) * step, true);
				_lastMouseX = mouseX;
			}
			return true;
		}

		case InputEvent::MouseUp:
		{
			if (data->MouseUp.button != VK_LBUTTON || _press == Press::None)
				return false;

			const bool wasClick = _press == Press::Field && !_scrubbing;
			EndPress();

			if (wasClick)
				BeginEdit();

			return true;
		}

		case InputEvent::KeyDown:
		{
			if (!_editing)
				return false;

			const int32_t key = data->KeyDown.key;
			if (key == VK_RETURN)
			{
				EndEdit(true);
				return true;
			}
			if (key == VK_ESCAPE)
			{
				EndEdit(false);
				return true;
			}

			// Swallow the keys we type with, so editor shortcuts on them
			// (Delete removing the selection, digit hotkeys) don't fire too.
			return IsEditKey(key);
		}

		case InputEvent::Char:
		{
			if (!_editing)
				return false;

			const wchar_t ch = (wchar_t)data->Char.ch;

			if (ch == VK_RETURN)
			{
				EndEdit(true);
				return true;
			}
			if (ch == VK_ESCAPE)
			{
				EndEdit(false);
				return true;
			}

			if (ch == VK_BACK)
			{
				if (_replaceOnType)
					_editText.clear();
				else if (!_editText.empty())
					_editText.pop_back();

				_replaceOnType = false;
				_canvas.Redraw();
				return true;
			}

			if (IsNumericChar(ch))
			{
				if (_replaceOnType)
				{
					_editText.clear();
					_replaceOnType = false;
				}

				if (_editText.size() < kMaxEditChars)
					_editText.push_back(ch);

				_canvas.Redraw();
			}

			return true;
		}

		default:
			break;
		}

		return false;
	}
}
