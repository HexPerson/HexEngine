
#include "SceneView.hpp"
#include "../EditorUI.hpp"
#include <HexEngine.Core/FileSystem/PrefabLoader.hpp>
#include <HexEngine.Core/Graphics/IShader.hpp>
#include <HexEngine.Core/Entity/Component/InteractionComponent.hpp>
#include <HexEngine.Core/Graphics/Material.hpp>
#include <HexEngine.Core/Graphics/MaterialLoader.hpp>
#include <HexEngine.Core/GUI/Elements/MaterialGraphDialog.hpp>
#include <HexEngine.Core/GUI/Elements/ConfirmDialog.hpp>
#include <HexEngine.Core/GUI/Elements/TabView.hpp>
#include <algorithm>
#include <unordered_set>

namespace HexEditor
{
	namespace
	{
		constexpr int32_t kUtilityBarHeight = 28;
		constexpr uint32_t kBoxColliderMaxFaces = 100;
		constexpr uint32_t kSphereColliderMaxFaces = 600;

		enum class AutoColliderType
		{
			Box,
			Sphere,
			TriangleMesh
		};

		AutoColliderType GetAutoColliderType(const HexEngine::Mesh& mesh)
		{
			uint32_t faceCount = mesh.GetNumFaces();
			if (faceCount == 0)
			{
				faceCount = static_cast<uint32_t>(mesh.GetNumIndices() / 3);
			}

			if (faceCount <= kBoxColliderMaxFaces)
				return AutoColliderType::Box;

			//if (faceCount <= kSphereColliderMaxFaces)
			//	return AutoColliderType::Sphere;

			return AutoColliderType::TriangleMesh;
		}

		/*float GetSphereColliderRadius(const dx::BoundingBox& aabb)
		{
			const auto& extents = aabb.Extents;
			const float radius = std::max({ extents.x, extents.y, extents.z });
			return std::max(radius, 0.01f);
		}*/

		class SceneSurface : public HexEngine::Element
		{
		public:
			SceneSurface(HexEngine::Element* parent, const HexEngine::Point& position, const HexEngine::Point& size) :
				HexEngine::Element(parent, position, size)
			{
				// Lazy-load on first render. Same shader the launcher uses to
				// copy the camera RT to the HDR backbuffer - using it here
				// keeps the editor preview in lockstep with the shipped game.
				_hdrPresentShader = HexEngine::IShader::Create("EngineData.Shaders/PresentHDR.hcs");
			}

		private:
			std::shared_ptr<HexEngine::IShader> _hdrPresentShader;

		public:

			virtual void Render(HexEngine::GuiRenderer* renderer, uint32_t w, uint32_t h) override
			{
				if (auto scene = HexEngine::g_pEnv->_sceneManager->GetCurrentScene(); scene != nullptr)
				{
					if (auto mainCamera = scene->GetMainCamera(); mainCamera != nullptr)
					{
						const auto absPos = GetAbsolutePosition();

						// Display the camera RT via the scene-RT present shader,
						// not the default UI shader. On an HDR backbuffer the
						// default (UIBasicHDR) applies saturate + sRGB gamma +
						// 1.9x scale which is correct for sRGB UI textures but
						// destroys the already-tonemapped scRGB content the
						// camera RT contains (clips all HDR values above 1.0,
						// re-gammas, and over-brightens). The launcher uses
						// PresentHDR.hcs for this same job - match it here so
						// the editor preview faithfully reflects what ships.
						//
						// On SDR backbuffers the default shader is correct: the
						// camera RT contains gamma-encoded sRGB output from
						// Tonemap.hcs and the swap chain expects gamma-encoded
						// sRGB. So gate the HDR-shader override on backbuffer
						// format, mirroring the launcher's gate in
						// Game3DEnvironment::Run.
						auto* backBuffer = HexEngine::g_pEnv->_graphicsDevice->GetBackBuffer();
						const bool hdrBackBuffer = backBuffer != nullptr
							&& backBuffer->GetFormat() == DXGI_FORMAT_R16G16B16A16_FLOAT;
						HexEngine::IShader* presentShader = hdrBackBuffer
							? _hdrPresentShader.get()
							: nullptr;

						if (presentShader != nullptr)
						{
							renderer->FillTexturedQuadWithShader(mainCamera->GetRenderTarget(),
								absPos.x, absPos.y,
								_size.x, _size.y,
								math::Color(1, 1, 1, 1),
								presentShader);
						}
						else
						{
							renderer->FillTexturedQuad(mainCamera->GetRenderTarget(),
								absPos.x, absPos.y,
								_size.x, _size.y,
								math::Color(1, 1, 1, 1));
						}
					}
				}
			}
		};

