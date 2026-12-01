
#include "ComponentWidget.hpp"
#include "LineEdit.hpp"
#include "ColourPicker.hpp"
#include "Vector2Edit.hpp"
#include "Vector3Edit.hpp"
#include "../GuiRenderer.hpp"
#include "UiDraw.hpp"
#include <algorithm>

namespace HexEngine
{
	const int32_t ComponentVerticalPadding = 10;

	namespace
	{
		constexpr int32_t kHeaderHeight = 20;		// children above this are header furniture (title, X, Revert)
		constexpr int32_t kContentPadding = 10;		// left/right inset of the rows (GetNextPos x)
		constexpr int32_t kRowStartMaxX = 24;		// rows starting further right sit beside another row: leave them alone
		constexpr int32_t kLabelGap = 20;			// space between the longest label and the value column (matches the elements' own fallback)
		constexpr int32_t kMinClampColumn = 110;	// never clamp the column narrower than this
		constexpr int32_t kSiblingGap = 4;			// gap kept before a control placed to the right of a row
		constexpr int32_t kMinValueWidth = 40;		// don't resize a row if its value area would be narrower than this

		bool IsStretchableRow(Element* element)
		{
			// Plain value rows whose drawing follows _size. Compound elements
			// (AssetSearch, EntitySearch, TextureSearch...) size their inner
			// children at construction, so they keep the width they were given.
			return dynamic_cast<LineEdit*>(element) != nullptr
				|| dynamic_cast<ColourPicker*>(element) != nullptr
				|| dynamic_cast<Vector3Edit*>(element) != nullptr
				|| dynamic_cast<Vector2Edit*>(element) != nullptr;
		}
	}

	ComponentWidget::ComponentWidget(Element* parent, const Point& position, const Point& size, const std::wstring& label) :
		Element(parent, position, size),
		_label(label)
	{}

	void ComponentWidget::OnAddChild(Element* child)
	{
		Element::OnAddChild(child);

		MarkLayoutDirty();
		AddComponentChild(child);
	}

	void ComponentWidget::OnRemoveChild(Element* child)
	{
		Element::OnRemoveChild(child);

		std::erase(_hiddenByCollapse, child);
		MarkLayoutDirty();
		RemoveComponentChild(child);
	}

	void ComponentWidget::AddComponentChild(Element* child)
	{
		if (child == nullptr || !child->ContributesToParentAutoLayout())
			return;

		if (child->GetPosition().y < kHeaderHeight)
			return;

		_totalHeight += (child->GetSize().y + ComponentVerticalPadding);

		MarkLayoutDirty();

		// cast the parent (if any) to a component widget and send the child addition upwards, so nested widgets work correctly
		if (auto parent = dynamic_cast<ComponentWidget*>(GetParent()); parent != nullptr)
		{
			parent->AddComponentChild(child);
		}
	}

	void ComponentWidget::RemoveComponentChild(Element* child)
	{
		if (child == nullptr || !child->ContributesToParentAutoLayout())
			return;

		if (child->GetPosition().y < kHeaderHeight)
			return;

		_totalHeight -= (child->GetSize().y + ComponentVerticalPadding);

		MarkLayoutDirty();

		// cast the parent (if any) to a component widget and send the child addition upwards, so nested widgets work correctly
		if (auto parent = dynamic_cast<ComponentWidget*>(GetParent()); parent != nullptr)
		{
			parent->RemoveComponentChild(child);
		}
	}

	void ComponentWidget::MarkLayoutDirty()
	{
		for (Element* e = this; e != nullptr; e = e->GetParent())
		{
			auto* widget = dynamic_cast<ComponentWidget*>(e);
			if (widget == nullptr)
				break;

			widget->_layoutDirty = true;
		}
	}

	bool ComponentWidget::HasComponentWidgetAncestor() const
	{
		return dynamic_cast<ComponentWidget*>(GetParent()) != nullptr;
	}

	void ComponentWidget::CollectFieldRows(std::vector<FieldRow>& rows, int32_t offsetX) const
	{
		for (Element* child : _children)
		{
			if (child == nullptr || child->WantsDeletion())
				continue;

			const Point& pos = child->GetPosition();
			if (pos.y < kHeaderHeight)
				continue;

			// Nested panel: its rows join this column, shifted by its indent.
			if (auto* nested = dynamic_cast<ComponentWidget*>(child); nested != nullptr)
			{
				nested->CollectFieldRows(rows, offsetX + pos.x);
				continue;
			}

			if (!child->ContributesToParentAutoLayout() || pos.x > kRowStartMaxX)
				continue;

			FieldRow row;
			row.element = child;
			row.container = const_cast<ComponentWidget*>(this);
			row.offsetX = offsetX + pos.x;
			row.labelWidth = child->GetLabelWidth();
			rows.push_back(row);
		}
	}

