
#pragma once

#include <HexEngine.Core\HexEngine.hpp>
#include <HexEngine.Core\Environment\IEditorContext.hpp>
#include "Elements\EntityList.hpp"
#include "Actions\Inspector.hpp"
#include "Actions\Explorer.hpp"
#include "Actions\ProjectManager.hpp"
#include "Actions/SceneView.hpp"
#include "PrefabController.hpp"
#include "EditorTransactions.hpp"
#include "../GameIntegrator.hpp"
#include <atomic>

namespace HexEditor
{
	class Gadget;
}

namespace HexEditor
{
	class EditorUI : public HexEngine::UIManager, public HexEngine::IEntityListener, public HexEngine::MessageListener, public HexEngine::IEditorContext
	{
public:
		enum PrimitiveType
		{
			Plane,
			Cube,
			Sphere,
			Terrain,
			Ocean
		};

		friend class EditorExtension;

		EditorUI();
		~EditorUI();

		virtual void Create(uint32_t width, uint32_t height) override;
		
		virtual bool OnInputEvent(HexEngine::InputEvent event, HexEngine::InputData* data) override;

		Explorer* GetExplorer() { return _lowerDock; }

		virtual void Render() override;

		virtual void Update(float frameTime) override;

		void ShowSettingsDialog();
		void ShowNavMeshDialog();
		void ShowMultiplayerDialog();

		EntityList* GetEntityTreeList() const { return _entityList; }
		Inspector* GetInspector() const { return _rightDock; }
		SceneView* GetSceneView() const { return _sceneView; }
		void BroadcastEditorToolMessage(HexEngine::Message& message);
		void TickEditorToolPlugins();

		// --- HexEngine::IEditorContext (editor state for Core plugins, e.g. the
		//     read-only MCP editor bridge). Called on the main thread. ---
		virtual HexEngine::Entity* GetSelectedEntity() override;
		virtual bool SetSelectedEntity(HexEngine::Entity* entity) override;
		virtual std::string GetProjectName() override;
		virtual std::string GetProjectFolderPath() override;
		virtual std::string GetProjectFilePath() override;
		virtual bool OpenProject(const std::string& projectFilePath, std::string& error) override;

		// Programmatic-authoring hooks (editor bridge). The Record* overrides
		// are the existing Record* methods below (same signatures).
		virtual HexEngine::FileSystem* GetProjectFileSystem() override;
		virtual void BeginUndoGroup(const std::string& label) override;
		virtual void EndUndoGroup() override;
		virtual bool Undo() override;
		virtual bool Redo() override;
		virtual size_t GetUndoCount() override;
		virtual size_t GetRedoCount() override;
		virtual void RecordEntityTransformChange(HexEngine::Entity* entity, const math::Vector3& positionBefore, const math::Quaternion& rotationBefore, const math::Vector3& scaleBefore) override;
		virtual void BeginComponentEdit(HexEngine::Entity* entity) override;
		virtual void EndComponentEdit(HexEngine::Entity* entity) override;
		virtual bool SaveAll(std::string& error) override;
		virtual json DescribePrefabInstance(HexEngine::Entity* entity) override;
		virtual bool ApplyPrefabInstance(HexEngine::Entity* entity, std::string& error) override;
		virtual HexEngine::Entity* RevertPrefabInstanceToAsset(HexEngine::Entity* entity, std::string& error) override;
		virtual bool UpdatePrefabInstance(HexEngine::Entity* entity, std::string& error) override;
		virtual HexEngine::Entity* CreatePrefabFromEntity(HexEngine::Entity* entity, const fs::path& prefabPath, bool replaceWithInstance, std::string& error) override;
		virtual bool OpenPrefabEditStage(const fs::path& prefabPath, std::string& error) override;
		virtual bool SavePrefabEditStage(std::string& error) override;
		virtual bool ClosePrefabEditStage(bool saveChanges, std::string& error) override;
		virtual bool IsPrefabEditStageOpen() override;
		virtual bool StartPlayMode(std::string& error) override;
		virtual bool StopPlayMode(std::string& error) override;
		virtual bool IsPlayModeActive() override;
		virtual bool BuildGameModule(std::string& error) override;
		virtual bool ReloadGameModule(std::string& error) override;
		virtual bool IsGameModuleLoaded() override;
		virtual void SetGameAutoReload(bool enabled) override;
		virtual bool GetGameAutoReload() override;
		virtual json ListProjectScenes() override;
		virtual bool CreateProjectScene(const std::string& name, bool withSun, bool activate, std::string& error) override;
		virtual bool ActivateProjectScene(const std::string& nameOrPath, std::string& error) override;
		virtual bool RemoveProjectScene(const std::string& nameOrPath, bool deleteFile, std::string& error) override;
		// Make `scene` the one the editor shows and edits (others disabled).
		void SwitchToScene(const std::shared_ptr<HexEngine::Scene>& scene);