		std::vector<HexEngine::Entity*> CollectPrefabRoots(const std::vector<HexEngine::Entity*>& spawnedEntities)
		{
			std::vector<HexEngine::Entity*> roots;
			if (spawnedEntities.empty())
				return roots;

			std::unordered_set<HexEngine::Entity*> spawnedSet;
			spawnedSet.reserve(spawnedEntities.size());
			for (auto* entity : spawnedEntities)
			{
				if (entity != nullptr)
					spawnedSet.insert(entity);
			}

			for (auto* entity : spawnedEntities)
			{
				if (entity == nullptr)
					continue;

				auto* parent = entity->GetParent();
				if (parent == nullptr || spawnedSet.find(parent) == spawnedSet.end())
				{
					roots.push_back(entity);
				}
			}

			if (roots.empty() && !spawnedEntities.empty())
			{
				roots.push_back(spawnedEntities.front());
			}

			return roots;
		}

	}

	SceneView::SceneView(Element* parent, const HexEngine::Point& position, const HexEngine::Point& size) :
		Element(parent, position, size)
	{
		InitializeUi();
	}

	SceneView::SceneView(
		Element* parent,
		const HexEngine::Point& position,
		const HexEngine::Point& size,
		const std::function<void()>& onRunGame,
		const std::function<void()>& onStopGame,
		const std::function<bool()>& isGameRunning,
		const std::function<void()>& onSavePrefab,
		const std::function<void()>& onExitPrefab,
		const std::function<bool()>& isPrefabMode) :
		Element(parent, position, size),
		_onRunGame(onRunGame),
		_onStopGame(onStopGame),
		_onSavePrefab(onSavePrefab),
		_onExitPrefab(onExitPrefab),
		_isGameRunning(isGameRunning),
		_isPrefabMode(isPrefabMode)
	{
		InitializeUi();
	}

	SceneView::~SceneView()
	{
		HexEngine::MaterialLoader::SetEditorOpenFn(nullptr);
	}

	void SceneView::InitializeUi()
	{
		// Every material open (inspector double-click, asset pickers, explorer)
		// lands in a full-size graph tab rather than a small floating dialog.
		HexEngine::MaterialLoader::SetEditorOpenFn(
			[this](const std::shared_ptr<HexEngine::Material>& material, const fs::path& path)
			{
				return OpenMaterialGraphTab(material, path);
			});

		_tabView = new HexEngine::TabView(
			this,
			HexEngine::Point(0, kUtilityBarHeight),
			HexEngine::Point(_size.x, _size.y - kUtilityBarHeight));

		_sceneTab = _tabView->AddTab(L"Scene");
		// The transform gizmos poll the mouse directly; keep them off while another
		// workspace tab (material graph, animation editor) hides the scene.
		_sceneTab->SetOnSelectedChanged([](bool selected) { HexEngine::Transform::SetEditorGizmosEnabled(selected); });

		const int32_t tabHeaderHeight = HexEngine::g_pEnv->GetUIManager().GetRenderer()->_style.tab_height;
		_sceneSurface = new SceneSurface(
			_sceneTab,
			HexEngine::Point(0, tabHeaderHeight),
			HexEngine::Point(_tabView->GetSize().x, std::max(1, _tabView->GetSize().y - tabHeaderHeight)));

		_runButton = new HexEngine::Button(
			this,
			HexEngine::Point(8, 4),
			HexEngine::Point(70, kUtilityBarHeight - 8),
			L"Run",
			[this](HexEngine::Button*) {
				if (_onRunGame)
					_onRunGame();
				return true;
			});
		_runButton->SetIcon(HexEngine::ITexture2D::Create("EngineData.Textures/UI/play.png"));
		_runButton->SetTooltip(L"Play the game in the editor");

		_stopButton = new HexEngine::Button(
			this,
			HexEngine::Point(84, 4),
			HexEngine::Point(70, kUtilityBarHeight - 8),
			L"Stop",
			[this](HexEngine::Button*) {
				if (_onStopGame)
					_onStopGame();
				return true;
			});
		_stopButton->SetIcon(HexEngine::ITexture2D::Create("EngineData.Textures/UI/stop.png"));
		_stopButton->SetTooltip(L"Stop playing and restore the scene");

		_savePrefabButton = new HexEngine::Button(
			this,
			HexEngine::Point(166, 4),
			HexEngine::Point(100, kUtilityBarHeight - 8),
			L"Save Prefab",
			[this](HexEngine::Button*) {
				if (_onSavePrefab)
					_onSavePrefab();
				return true;
			});

		_exitPrefabButton = new HexEngine::Button(
			this,
			HexEngine::Point(272, 4),
			HexEngine::Point(100, kUtilityBarHeight - 8),
			L"Exit Prefab",
			[this](HexEngine::Button*) {
				if (_onExitPrefab)
					_onExitPrefab();
				return true;
			});
	}

