
#include "Game3DEnvironment.hpp"
#include "../FileSystem/FileSystem.hpp"
#include "TimeManager.hpp"
#include "LogFile.hpp"
#include "../FileSystem/KeyValues.hpp"
#include "../FileSystem/ResourceSystem.hpp"
#include "../FileSystem/ICompressionProvider.hpp"
#include "../FileSystem/AssetPackageManager.hpp"
#include "../Graphics/ShaderSystem.hpp"
#include "../Graphics/OffscreenRenderHooks.hpp"
#include "../Graphics/MaterialLoader.hpp"
#include "../Entity/Component/RigidBody.hpp"
#include "../Scene/SceneManager.hpp"
#include "../Input/InputSystem.hpp"
#include "../Graphics/AtmosphereLUTs.hpp"
#include "../Graphics/VolumetricScattering.hpp"
#include "../Graphics/DebugRenderer.hpp"
#include "../Graphics/ISSAOProvider.hpp"
#include "../Graphics/DiffuseGIAOProvider.hpp"
#include "../Input/Hvar.hpp"
#include "../Terrain/ChunkManager.hpp"
#include "../Plugin/PluginSystem.hpp"
#include "../GUI/UIManager.hpp"
#include "../Graphics/IconService.hpp"
#include "../Scripting/IScriptEngine.hpp"
#include "../Graphics/IDenoiserProvider.hpp"
#include "../Steam/ISteamworksProvider.hpp"
#include "../Network/INetworkSystem.hpp"
#include "../Scene/NetworkReplicationSystem.hpp"
#include "../Graphics/MeshLoader.hpp"
#include "../FileSystem/PrefabLoader.hpp"
#include "../FileSystem/ParticleEffectLoader.hpp"
#include "../Scene/ParticleWorldSystem.hpp"

#define USE_MULTITHREADED_PHYSICS 0


namespace HexEngine
{
	HVar cl_simulationRate("cl_simulationRate", "The speed at which physics is simulated in hz", 120.0f, 1.0f, 240.0f);
	HVar phys_loadSettleSeconds("phys_loadSettleSeconds", "After a scene load / play-mode restore, keep physics held up to this long while async collider cooks (volumetric terrain) are in flight", 10.0f, 0.0f, 60.0f);
	HVar cl_showfps("cl_showfps", "Draw the current frames per-second on the screen", false, false, true);
	HVar cl_forcelagframe("cl_forcelagframe", "Forcefully delay each frame by this amount (in milliseconds)", 0, 0, 1000);
	HVar r_debugFrameInfo("r_debugFrameInfo", "Draws per-frame renderer diagnostics (weather, HDR, SSR/TAA state, camera) as text overlay", false, false, true);

	// 0 = auto (prefer the highest-tier backend whose plugin is loaded), 1 = D3D11, 2 = D3D12.
	// Each renderer plugin's CreateInterface() honours this: plugins whose backend tag doesn't
	// match the selection return nullptr, so only the correct plugin's IGraphicsDevice is
	// handed to the engine. In auto-mode for now we resolve to D3D11 because D3D12 is a Phase B
	// implementation - update the resolution rule in IGraphicsDevice::ShouldActivateBackend once
	// the D3D12 plugin is feature-complete.
	HEX_API HVar r_renderer("r_renderer", "Renderer backend selection. 0 = auto, 1 = D3D11, 2 = D3D12", 0, 0, 2);

	// Networking backend selection, honoured by each networking plugin's
	// CreateInterface() (self-rejection, same pattern as r_renderer):
	//   0 = auto / GameNetworkingSockets direct-IP (default, no Steam needed)
	//   1 = GameNetworkingSockets (direct IP / LAN / port-forwarded)
	//   2 = Steam P2P (SteamID + SDR relay/NAT-punch; requires Steam running)
	HEX_API HVar net_backend("net_backend", "Networking backend. 0 = auto/GNS direct-IP, 1 = GNS, 2 = Steam P2P", 0, 0, 2);

	Game3DEnvironment::Game3DEnvironment() :
		_running(false)
	{
	}