		HexEngine::RayHit RayCastWorld(const std::vector<HexEngine::Entity*>& entsToIgnore = {}, bool useMousePos = true);

		void RecordEntityPositionChange(HexEngine::Entity* entity, const math::Vector3& before, const math::Vector3& after);
		void RecordEntityRotationChange(HexEngine::Entity* entity, const math::Quaternion& before, const math::Quaternion& after);
		void RecordEntityScaleChange(HexEngine::Entity* entity, const math::Vector3& before, const math::Vector3& after);
		void RecordStaticMeshMaterialChange(HexEngine::Entity* entity, const fs::path& before, const fs::path& after);
		void RecordEntityRename(HexEngine::Entity* entity, const std::string& beforeName, const std::string& afterName);
		void RecordEntityParentChange(HexEngine::Entity* entity, HexEngine::Entity* beforeParent, HexEngine::Entity* afterParent);
		void RecordEntityVisibilityChange(HexEngine::Entity* entity, bool beforeHidden, bool afterHidden);
		void RecordComponentAdded(HexEngine::BaseComponent* component);
		void RecordComponentDeleted(HexEngine::BaseComponent* component);
		void RecordComponentPropertyStateChange(
			HexEngine::Entity* entity,
			const Detail::EntityComponentStateSnapshot& before,
			const Detail::EntityComponentStateSnapshot& after);
		void RecordEntityCreated(HexEngine::Entity* entity);
		void RecordEntityDeleted(HexEngine::Entity* entity);
		bool UndoLastTransaction();
		bool RedoLastTransaction();
		bool OpenPrefabStage(const fs::path& prefabPath);
		bool SavePrefabStage();
		bool ClosePrefabStage(bool saveChanges);
		bool IsPrefabStageActive() const;
		bool IsPrefabInstanceEntity(HexEngine::Entity* entity) const;
		bool IsPrefabInstanceRootEntity(HexEngine::Entity* entity) const;
		bool HasPrefabInstanceOverrides(HexEngine::Entity* entity) const;
		bool GetPrefabInstancePropertyOverrides(HexEngine::Entity* entity, std::vector<PrefabController::PrefabPropertyOverride>& outOverrides) const;
		bool RevertPrefabInstancePropertyOverride(HexEngine::Entity* entity, const std::string& componentName, const std::string& propertyPath);
		bool RevertPrefabInstanceComponentOverrides(HexEngine::Entity* entity, const std::string& componentName);
		bool ApplySelectedPrefabInstanceOverridesToAsset(HexEngine::Entity* entity, const std::vector<PrefabController::PrefabPropertyOverride>& selectedOverrides);
		HexEngine::Entity* RevertPrefabInstance(HexEngine::Entity* entity);
		bool IsPrefabInstanceOutOfDate(HexEngine::Entity* entity) const;
		bool UpdatePrefabInstanceFromAsset(HexEngine::Entity* entity);
		bool ApplyPrefabInstanceToPrefabAsset(HexEngine::Entity* entity);
		bool IsVariantStageEntity(HexEngine::Entity* entity) const;
		bool GetVariantStageEntityOverrideComponents(HexEngine::Entity* entity, std::unordered_set<std::string>& outComponentNames) const;
		bool RevertVariantStageComponentToBase(HexEngine::Entity* entity, const std::string& componentName);

		const std::vector<Gadget*> GetAllGadgets() const { return _gadgets; }

		// Scene > Generate HLOD (also the hlod_generate console command).
		void OnGenerateHLOD();

	private:		
		void CreateMenuBar();
		void CreateDocks(uint32_t width, uint32_t height);
		void CreateEntityList();

		void ForEachElementImpl(HexEngine::Element* element, std::function<void(HexEngine::Element*)> doAction);

		void HandleDeletions();
		void HandleDeletetionImpl(HexEngine::Element* element);