	void SceneView::SetMaterialDragHighlight(HexEngine::Entity* entity)
	{
		if (entity == _materialDragHighlightEntity)
			return;

		// Clear the previous highlight, removing the InteractionComponent only
		// if we added it - entities that already had one keep theirs.
		if (_materialDragHighlightEntity != nullptr)
		{
			HexEngine::InteractionComponent::SetEditorFocusOverride(nullptr);
			if (_materialDragHighlightOwnsComponent)
			{
				if (auto* ic = _materialDragHighlightEntity->GetComponentDerived<HexEngine::InteractionComponent>(); ic != nullptr)
					_materialDragHighlightEntity->RemoveComponent(ic);
			}
			_materialDragHighlightEntity = nullptr;
			_materialDragHighlightOwnsComponent = false;
		}

		if (entity == nullptr)
			return;

		auto* ic = entity->GetComponentDerived<HexEngine::InteractionComponent>();
		if (ic == nullptr)
		{
			ic = entity->AddComponent<HexEngine::InteractionComponent>();
			_materialDragHighlightOwnsComponent = true;
		}
		_materialDragHighlightEntity = entity;
		HexEngine::InteractionComponent::SetEditorFocusOverride(ic);
	}

	bool SceneView::OnInputEvent(HexEngine::InputEvent event, HexEngine::InputData* data)
	{
		if (event == HexEngine::InputEvent::MouseDown && IsMouseOverSceneViewport())
		{
			_mouseActionStartPos.x = data->MouseDown.xpos;
			_mouseActionStartPos.y = data->MouseDown.ypos;

			switch (data->MouseDown.button)
			{
			case VK_RBUTTON:
				_roamState = RoamState::FreeLook;
				break;
			}
			return false;
		}
		else if (event == HexEngine::InputEvent::MouseUp)
		{
			_roamState = RoamState::None;

			if (data->MouseUp.button == VK_LBUTTON)
			{
				// Any pending material drag-hover highlight ends with the drag,
				// whether or not the drop lands on a mesh.
				SetMaterialDragHighlight(nullptr);

				if (_dragAndDropEntity != nullptr)
				{
					if (_dragAndDropPrefabRoots.empty())
					{
						g_pUIManager->RecordEntityCreated(_dragAndDropEntity);
					}
					else
					{
						for (auto* rootEntity : _dragAndDropPrefabRoots)
						{
							if (rootEntity != nullptr)
								g_pUIManager->RecordEntityCreated(rootEntity);
						}
					}

					g_pUIManager->GetInspector()->InspectEntity(_dragAndDropEntity);
					_dragAndDropEntity = nullptr;
					_dragAndDropPrefabRoots.clear();
					_dragAndDropPrefabRootOffsets.clear();
					// AssetExplorer publishes a deferred "recently dropped" path on mouse-up.
					// Ignore that one-shot token since this drag/drop has already been finalized.
					_ignoreNextConsumedDroppedAsset = true;
					return true;
				}

				if (!IsMouseOverSceneViewport())
					return true;

				fs::path droppedAssetPath;
				bool usingLiveDraggedAsset = false;
				if (auto draggingAsset = g_pUIManager->GetExplorer()->GetCurrentlyDraggedAsset(); draggingAsset != nullptr)
				{
					droppedAssetPath = draggingAsset->path;
					usingLiveDraggedAsset = true;
				}
				else
				{
					g_pUIManager->GetExplorer()->ConsumeRecentlyDroppedAssetPath(droppedAssetPath);
					if (!droppedAssetPath.empty() && _ignoreNextConsumedDroppedAsset)
					{
						droppedAssetPath.clear();
						_ignoreNextConsumedDroppedAsset = false;
					}
				}

				if (usingLiveDraggedAsset)
				{
					_ignoreNextConsumedDroppedAsset = true;
				}

				if (!droppedAssetPath.empty())
				{
					if (droppedAssetPath.extension() == ".hmat")
					{
						auto hit = g_pUIManager->RayCastWorld();

						if (hit.entity != nullptr)
						{
							if (auto smc = hit.entity->GetComponent<HexEngine::StaticMeshComponent>(); smc != nullptr)
							{
								const fs::path previousMaterialPath = smc->GetMaterial() ? smc->GetMaterial()->GetFileSystemPath() : fs::path();
								auto newMaterial = HexEngine::Material::Create(droppedAssetPath);
								if (newMaterial != nullptr)
								{
									const fs::path newMaterialPath = newMaterial->GetFileSystemPath();
									smc->SetMaterial(newMaterial);
									g_pUIManager->RecordStaticMeshMaterialChange(hit.entity, previousMaterialPath, newMaterialPath);
								}
							}
						}
					}
					else if (droppedAssetPath.extension() == ".hprefab")
					{
						auto hit = g_pUIManager->RayCastWorld();
						if (hit.entity != nullptr)
						{
							auto currentScene = HexEngine::g_pEnv->_sceneManager->GetCurrentScene();
							if (currentScene != nullptr)
							{
								auto spawnedEntities = HexEngine::g_pEnv->_prefabLoader->LoadPrefab(currentScene, droppedAssetPath);
								auto rootEntities = CollectPrefabRoots(spawnedEntities);
								if (!rootEntities.empty())
								{
									const auto anchorStart = rootEntities.front()->GetPosition();
									const auto placementDelta = hit.position - anchorStart;

									for (auto* rootEntity : rootEntities)
									{
										if (rootEntity != nullptr)
										{
											rootEntity->SetPosition(rootEntity->GetPosition() + placementDelta);
											g_pUIManager->RecordEntityCreated(rootEntity);
										}
									}

									g_pUIManager->GetInspector()->InspectEntity(rootEntities.front());
									return true;
								}
							}
						}
					}
				}
			}
			return true;
		}

		// handle resource drag & dropping

		if (event == HexEngine::InputEvent::MouseMove && IsMouseOverSceneViewport())
		{
			if (auto draggingAsset = g_pUIManager->GetExplorer()->GetCurrentlyDraggedAsset(); draggingAsset != nullptr)
			{
				if (draggingAsset->path.extension() == ".hmesh")
				{
					auto hit = g_pUIManager->RayCastWorld({ _dragAndDropEntity });

					//if (hit.entity != nullptr)
					{
						if (_dragAndDropEntity == nullptr)
						{
							_dragAndDropEntity = HexEngine::g_pEnv->_sceneManager->GetCurrentScene()->CreateEntity(
								ws2s(draggingAsset->assetNameFull.stem()),
								hit.position,
								math::Quaternion(),
								math::Vector3(1.0f)
							);

							auto staticMesh = _dragAndDropEntity->AddComponent<HexEngine::StaticMeshComponent>();
							auto rigidBody = _dragAndDropEntity->AddComponent<HexEngine::RigidBody>();
							auto mesh = HexEngine::Mesh::Create(draggingAsset->path);							

							staticMesh->SetMesh(mesh);

							if (mesh->HasAnimations())
							{
								auto skeleton = _dragAndDropEntity->AddComponent<HexEngine::SkeletalAnimationComponent>();
								skeleton->SetAnimationData(dynamic_pointer_cast<HexEngine::AnimatedMesh>(mesh), mesh->GetAnimationData());
							}

							if (mesh != nullptr)
							{
								switch (GetAutoColliderType(*mesh))
								{
								case AutoColliderType::Box:
									rigidBody->AddBoxCollider(mesh->GetAABB());
									break;
								//case AutoColliderType::Sphere:
								//	rigidBody->AddSphereCollider(GetSphereColliderRadius(mesh->GetAABB()));
								//	break;
								case AutoColliderType::TriangleMesh:
									rigidBody->AddTriangleMeshCollider(mesh.get(), true);
									break;
								}
							}
						}
						else
						{							
							_dragAndDropEntity->SetPosition(hit.position);
							HexEngine::g_pEnv->_sceneManager->GetCurrentScene()->FlushPVS(_dragAndDropEntity);
						}
					}
				}
				else if (draggingAsset->path.extension() == ".hprefab")
				{
					std::vector<HexEngine::Entity*> entsToIgnore = _dragAndDropPrefabRoots;
					if (entsToIgnore.empty() && _dragAndDropEntity != nullptr)
						entsToIgnore.push_back(_dragAndDropEntity);

					auto hit = g_pUIManager->RayCastWorld(entsToIgnore);
					if (hit.entity != nullptr)
					{
						if (_dragAndDropEntity == nullptr)
						{
							auto currentScene = HexEngine::g_pEnv->_sceneManager->GetCurrentScene();
							if (currentScene == nullptr)
								return true;

							auto spawnedEntities = HexEngine::g_pEnv->_prefabLoader->LoadPrefab(currentScene, draggingAsset->path);
							_dragAndDropPrefabRoots = CollectPrefabRoots(spawnedEntities);
							_dragAndDropPrefabRootOffsets.clear();

							if (_dragAndDropPrefabRoots.empty())
								return true;

							_dragAndDropEntity = _dragAndDropPrefabRoots.front();

							const auto anchorStart = _dragAndDropEntity->GetPosition();
							_dragAndDropPrefabRootOffsets.reserve(_dragAndDropPrefabRoots.size());
							for (auto* rootEntity : _dragAndDropPrefabRoots)
							{
								if (rootEntity != nullptr)
									_dragAndDropPrefabRootOffsets.push_back(rootEntity->GetPosition() - anchorStart);
								else
									_dragAndDropPrefabRootOffsets.push_back(math::Vector3::Zero);
							}
						}

						if (_dragAndDropEntity != nullptr)
						{
							for (size_t i = 0; i < _dragAndDropPrefabRoots.size(); ++i)
							{
								auto* rootEntity = _dragAndDropPrefabRoots[i];
								if (rootEntity == nullptr)
									continue;

								const auto targetPosition = hit.position + _dragAndDropPrefabRootOffsets[i];
								rootEntity->SetPosition(targetPosition);
								HexEngine::g_pEnv->_sceneManager->GetCurrentScene()->FlushPVS(_dragAndDropEntity);
							}
						}
					}
				}
				else if (draggingAsset->path.extension() == ".hmat")
				{
					// Outline-glow the static mesh under the cursor so it's obvious
					// which mesh will receive the material on drop.
					auto hit = g_pUIManager->RayCastWorld();
					HexEngine::Entity* target = nullptr;
					if (hit.entity != nullptr && hit.entity->GetComponent<HexEngine::StaticMeshComponent>() != nullptr)
						target = hit.entity;
					SetMaterialDragHighlight(target);
				}
			}
			else if (_materialDragHighlightEntity != nullptr)
			{
				// Drag ended/cancelled without a drop in the viewport.
				SetMaterialDragHighlight(nullptr);
			}
		}

		return Element::OnInputEvent(event, data);
	}

