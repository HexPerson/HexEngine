

#include "../HexEngine.Core/HexEngine.hpp"
#include "../HexEngine.Core/FileSystem/AssetPackage.hpp"
#include "../HexEngine.Core/Entity/Component/PlayerStartComponent.hpp"
#include "Splash.hpp"

//HVar* HexEngine::g_hvars = nullptr;
//HCommand* HexEngine::g_commands = nullptr;
//int32_t HexEngine::g_numVars = 0;
//int32_t HexEngine::g_numCommands = 0;

// Holds the lifetime of the GameData mount so the AssetPackage isn't freed
// while the game is still loading resources from it. Kept at file scope rather
// than as a local in WinMain because the package needs to outlive the game
// loop without forcing every game-side resource load to keep its own ref.
static std::shared_ptr<HexEngine::AssetPackage> g_gameDataPackage;
static HexEngine::FileSystem* g_gameDataDiskFs = nullptr;

// True when `dir` holds anything besides the AssetPackages folder. An exported
// or dev Build/Data/ normally contains only AssetPackages/ (EngineAssets.pkg,
// GameData.pkg), which is not loose game data.
static bool HasLooseGameData(const fs::path& dir)
{
	std::error_code ec;
	if (!fs::is_directory(dir, ec))
		return false;

	for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
	{
		if (_wcsicmp(it->path().filename().c_str(), L"AssetPackages") != 0)
			return true;
	}
	return false;
}

// Auto-mounts the game's data so resource loads find their assets. Three
// scenarios, in order:
//   1. Exported / shipped game next to GameData.pkg -> mount the pkg under the
//      "GameData" filesystem name; resource loads stream from the package.
//   2. Loose Data/ folder next to the exe -> mount it as a regular FileSystem
//      under "GameData".
//   3. Dev run from a game project's Build/ folder (Visual Studio F5 on the
//      game project launches <Build>/<Game>.exe) with no pkg yet -> mount the
//      PROJECT's own Data/ (<Build>/../Data). The game's post-build step no
//      longer copies the project Data/ into Build/, so this is how a dev run
//      finds it without a duplicate loose copy.
// The editor takes a different path (Editor.cpp creates a "GameData"
// FileSystem rooted at the project folder), so none of these double-mounts.
static void MountGameData()
{
	if (HexEngine::g_pEnv == nullptr)
		return;

	const fs::path exeDir = fs::current_path();
	const fs::path packagePath = exeDir / L"Data" / L"AssetPackages" / L"GameData.pkg";

	if (fs::exists(packagePath))
	{
		// A bootstrap FileSystem rooted at exeDir gives AssetPackage::Create
		// a place to resolve the loader path; the pkg's loader needs a
		// hosting FileSystem entry the resource system can walk.
		HexEngine::FileSystem* bootstrapFs = new HexEngine::FileSystem(L"GameDataBootstrap");
		bootstrapFs->SetBaseDirectory(exeDir);
		HexEngine::g_pEnv->GetResourceSystem().AddFileSystem(bootstrapFs);

		LOG_INFO("Loading game asset package from '%S'", packagePath.wstring().c_str());
		g_gameDataPackage = HexEngine::AssetPackage::Create(L"GameDataBootstrap.AssetPackages/GameData.pkg", L"GameData");

		HexEngine::g_pEnv->GetResourceSystem().RemoveFileSystem(bootstrapFs);
		delete bootstrapFs;

		if (!g_gameDataPackage)
		{
			LOG_CRIT("Failed to load GameData.pkg from '%S'; game asset lookups will fail until a Data/ folder is mounted.", packagePath.wstring().c_str());
		}
		return;
	}

	const fs::path looseDataDir = exeDir / L"Data";
	if (HasLooseGameData(looseDataDir))
	{
		g_gameDataDiskFs = new HexEngine::FileSystem(L"GameData");
		g_gameDataDiskFs->SetBaseDirectory(exeDir);
		HexEngine::g_pEnv->GetResourceSystem().AddFileSystem(g_gameDataDiskFs);
		LOG_INFO("Loading game data from loose directory '%S'", looseDataDir.wstring().c_str());
		return;
	}

	// Game project layout: <project>/Build/<Game>.exe with <project>/Data and
	// <project>/Code beside Build. Requiring Code/ keeps this to a development
	// checkout; an installed game never has it.
	const fs::path projectDir = exeDir.parent_path();
	std::error_code ec;
	if (!projectDir.empty() && projectDir != exeDir &&
		fs::is_directory(projectDir / L"Code", ec) &&
		HasLooseGameData(projectDir / L"Data"))
	{
		g_gameDataDiskFs = new HexEngine::FileSystem(L"GameData");
		g_gameDataDiskFs->SetBaseDirectory(projectDir);
		HexEngine::g_pEnv->GetResourceSystem().AddFileSystem(g_gameDataDiskFs);
		LOG_INFO("No GameData.pkg next to the executable; loading game data from the project folder '%S' (dev run)",
			(projectDir / L"Data").wstring().c_str());
		return;
	}

	LOG_WARN("No GameData.pkg or Data/ directory found next to the executable. Game.dll resource lookups will fail.");
}

HexEngine::IGameExtension* LoadGameExtension()
{
	fs::path gameDllPath = fs::current_path() / fs::path(L"Game.dll");

	HMODULE gameDll = LoadLibraryW(gameDllPath.wstring().c_str());

	LOG_INFO("Loading game DLL from '%S'", gameDllPath.wstring().c_str());

	if (gameDll == nullptr)
	{
		LOG_CRIT("Could not load game DLL. Error: %d", GetLastError());
		return nullptr;
	}

	using tCreateGame = HexEngine::IGameExtension * (*)(HexEngine::IEnvironment* pEnv);
	tCreateGame CreateGame = (tCreateGame)GetProcAddress(gameDll, "CreateGame");

	if (!CreateGame)
	{
		LOG_CRIT("Could not find CreateGame function in Game.dll");
		return nullptr;
	}

	return CreateGame(HexEngine::g_pEnv);
}

