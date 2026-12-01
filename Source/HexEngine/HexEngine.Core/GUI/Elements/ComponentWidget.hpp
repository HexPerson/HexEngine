
#pragma once

#include "Element.hpp"

namespace HexEngine
{
	/**
	 * @brief Titled panel that stacks labelled field rows (one per GetNextPos()).
	 *
	 * Label alignment: every row that starts at the left edge and carries a
	 * label gets the same label column, so the value boxes line up. The
	 * column also reaches into nested ComponentWidgets (their rows share the
	 * outermost widget's column, minus their indent), and AlignLabelColumns()
	 * shares one column across sibling widgets (the Inspector does this so
	 * every component lines up). Labelled rows are also stretched to the
	 * panel's right edge, stopping short of anything placed beside them.
	 *
	 * Layout runs lazily from Render() whenever children, the width or the
	 * shared column change - layout during a child's constructor would see
	 * the Element base vtable (GetLabelWidth() == 0), which is why the old
	 * per-add measuring never lined anything up.
	 */
	class HEX_API ComponentWidget : public Element
	{
	public:
		ComponentWidget(Element* parent, const Point& position, const Point& size, const std::wstring& label);

		virtual void OnAddChild(Element* child) override;
		virtual void OnRemoveChild(Element* child) override;

		virtual void Render(GuiRenderer* renderer, uint32_t w, uint32_t h) override;
		virtual bool OnInputEvent(InputEvent event, InputData* data) override;

		using OnCollapseToggledFn = std::function<void(ComponentWidget* widget, bool collapsed)>;

		/**
		 * @brief Clicking the header folds the panel down to its title bar. Off
		 * by default (dialogs built from panels keep them open); the Inspector
		 * turns it on and re-stacks its panels from onToggled.
		 */
		void SetCollapsible(bool collapsible, OnCollapseToggledFn onToggled = nullptr);
		/** Hides / shows the rows (header buttons stay). Call after the rows exist. */
		void SetCollapsed(bool collapsed);
		bool IsCollapsed() const { return _collapsed; }
		const std::wstring& GetLabel() const { return _label; }

		Point GetNextPos();

		int32_t GetTotalHeight() const;

		/** Lays out the label column and row widths now (normally done lazily in Render). */
		void CalculateLargestLabelWidth();

		/**
		 * @brief The label column (widget-relative x of the value boxes) this
		 * widget's rows need on their own, clamped to half the widget width.
		 */
		int32_t MeasureLabelColumn() const;

		/** Force the label column (widget-relative); 0 = use MeasureLabelColumn(). */
		void SetSharedLabelColumn(int32_t column);

		/** Give every widget the widest column any of them needs, so they line up with each other. */
		static void AlignLabelColumns(const std::vector<ComponentWidget*>& widgets);

		void AddComponentChild(Element* child);
		void RemoveComponentChild(Element* child);
		void SetOverrideActive(bool active);

	private:
		struct FieldRow
		{
			Element* element = nullptr;
			ComponentWidget* container = nullptr;
			int32_t offsetX = 0;		// element x relative to the outermost widget
			int32_t labelWidth = 0;
		};

		void MarkLayoutDirty();
		bool HasComponentWidgetAncestor() const;
		void CollectFieldRows(std::vector<FieldRow>& rows, int32_t offsetX) const;
		int32_t ColumnFromRows(const std::vector<FieldRow>& rows) const;
		void ApplyLayout();
		static void StretchRow(const FieldRow& row);

	private:
		int32_t _totalHeight = 0;
		std::wstring _label;
		bool _overrideActive = false;
		bool _collapsible = false;
		bool _collapsed = false;
		std::vector<Element*> _hiddenByCollapse;	// rows this widget disabled, re-enabled on expand
		OnCollapseToggledFn _onCollapseToggled;
		bool _layoutDirty = true;
		int32_t _sharedLabelColumn = 0;
		int32_t _laidOutWidth = -1;
	};
}
