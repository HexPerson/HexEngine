#pragma once

#include <HexEngine.Core\HexEngine.hpp>

namespace HexEditor
{
	class SettingsCategoryList;

	// Engine settings dialog. Data-driven: enumerates the global HVar registry
	// (g_hvars), buckets every cvar into a category by name prefix, and emits a
	// typed control per row (checkbox / drag-float / drag-int / vector3) with
	// the HVar's own description in smaller text beneath it. New cvars appear
	// automatically - the only maintenance surface is the prefix->category
	// table in Settings.cpp, and anything unmatched lands in Misc rather than
	// silently vanishing.
	//
	// Layout: a search box across the top (searches every category: cvar
	// names, descriptions and category names), a category sidebar on the
	// left, and the selected category - or the search results grouped by
	// category - on the right.
	class Settings : public HexEngine::Dialog
	{
	public:
		using OnCompleted = std::function<void(const fs::path&, const std::string&, bool)>;

		static constexpr size_t kAllMatches = (size_t)-1;	// sidebar entry shown while searching

		Settings(Element* parent, const HexEngine::Point& position, const HexEngine::Point& size);
		~Settings();

		static Settings* CreateSettingsDialog(Element* parent, OnCompleted onCompletedAction);

		virtual void PostRenderChildren(HexEngine::GuiRenderer* renderer, uint32_t w, uint32_t h) override;
		virtual bool OnInputEvent(HexEngine::InputEvent event, HexEngine::InputData* data) override;

		// --- Used by the category sidebar ---------------------------------
		bool IsSearching() const { return !_searchTerms.empty(); }
		size_t GetSelectedCategory() const;
		void SelectCategory(size_t category);
		/** Settings in the category, or matches while searching. */
		int32_t GetCategoryCount(size_t category) const;
		int32_t GetTotalMatchCount() const { return _totalMatches; }

	private:
		struct SettingRow
		{
			size_t category = 0;
			bool pinned = false;			// bespoke controls sit above the auto rows
			std::string sortKey;
			std::string haystack;			// lower-case text the search matches against
			std::function<void(HexEngine::ComponentWidget* widget, int32_t controlWidth)> build;
		};

		void BuildRows();
		void BuildLayout();
		void OnSearchChanged(const std::wstring& text);
		void RebuildContent();
		bool RowMatches(const SettingRow& row) const;

	private:
		std::vector<SettingRow> _rows;
		std::vector<int32_t> _categoryTotals;
		std::vector<int32_t> _categoryMatches;
		int32_t _totalMatches = 0;

		std::vector<std::string> _searchTerms;	// lower-case, split on spaces
		std::wstring _searchText;
		size_t _selectedCategory = 0;			// when not searching
		size_t _searchCategory = kAllMatches;	// when searching

		HexEngine::LineEdit* _searchEdit = nullptr;
		HexEngine::Button* _clearSearchBtn = nullptr;
		SettingsCategoryList* _categoryList = nullptr;
		HexEngine::ScrollView* _content = nullptr;

		HexEngine::Point _contentPos;
		HexEngine::Point _contentSize;
	};
}