int WinMain(
	HINSTANCE hInstance,
	HINSTANCE hPrevInstance,
	LPSTR     lpCmdLine,
	int       nShowCmd
)
{
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);

	// Run from the executable's own folder. Everything the game loads at startup
	// (EngineAssets.pkg, GameData.pkg / Data, Game.dll, Plugins) is resolved from
	// the working directory, which is wherever the game was STARTED from - a
	// shortcut, a debugger or a command prompt elsewhere found none of it.
	{
		wchar_t exePath[MAX_PATH * 4] = {};
		const DWORD len = GetModuleFileNameW(nullptr, exePath, (DWORD)(sizeof(exePath) / sizeof(exePath[0])));
		if (len > 0 && len < (DWORD)(sizeof(exePath) / sizeof(exePath[0])))
			SetCurrentDirectoryW(fs::path(exePath).parent_path().wstring().c_str());
	}

	// Intro splash: plays in its own topmost window on its own thread while the
	// engine and game load underneath it. Launcher only - the editor's play mode
	// never goes through here. -nosplash skips it.
	if (!Splash::IsDisabledByCommandLine())
		Splash::Start();

	// Get the desktop resolution
	int screenWidth, screenheight;
	HexEngine::Window::GetDesktopResolution(screenWidth, screenheight);

	

	// Initialise a game window for rendering
	//
	HexEngine::Window* mainWindow = HexEngine::Window::Create(0, 0, screenWidth, screenheight, HexEngine::DisplayMode::FullscreenBorderless, "A Hex Engine Game");

	// Create a new Game3DOptions instance
	//
	HexEngine::Game3DOptions environmentOpts;

	environmentOpts.window = mainWindow;
	environmentOpts.mountEngineAssetPackage = true;

	// Create a 3D Game environment
	//
	if (HexEngine::Game3DEnvironment::Create(environmentOpts) == nullptr)
	{
		Splash::Close(nullptr);

		HexEngine::Window::Destroy(mainWindow);

		HexEngine::DestroyEnvironment();

		// Add an error message here?
		return EXIT_FAILURE;
	}

	// Mount the game's data BEFORE the game extension's OnRegisterClasses /
	// OnLoadGameWorld runs so resource lookups it kicks off can resolve
	// against the package (or loose Data/ fallback) immediately.
	MountGameData();

	auto pGameExtension = LoadGameExtension();

	if (pGameExtension)
	{
		// mainWindow->SetTitle ...
		HexEngine::g_pEnv->AddGameExtension(pGameExtension);
		pGameExtension->OnRegisterClasses();
		pGameExtension->OnLoadGameWorld();

		// The world is loaded; let the intro finish (or be skipped) before the
		// game starts proper, so its menu / music don't begin under the splash.
		// The splash itself stays up until the first frames have presented.
		Splash::WaitUntilDone(mainWindow->GetHandle());

		// Spawn the player at the scene's Player Start (if any) before
		// OnCreateGame, mirroring the editor's GameIntegrator::RunGame. We move
		// the main camera's entity to the marker's transform; a game that
		// attaches a camera controller to the main camera in OnCreateGame then
		// begins play there, and can still override it.
		if (auto scene = HexEngine::g_pEnv->_sceneManager->GetCurrentScene().get(); scene != nullptr)
		{
			if (auto* cam = scene->GetMainCamera(); cam != nullptr && cam->GetEntity() != nullptr)
			{
				std::vector<HexEngine::PlayerStartComponent*> starts;
				if (scene->GetComponents<HexEngine::PlayerStartComponent>(starts) && !starts.empty())
				{
					HexEngine::PlayerStartComponent* chosen = starts.front();
					for (auto* s : starts) { if (s != nullptr && s->IsPrimary()) { chosen = s; break; } }
					if (chosen != nullptr && chosen->GetEntity() != nullptr)
					{
						cam->GetEntity()->SetPosition(chosen->GetEntity()->GetWorldTM().Translation());
						cam->GetEntity()->SetRotation(chosen->GetEntity()->GetRotation());
					}
				}
			}
		}

		HexEngine::g_pEnv->SetGameRunning(true);
		pGameExtension->OnCreateGame();
	}

	// Rebuild the PVS after game launch
	HexEngine::g_pEnv->_sceneManager->GetCurrentScene()->ForceRebuildPVS();

	// No game extension: nothing waited on the splash above.
	Splash::WaitUntilDone(mainWindow->GetHandle());

	// Keep the splash over the game window until it has presented a couple of
	// frames, so revealing it doesn't flash an unpainted window.
	int framesUntilSplashCloses = 2;

	//g_pEnv->_inputSystem->EnableRawInput(true);

	// Now that everything is created, enter the game loop
	//
	while (HexEngine::g_pEnv->IsRunning())
	{
		HexEngine::g_pEnv->Run();

		if (framesUntilSplashCloses > 0 && --framesUntilSplashCloses == 0)
			Splash::Close(mainWindow->GetHandle());
	}

	Splash::Close(nullptr);

	pGameExtension->OnStopGame();
	HexEngine::g_pEnv->SetGameRunning(false);

	HexEngine::Window::Destroy(mainWindow);

	// Finally, destroy the environment
	//
	HexEngine::DestroyEnvironment();

	// this will show as a leak, but its not
	return EXIT_SUCCESS;
}

	