	void SceneView::Render(HexEngine::GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		const auto absPos = GetAbsolutePosition();
		renderer->FillQuad(absPos.x, absPos.y, _size.x, kUtilityBarHeight, renderer->_style.win_title_colour1);
		renderer->Frame(absPos.x, absPos.y, _size.x, kUtilityBarHeight, 1, renderer->_style.win_border);

		const bool gameRunning = _isGameRunning ? _isGameRunning() : false;
		const bool prefabMode = _isPrefabMode ? _isPrefabMode() : false;
		const std::wstring stateLabel = gameRunning ? L"Running" : L"Stopped";
		renderer->PrintText(
			renderer->_style.font.get(),
			(uint8_t)HexEngine::Style::FontSize::Small,
			absPos.x + _size.x - 10,
			absPos.y + (kUtilityBarHeight / 2),
			gameRunning ? HexEngine::Palette::Success : renderer->_style.text_regular,
			HexEngine::FontAlign::Right | HexEngine::FontAlign::CentreUD,
			stateLabel);

		if (_runButton != nullptr && _stopButton != nullptr)
		{
			_runButton->EnableInput(!gameRunning && !prefabMode);
			_stopButton->EnableInput(gameRunning && !prefabMode);
		}

		if (_savePrefabButton != nullptr && _exitPrefabButton != nullptr)
		{
			_savePrefabButton->EnableInput(prefabMode);
			_exitPrefabButton->EnableInput(prefabMode);
		}

		if (!IsSceneTabActive())
			return;
	}