	int32_t ComponentWidget::ColumnFromRows(const std::vector<FieldRow>& rows) const
	{
		int32_t needed = 0;
		for (const FieldRow& row : rows)
		{
			if (row.labelWidth > 0)
				needed = std::max(needed, row.offsetX + row.labelWidth + kLabelGap);
		}

		if (needed == 0)
			return 0;

		// One very long label shouldn't squeeze every value box: past half the
		// width, that row alone keeps its natural label width.
		const int32_t maxColumn = std::max(kMinClampColumn, _size.x / 2);
		return std::min(needed, maxColumn);
	}

	int32_t ComponentWidget::MeasureLabelColumn() const
	{
		std::vector<FieldRow> rows;
		CollectFieldRows(rows, 0);
		return ColumnFromRows(rows);
	}

	void ComponentWidget::SetSharedLabelColumn(int32_t column)
	{
		if (_sharedLabelColumn == column)
			return;

		_sharedLabelColumn = column;
		MarkLayoutDirty();
	}

	void ComponentWidget::AlignLabelColumns(const std::vector<ComponentWidget*>& widgets)
	{
		int32_t column = 0;
		for (auto* widget : widgets)
		{
			if (widget != nullptr && !widget->WantsDeletion())
				column = std::max(column, widget->MeasureLabelColumn());
		}

		for (auto* widget : widgets)
		{
			if (widget != nullptr && !widget->WantsDeletion())
			{
				widget->SetSharedLabelColumn(column);
				widget->ApplyLayout();
			}
		}
	}

	void ComponentWidget::StretchRow(const FieldRow& row)
	{
		Element* element = row.element;
		if (!IsStretchableRow(element))
			return;

		const Point pos = element->GetPosition();
		const Point size = element->GetSize();

		int32_t right = row.container->GetSize().x - kContentPadding;

		// Stop short of anything sat on the same line to the right (inline
		// buttons, prefab OVR / Revert markers, ...).
		for (Element* sibling : row.container->GetChildren())
		{
			if (sibling == element || sibling == nullptr || sibling->WantsDeletion())
				continue;

			const Point& sp = sibling->GetPosition();
			const Point& ss = sibling->GetSize();
			if (sp.x <= pos.x)
				continue;
			if (sp.y >= pos.y + size.y || sp.y + ss.y <= pos.y)
				continue;

			right = std::min(right, sp.x - kSiblingGap);
		}

		const int32_t width = right - pos.x;
		if (width != size.x && width >= element->GetLabelMinSize() + kMinValueWidth)
		{
			element->SetSize(Point(width, size.y));
		}
	}

	void ComponentWidget::ApplyLayout()
	{
		std::vector<FieldRow> rows;
		CollectFieldRows(rows, 0);

		const int32_t column = _sharedLabelColumn > 0 ? _sharedLabelColumn : ColumnFromRows(rows);

		for (const FieldRow& row : rows)
		{
			if (row.labelWidth <= 0)
				continue;

			// The shared column, measured from this row's own left edge. A label
			// too long for the (clamped) column keeps its natural width instead
			// of running under the value box.
			const int32_t labelMin = std::max(column - row.offsetX, row.labelWidth + kLabelGap);
			row.element->SetLabelMinSize(labelMin);

			StretchRow(row);
		}

		// Nested panels are laid out from here; clear their flags too.
		std::vector<ComponentWidget*> stack{ this };
		while (!stack.empty())
		{
			ComponentWidget* widget = stack.back();
			stack.pop_back();

			widget->_layoutDirty = false;
			widget->_laidOutWidth = widget->_size.x;

			for (Element* child : widget->_children)
			{
				if (auto* nested = dynamic_cast<ComponentWidget*>(child); nested != nullptr)
					stack.push_back(nested);
			}
		}
	}

	void ComponentWidget::CalculateLargestLabelWidth()
	{
		// Always lay out from the outermost widget so nested rows share its column.
		ComponentWidget* root = this;
		while (auto* parent = dynamic_cast<ComponentWidget*>(root->GetParent()))
			root = parent;

		root->ApplyLayout();
	}

	namespace
	{
		constexpr int32_t kHeaderBand = 22;		// title bar height
		constexpr int32_t kFirstRowY = 30;		// first row, under the title bar
		constexpr int32_t kBodyPadding = 30;	// total height = rows + this (10 px bottom margin after the last row's own 10)
		constexpr int32_t kCollapsedHeight = kHeaderBand + 1;
		constexpr int32_t kChevronX = 12;
		constexpr int32_t kTitleX = 10;
		constexpr int32_t kTitleXCollapsible = 24;
	}

