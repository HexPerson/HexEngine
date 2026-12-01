#pragma once

#include <HexEngine.Core\HexEngine.hpp>

namespace HexEditor
{
	class ProjectGrid;

	/** Everything the project manager shows about one entry of Projects.json. */
	struct ProjectEntry
	{
		fs::path projectFile;				// as stored in Projects.json
		std::wstring name;
		bool exists = false;				// project file still on disk

		int64_t lastOpened = 0;				// unix seconds, 0 = not recorded
		int64_t lastSaved = 0;				// newest of the project/scene files
		int64_t created = 0;				// project file creation time

		std::vector<std::wstring> sceneNames;
		int32_t engineVersion = 0;
		bool hasCode = false;				// <project>/Code exists
		int64_t gameDllBuilt = 0;			// <project>/Build/Game.dll write time, 0 = not built

		std::shared_ptr<HexEngine::ITexture2D> thumbnail;	// <project>/.hexengine/thumbnail.png

		fs::path Folder() const { return projectFile.parent_path(); }
		int64_t SortTime() const { return lastOpened > 0 ? lastOpened : lastSaved; }
	};

	/**
	 * Start-up project browser: a grid of recent projects (thumbnail, name,
	 * last opened), a details panel for the selection (metadata plus open /
	 * show in Explorer / remove from list / delete), and the create-new form.
	 *
	 * Projects.json keeps its original "projects" string array (older editors
	 * still read it) and gains a "lastOpened" map keyed by normalised path.
	 */
	class ProjectManager : public HexEngine::Dialog
	{
	public:
		using OnCompleted = std::function<void(const fs::path&, const std::string&, bool, const std::wstring&, HexEngine::LoadingDialog* loadingDlg)>;

		ProjectManager(Element* parent, const HexEngine::Point& position, const HexEngine::Point& size);
		~ProjectManager();

		static ProjectManager* CreateProjectManagerDialog(Element* parent, OnCompleted onCompletedAction);

		void ReadProjectList();
		void AddNewProjectPath(const fs::path& path);

		// --- Projects.json / thumbnail bookkeeping shared with EditorUI -----
		/** Adds the project to Projects.json if needed and stamps its last-opened time. Thread-safe. */
		static void RecordProjectOpened(const fs::path& projectFile);
		/** Saves a small screenshot of the current scene view as the project's thumbnail. Main thread. */
		static void CaptureProjectThumbnail(const fs::path& projectFolder);
		static fs::path GetThumbnailPath(const fs::path& projectFolder);

		virtual void Render(HexEngine::GuiRenderer* renderer, uint32_t w, uint32_t h) override;

		// --- Used by the card grid -------------------------------------------
		const std::vector<ProjectEntry>& GetEntries() const { return _entries; }
		int32_t GetSelectedIndex() const { return _selected; }
		void SelectEntry(int32_t index);
		void OpenEntry(int32_t index);

	private:
		bool OnBrowseFolderPath();
		bool OnCreateProject();
		bool OnAddExisting();
		bool OnOpenSelected();
		bool OnShowInExplorer();
		bool OnRemoveSelected();
		bool OnDeleteSelected();

		void LayoutChildren();
		void UpdateDetailButtons();
		void RenderDetails(HexEngine::GuiRenderer* renderer);
		void RemoveFromList(const fs::path& projectFile);
		void DeleteProjectFolder(const fs::path& projectFile);
		const ProjectEntry* GetSelectedEntry() const;

	private:
		// Create new
		HexEngine::GroupBox* _newProjectGroup = nullptr;
		HexEngine::LineEdit* _projectName = nullptr;
		HexEngine::LineEdit* _projectPath = nullptr;
		HexEngine::LineEdit* _namespaceName = nullptr;
		HexEngine::Button* _browsePathBtn = nullptr;
		HexEngine::Button* _createProjectBtn = nullptr;

		// Recent projects
		ProjectGrid* _grid = nullptr;
		HexEngine::Button* _addExistingBtn = nullptr;

		// Details panel
		HexEngine::Button* _openBtn = nullptr;
		HexEngine::Button* _explorerBtn = nullptr;
		HexEngine::Button* _removeBtn = nullptr;
		HexEngine::Button* _deleteBtn = nullptr;

		// Layout (content-relative, i.e. below the title bar)
		HexEngine::Point _gridHeaderPos;
		HexEngine::Point _detailsPos;
		HexEngine::Point _detailsSize;

		std::vector<ProjectEntry> _entries;
		int32_t _selected = -1;

		// Confirm prompts outlive nothing: they check this before acting.
		std::shared_ptr<bool> _alive = std::make_shared<bool>(true);

		OnCompleted _onCompleted;
	};
}
