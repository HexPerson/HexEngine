
#include "Vector3Edit.hpp"
#include "../GuiRenderer.hpp"
#include "../UIManager.hpp"
#include <algorithm>
#include <cmath>

namespace HexEngine
{
	const int32_t Vector3EditBoxWidth = 75;

	Vector3Edit::Vector3Edit(Element* parent, const Point& position, const Point& size, const std::wstring& label, math::Vector3* vector, std::function<void (const math::Vector3&)> callback) :
		Element(parent, position, size),
		_label(label),
		_vector(vector),
		_callback(callback)
	{
		int32_t xpos = 90;
		for (int i = 0; i < 3; ++i)
		{
			_lineEdits[i] = new InputFloat(this, Point(xpos, 0), Point(Vector3EditBoxWidth, size.y), L"", &((float*)&vector->x)[i], -9999.0f, 9999.0f, 0.1f, 3);

			_lineEdits[i]->SetValue(_lineEdits[i]->FormatValue(((float*)&vector->x)[i]));	
			_lineEdits[i]->SetOnDrag(std::bind(&Vector3Edit::OnSetAxisValueFloat, this, i, std::placeholders::_1));
			_lineEdits[i]->SetOnInputFn(std::bind(&Vector3Edit::OnSetAxisValue, this, i, std::placeholders::_1, std::placeholders::_2));

			xpos += Vector3EditBoxWidth + 20;
		}

		LayoutAxisBoxes();

		// give the axis labels some default values
		_axisLabels[0] = L"X";
		_axisLabels[1] = L"Y";
		_axisLabels[2] = L"Z";
	}

	void Vector3Edit::OnSetAxisValue(int32_t axis, LineEdit* edit, const std::wstring& value)
	{
		if (axis >= 0 && axis <= 2)
		{
			math::Vector3 changedValue = *_vector;

			// Unparsable text (e.g. "-" mid-typing): keep the current value.
			wchar_t* end = nullptr;
			const float parsed = std::wcstof(value.c_str(), &end);
			if (end == value.c_str() || !std::isfinite(parsed))
				return;
			((float*)&changedValue.x)[axis] = parsed;

			if (_callback)
				_callback(changedValue);

			*_vector = changedValue;
		}
	}

	void Vector3Edit::OnSetAxisValueFloat(int32_t axis, float value)
	{
		if (axis >= 0 && axis <= 2)
		{
			math::Vector3 changedValue = *_vector;

			((float*)&changedValue.x)[axis] = value;

			if (_callback)
				_callback(changedValue);

			*_vector = changedValue;
		}
	}

	void Vector3Edit::SetAxisLabels(const std::wstring labels[3])
	{
		for (int i = 0; i < 3; ++i)
			_axisLabels[i] = labels[i];
	}

	void Vector3Edit::Render(GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		LayoutAxisBoxes();

		auto pos = GetAbsolutePosition();

		const math::Color axisCols[3] = {
			Palette::AxisX,
			Palette::AxisY,
			Palette::AxisZ
		};

		if(_label.length() > 0)
			renderer->PrintText(renderer->_style.font.get(), (uint8_t)Style::FontSize::Tiny, pos.x, pos.y + _size.y / 2, renderer->_style.text_regular, FontAlign::CentreUD, _label);

		// draw the axis boxes
		for (int32_t i = 0; i < 3; ++i)
		{
			// Update the line edits if the vector changed
			if (((float*)&_vector->x)[i] != ((float*)&_lastVectorVal.x)[i])
			{
				_lineEdits[i]->SetValue(_lineEdits[i]->FormatValue(((float*)&_vector->x)[i]));
			}

			auto editPos = _lineEdits[i]->GetAbsolutePosition();

			renderer->FillQuad(editPos.x - 13, editPos.y, 12, _size.y, axisCols[i]);
			renderer->PrintText(renderer->_style.font.get(), (uint8_t)Style::FontSize::Tiny, editPos.x - 13 + 6, editPos.y + _size.y / 2, Palette::TextOnAccent, FontAlign::CentreLR | FontAlign::CentreUD, _axisLabels[i]);
		}

		_lastVectorVal = *_vector;
	}

	void Vector3Edit::SetLabelMinSize(int32_t minSize)
	{
		Element::SetLabelMinSize(minSize);
		LayoutAxisBoxes();
	}

	void Vector3Edit::LayoutAxisBoxes()
	{
		// The axis boxes start at the label column (shared with the other rows
		// of a ComponentWidget) and split the remaining width evenly. Each
		// segment is [coloured axis tag][value box], with a gap between segments.
		constexpr int32_t kAxisCount = 3;
		constexpr int32_t kTagWidth = 13;		// 12 px tag + 1 px gap (drawn in Render)
		constexpr int32_t kSegmentGap = 6;
		constexpr int32_t kMinBoxWidth = 30;

		const int32_t column = _label.empty() ? 0 : (_labelMinSize > 0 ? _labelMinSize : GetLabelWidth() + 20);
		if (column == _laidOutColumn && _size.x == _laidOutWidth)
			return;

		_laidOutColumn = column;
		_laidOutWidth = _size.x;

		const int32_t available = _size.x - column;
		const int32_t segment = (available - kSegmentGap * (kAxisCount - 1)) / kAxisCount;
		const int32_t boxWidth = std::max(kMinBoxWidth, segment - kTagWidth);

		for (int32_t i = 0; i < kAxisCount; ++i)
		{
			if (_lineEdits[i] == nullptr)
				continue;

			const int32_t x = column + i * (kTagWidth + boxWidth + kSegmentGap) + kTagWidth;
			_lineEdits[i]->SetPosition(Point(x, 0));
			_lineEdits[i]->SetSize(Point(boxWidth, _size.y));
		}
	}

	int32_t Vector3Edit::GetLabelWidth() const
	{
		int32_t width = 0, height = 0;

		if (_label.length() > 0)
			g_pEnv->GetUIManager().GetRenderer()->_style.font->MeasureText((int32_t)Style::FontSize::Tiny, _label, width, height);

		return width;
	}

	std::wstring Vector3Edit::GetLabelText() const
	{
		return _label;
	}
}