	/**
	 * @brief Creates and initializes a full 3D runtime environment.
	 * @param options Startup options (window, flags, app metadata).
	 * @return Initialized environment instance, or `nullptr` on failure.
	 */
	Game3DEnvironment* Game3DEnvironment::Create(const Game3DOptions& options)
	{
		//CoInitialize(nullptr);

		CoInitializeEx(NULL, COINIT_MULTITHREADED | COINIT_APARTMENTTHREADED);

		// Create a new instance
		//
		Game3DEnvironment* env = new Game3DEnvironment;

		// Set the global environment before we do anything else because other modules might rely on it
		//
		g_pEnv = reinterpret_cast<Game3DEnvironment*>(env);		

		env->_classRegistry = new ClassRegistry;
		env->_classRegistry->RegisterAllClasses();

		// Set up the file system
		//
		// load the standard assets
		// Create the resource system
		//
		env->_resourceSystem = new ResourceSystem;
		env->_resourceSystem->Create();

		env->_assetPackageManager = new AssetPackageManager;

		// Where EngineAssets.pkg lives: the working directory (the editor's run
		// layout), else beside the executable. A shipped game started from
		// anywhere else - a shortcut, a debugger with another working directory,
		// a command prompt - used to miss the package and fall back to loose
		// files that aren't there (no shaders).
		fs::path engineAssetsRoot;
		std::wstring engineAssetsSearched;
		if (options.mountEngineAssetPackage)
		{
			std::error_code ec;
			const fs::path roots[] = { fs::current_path(ec), FileSystem::GetExecutableDirectory() };
			for (const fs::path& root : roots)
			{
				if (root.empty())
					continue;
				engineAssetsSearched += (engineAssetsSearched.empty() ? L"" : L" ; ") + root.wstring();
				if (fs::exists(root / L"Data" / L"AssetPackages" / L"EngineAssets.pkg", ec))
				{
					engineAssetsRoot = root;
					break;
				}
			}
		}

		if (!engineAssetsRoot.empty())
		{
			FileSystem tempFs(L"EngineDataBootStrap");
			tempFs.SetBaseDirectory(engineAssetsRoot);
			env->_resourceSystem->AddFileSystem(&tempFs);

			LOG_INFO("Loading standard asset package");
			env->_standardAssets = AssetPackage::Create("EngineDataBootStrap.AssetPackages/EngineAssets.pkg", L"EngineData");

			if(env->_standardAssets)
				env->_fileSystem = env->_standardAssets.get();

			env->_resourceSystem->RemoveFileSystem(&tempFs);
			// AssetPackage::Create already calls AddFileSystem internally; do
			// NOT add env->_fileSystem again below (this used to show up as a
			// double "EngineData" entry in the resource system's mount list
			// until the AddFileSystem dedup was added; the dedup catches it
			// now but the second call was still pointless).
		}
		if (env->_fileSystem == nullptr)
		{
			// No package (or it failed to load): loose Data/ in the working directory.
			env->_fileSystem = new FileSystem(L"EngineData");
			env->_fileSystem->SetBaseDirectory(fs::current_path());
			// Disk-based fallback was never registered with ResourceSystem
			// by anyone else, so add it here. Pkg-loaded path already did.
			env->_resourceSystem->AddFileSystem(env->_fileSystem);
		}

		// Create the log file
		//
		env->CreateLogFile(options);

		// (The package was mounted before the log existed - report it now.)
		if (env->_standardAssets)
		{
			LOG_INFO("Engine assets: mounted '%S'", (engineAssetsRoot / L"Data" / L"AssetPackages" / L"EngineAssets.pkg").wstring().c_str());
		}
		else if (options.mountEngineAssetPackage)
		{
			LOG_WARN("Engine assets: EngineAssets.pkg not found or failed to load (looked in: %S). Using loose Data/ in the working directory.",
				engineAssetsSearched.c_str());
		}

		LOG_INFO("Creating HexEngine using Game3DEnvironment configuration");		

		
		// Copy the target window pointer
		//
		if(options.window != nullptr)
			env->_windows.push_back(options.window);

		// Create the time manager
		//
		env->_timeManager = new TimeManager;

		LOG_DEBUG("TimeManager was successfully created (0x%p)", env->_timeManager);

		// (AddFileSystem for env->_fileSystem now happens above, inside whichever
		// branch created/loaded it - pkg path via AssetPackage::Create, loose-
		// data path via the explicit else branch. The previous unconditional
		// add here double-registered the pkg.)

		env->_inputSystem = new InputSystem;

		env->_commandManager = new CommandManager;
		env->_commandManager->Create();

		env->_prefabLoader = new PrefabLoader;
		env->_particleEffectLoader = new ParticleEffectLoader;
		
		if (!HEX_HASFLAG(options.flags, GameOptions::GameOptions_NoRenderer))
		{
			if (options.window != nullptr)
			{
				env->_windowWidth = options.window->GetClientWidth();
				env->_windowHeight = options.window->GetClientHeight();
				env->_windowHandle = options.window->GetHandle();

				env->_inputSystem->Create(options.window->GetHandle());

				env->_inputSystem->SetMousePosition(options.window->GetClientWidth() / 2, options.window->GetClientHeight() / 2, true);
			}
		}

		// Renderer backend override for launch-time selection. r_renderer must be
		// set BEFORE the plugin system loads (each renderer plugin self-rejects in
		// CreateInterface based on it), and nothing external can set a cvar that
		// early - there is no command line or config pass yet. An env var is the
		// minimal hook: lets a dev shell / test harness force D3D12 without a
		// debugger. Values match the cvar: 1 = D3D11, 2 = D3D12.
		{
			char rendererEnv[8] = {};
			if (GetEnvironmentVariableA("HEXENGINE_RENDERER", rendererEnv, sizeof(rendererEnv)) > 0)
			{
				const int32_t requested = atoi(rendererEnv);
				if (requested >= 0 && requested <= 2 && requested != r_renderer._val.i32)
				{
					LOG_INFO("HEXENGINE_RENDERER=%d overriding r_renderer (was %d)", requested, r_renderer._val.i32);
					r_renderer._val.i32 = requested;
				}
			}
		}

		env->_pluginSystem = new PluginSystem;
		if (auto numPluginsLoaded = env->_pluginSystem->LoadAllPlugins(); numPluginsLoaded > 0)
		{
			LOG_INFO("Loaded %d plugins", numPluginsLoaded);
		}

		env->_meshLoader = new MeshLoader;

		env->_modelImporter = (IModelImporter*)env->_pluginSystem->CreateInterface(IModelImporter::InterfaceName);
		env->_modelImporter->Create();		

		env->_compressionProvider = (ICompressionProvider*)env->_pluginSystem->CreateInterface(ICompressionProvider::InterfaceName);
		env->_compressionProvider->Create();

		env->_physicsSystem = (IPhysicsSystem*)env->_pluginSystem->CreateInterface(IPhysicsSystem::InterfaceName);
		env->_physicsSystem->Create();

		env->_fontImporter = (IFontImporter*)env->_pluginSystem->CreateInterface(IFontImporter::InterfaceName);
		env->_fontImporter->Create();

		env->_navMeshProvider = (INavMeshProvider*)env->_pluginSystem->CreateInterface(INavMeshProvider::InterfaceName);
		env->_navMeshProvider->Create();

		// Gameplay scripting - optional (HexEngine.ScriptingPlugin). Without it
		// ScriptComponents stay inert; with it they run in play mode.
		env->_scriptEngine = (IScriptEngine*)env->_pluginSystem->TryCreateInterface(IScriptEngine::InterfaceName);
		if (env->_scriptEngine != nullptr && !env->_scriptEngine->Create())
		{
			env->_scriptEngine->Destroy();
			delete env->_scriptEngine;
			env->_scriptEngine = nullptr;
		}

		env->_meshPrimitives = new MeshPrimitives;

		env->_materialLoader = new MaterialLoader;

		env->_streamlineProvider = (IStreamlineProvider*)env->_pluginSystem->CreateInterface(IStreamlineProvider::InterfaceName);
		env->_streamlineProvider->Create();

		env->_denoiserProvider = (IDenoiserProvider*)env->_pluginSystem->CreateInterface(IDenoiserProvider::InterfaceName);
		env->_denoiserProvider->Create();

		// Steamworks integration - optional. TryCreateInterface returns null
		// silently when no plugin provides it OR when running outside Steam
		// (no app launched via Steam = SteamAPI_Init fails inside the plugin
		// and Create returns false - we surface that as "not initialised" via
		// IsInitialised() rather than leaving a half-dead provider around).
		env->_steamworksProvider = (ISteamworksProvider*)env->_pluginSystem->TryCreateInterface(ISteamworksProvider::InterfaceName);
		if (env->_steamworksProvider != nullptr)
		{
			if (!env->_steamworksProvider->Create())
			{
				// Steam isn't running / app id mismatch / DRM rejected. Drop the
				// provider so game code's "if (_steamworksProvider != null)"
				// guards do the right thing.
				// The object belongs to its plugin (freed when the plugin
				// unloads) - deleting it here too was a double free on exit.
				env->_steamworksProvider->Destroy();
				env->_steamworksProvider = nullptr;
			}
		}

		// Game networking transport - optional. TryCreateInterface returns null
		// when the GameNetworkingSockets plugin (or its vcpkg-built deps) isn't
		// present; we then run single-player. Create() initialises the GNS lib;
		// if it fails, drop the provider so g_pEnv->_networkSystem stays null.
		env->_networkSystem = (INetworkSystem*)env->_pluginSystem->TryCreateInterface(INetworkSystem::InterfaceName);
		if (env->_networkSystem != nullptr)
		{
			if (!env->_networkSystem->Create())
			{
				env->_networkSystem->Destroy();   // plugin-owned, see Steamworks above
				env->_networkSystem = nullptr;
			}
		}

		// Create the graphics engine
		//
		if (!HEX_HASFLAG(options.flags, GameOptions::GameOptions_NoRenderer))
		{
			if (env->CreateGraphicsSystem(options) == false)
			{
				return nullptr;
			}

			// TryCreateInterface (vs CreateInterface): silently returns null
			// when no plugin SSAO is loaded, so we can fall back to the
			// in-engine DiffuseGIAOProvider without raising the modal
			// "Critical Error" dialog that LOG_CRIT pops up.
			env->_ssaoProvider = (ISSAOProvider*)env->_pluginSystem->TryCreateInterface(ISSAOProvider::InterfaceName);
			const bool hadPluginSsao = env->_ssaoProvider != nullptr;
			if (env->_ssaoProvider == nullptr)
			{
				// The provider pulls AO from the DiffuseGI volume's voxel cone
				// trace alpha so we get a free AO signal without a dedicated
				// screen-space pass. _gi pointer is filled in lazily on first
				// ApplyAmbientOcclusion call - SceneRenderer (and hence
				// _diffuseGi) doesn't exist yet at this point in startup.
				env->_ssaoProvider = new DiffuseGIAOProvider(nullptr);
			}
			env->_ssaoProvider->Create();

			// When a plugin SSAO is loaded, also stand up a sibling
			// DiffuseGIAOProvider for the r_useGIAO compound path. The
			// sibling samples DiffuseGI's bilateral-blurred AO target, so
			// it adds smooth medium-scale ambient occlusion on top of the
			// plugin's fine screen-space crevices without the per-voxel
			// grid artifacts that killed the unblurred version of this
			// feature. Skipped when no plugin SSAO is present - in that
			// configuration _ssaoProvider IS already a DiffuseGIAOProvider
			// and stacking would double-multiply the same signal.
			if (hadPluginSsao)
			{
				env->_giAOProvider = new DiffuseGIAOProvider(nullptr);
				env->_giAOProvider->Create();
			}

			// Temporal upscaler (FSR plugin) - optional, owned by its plugin. Its GPU
			// state is created lazily on first use, after the renderer exists.
			env->_upscalerProvider = (IUpscalerProvider*)env->_pluginSystem->TryCreateInterface(IUpscalerProvider::InterfaceName);
			if (env->_upscalerProvider != nullptr && !env->_upscalerProvider->Create())
			{
				env->_upscalerProvider->Destroy();
				env->_upscalerProvider = nullptr;
			}
		}

		env->_debugGui = new DebugGUI;

		// Atmosphere LUT subsystem - lives alongside the renderer and is
		// driven from SceneRenderer::RenderEnvironment each frame. Created
		// here (not inside SceneRenderer) so its lifetime spans level
		// reloads and so other systems can sample its LUTs without having
		// to reach through the SceneRenderer.
		env->_atmosphereLUTs = new AtmosphereLUTs;
		if (!env->_atmosphereLUTs->Create())
		{
			LOG_WARN("AtmosphereLUTs creation failed - sky/aerial-perspective will fall back to the analytic path");
		}

		// Phase D volumetric scattering. Independent of atmosphere LUTs but
		// runs in the same per-frame slot. Failure is non-fatal: the legacy
		// VolumetricLighting per-pixel march continues to handle sun shafts.
		env->_volumetricScattering = new VolumetricScattering;
		if (!env->_volumetricScattering->Create())
		{
			LOG_WARN("VolumetricScattering creation failed - falling back to per-pixel volumetric lighting");
		}

		env->_sceneManager = new SceneManager;
		env->_sceneRenderer = new SceneRenderer;
		env->_sceneRenderer->Create();

		env->_particleWorldSystem = new ParticleWorldSystem;
		env->_particleWorldSystem->Create();

		env->_debugRenderer = new DebugRenderer;
		env->_debugRenderer->Create();

		env->_chunkManager = new ChunkManager;
		env->_audioManager = new AudioManager;
		env->_audioManager->Create();

		env->_uiManager = new UIManager;
		env->_hdrPresentShader = IShader::Create("EngineData.Shaders/PresentHDR.hcs");

		if (options.window != nullptr)
		{
			env->_uiManager->Create(options.window->GetClientWidth(), options.window->GetClientHeight());
		}
		
		if (options.createIconService)
		{
			env->_iconService = new IconService;
			env->_iconService->Create(L"IconScene");
		}

		env->_commandManager->GetConsole()->Create();


		LOG_INFO("HexEngine setup complete");		

		// We can now set the engine to "running" mode so the main loop can proceed
		//
		env->_running = true;

		// create the change watch after _running becomes true otherwise the thread will exit immediately
		env->_fileSystem->CreateChangeNotifier(env->_fileSystem->GetDataDirectory());

#if USE_MULTITHREADED_PHYSICS == 1
		env->_physicsThread = std::thread([env]() {

			const float physicsSpeed = cl_simulationRate._val.f32;

			TimeManager physicsTime;
			physicsTime.SetTargetFps(physicsSpeed);

			if (env->IsPhysicsSystemEnabled())
			{
				env->_isPhysicsThreadActive = true;

				while (env->IsRunning())
				{
					physicsTime.FrameStart();

					const double timeStep = 1.0 / physicsSpeed;// cl_simulationRate._val.f32;

					while (physicsTime._accumulatedSimulationTime >= timeStep)
					{
						env->_physicsSystem->Simulate(timeStep);

						physicsTime._accumulatedSimulationTime -= timeStep;
						physicsTime._simulationTime += timeStep;
					}

					env->_timeManager->_interpolationFactor = physicsTime._accumulatedSimulationTime / timeStep;

					physicsTime.FrameEnd();
				}

				env->_isPhysicsThreadActive = false;
			}
			});
		env->_physicsThread.detach();
#endif

		return env;
	}