	HexEngine::TabItem* SceneView::AddWorkspaceTab(const std::wstring& label)
	{
		if (!_tabView)
			return nullptr;

		return _tabView->AddTab(label);
	}

	HexEngine::Dialog* SceneView::OpenMaterialGraphTab(const std::shared_ptr<HexEngine::Material>& material, const fs::path& path)
	{
		if (_tabView == nullptr || material == nullptr)
			return nullptr;

		// Forget tabs that have been closed, then re-use one already editing
		// this material rather than stacking duplicates.
		const auto& tabs = _tabView->GetTabs();
		std::erase_if(_materialGraphTabs, [&](const MaterialGraphTab& entry)
		{
			return entry.material.expired() ||
				std::find(tabs.begin(), tabs.end(), entry.tab) == tabs.end() ||
				entry.tab->WantsDeletion();
		});

		for (const auto& entry : _materialGraphTabs)
		{
			if (entry.material.lock() == material)
			{
				SetActiveWorkspaceTab(entry.tab);
				return entry.dialog;
			}
		}

		const wchar_t* kind = material->_hasGraphInstance ? L"Instance" : L"Material";
		auto* tab = AddWorkspaceTab(std::format(L"{}: {}", kind, path.stem().wstring()));
		if (tab == nullptr)
			return nullptr;

		// Tab content is positioned relative to the tab header, which sits at
		// its own x in the strip: shift back so the graph fills the whole view.
		const int32_t tabHeaderHeight = HexEngine::g_pEnv->GetUIManager().GetRenderer()->_style.tab_height;
		const auto tabSize = tab->GetSize();
		const int32_t tabOffsetX = tab->GetPosition().x;
		auto* dialog = new HexEngine::MaterialGraphDialog(
			tab,
			HexEngine::Point(-tabOffsetX, tabHeaderHeight),
			HexEngine::Point(tabSize.x, std::max(1, tabSize.y - tabHeaderHeight)),
			std::format(L"Material Graph '{}'", path.filename().wstring()),
			material,
			true);

		// Graph tabs can be closed (the Scene tab and other panels' tabs stay
		// fixed). Graph edits go straight into the live material, so unsaved
		// work has to be saved before the tab goes - closing can't undo them.
		tab->SetClosable(true, [this, tab, dialog, name = path.filename().wstring()]()
		{
			if (!dialog->IsDirty())
				return true;

			HexEngine::ConfirmDialog::Options options;
			options.confirmLabel = L"Save and close";
			options.cancelLabel = L"Keep editing";
			HexEngine::ConfirmDialog::Show(
				L"Unsaved material changes",
				std::format(L"'{}' has unsaved changes. Save them before closing the tab?", name),
				options,
				[this, tab, dialog](bool confirmed)
				{
					if (!confirmed || _tabView == nullptr)
						return;

					// The tab may have gone while the prompt was up.
					const auto& tabs = _tabView->GetTabs();
					if (std::find(tabs.begin(), tabs.end(), tab) == tabs.end() || tab->WantsDeletion())
						return;

					// A compile error keeps the tab open; the graph's status bar says why.
					if (dialog->SaveAndApply())
						_tabView->RemoveTab(tab);
				});

			return false;
		});

		_materialGraphTabs.push_back({ material, tab, dialog });
		SetActiveWorkspaceTab(tab);
		return dialog;
	}

