
#include "Button.hpp"
#include "../GuiRenderer.hpp"
#include <algorithm>

namespace HexEngine
{
	Button::Button(Element* parent, const Point& position, const Point& size, const std::wstring& label, std::function<bool(Button*)> action) :
		Element(parent, position, size),
		_label(label),
		_action(action)
	{}

	Button::Button(Element* parent, const Point& position, const Point& size, const std::shared_ptr<ITexture2D>& icon, std::function<bool(Button*)> action) :
		Element(parent, position, size),
		_icon(icon),
		_action(action)
	{
	}

	namespace
	{
		bool IsPrimaryMouseHeld()
		{
			const int button = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
			return (GetAsyncKeyState(button) & 0x8000) != 0;
		}

		math::Color Mix(const math::Color& a, const math::Color& b, float t)
		{
			return math::Color(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w);
		}
	}

	void Button::Render(GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		auto pos = GetAbsolutePosition();

		const bool hovering = IsInputEnabled() && IsMouseOver(true);
		const bool pressed = hovering && IsPrimaryMouseHeld();
		if (hovering != _wasHovering || pressed != _wasPressed)
		{
			_wasHovering = hovering;
			_wasPressed = pressed;
			_canvas.Redraw();
		}

		if (_canvas.BeginDraw(renderer, _size.x, _size.y))
		{
			// One soft border; hover lifts the fill, press sinks it. A highlight
			// override marks a state (active mode, pending changes, destructive
			// action) and replaces the neutral fill.
			math::Color fill = pressed ? Palette::Surface2
				: hovering ? renderer->_style.button_back2
				: renderer->_style.button_back;
			math::Color border = hovering ? Palette::Surface5 : Palette::Line;
			math::Color textColour = hovering ? Palette::TextBright : renderer->_style.text_regular;

			const bool ghostIdle = _ghost && !hovering;
			if (_ghost && hovering)
			{
				fill = pressed ? Mix(_ghostHoverFill, Palette::Void, 0.25f) : _ghostHoverFill;
				border = fill;
				textColour = Palette::TextBright;
			}
			else if (ghostIdle)
			{
				textColour = Palette::TextMuted;
			}
			else if (_hasHighlightOverride)
			{
				fill = _highlightOverride;
				if (pressed)
					fill = Mix(fill, Palette::Void, 0.25f);
				else if (hovering)
					fill = Mix(fill, math::Color(1, 1, 1, fill.w), 0.15f);
				border = Mix(fill, Palette::Void, 0.35f);

				// Dark text on light fills (e.g. bright green), light text otherwise.
				const float luma = 0.2126f * fill.x + 0.7152f * fill.y + 0.0722f * fill.z;
				textColour = luma > 0.5f ? Palette::TextOnAccent : Palette::TextBright;
			}

			if (!ghostIdle)
			{
				renderer->FillQuad(0, 0, _size.x, _size.y, fill);
				// A hairline of light along the top edge gives raised buttons some depth.
				if (!pressed && !_ghost)
					renderer->FillQuad(1, 1, _size.x - 2, 1, Palette::WithAlpha(Palette::TextBright, hovering ? 0.08f : 0.05f));
				renderer->Frame(0, 0, _size.x, _size.y, 1, border);
			}

			auto centre = Point().GetCenter(_size);
			const int32_t pressOffset = pressed ? 1 : 0;

			if (_icon)
			{
				const int32_t iconSize = std::max(4, _size.y - 4);
				renderer->FillTexturedQuad(_icon.get(),
					centre.x - iconSize / 2,
					centre.y - iconSize / 2 + pressOffset,
					iconSize,
					iconSize,
					hovering ? Palette::TextBright : Palette::TextPrimary);
			}
			else
			{
				renderer->PrintText(renderer->_style.font.get(), (uint8_t)Style::FontSize::Tiny, centre.x, centre.y + pressOffset, textColour, FontAlign::CentreLR | FontAlign::CentreUD, _label);
			}

			_canvas.EndDraw(renderer);
		}

		_canvas.Present(renderer, pos.x, pos.y, _size.x, _size.y);
	}

	void Button::SetGhostStyle(const math::Color& hoverFill)
	{
		_ghost = true;
		_ghostHoverFill = hoverFill;
		_canvas.Redraw();
	}

	void Button::SetIcon(std::shared_ptr<ITexture2D> icon)
	{
		_icon = icon;
	}

	bool Button::OnInputEvent(InputEvent event, InputData* data)
	{
		if (event == InputEvent::MouseDown && data->MouseDown.button == VK_LBUTTON)
		{
			if (IsMouseOver(true) && _action && IsInputEnabled())
			{
				if (_action(this))
					return true;
			}
		}
		return false;
	}

	void Button::SetHighlightOverride(const math::Color& colour)
	{
		// Some callers re-apply the override every update; only re-render the
		// cached canvas when the look actually changes.
		if (_hasHighlightOverride && _highlightOverride == colour)
			return;

		_highlightOverride = colour;
		_hasHighlightOverride = true;
		_canvas.Redraw();
	}

	void Button::RemoveHighlightOverride()
	{
		if (!_hasHighlightOverride)
			return;

		_hasHighlightOverride = false;
		_canvas.Redraw();
	}
}