	/** @brief Destroys this environment instance and all owned subsystems. */
	void Game3DEnvironment::Destroy()
	{
#if USE_MULTITHREADED_PHYSICS == 1
		// Wait for the physics thread to cease, if it is running
		while (_isPhysicsThreadActive)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		}
#endif

		for(auto& extension : _gameExtensions)
		{
			extension->OnShutdown();
			delete extension;
		}

		if (_iconService)
		{
			_iconService->Destroy();
			SAFE_DELETE(_iconService);
		}

		// Delete all the interfaces that we used
		//
		if (_sceneManager)
		{
			_sceneManager->Destroy();
			SAFE_DELETE(_sceneManager);
		}		

		_meshPrimitives->Destroy();
		SAFE_DELETE(_meshPrimitives);

		_sceneRenderer->Destroy();
		SAFE_DELETE(_sceneRenderer);

		if (_particleWorldSystem)
		{
			_particleWorldSystem->Destroy();
			SAFE_DELETE(_particleWorldSystem);
		}

		SAFE_DELETE(_meshLoader);

		SAFE_DELETE(_debugGui);
		
		// With EngineAssets.pkg mounted, _fileSystem is the package itself, which
		// _standardAssets (a shared_ptr) owns - deleting it here freed it twice
		// (crash on quit in every packaged build). Only the loose-Data fallback
		// FileSystem is ours to delete.
		if (_fileSystem != nullptr && _fileSystem == _standardAssets.get())
			_fileSystem = nullptr;
		else
			SAFE_DELETE(_fileSystem);