	void SceneView::SetActiveWorkspaceTab(HexEngine::TabItem* tab)
	{
		if (_tabView == nullptr || tab == nullptr)
			return;

		_tabView->SetActiveTab(tab);
	}

	bool SceneView::IsSceneTabActive() const
	{
		return _tabView && _tabView->GetCurrentTabIndex() == 0;
	}

	HexEngine::Point SceneView::GetSceneSurfaceOffset() const
	{
		const int32_t tabHeaderHeight = HexEngine::g_pEnv->GetUIManager().GetRenderer()->_style.tab_height;
		return HexEngine::Point(0, kUtilityBarHeight + tabHeaderHeight);
	}

	HexEngine::Point SceneView::GetSceneViewportAbsolutePosition() const
	{
		if (_sceneSurface != nullptr)
			return _sceneSurface->GetAbsolutePosition();

		return GetAbsolutePosition() + GetSceneSurfaceOffset();
	}

	HexEngine::Point SceneView::GetSceneViewportSize() const
	{
		if (_sceneSurface != nullptr)
			return _sceneSurface->GetSize();

		const int32_t tabHeaderHeight = HexEngine::g_pEnv->GetUIManager().GetRenderer()->_style.tab_height;
		const int32_t viewportHeight = std::max(1, _size.y - kUtilityBarHeight - tabHeaderHeight);
		return HexEngine::Point(_size.x, viewportHeight);
	}

	bool SceneView::IsMouseOverSceneViewport() const
	{
		if (!IsSceneTabActive())
			return false;

		return IsMouseOver(GetSceneViewportAbsolutePosition(), GetSceneViewportSize());
	}
}