		void CheckCentralDockRoamState();
		// Render the main camera (editor camera, or the game's in play) at the
		// Scene panel's size rather than the whole window's.
		void SyncSceneViewRenderSize();
		void TryBeginPendingComponentEdit(HexEngine::InputEvent event, HexEngine::InputData* data);
		void TryCommitPendingComponentEdit(HexEngine::InputEvent event, HexEngine::InputData* data);
		bool IsFocusedElementWithinInspector() const;
		static HexEngine::Element* FindFocusedElement(HexEngine::Element* root);
		static bool IsDescendantOf(const HexEngine::Element* element, const HexEngine::Element* ancestor);
		static bool HasMatchingComponentLayout(const json& before, const json& after);

		void CreateLineEditDialog(const std::wstring& label, std::function<void(EditorUI*, const std::wstring&)> callback);

		void OnAddLight();
		void OnAddSpotLight();
		void OnAddAreaLight(HexEngine::AreaLight::Shape shape);
		void OnAddEmptyEntity();
		void OnSaveAction();
		void OnExportAction();
		void OnAddBillboard();
		void OnAddDecal();
		void OnAddPlayerStart();
		void OnProjectManagerCompleted(const fs::path& projectFolder, const std::string& projectName, bool didLoadExisting, const std::wstring& namespaceName, HexEngine::LoadingDialog* loadingDlg);
		void OnAddPrimitive(PrimitiveType type);

		void RunGame();
		void StopGame();

			

	private:
		// IEntityListener overrides
		virtual void OnAddEntity(HexEngine::Entity* entity) override;

		virtual void OnRemoveEntity(HexEngine::Entity* entity) override;

		virtual void OnAddComponent(HexEngine::Entity* entity, HexEngine::BaseComponent* component) override;

		virtual void OnRemoveComponent(HexEngine::Entity* entity, HexEngine::BaseComponent* component) override;
		virtual void OnMessage(HexEngine::Message* message, HexEngine::MessageListener* sender) override;

	private:
		// menu bar actions
		void OnCreateNewSceneAction(const std::wstring& sceneName);
		void OnDeleteSceneAction();
		void OnStartPaintTreeDialog();
		void NotifyEditorToolPluginsCreateUI();


	private:
		// docks
		HexEngine::Element* _leftDock = nullptr;
		Inspector* _rightDock = nullptr;
		SceneView* _sceneView = nullptr;
		Explorer* _lowerDock = nullptr;
		// SyncSceneViewRenderSize: a new Scene panel size waits to settle (each
		// renderer resize rebuilds every full-screen buffer).
		HexEngine::Point _sceneViewPendingSize;
		uint64_t _sceneViewPendingSinceMs = 0;
		HexEngine::LineEdit* _entitySearch = nullptr;
		EntityList* _entityList = nullptr;

		math::Vector3 _freeLookDir;
		float _freeLookMultiplier = 1.0f;

		ProjectManager* _projectManager = nullptr;
		fs::path _projectFolderPath;
		fs::path _projectFilePath;

		HexEngine::ProjectFile* _projectFile = nullptr;
		std::vector<HexEngine::SceneSaveFile*> _sceneFiles;

		std::vector<Gadget*> _gadgets;
		GameIntegrator _integrator;
		PrefabController _prefabController;
		HexEngine::MenuBar* _mainMenu = nullptr;
		EditorTransactionStack _transactions;

		enum class PendingComponentEditSource
		{
			None,
			Mouse,
			Keyboard
		};

		bool _pendingComponentEditActive = false;
		PendingComponentEditSource _pendingComponentEditSource = PendingComponentEditSource::None;
		Detail::EntityComponentStateSnapshot _pendingComponentEditBefore;
		std::atomic_bool _entityListRefreshPending = false;
		// Set by the project-load worker thread; the prefab out-of-date check
		// touches the entity list / inspector / dialogs, so it runs on the main
		// thread in Update.
		std::atomic_bool _prefabLoadCheckPending = false;
		// True while OnProjectManagerCompleted loads the project's scenes on its worker
		// thread. Scene open/create from the main thread (bridge, menus) must wait: a
		// scene isn't in _sceneFiles until its load finishes, so opening it meanwhile
		// loaded a SECOND copy, concurrently, and appended it to the project file again.
		std::atomic_bool _projectLoading = false;
		// Component-state snapshots between Begin/EndComponentEdit (bridge).
		std::unordered_map<HexEngine::Entity*, Detail::EntityComponentStateSnapshot> _programmaticComponentEdits;

	};

	inline EditorUI* g_pUIManager = nullptr;
}
