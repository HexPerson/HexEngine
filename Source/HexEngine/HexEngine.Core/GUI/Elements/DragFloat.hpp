#pragma once

#include "Element.hpp"
#include "LineEdit.hpp"

namespace HexEngine
{
	/**
	 * Numeric float field with an optional slider.
	 *
	 *   [label]  [ value box ]  [====o-----]
	 *
	 * Value box: drag horizontally to scrub (scale per pixel, Shift = x0.1),
	 * click without dragging to type a value (the text starts selected, so
	 * typing replaces it). Enter or clicking away commits, Esc cancels.
	 *
	 * Track: click or drag anywhere along it to set the value directly. It is
	 * only shown when the range is small enough to be useful as a slider and
	 * the widget is wide enough; otherwise the value box fills the row.
	 */
	class HEX_API DragFloat : public LineEdit
	{
	public:
		using OnDrag = std::function<void(float, float, float)>;

		DragFloat(Element* parent, const Point& position, const Point& size, const std::wstring& label, float* value, float min, float max, float scale, int32_t decimalPlaces = 2);

		virtual void Render(GuiRenderer* renderer, uint32_t w, uint32_t h) override;
		virtual bool OnInputEvent(InputEvent event, InputData* data) override;
		void SetOnDrag(OnDrag fn);

	private:
		enum class Press : uint8_t
		{
			None,
			Field,	// mouse held on the value box: a click (-> edit) or a scrub
			Track,	// mouse held on the slider track: absolute positioning
		};

		struct Layout
		{
			int32_t rowX = 0, rowY = 0, rowH = 0;
			int32_t fieldX = 0, fieldW = 0;
			bool hasTrack = false;
			int32_t railX = 0, railW = 0;	// thumb centre travels railX..railX+railW
		};

		std::wstring FormatValue(float value) const;
		void ApplyValue(float value, bool invokeCallback);
		void ApplyTrackPosition(const Layout& layout, int32_t mouseX);
		Layout ComputeLayout(GuiRenderer* renderer) const;

		void BeginEdit();
		void EndEdit(bool commit);
		void EndPress();

		static int32_t MouseXFromEvent(InputEvent event, InputData* data);

	private:
		float* _value;
		float _min;
		float _max;
		float _scale;
		float _lastValue;
		int32_t _decimalPlaces;
		OnDrag _onDrag = nullptr;

		// Interaction state.
		Press _press = Press::None;
		bool _scrubbing = false;
		int32_t _pressX = 0;
		int32_t _lastMouseX = 0;

		bool _editing = false;
		bool _replaceOnType = false;	// edit text is "selected": the next key replaces it
		std::wstring _editText;

		bool _fieldHovered = false;
		bool _trackHovered = false;
		bool _ownsCursor = false;		// we set the cursor last frame and must reset it on leave

		// Widest formatted value (min / max) in pixels, measured once.
		mutable int32_t _valueTextWidth = -1;

		// Canvas-cache invalidation: redraw only when something drawn changes.
		uint32_t _lastRenderStateKey = 0xFFFFFFFFu;
		float _lastRenderedValue = 0.0f;
		std::wstring _lastRenderedText;
	};
}