		// OWNERSHIP: an interface handed out by PluginSystem::CreateInterface
		// belongs to its plugin, which deletes it in IPlugin::Destroy when
		// UnloadAllPlugins runs (below). Here we only Destroy() it (release
		// its resources in our order) and drop the pointer. Deleting them
		// here as well was a double free - the release game crashed on quit
		// in AssimpPlugin::Destroy, the first plugin to unload. Exceptions:
		// the script engine (its plugin hands ownership over, see
		// ScriptingPlugin::Destroy) and the in-engine DiffuseGIAOProvider
		// fallbacks, which we allocate ourselves.
		_modelImporter->Destroy();
		_modelImporter = nullptr;

		if (_ssaoProvider != nullptr)
		{
			_ssaoProvider->Destroy();
			if (dynamic_cast<DiffuseGIAOProvider*>(_ssaoProvider) != nullptr)
				delete _ssaoProvider;   // in-engine fallback (no SSAO plugin)
			_ssaoProvider = nullptr;
		}

		// Release the upscaler's GPU objects while the device is still alive; the
		// object itself belongs to its plugin.
		if (_upscalerProvider != nullptr)
		{
			_upscalerProvider->Destroy();
			_upscalerProvider = nullptr;
		}

		// Sibling r_useGIAO provider is only allocated when a plugin SSAO
		// was loaded at Create() time, so null in the fallback config.
		if (_giAOProvider != nullptr)
		{
			_giAOProvider->Destroy();
			SAFE_DELETE(_giAOProvider);
		}

		// Atmosphere LUTs - safe to delete unconditionally; Destroy() is a
		// no-op when Create() bailed (e.g. graphics device wasn't ready).
		if (_atmosphereLUTs != nullptr)
		{
			_atmosphereLUTs->Destroy();
			SAFE_DELETE(_atmosphereLUTs);
		}

		if (_volumetricScattering != nullptr)
		{
			_volumetricScattering->Destroy();
			SAFE_DELETE(_volumetricScattering);
		}

		// Steamworks may have been declined at Create() (no Steam running etc)
		// so the provider pointer is null on the no-steam path. Only release
		// when we actually got an instance.
		if (_steamworksProvider != nullptr)
		{
			_steamworksProvider->Destroy();
			_steamworksProvider = nullptr;   // plugin-owned
		}

		// Networking transport is optional (null when the plugin isn't loaded).
		if (_networkSystem != nullptr)
		{
			_networkSystem->Destroy();
			_networkSystem = nullptr;   // plugin-owned
		}

		_compressionProvider->Destroy();
		_compressionProvider = nullptr;   // plugin-owned

		_fontImporter->Destroy();
		_fontImporter = nullptr;   // plugin-owned

		_navMeshProvider->Destroy();
		_navMeshProvider = nullptr;   // plugin-owned

		// After the scene manager (above): components release their script
		// instances while the engine is still alive. Destroy() detaches any
		// instance that outlived its scene.
		if (_scriptEngine != nullptr)
		{
			_scriptEngine->Destroy();
			SAFE_DELETE(_scriptEngine);
		}

