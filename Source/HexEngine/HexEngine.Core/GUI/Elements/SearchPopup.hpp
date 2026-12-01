
#pragma once

#include "Element.hpp"

namespace HexEngine
{
	class LineEdit;

	/**
	 * @brief Drop-down picker with a search box: an alphabetical, filterable,
	 * scrollable list that opens under an anchor element (e.g. a button).
	 *
	 *   std::vector<SearchPopup::Item> items = ...;
	 *   SearchPopup::Show(button, std::move(items), L"Search components", L"No matching components");
	 *
	 * The search box takes keyboard focus as soon as it opens, so typing filters
	 * straight away. Every whitespace-separated word must appear in an item's
	 * label (case-insensitive). Up/Down/PageUp/PageDown/Home/End move the
	 * highlight, Enter picks it, Esc or a click outside closes. Disabled items
	 * stay listed (greyed, with their detail text) but can't be picked.
	 */
	class HEX_API SearchPopup : public Element
	{
	public:
		struct Item
		{
			std::wstring label;
			std::wstring detail;			// right-aligned note, e.g. "added"
			bool enabled = true;
			std::function<void()> onPick;
		};

		using OnClosedFn = std::function<void()>;

		/** Creates the popup on the UI root, under `anchor` (or above it if there's no room), in front of everything. */
		static SearchPopup* Show(Element* anchor, std::vector<Item> items, const std::wstring& placeholder, const std::wstring& emptyText, OnClosedFn onClosed = nullptr);

		SearchPopup(Element* parent, Element* anchor, std::vector<Item> items, const std::wstring& placeholder, const std::wstring& emptyText, OnClosedFn onClosed);
		virtual ~SearchPopup();

		/** Closes (deferred delete) and fires onClosed once. Safe to call repeatedly. */
		void Close();

		virtual void Render(GuiRenderer* renderer, uint32_t w, uint32_t h) override;
		virtual void PostRenderChildren(GuiRenderer* renderer, uint32_t w, uint32_t h) override;
		virtual bool OnInputEvent(InputEvent event, InputData* data) override;

		/** Navigation keys from the search box (it keeps focus so the editor treats keys as typing). */
		bool HandleNavigationKey(int32_t key);

	private:
		class SearchField;

		void ApplyFilter(const std::wstring& text);
		void UpdateLayout();
		void MoveHighlight(int32_t delta);
		void EnsureHighlightVisible();
		void PickHighlighted();
		int32_t RowAt(int32_t mouseX, int32_t mouseY) const;
		int32_t GetListTop() const;
		int32_t GetListHeight() const;

	private:
		Element* _anchor = nullptr;
		SearchField* _field = nullptr;
		std::vector<Item> _items;				// sorted A-Z
		std::vector<int32_t> _filtered;		// indices into _items
		std::wstring _placeholder;
		std::wstring _emptyText;
		std::wstring _firstToken;				// lower-case, for match highlighting
		OnClosedFn _onClosed;
		int32_t _highlighted = -1;				// index into _filtered
		int32_t _scrollRow = 0;
		int32_t _visibleRows = 0;
		bool _closed = false;
	};
}