	void ComponentWidget::Render(GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		// Children render after this, so they pick up the new layout this frame.
		if (!HasComponentWidgetAncestor() && (_layoutDirty || _laidOutWidth != _size.x))
		{
			ApplyLayout();
		}

		auto pos = GetAbsolutePosition();
		const int32_t height = GetTotalHeight();

		const math::Color background = _overrideActive
			? Palette::SuccessSurface
			: renderer->_style.inspector_widget_back;
		const math::Color border = _overrideActive
			? Palette::SuccessBorder
			: Palette::Line;

		renderer->FillQuad(pos.x, pos.y, _size.x, height, background);

		// Title bar: a slightly lifted band with a hairline under it.
		const bool headerHovered = _collapsible && IsMouseOverClipped(pos.x, pos.y, _size.x, kHeaderBand);
		renderer->FillQuad(pos.x, pos.y, _size.x, kHeaderBand,
			Palette::WithAlpha(Palette::TextBright, headerHovered ? 0.07f : 0.035f));
		if (!_collapsed)
			renderer->FillQuad(pos.x, pos.y + kHeaderBand, _size.x, 1, Palette::WithAlpha(Palette::Void, 0.6f));

		renderer->Frame(pos.x, pos.y, _size.x, height, 1, border);

		auto* font = renderer->_style.font.get();
		const int32_t titleY = pos.y + kHeaderBand / 2;
		int32_t titleX = pos.x + kTitleX;
		if (_collapsible)
		{
			UiDraw::Chevron(renderer, pos.x + kChevronX, titleY, 6, !_collapsed, headerHovered ? Palette::TextBright : Palette::TextMuted);
			titleX = pos.x + kTitleXCollapsible;
		}

		renderer->PrintText(font, (uint8_t)Style::FontSize::Tiny, titleX, titleY, Palette::TextBright, FontAlign::CentreUD, _label);

		if (_overrideActive)
		{
			// Badge right after the title (the header's right end holds buttons).
			int32_t titleW = 0, titleH = 0;
			font->MeasureText((uint8_t)Style::FontSize::Tiny, _label, titleW, titleH);
			renderer->PrintText(font, (uint8_t)Style::FontSize::Tiny, titleX + titleW + 10, titleY,
				Palette::SuccessText, FontAlign::CentreUD, L"OVERRIDE");
		}
	}

	bool ComponentWidget::OnInputEvent(InputEvent event, InputData* data)
	{
		// Header buttons (remove, revert) are children, so they see the click first.
		if (_collapsible && event == InputEvent::MouseDown && data->MouseDown.button == VK_LBUTTON)
		{
			const auto pos = GetAbsolutePosition();
			if (IsMouseOverClipped(pos.x, pos.y, _size.x, kHeaderBand))
			{
				SetCollapsed(!_collapsed);
				if (_onCollapseToggled)
					_onCollapseToggled(this, _collapsed);
				return true;
			}
		}

		return Element::OnInputEvent(event, data);
	}

	void ComponentWidget::SetCollapsible(bool collapsible, OnCollapseToggledFn onToggled)
	{
		_collapsible = collapsible;
		_onCollapseToggled = std::move(onToggled);
		if (!collapsible && _collapsed)
			SetCollapsed(false);
	}

	void ComponentWidget::SetCollapsed(bool collapsed)
	{
		if (_collapsed == collapsed)
			return;

		_collapsed = collapsed;

		if (collapsed)
		{
			_hiddenByCollapse.clear();
			for (Element* child : _children)
			{
				// Rows only; header furniture (title-bar buttons) stays usable.
				if (child == nullptr || child->WantsDeletion() || child->GetPosition().y < kHeaderHeight || !child->IsEnabled())
					continue;
				child->DisableRecursive();
				_hiddenByCollapse.push_back(child);
			}
		}
		else
		{
			for (Element* child : _hiddenByCollapse)
			{
				if (std::find(_children.begin(), _children.end(), child) != _children.end() && !child->WantsDeletion())
					child->EnableRecursive();
			}
			_hiddenByCollapse.clear();
			MarkLayoutDirty();
		}
	}

	Point ComponentWidget::GetNextPos()
	{
		return Point(kContentPadding, kFirstRowY + _totalHeight);
	}

	int32_t ComponentWidget::GetTotalHeight() const
	{
		return _collapsed ? kCollapsedHeight : _totalHeight + kBodyPadding;
	}

	void ComponentWidget::SetOverrideActive(bool active)
	{
		_overrideActive = active;
	}
}