		SAFE_DELETE(_debugRenderer);
		SAFE_DELETE(_timeManager);
		SAFE_DELETE(_uiManager);
		SAFE_DELETE(_chunkManager);
		SAFE_DELETE(_audioManager);
		SAFE_DELETE(_classRegistry);
		SAFE_DELETE(_inputSystem);

		if (_physicsSystem)
		{
			_physicsSystem->Destroy();
			_physicsSystem = nullptr;   // plugin-owned
		}

		// GPU objects whose code lives in the renderer plugin go while it is
		// still loaded (these used to be freed after UnloadAllPlugins, i.e.
		// after its FreeLibrary).
		IInputLayout::Destroy();
		SAFE_DELETE(_shaderLoader);
		if (_commandManager != nullptr && _commandManager->GetConsole() != nullptr)
			_commandManager->GetConsole()->Destroy();   // console canvas render target

		// Release the swap chain + device NOW, before plugins unload: they were
		// created through Streamline's interposer (proxy objects whose code is
		// in sl.interposer.dll), and the Streamline plugin unloads before the
		// renderer plugin and frees the interposer. The device object itself
		// is deleted by its plugin; its destructor's second Destroy() is a no-op.
		if (_graphicsDevice != nullptr)
			_graphicsDevice->Destroy();

		_pluginSystem->UnloadAllPlugins();
		SAFE_DELETE(_pluginSystem);
		_graphicsDevice = nullptr;   // freed by its renderer plugin in UnloadAllPlugins
		SAFE_DELETE(_prefabLoader);
		SAFE_DELETE(_particleEffectLoader);

		if (_resourceSystem)
		{
			_resourceSystem->Destroy();
			SAFE_DELETE(_resourceSystem);
		}

		SAFE_DELETE(_commandManager);

		SAFE_DELETE(_logFile);
		

		// Lastly, delete the environment
		//
		SAFE_DELETE(g_pEnv);

		CoUninitialize();

#ifdef _DEBUG
		_CrtDumpMemoryLeaks();
#endif

#if ENABLE_MEMORY_LEAK_TRACKER
		gMemoryTracker.DumpMemoryLeaks();
#endif
	}

	/** @brief Returns whether the environment main loop is still running. */
	bool Game3DEnvironment::IsRunning()
	{
		return _running;
	}

	// The scene-load hold, extended past the load itself while async collider
	// cooks it triggered are still in flight: volumetric terrain recooks its
	// chunk colliders asynchronously on every (re)load - including the editor's
	// play-mode restore - so a dynamic body resting on it (the bikes) fell
	// through before its ground arrived. Bounded by phys_loadSettleSeconds so
	// gameplay-time terrain streaming never freezes physics.
	bool Game3DEnvironment::IsWorldSettling() const
	{
		if (_sceneManager->IsLoadingScene())
			return true;
		const bool groundPending = _sceneManager->GetWorldSettleBlockers() > 0 || RigidBody::GetAsyncCooksInFlight() > 0;
		return groundPending && _sceneManager->SecondsSinceSceneLoad() < (double)phys_loadSettleSeconds._val.f32;
	}

	void Game3DEnvironment::FixedStep(float dt)
	{
		// No physics or fixed update while a scene is still loading - see the main loop.
		const bool worldLoading = IsWorldSettling();

#if USE_MULTITHREADED_PHYSICS == 0
		if (IsPhysicsSystemEnabled() && !worldLoading)
			_physicsSystem->Simulate(dt);
#endif

		if (!worldLoading)
			_sceneManager->FixedUpdate(dt);

		for (auto& extension : _gameExtensions)
		{
			extension->OnFixedUpdate(dt);
		}

		_timeManager->_accumulatedSimulationTime -= dt;

		//if (_timeManager->_accumulatedSimulationTime < 0)
		//	_timeManager->_accumulatedSimulationTime = 0;

		_timeManager->_simulationTime += dt;
	}

	/** @brief Executes one frame of the game environment main loop. */
	void Game3DEnvironment::Run()
	{
		static bool hasUpdatedOnce = false;

		_timeManager->FrameStart(hasUpdatedOnce);


		MSG msg = { 0 };

		while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE))
		{
			if (msg.message == WM_QUIT)
			{
				OnRecieveQuitMessage();
				break;
			}

			TranslateMessage(&msg);
			DispatchMessage(&msg);
		}

		for (auto& window : _windows)
		{
			window->Update();
		}
		
		const float timeStep = 1.0f / cl_simulationRate._val.f32;

		_inputSystem->Update(_timeManager->_frameTime);

		// Steamworks callbacks. Must run on the main thread once per frame
		// BEFORE any other Steam call so overlay-activated / achievement /
		// stat callbacks have a chance to fire. Calling later in the frame
		// would still pump them but they'd be one frame stale for any code
		// that read provider state during the frame.
		if (_steamworksProvider != nullptr)
			_steamworksProvider->Tick();

		// Pump the networking transport once per frame (runs socket callbacks,
		// buffers inbound messages/events), then have the scene's replication
		// system drain + apply them BEFORE the scene updates - so this frame's
		// component Update()/interpolation sees freshly-applied remote state.
		if (_networkSystem != nullptr)
		{
			_networkSystem->Tick();
			if (auto scene = _sceneManager->GetCurrentScene())
				scene->GetNetworkReplicationSystem()->Pump(_timeManager->_frameTime);
		}

		// Paused simulation with requested steps: run exactly that many fixed ticks
		// this frame (any leftover partial tick is discarded so the count is exact),
		// and let gameplay's variable-rate update see the same span of time.
		if (_timeManager->_simulationPaused && _timeManager->_pendingSimulationSteps > 0)
		{
			const uint32_t steps = std::min<uint32_t>(_timeManager->_pendingSimulationSteps, 120u);
			_timeManager->_pendingSimulationSteps -= steps;
			_timeManager->_accumulatedSimulationTime = ((float)steps + 0.5f) * timeStep;
			_timeManager->_gameFrameTime = (float)steps * timeStep;
		}

		while (_timeManager->_accumulatedSimulationTime >= timeStep)
		{
			// A scene that is still deserializing (the editor loads on a worker thread)
			// is only part of a world: its colliders arrive entity by entity. Stepping
			// physics - or the fixed update, where components push forces into bodies -
			// in that window drops every already-created dynamic body through ground
			// that hasn't loaded yet. Hold both; simulation time still advances, so
			// there is no catch-up burst when the load completes.
			const bool worldLoading = IsWorldSettling();

			if (!worldLoading)
				_sceneManager->FixedUpdate(timeStep);

			for (auto& extension : _gameExtensions)
			{
				extension->OnFixedUpdate(timeStep);
			}

#if USE_MULTITHREADED_PHYSICS == 0
			if (IsPhysicsSystemEnabled() && !worldLoading)
			{
				_physicsSystem->Simulate(timeStep);
				_physicsSystem->Update(timeStep);
			}
#endif	

			_timeManager->_accumulatedSimulationTime -= timeStep;
			_timeManager->_simulationTime += timeStep;

			hasUpdatedOnce = true;
		}

		// A game that pauses the simulation before its first fixed tick (a front-end
		// menu over a frozen world) accumulates no simulation time, so the loop above
		// never runs and nothing below would ever render - a black screen in a
		// standalone launch. (The editor hid this: edit mode had already ticked.)
		// Paused is still a valid world to draw.
		if (_timeManager->_simulationPaused && IsGameRunning())
			hasUpdatedOnce = true;

		if(GetHasFocus() == false)
			std::this_thread::sleep_for(std::chrono::milliseconds(50));

		if (hasUpdatedOnce)
		{
			if (hasUpdatedOnce)
			{
#if USE_MULTITHREADED_PHYSICS == 0
				// Calculate the interpolation factor
				//
				_timeManager->_interpolationFactor = std::clamp(_timeManager->_accumulatedSimulationTime / timeStep, 0.0f, 1.0f);
#endif

				_audioManager->Update();

				_uiManager->Update(_timeManager->_frameTime);

				// Script runtime housekeeping (hot reload, input edges) on real
				// time, before the scene update runs the scripts themselves.
				if (_scriptEngine != nullptr)
					_scriptEngine->Tick(_timeManager->_frameTime);

				// Gameplay runs on GAME time (scaled / paused - see TimeManager);
				// the UI above keeps real time.
				_sceneManager->Update(_timeManager->_gameFrameTime);

				// Host: broadcast transform snapshots now the scene's transforms are
				// final for this frame (runs outside the scene update lock).
				if (_networkSystem != nullptr)
				{
					if (auto scene = _sceneManager->GetCurrentScene())
						scene->GetNetworkReplicationSystem()->SendUpdates(_timeManager->_frameTime);
				}

				_resourceSystem->Update();

				for (auto& extension : _gameExtensions)
				{
					extension->OnUpdate(_timeManager->_gameFrameTime);
				}

				bool shouldUseDepthBuffer = true;

				if (auto currentScene = _sceneManager->GetCurrentScene(); currentScene != nullptr)
				{
					if (auto mainCamera = currentScene->GetMainCamera(); mainCamera != nullptr)
					{
						// The gbuffer depth is render-sized while upscaling; the back buffer isn't.
						shouldUseDepthBuffer = !mainCamera->IsUpscalingEnabled();
					}
				}

				for (auto& win : _windows)
				{
					_graphicsDevice->BeginFrame(win, shouldUseDepthBuffer ? _sceneRenderer->GetGBuffer()->GetDepthBuffer() : nullptr);
					{
						if (_iconService)
							_iconService->Render();

						// Private preview scenes (e.g. the editor's animation viewport).
						OffscreenRenderHooks::RunAll();

						_sceneManager->Render();

						// Scene renders may bias material sampling for an upscaler
						// (SceneRenderer, r_fsrMipBias); UI textures sample unbiased.
						_graphicsDevice->SetTextureMipBias(0.0f);

						if (_iconService)
							_iconService->CompletedFrame();

						g_pEnv->_graphicsDevice->SetRenderTarget(g_pEnv->_graphicsDevice->GetBackBuffer());

						// Restore the viewport back to the backbuffer's, we need this incase DLSS is on
						auto graphics = g_pEnv->_graphicsDevice;
						graphics->SetViewport(graphics->GetBackBufferViewport());



						_uiManager->GetRenderer()->StartFrame();
						_uiManager->GetRenderer()->EnableScaling(true);

						_graphicsDevice->SetBlendState(BlendState::Transparency);

						// Play-in-editor: the editor publishes its scene-panel rect
						// to the engine via InputSystem::SetInputViewport (mouse
						// input is already remapped with it). When that rect exists,
						// the GAME's UI below is confined to it - and the fullscreen
						// scene blit is skipped entirely: the editor's SceneSurface
						// element already displays the camera RT inside the panel,
						// so the blit was a wasted full-window draw painted over by
						// the editor background every frame.
						math::Viewport sceneViewRect;
						const bool confineGameUi =
							_inputSystem != nullptr &&
							_inputSystem->GetInputViewport(sceneViewRect) &&
							sceneViewRect.width > 0.0f && sceneViewRect.height > 0.0f;

						if (!_inEditorMode && !confineGameUi)
						{
							auto presentShader = _graphicsDevice->IsHdrOutput()
								? _hdrPresentShader.get() : (IShader*)nullptr;

							_uiManager->GetRenderer()->FullScreenTexturedQuad(_sceneManager->GetCurrentScene()->GetMainCamera()->GetRenderTarget(), presentShader);
						}

						//_sceneRenderer->RenderOverlays(SceneFlags::PostProcessingEnabled);

						_uiManager->Render();

						// GAME UI (per-component OnGUI + game-extension HUDs). With a
						// scene-view rect active, set the HARDWARE viewport to it: the
						// viewport transform then squeezes the full-window-authored
						// game UI into the panel - the same linear mapping the 3D
						// scene RT gets when SceneSurface displays it - and the
						// rasterizer clips anything outside. This covers every draw
						// path (quads, glyphs, fullscreen fades) without touching
						// GuiRenderer's several inline NDC mappings. Standalone
						// builds have no custom input viewport and are untouched.
						if (confineGameUi)
						{
							graphics->SetViewport(Viewport(
								sceneViewRect.x, sceneViewRect.y,
								sceneViewRect.width, sceneViewRect.height));
						}

						_sceneManager->GetCurrentScene()->OnGUI();

						for (auto& extension : _gameExtensions)
						{
							extension->OnGUI();
						}

						// Editor overlays below (console, debug GUI, fps) draw at
						// full window again.
						if (confineGameUi)
							graphics->SetViewport(graphics->GetBackBufferViewport());

						if (auto console = _commandManager->GetConsole(); console != nullptr)
						{
							if (console->GetActive())
								console->Render(_uiManager->GetRenderer());
						}

						if (_debugGui)
							_debugGui->Render();

						if (cl_showfps._val.b)
						{
							_uiManager->GetRenderer()->PrintText(_uiManager->GetRenderer()->_style.font.get(), (uint8_t)Style::FontSize::Small, 5, 5, math::Color(1, 1, 1, 1), 0, std::format(L"FPS: {:d}", _timeManager->_fps));
						}

						// Side-by-side diagnostic overlay - sample any per-frame
						// renderer inputs that legitimately can diverge between
						// editor and launcher (weather state, HDR calibration,
						// SSR/TAA toggles, camera state) and draw them as text.
						// Enables quick visual A/B without needing a graphics
						// debugger attached, which has been intermittently
						// failing to capture this engine's swap chain.
						if (r_debugFrameInfo._val.b)
						{
							auto* renderer = _uiManager->GetRenderer();
							auto* font = renderer->_style.font.get();
							const uint8_t fs = (uint8_t)Style::FontSize::Small;
							const math::Color col(1.0f, 1.0f, 0.6f, 1.0f);

							int32_t y = 30;
							auto line = [&](const std::wstring& s)
							{
								renderer->PrintText(font, fs, 5, y, col, 0, s);
								y += 14;
							};

							line(std::format(L"-- r_debugFrameInfo --"));
							line(std::format(L"editorMode: {}", _inEditorMode ? L"true" : L"false"));

							uint32_t sw = 0, sh = 0;
							_graphicsDevice->GetBackBufferDimensions(sw, sh);
							line(std::format(L"backbuffer: {}x{}", sw, sh));
							if (auto* bb = _graphicsDevice->GetBackBuffer(); bb != nullptr)
							{
								line(std::format(L"backbuffer fmt: {} (hdr={})",
									(int32_t)bb->GetFormat(),
									bb->GetFormat() == DXGI_FORMAT_R16G16B16A16_FLOAT ? L"yes" : L"no"));
							}

							// HDR HVars - easy lookups by name to avoid extern wiring.
							auto getf = [this](const char* n) -> float {
								if (auto* h = _commandManager->FindHVar(n)) return h->_val.f32;
								return -1.0f;
							};
							auto getb = [this](const char* n) -> bool {
								if (auto* h = _commandManager->FindHVar(n)) return h->_val.b;
								return false;
							};
							auto geti = [this](const char* n) -> int32_t {
								if (auto* h = _commandManager->FindHVar(n)) return h->_val.i32;
								return -1;
							};

							line(std::format(L"r_hdrOutput: {}", getb("r_hdrOutput") ? L"1" : L"0"));
							line(std::format(L"r_hdrPaperWhiteNits: {:.1f}", getf("r_hdrPaperWhiteNits")));
							line(std::format(L"r_hdrPeakNits: {:.1f}", getf("r_hdrPeakNits")));
							line(std::format(L"r_ssr: {}  r_ssrDenoise: {}  r_taa: {}",
								getb("r_ssr") ? L"1" : L"0",
								getb("r_ssrDenoise") ? L"1" : L"0",
								geti("r_taa")));
							line(std::format(L"r_exposure: {:.2f}  r_autoExposureMax: {:.1f}",
								getf("r_exposure"), getf("r_autoExposureMax")));

							if (auto scene = _sceneManager ? _sceneManager->GetCurrentScene() : nullptr; scene != nullptr)
							{
								const auto& wsp = scene->GetWeatherSurfaceParams();
								line(std::format(L"weather wetness: {:.3f}  puddle: {:.3f}",
									wsp.wetness, wsp.puddleAmount));
								line(std::format(L"weather precip: {:.3f}  snow: {:.3f}",
									wsp.precipitationIntensity, wsp.snowCoverage));

								if (auto cam = scene->GetMainCamera(); cam != nullptr && cam->GetEntity() != nullptr)
								{
									auto p = cam->GetEntity()->GetPosition();
									line(std::format(L"camera pos: ({:.4f}, {:.4f}, {:.4f})", p.x, p.y, p.z));

									// Per-frame delta - if the player is "stationary" but
									// the camera entity is creeping by gravity / physics /
									// lerp smoothing, NRD reads the velocity buffer as
									// scene motion and accumulates a reprojection trail.
									// Shows micro-motion the user can't see directly.
									static math::Vector3 sPrevCamPos = p;
									const math::Vector3 d = p - sPrevCamPos;
									sPrevCamPos = p;
									line(std::format(L"camera delta: ({:.6f}, {:.6f}, {:.6f}) |d|={:.6f}",
										d.x, d.y, d.z, d.Length()));

									const auto& vp = cam->GetViewport();
									line(std::format(L"camera viewport: {}x{}", (int32_t)vp.width, (int32_t)vp.height));
									line(std::format(L"camera fov: {:.3f}", cam->GetFov()));
								}
							}

							line(std::format(L"frame: {}", _timeManager ? _timeManager->_frameCount : 0u));
						}

						_uiManager->GetRenderer()->EnableScaling(false);
						_uiManager->GetRenderer()->EndFrame();


					}
					_graphicsDevice->EndFrame(win);
				}

				_sceneManager->LateUpdate(_timeManager->_gameFrameTime);

				if (cl_forcelagframe._val.i32 > 0)
					std::this_thread::sleep_for(std::chrono::milliseconds(cl_forcelagframe._val.i32));
			}
		}
		else
		{
			
		}

		//_sceneManager->LateUpdate(_timeManager->_frameTime);

		_timeManager->FrameEnd();
	}

	void Game3DEnvironment::SetEditorMode(bool editorMode)
	{
		_inEditorMode = editorMode;
	}

	/** @brief Handles a quit request and stops the environment loop. */
	void Game3DEnvironment::OnRecieveQuitMessage()
	{
		LOG_INFO("A quit signal was recieved, ending the session");

		_running = false;
	}

	/**
	 * @brief Creates and initializes the graphics backend subsystem.
	 * @param options Startup options containing the target window.
	 * @return True when graphics initialization succeeds.
	 */
	bool Game3DEnvironment::CreateGraphicsSystem(const Game3DOptions& options)
	{
		_shaderLoader = new ShaderSystem;

		_graphicsDevice = (IGraphicsDevice*)_pluginSystem->CreateInterface(IGraphicsDevice::InterfaceName);

		if (_graphicsDevice == nullptr)
		{
			return false;
		}

		if (_graphicsDevice->Create() == false)
		{
			_graphicsDevice = nullptr;   // owned by its renderer plugin
			return false;
		}

		std::vector<ScreenDisplayMode> displayModes;
		if (_graphicsDevice->GetSupportedDisplayModes(displayModes))
		{
			for (auto&& mode : displayModes)
			{
				LOG_DEBUG("Found display mode %dx%d @ %dhz", mode.width, mode.height, mode.refresh.numerator / mode.refresh.denominator);
			}
		}

		if (options.window != nullptr)
		{
			if (_graphicsDevice->AttachToWindow(options.window) == false)
			{
				return false;
			}
		}
		else
		{
			LOG_CRIT("No suitable graphics window was supplied, exiting!");
			return false;
		}

		return true;
	}

	void Game3DEnvironment::CreateLogFile(const Game3DOptions& options)
	{
		if (!_fileSystem)
			return;

		// Initialise a new log file instance
		//
		// Under the per-user data root: beside the exe for dev/portable builds (as
		// before), %LOCALAPPDATA%\HexEngine for an installed (read-only) build.
		std::wstring logName = L"Logs/LogFile_" + options.applicationName + L".txt";
		_logFile = new LogFile(FileSystem::GetUserDataRoot() / logName, LogOptions::IncludeTime, LogLevel::Crit);

		// Output our standard header
		//
		_logFile->WriteLine(LogLevel::Info, "**********************************************************************");
		_logFile->WriteLine(LogLevel::Info, "**  HexEngine %s%s (format v%d.%d)", HEX_VERSION_STRING, HEX_VERSION_IS_DEV ? "-dev" : "",
			GET_MAJOR_VERSION(HexEngineVersion), GET_MINOR_VERSION(HexEngineVersion));
		_logFile->WriteLine(LogLevel::Info, "**  Built on %s %s", __DATE__, __TIME__);
		_logFile->WriteLine(LogLevel::Info, "**********************************************************************");
	}

	float Game3DEnvironment::GetAspectRatio()
	{
		return (float)_windowWidth / (float)_windowHeight;
	}

	float Game3DEnvironment::GetScreenScaleX() const
	{
		return (float)_windowWidth / (float)DEV_RESOLUTION_X;
	}

	float Game3DEnvironment::GetScreenScaleY() const
	{
		return (float)_windowHeight / (float)DEV_RESOLUTION_Y;
	}

	int32_t Game3DEnvironment::GetScreenWidth() const
	{
		return _windowWidth;
	}

	int32_t Game3DEnvironment::GetScreenHeight() const
	{
		return _windowHeight;
	}

	void Game3DEnvironment::OnResizeWindow(Window* window, uint32_t width, uint32_t height)
	{
		LOG_DEBUG("Resizing game window to %dx%d", width, height);

		// Minimised: WM_SIZE reports 0x0. Keep everything at the last real size.
		// Applying it rebuilt the main camera's projection with a 0/0 aspect (NaN)
		// and a 0x0 viewport; on restore NRD received that as the previous frame's
		// matrices and asserted (sqrt of NaN), and the assert dialog's message pump
		// re-entered a resize mid-frame, failing ResizeBuffers with outstanding
		// backbuffer refs - the editor died on minimise/restore.
		if (width == 0 || height == 0)
			return;

		_windowWidth = width;
		_windowHeight = height;

		if (width > 0 && height > 0)
		{
			if (_graphicsDevice)
				_graphicsDevice->Resize(window, width, height);

			if (_sceneRenderer)
				_sceneRenderer->Resize(width, height);
		}

		if (_sceneManager)
		{
			if (auto currentScene = _sceneManager->GetCurrentScene(); currentScene != nullptr)
			{
				if (auto mainCamera = currentScene->GetMainCamera(); mainCamera != nullptr)
				{
					mainCamera->SetPespectiveParameters(mainCamera->GetFov(), GetAspectRatio(), mainCamera->GetNearZ(), mainCamera->GetFarZ());

					mainCamera->SetViewport(math::Viewport(0.0f, 0.0f, (float)_windowWidth, (float)_windowHeight));
				}
			}
		}

		if (_uiManager)
		{
			_uiManager->Resize(width, height);
		}

		if (_debugGui)
		{
			_debugGui->Resize(_windowHandle);
		}

		for (auto& extension : _gameExtensions)
		{
			extension->OnResize(width, height);
		}
	}

	void Game3DEnvironment::GetScreenSize(uint32_t& width, uint32_t& height) const
	{
		width = _windowWidth;
		height = _windowHeight;
	}

	bool Game3DEnvironment::GetHasFocus() const
	{
		return _hasFocus;
	}

	void Game3DEnvironment::SetHasFocus(bool hasFocus)
	{
		_hasFocus = hasFocus;
	}

	bool Game3DEnvironment::IsEditorMode() const
	{
		return _inEditorMode;
	}
}
