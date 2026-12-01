
#include "GameIntegrator.hpp"
#include "Editor.hpp"
#include "UI/EditorUI.hpp"
#include <HexEngine.Core\Entity\Component\PlayerStartComponent.hpp>
#include <HexEngine.Core\Entity\Component\RigidBody.hpp>
#include <HexEngine.Core\Environment\LogFile.hpp>
#include <HexEngine.Core\FileSystem\SceneSaveFile.hpp>
#include <HexEngine.Core\FileSystem\GameStateSave.hpp>

#include <array>
#include <chrono>
#include <deque>
#include <fstream>
#include <unordered_set>

namespace HexEditor
{
	constexpr auto GameReloadDebounce = std::chrono::milliseconds(400);

	std::wstring QuoteForCommandLine(const fs::path& path)
	{
		std::wstring quoted(1, L'"');
		quoted += path.wstring();
		quoted += L'"';
		return quoted;
	}

	class IGameBuildService
	{
	public:
		virtual ~IGameBuildService() = default;
		virtual bool Build(const fs::path& projectPath, const fs::path& projectBaseDir, const fs::path& msbuildPath, uint64_t& reloadGeneration) const = 0;
	};

	class MSBuildGameBuildService final : public IGameBuildService
	{
	public:
		bool Build(const fs::path& projectPath, const fs::path& projectBaseDir, const fs::path& msbuildPath, uint64_t& reloadGeneration) const override
		{
			const fs::path logPath = projectBaseDir / L"Build" / L"GameBuild.log";
			fs::create_directories(logPath.parent_path());

			SECURITY_ATTRIBUTES sa = {};
			sa.nLength = sizeof(sa);
			sa.bInheritHandle = TRUE;

			HANDLE logFile = CreateFileW(
				logPath.wstring().c_str(),
				GENERIC_WRITE,
				FILE_SHARE_READ | FILE_SHARE_WRITE,
				&sa,
				CREATE_ALWAYS,
				FILE_ATTRIBUTE_NORMAL,
				nullptr);
			if (logFile == INVALID_HANDLE_VALUE)
			{
				LOG_CRIT("Could not create game build log file '%S'. Error: %d", logPath.wstring().c_str(), GetLastError());
				return false;
			}

			const fs::path hotReloadDir = projectBaseDir / L"Build" / L"HotReload";
			fs::create_directories(hotReloadDir);

			// Pick a reload id strictly higher than any Game_XXXXXX.pdb already
			// on disk. The previous behaviour just used ++reloadGeneration (so
			// the first build of an editor session always wrote Game_000001.pdb),
			// which collides with any DLL currently loaded by the editor whose
			// PDB metadata still points at the previous session's Game_000001.pdb -
			// the linker can't overwrite a mapped PDB and bails with LNK1201.
			// Scanning the directory once before each build and starting above
			// the max guarantees the new PDB has no readers regardless of what
			// the editor currently has loaded.
			uint64_t maxExistingId = reloadGeneration;
			std::error_code scanEc;
			for (const auto& entry : fs::directory_iterator(hotReloadDir, scanEc))
			{
				if (scanEc)
					break;
				if (!entry.is_regular_file())
					continue;
				const auto filename = entry.path().filename().wstring();
				// Match both Game_NNNNNN.pdb and Game_Loaded_NNNNNN.dll - either
				// could be holding a previous-gen PDB mapping open.
				constexpr std::wstring_view kGamePrefix = L"Game_";
				if (filename.compare(0, kGamePrefix.size(), kGamePrefix) != 0)
					continue;
				// Find the trailing 6-digit number (last run of digits before the ext).
				const auto dotPos = filename.find_last_of(L'.');
				if (dotPos == std::wstring::npos)
					continue;
				size_t digitsEnd = dotPos;
				size_t digitsBegin = digitsEnd;
				while (digitsBegin > 0 && filename[digitsBegin - 1] >= L'0' && filename[digitsBegin - 1] <= L'9')
					--digitsBegin;
				if (digitsBegin == digitsEnd)
					continue;
				try
				{
					const uint64_t n = std::stoull(std::wstring(filename.substr(digitsBegin, digitsEnd - digitsBegin)));
					maxExistingId = std::max(maxExistingId, n);
				}
				catch (...)
				{
				}
			}

			reloadGeneration = maxExistingId + 1;
			const auto reloadId = reloadGeneration;
			const fs::path pdbPath = hotReloadDir / std::format(L"Game_{:06}.pdb", reloadId);
			const fs::path overridePropsPath = hotReloadDir / std::format(L"HotReload_{:06}.props", reloadId);
			{
				std::wofstream overrideProps(overridePropsPath);
				if (!overrideProps)
				{
					CloseHandle(logFile);
					LOG_CRIT("Could not create hot reload MSBuild overrides file '%S'", overridePropsPath.wstring().c_str());
					return false;
				}

				overrideProps
					<< LR"(<?xml version="1.0" encoding="utf-8"?>)" << L"\n"
					<< LR"(<Project ToolsVersion="Current" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">)" << L"\n"
					<< LR"(  <ItemDefinitionGroup>)" << L"\n"
					<< LR"(    <Link>)" << L"\n"
					<< L"      <ProgramDatabaseFile>" << pdbPath.wstring() << L"</ProgramDatabaseFile>" << L"\n"
					<< LR"(      <LinkIncremental>false</LinkIncremental>)" << L"\n"
					<< LR"(    </Link>)" << L"\n"
					<< LR"(  </ItemDefinitionGroup>)" << L"\n"
					<< LR"(</Project>)" << L"\n";
			}

			const wchar_t* buildConfiguration =
#ifdef _DEBUG
				L"Debug";
#else
				L"Release";
#endif

			std::wstring commandLine = std::format(
				L"{} {} /t:Build /p:Configuration={} /p:Platform=x64 /p:ForceImportAfterCppProps={} /m /nologo /verbosity:minimal",
				QuoteForCommandLine(msbuildPath),
				QuoteForCommandLine(projectPath),
				buildConfiguration,
				QuoteForCommandLine(overridePropsPath));

			STARTUPINFOW si = {};
			si.cb = sizeof(si);
			si.dwFlags = STARTF_USESTDHANDLES;
			si.hStdOutput = logFile;
			si.hStdError = logFile;
			si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

			PROCESS_INFORMATION pi = {};
			std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
			mutableCommand.push_back(L'\0');

			LOG_INFO("Building game code with command: %S", commandLine.c_str());
			LOG_INFO("Writing game build log to '%S'", logPath.wstring().c_str());

			if (!CreateProcessW(
				nullptr,
				mutableCommand.data(),
				nullptr,
				nullptr,
				TRUE,
				CREATE_NO_WINDOW,
				nullptr,
				projectPath.parent_path().wstring().c_str(),
				&si,
				&pi))
			{
				const auto error = GetLastError();
				CloseHandle(logFile);
				LOG_CRIT("Could not start MSBuild. Error: %d", error);
				return false;
			}

			WaitForSingleObject(pi.hProcess, INFINITE);

			DWORD exitCode = 1;
			GetExitCodeProcess(pi.hProcess, &exitCode);
			CloseHandle(pi.hThread);
			CloseHandle(pi.hProcess);
			CloseHandle(logFile);

			if (exitCode != 0)
			{
				std::ifstream logStream(logPath);
				if (logStream)
				{
					std::deque<std::string> tail;
					std::string line;
					while (std::getline(logStream, line))
					{
						if (!line.empty())
						{
							tail.push_back(line);
							if (tail.size() > 12)
								tail.pop_front();
						}
					}

					for (const auto& tailLine : tail)
					{
						LOG_WARN("MSBuild: %s", tailLine.c_str());
					}
				}

				// A compile error is routine, not critical: LOG_CRIT pops a modal
				// "Critical Error" box that stalls whatever thread built (the main
				// thread for watcher reloads, the bridge's build thread for agents).
				// The errors are already in the log/console above and in GameBuild.log.
				LOG_WARN("Game code build failed with exit code %d. See '%S'", exitCode, logPath.wstring().c_str());
				return false;
			}

			LOG_INFO("Game code build finished successfully");
			return true;
		}
	};

	GameIntegrator::~GameIntegrator()
	{
		UnloadGame();
	}

	void GameIntegrator::Update()
	{
		bool shouldReload = false;
		{
			std::scoped_lock lock(_reloadMutex);
			if (_autoReloadEnabled && _reloadRequested && !_isReloading && (std::chrono::steady_clock::now() - _lastCodeChange) >= GameReloadDebounce)
			{
				_reloadRequested = false;
				_isReloading = true;
				shouldReload = true;
			}
		}

		if (!shouldReload)
			return;

		HotReloadGame();

		std::scoped_lock lock(_reloadMutex);
		_isReloading = false;
	}

	bool GameIntegrator::LoadGame()
	{
		EnsureCodeWatcher();

		if (_gameDll && _gameExtension)
		{
			if (!_runtimeFS)
			{
				_runtimeFS = new HexEngine::FileSystem(L"RuntimeGameData");
				_runtimeFS->SetBaseDirectory(g_pEditor->_projectFS->GetBaseDirectory() / L"Build");
			}

			return true;
		}

		const fs::path builtGameDllPath = g_pEditor->_projectFS->GetBaseDirectory() / L"Build" / L"Game.dll";

		if (!fs::exists(builtGameDllPath))
		{
			LOG_INFO("Building game DLL as it was not found");

			if (!BuildGame(_lastBuildProjectFileName))
			{
				LOG_CRIT("Could not build the game before loading '%S'", builtGameDllPath.wstring().c_str());
				return false;
			}

			LOG_INFO("Game DLL was successfully built");
		}

		if (!fs::exists(builtGameDllPath))
		{
			LOG_CRIT("Built game DLL was not found at '%S'", builtGameDllPath.wstring().c_str());
			return false;
		}

		if (!_runtimeFS)
		{
			_runtimeFS = new HexEngine::FileSystem(L"RuntimeGameData");
			_runtimeFS->SetBaseDirectory(g_pEditor->_projectFS->GetBaseDirectory() / L"Build");
		}

		_loadedGameDllPath = StageRuntimeGameDllCopy(builtGameDllPath);
		if (_loadedGameDllPath.empty())
		{
			LOG_CRIT("Could not stage a hot reload copy of '%S'", builtGameDllPath.wstring().c_str());
			SAFE_DELETE(_runtimeFS);
			return false;
		}

		LOG_INFO("Loading game DLL from '%S'", _loadedGameDllPath.wstring().c_str());
		_gameDll = LoadLibraryW(_loadedGameDllPath.wstring().c_str());

		if (_gameDll == nullptr)
		{
			LOG_CRIT("Could not load game DLL. Error: %d", GetLastError());
			SAFE_DELETE(_runtimeFS);
			return false;
		}

		using tCreateGame = HexEngine::IGameExtension * (*)();
		auto CreateGame = reinterpret_cast<tCreateGame>(GetProcAddress(_gameDll, "CreateGame"));
		if (!CreateGame)
		{
			LOG_CRIT("Could not find CreateGame function in Game.dll");
			UnloadGame();
			return false;
		}

		_gameExtension = CreateGame();
		if (!_gameExtension)
		{
			LOG_CRIT("Could not create IGameExtension, something is probably wrong in the game code!");
			UnloadGame();
			return false;
		}

		_gameExtension->OnRegisterClasses();
		_state = GameTestState::Loaded;

		// Hot reload: put back the game components stashed by UnloadGame(true),
		// now built from the new module's factories.
		RestoreGameComponents();
		return true;
	}

	bool GameIntegrator::BuildGame(const std::wstring& projectFileName)
	{
		_buildProjectPath = ResolveBuildProjectPath(projectFileName);
		if (_buildProjectPath.empty())
		{
			LOG_CRIT("Could not locate a Visual Studio solution or project to build in the project Code directory");
			return false;
		}

		_lastBuildProjectFileName = projectFileName;

		auto msbuildPath = FindMSBuildExecutable();
		if (msbuildPath.empty())
		{
			LOG_CRIT("Could not locate MSBuild.exe");
			return false;
		}

		MSBuildGameBuildService buildService;
		return buildService.Build(_buildProjectPath, g_pEditor->_projectFS->GetBaseDirectory(), msbuildPath, _reloadGeneration);
	}

	bool GameIntegrator::PackageAssets(bool compress, const fs::path& outputPkg)
	{
		if (g_pEditor == nullptr || g_pEditor->_projectFS == nullptr)
		{
			LOG_CRIT("Cannot package assets: editor project is not open.");
			return false;
		}

		const fs::path projectBaseDir = g_pEditor->_projectFS->GetBaseDirectory();
		const fs::path dataDir = projectBaseDir / L"Data";
		if (!fs::exists(dataDir) || !fs::is_directory(dataDir))
		{
			LOG_CRIT("Cannot package assets: project Data directory does not exist at '%S'.", dataDir.wstring().c_str());
			return false;
		}

		const fs::path resolvedOutput = outputPkg.empty()
			? (projectBaseDir / L"Build" / L"Data" / L"AssetPackages" / L"GameData.pkg")
			: outputPkg;
		std::error_code ec;
		fs::create_directories(resolvedOutput.parent_path(), ec);

		// Locate the AssetPacker executable. The editor exe and the asset packer
		// exe are both built into the engine's output bin directory next to
		// HexEngine.Launcher.exe / HexEngine.Editor.exe; look there first.
		wchar_t exeBuf[MAX_PATH] = {};
		GetModuleFileNameW(nullptr, exeBuf, MAX_PATH);
		const fs::path editorExeDir = fs::path(exeBuf).parent_path();
		const fs::path packerExe = editorExeDir / L"HexEngine.AssetPacker.exe";
		if (!fs::exists(packerExe))
		{
			LOG_CRIT("Cannot package assets: HexEngine.AssetPacker.exe not found next to the editor at '%S'.", packerExe.wstring().c_str());
			return false;
		}

		const fs::path logPath = projectBaseDir / L"Build" / L"AssetPack.log";
		fs::create_directories(logPath.parent_path(), ec);

		SECURITY_ATTRIBUTES sa = {};
		sa.nLength = sizeof(sa);
		sa.bInheritHandle = TRUE;

		HANDLE logFile = CreateFileW(
			logPath.wstring().c_str(),
			GENERIC_WRITE,
			FILE_SHARE_READ | FILE_SHARE_WRITE,
			&sa,
			CREATE_ALWAYS,
			FILE_ATTRIBUTE_NORMAL,
			nullptr);
		if (logFile == INVALID_HANDLE_VALUE)
		{
			LOG_CRIT("Could not create asset pack log file '%S'. Error: %d", logPath.wstring().c_str(), GetLastError());
			return false;
		}

		// cxxopts needs `-C true` / `-C false` explicitly; the AssetPacker's
		// compression flag is `cxxopts::value<bool>()` without an implicit
		// value, so we always pass it explicitly.
		std::wstring commandLine = std::format(
			L"{} -I {} -O {} -C {}",
			QuoteForCommandLine(packerExe),
			QuoteForCommandLine(dataDir),
			QuoteForCommandLine(resolvedOutput),
			compress ? L"true" : L"false");

		STARTUPINFOW si = {};
		si.cb = sizeof(si);
		si.dwFlags = STARTF_USESTDHANDLES;
		si.hStdOutput = logFile;
		si.hStdError = logFile;
		si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

		PROCESS_INFORMATION pi = {};
		std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
		mutableCommand.push_back(L'\0');

		LOG_INFO("Packaging game assets with command: %S", commandLine.c_str());
		LOG_INFO("Writing asset pack log to '%S'", logPath.wstring().c_str());

		// Inherit the editor's cwd rather than parking the child in editorExeDir.
		// The two diverge in source builds: the editor exe sits in
		// <repo>/Source/HexEngine/x64/Debug/ while its working directory is
		// the run-from layout under <repo>/Bin/x64/Debug/ which is the only
		// place a Plugins/ folder actually exists. AssetPacker's
		// HeadlessEnvironment::Create resolves "Plugins" relative to cwd
		// (via fs::current_path()), so parking it next to the editor exe
		// made plugin discovery silently find nothing - which is what
		// reported "ICompressionProvider001 not found" on export.
		if (!CreateProcessW(
			nullptr,
			mutableCommand.data(),
			nullptr,
			nullptr,
			TRUE,
			CREATE_NO_WINDOW,
			nullptr,
			nullptr,
			&si,
			&pi))
		{
			const auto error = GetLastError();
			CloseHandle(logFile);
			LOG_CRIT("Could not start AssetPacker. Error: %d", error);
			return false;
		}

		WaitForSingleObject(pi.hProcess, INFINITE);

		DWORD exitCode = 1;
		GetExitCodeProcess(pi.hProcess, &exitCode);
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
		CloseHandle(logFile);

		if (exitCode != 0)
		{
			// Tail the log on failure so the user sees the AssetPacker error in
			// the editor console without having to dig out a file.
			std::ifstream logStream(logPath);
			if (logStream)
			{
				std::deque<std::string> tail;
				std::string line;
				while (std::getline(logStream, line))
				{
					if (!line.empty())
					{
						tail.push_back(line);
						if (tail.size() > 12)
							tail.pop_front();
					}
				}

				for (const auto& tailLine : tail)
					LOG_WARN("AssetPacker: %s", tailLine.c_str());
			}

			LOG_CRIT("AssetPacker failed with exit code %d. See '%S'", exitCode, logPath.wstring().c_str());
			return false;
		}

		if (!fs::exists(resolvedOutput))
		{
			LOG_CRIT("AssetPacker reported success but '%S' does not exist", resolvedOutput.wstring().c_str());
			return false;
		}

		LOG_INFO("Asset package written to '%S'", resolvedOutput.wstring().c_str());

		// An exported build ships GameData.pkg only: the launcher mounts the pkg
		// and never reads loose files beside it. Older game project templates
		// xcopy'd the whole project Data/ into Build/Data/ on every build, so
		// flag any leftovers (anything but AssetPackages/) rather than shipping
		// a second, unused copy of the game's data. Not deleted automatically.
		if (outputPkg.empty())
		{
			const fs::path buildDataDir = resolvedOutput.parent_path().parent_path();
			std::wstring stale;
			for (fs::directory_iterator it(buildDataDir, ec), end; !ec && it != end; it.increment(ec))
			{
				const std::wstring name = it->path().filename().wstring();
				if (_wcsicmp(name.c_str(), L"AssetPackages") == 0)
					continue;
				stale += (stale.empty() ? L"" : L", ") + name;
			}

			if (!stale.empty())
			{
				LOG_WARN("Build output '%S' still holds loose game data (%S) from an older post-build copy. "
					"The exported game only reads Data/AssetPackages/GameData.pkg; delete these to avoid shipping a duplicate.",
					buildDataDir.wstring().c_str(), stale.c_str());
			}
		}

		return true;
	}

	bool GameIntegrator::DeployEngineBinaries(const fs::path& destDir)
	{
		std::error_code ec;
		fs::create_directories(destDir, ec);
		if (ec)
		{
			LOG_CRIT("DeployEngineBinaries: could not create destination '%S': %s",
				destDir.wstring().c_str(), ec.message().c_str());
			return false;
		}

		// Resolve the editor's currently-loaded Core.dll via its module handle
		// rather than guessing a path. The post-build copy from
		// Source/HexEngine/x64/Debug -> Bin/x64/Debug can silently fail if the
		// editor had Bin's Core.dll locked at link time, leaving Bin stale even
		// though the editor itself is running on the fresh source-built copy.
		// GetModuleFileNameW on the live handle gives us the actual bits the
		// editor is using.
		HMODULE coreModule = GetModuleHandleW(L"HexEngine.Core.dll");
		if (coreModule == nullptr)
		{
			LOG_CRIT("DeployEngineBinaries: HexEngine.Core.dll module handle not found in this process");
			return false;
		}

		wchar_t coreModuleBuf[MAX_PATH] = {};
		if (GetModuleFileNameW(coreModule, coreModuleBuf, MAX_PATH) == 0)
		{
			LOG_CRIT("DeployEngineBinaries: GetModuleFileName for Core.dll failed (error %d)", GetLastError());
			return false;
		}

		const fs::path coreSrcPath = coreModuleBuf;
		const fs::path coreDstPath = destDir / L"HexEngine.Core.dll";

		auto copyFileWithLog = [](const fs::path& src, const fs::path& dst) -> bool
		{
			std::error_code copyEc;
			fs::create_directories(dst.parent_path(), copyEc);
			fs::copy_file(src, dst, fs::copy_options::overwrite_existing, copyEc);
			if (copyEc)
			{
				LOG_CRIT("DeployEngineBinaries: copy '%S' -> '%S' failed: %s",
					src.wstring().c_str(), dst.wstring().c_str(), copyEc.message().c_str());
				return false;
			}
			LOG_INFO("DeployEngineBinaries: copied '%S' -> '%S'",
				src.filename().wstring().c_str(), dst.wstring().c_str());
			return true;
		};

		bool ok = true;

		// Core.dll - required.
		ok &= copyFileWithLog(coreSrcPath, coreDstPath);

		// Plugins: enumerate <editorCwd>/Plugins/ and copy every .dll there into
		// <destDir>/Plugins/. The launcher's PluginSystem loads plugins from
		// cwd/Plugins/ (cwd = launcher folder), so the destination layout mirrors
		// the editor's source layout one-for-one.
		const fs::path pluginsSrcDir = fs::current_path() / L"Plugins";
		const fs::path pluginsDstDir = destDir / L"Plugins";

		if (fs::exists(pluginsSrcDir) && fs::is_directory(pluginsSrcDir))
		{
			fs::create_directories(pluginsDstDir, ec);
			if (ec)
			{
				LOG_CRIT("DeployEngineBinaries: could not create Plugins/ at '%S': %s",
					pluginsDstDir.wstring().c_str(), ec.message().c_str());
				ok = false;
			}
			else
			{
				std::error_code iterEc;
				for (const auto& entry : fs::directory_iterator(pluginsSrcDir, iterEc))
				{
					if (iterEc)
						break;
					if (!entry.is_regular_file())
						continue;
					if (entry.path().extension() != L".dll")
						continue;

					ok &= copyFileWithLog(entry.path(), pluginsDstDir / entry.path().filename());
				}
			}
		}
		else
		{
			LOG_WARN("DeployEngineBinaries: editor cwd has no Plugins/ directory at '%S' - "
				"shipped launcher may not have any plugins available.",
				pluginsSrcDir.wstring().c_str());
		}

		// EngineAssets.pkg - optional but typically required for shaders /
		// engine textures / built-in materials. Skip silently if not present
		// (some dev configs use loose Data/ instead of the .pkg).
		const fs::path engineAssetsSrc = fs::current_path() / L"Data" / L"AssetPackages" / L"EngineAssets.pkg";
		const fs::path engineAssetsDst = destDir / L"Data" / L"AssetPackages" / L"EngineAssets.pkg";
		if (fs::exists(engineAssetsSrc))
		{
			ok &= copyFileWithLog(engineAssetsSrc, engineAssetsDst);

			// The package's integrity sidecar has to travel with it. A package
			// copied without it kept whatever .hashmanifest an EARLIER export
			// left in the destination - a different hash - and the shipped game
			// refused to load its engine assets (VerifyPackageIntegrity false).
			fs::path manifestSrc = engineAssetsSrc;
			manifestSrc += L".hashmanifest";
			fs::path manifestDst = engineAssetsDst;
			manifestDst += L".hashmanifest";
			std::error_code ec;
			if (fs::exists(manifestSrc, ec))
			{
				ok &= copyFileWithLog(manifestSrc, manifestDst);
			}
			else if (fs::exists(manifestDst, ec))
			{
				// Source is unsigned: a leftover sidecar would describe some
				// other package, so drop it (an unsigned package still loads).
				fs::remove(manifestDst, ec);
				LOG_WARN("DeployEngineBinaries: EngineAssets.pkg has no .hashmanifest; removed the stale one at '%S'",
					manifestDst.wstring().c_str());
			}
		}
		else
		{
			LOG_INFO("DeployEngineBinaries: no EngineAssets.pkg at '%S' (dev loose-Data mode?). Skipped.",
				engineAssetsSrc.wstring().c_str());
		}

		// Braces required - LOG_* macros expand to `if(env){body}` and a
		// bare if/else around them dangles the else onto the inner if.
		if (ok)
		{
			LOG_INFO("DeployEngineBinaries: engine binaries deployed to '%S'", destDir.wstring().c_str());
		}
		else
		{
			LOG_WARN("DeployEngineBinaries: deployment to '%S' had errors - shipped launcher may not run cleanly.", destDir.wstring().c_str());
		}

		return ok;
	}

	bool GameIntegrator::RunGame()
	{
		if ((!_gameExtension || !_runtimeFS || !_gameDll) && !LoadGame())
			return false;

		if (_state == GameTestState::Started)
			return true;

		HexEngine::g_pEnv->GetResourceSystem().AddFileSystem(_runtimeFS);
		HexEngine::g_pEnv->AddGameExtension(_gameExtension);
		HexEngine::g_pEnv->SetEditorMode(false);
		HexEngine::g_pEnv->_sceneManager->GetCurrentScene()->AddEntityListener(this);

		// make a backup of the main camera for restoring after the game stops
		auto* runScene = HexEngine::g_pEnv->_sceneManager->GetCurrentScene().get();
		_origMainCamera = runScene->GetMainCamera();

		// Snapshot all authored transforms before play mutates anything, so StopGame
		// can put the scene back exactly as it was.
		SnapshotSceneState();

		// Spawn the player at the Player Start, if the scene has one. We move the
		// MAIN CAMERA's entity to the marker's transform BEFORE OnCreateGame, so
		// a game that simply attaches a camera controller to the main camera
		// begins play at the Player Start with the authored facing. Running
		// before OnCreateGame (rather than after) means it's a sensible default
		// the game can still override with bespoke spawn logic. Restored to the
		// editor camera by StopGame via _origMainCamera.
		if (runScene != nullptr && _origMainCamera != nullptr && _origMainCamera->GetEntity() != nullptr)
		{
			std::vector<HexEngine::PlayerStartComponent*> starts;
			if (runScene->GetComponents<HexEngine::PlayerStartComponent>(starts) && !starts.empty())
			{
				// Prefer a start flagged primary; fall back to the first found.
				HexEngine::PlayerStartComponent* chosen = starts.front();
				for (auto* s : starts)
				{
					if (s != nullptr && s->IsPrimary()) { chosen = s; break; }
				}

				if (chosen != nullptr && chosen->GetEntity() != nullptr)
				{
					HexEngine::Entity* startEnt = chosen->GetEntity();
					HexEngine::Entity* camEnt   = _origMainCamera->GetEntity();
					const auto spawnPos = startEnt->GetWorldTM().Translation();
					camEnt->SetPosition(spawnPos);
					camEnt->SetRotation(startEnt->GetRotation());

					// The player transform has interpolation enabled (the camera controller
					// turns it on), so GetWorldTM keeps returning the pre-spawn interpolated
					// position until an interpolation tick runs. That matters because the
					// character controller is (re)built from the entity's world matrix during
					// OnCreateGame below - if the matrix is still stale the capsule spawns at
					// the old location and the player ends up under/away from the map. Snap
					// the interpolation so the world matrix is authoritative right now.
					if (auto* tf = camEnt->GetComponent<HexEngine::Transform>(); tf != nullptr)
						tf->SnapInterpolation();

					// If a physics body/controller already exists (built at scene load rather
					// than in OnCreateGame), teleport it explicitly - SnapInterpolation only
					// fixes what the transform reports, not an already-placed capsule.
					if (auto* rb = camEnt->GetComponent<HexEngine::RigidBody>(); rb != nullptr && rb->GetIRigidBody() != nullptr)
						rb->GetIRigidBody()->UpdatePosePosition(spawnPos);
				}
			}
		}

		HexEngine::g_pEnv->SetGameRunning(true);
		_gameExtension->OnCreateGame();

		_state = GameTestState::Started;
		return true;
	}

	bool GameIntegrator::StopGame()
	{
		if (_state != GameTestState::Started || !_gameExtension)
			return false;

		if (_runtimeFS)
		{
			HexEngine::g_pEnv->GetResourceSystem().RemoveFileSystem(_runtimeFS);
			delete _runtimeFS;
			_runtimeFS = nullptr;
		}

		auto* teardownScene = HexEngine::g_pEnv->_sceneManager->GetCurrentScene().get();
		teardownScene->RemoveEntityListener(this);

		// Destroy the entities spawned during play. Snapshot their ids FIRST: the
		// listener is already removed (so freed entities won't be pruned from the
		// list), and DestroyEntity cascades to children — which may themselves be in
		// this list — so iterating the raw pointers would dereference a dangling entry
		// (use-after-free in the log). Look each up by id and skip any the cascade
		// already removed.
		std::vector<HexEngine::EntityId> tempIds;
		tempIds.reserve(_tempEntitiesCreated.size());
		for (auto* tempEnt : _tempEntitiesCreated)
			if (tempEnt != nullptr)
				tempIds.push_back(tempEnt->GetId());
		_tempEntitiesCreated.clear();

		if (teardownScene != nullptr)
		{
			for (const HexEngine::EntityId id : tempIds)
			{
				if (HexEngine::Entity* tempEnt = teardownScene->TryGetEntity(id))
					teardownScene->DestroyEntity(tempEnt);
			}
		}

		_gameExtension->OnStopGame();
		HexEngine::g_pEnv->SetGameRunning(false);
		// The game's save baseline and Esc claim belong to this play session.
		HexEngine::GameStateSave::ClearBaseline();
		HexEngine::g_pEnv->_inputSystem->SetGameOwnsEscape(false);

		// Restore the whole scene to its authored state first (undoes door swings,
		// physics displacement, the camera spawn move, any runtime field changes,
		// re-creates entities destroyed during play). The load override reuses the
		// existing entities, so _origMainCamera stays valid across this.
		RestoreSceneState();

		// Then make sure the editor camera is the active one (restore may have
		// re-applied the authored main-camera designation; this keeps it explicit).
		HexEngine::g_pEnv->_sceneManager->GetCurrentScene()->SetMainCamera(_origMainCamera);

		HexEngine::g_pEnv->_sceneManager->GetCurrentScene()->ForceRebuildPVS();

		HexEngine::g_pEnv->SetEditorMode(true);
		HexEngine::g_pEnv->_inputSystem->SetMouseLockMode(HexEngine::MouseLockMode::Free);
		HexEngine::g_pEnv->RemoveGameExtension(_gameExtension);

		_state = GameTestState::Stopped;
		return true;
	}

	void GameIntegrator::SnapshotSceneState()
	{
		_playSnapshotPath.clear();

		auto scene = HexEngine::g_pEnv->_sceneManager->GetCurrentScene();
		if (!scene)
			return;

		std::error_code ec;
		const fs::path path = fs::temp_directory_path(ec) / L"HexEngine_PlayModeSnapshot.hscene";
		if (ec)
		{
			LOG_WARN("Play-mode snapshot: no temp dir; scene won't be restored on stop.");
			return;
		}

		// Full serialised snapshot of the scene via the normal save codec.
		const auto saveStart = std::chrono::steady_clock::now();
		HexEngine::SceneSaveFile save(path, std::ios::out | std::ios::trunc, scene);
		if (save.Save())
			_playSnapshotPath = path;
		else
			LOG_WARN("Play-mode snapshot save failed; scene won't be restored on stop.");
		LOG_INFO("Play-mode snapshot: saved in %.0f ms", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - saveStart).count());
	}

	void GameIntegrator::RestoreSceneState()
	{
		if (_playSnapshotPath.empty())
			return;

		auto scene = HexEngine::g_pEnv->_sceneManager->GetCurrentScene();
		if (scene)
		{
			// Load() renames the scene to the snapshot file's stem - preserve the
			// real name across the restore.
			const auto sceneName = scene->GetName();

			const auto restoreStart = std::chrono::steady_clock::now();
			double compareMs = 0.0;
			HexEngine::SceneSaveFile load(_playSnapshotPath, std::ios::in, scene);

			// Restore into entities that still exist (keeps editor-held pointers -
			// selection, gizmo target, _origMainCamera - valid); only recreate ones
			// that were destroyed during play. The deserialize passes are idempotent
			// per component, so reusing an entity restores it in place.
			load.SetLoadOverride(
				[&compareMs](json& data, const std::string& name, HexEngine::Scene* s, HexEngine::SceneSaveFile* f) -> HexEngine::Entity*
				{
					if (auto* existing = s->GetEntityByName(name); existing != nullptr)
					{
						// Entity::Deserialize only ORs saved flags in, so a flag play SET
						// (DoNotRender on an agent hidden at work / in a car) survived the
						// stop - and a scene save afterwards baked hidden residents, cars
						// and bone attachments into the level. Clear the authored bits the
						// snapshot doesn't have; Deserialize ORs the rest back.
						if (auto f = data.find("flags"); f != data.end() && f->is_number_integer())
						{
							using HexEngine::EntityFlags;
							const EntityFlags kAuthored = EntityFlags::DoNotSave | EntityFlags::DoNotBlockNavMesh |
								EntityFlags::DoNotRender | EntityFlags::ExcludeFromHLOD | EntityFlags::DoNotPickInEditor |
								EntityFlags::DoNotCastShadows;
							const EntityFlags snap = static_cast<EntityFlags>(f->get<int32_t>());
							const EntityFlags drop = existing->GetFlags() & kAuthored & ~snap;
							if (drop != EntityFlags::None)
								existing->ClearFlags(drop);
						}

						const auto compareStart = std::chrono::steady_clock::now();
						struct AddElapsed { double& ms; std::chrono::steady_clock::time_point t; ~AddElapsed() { ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); } } addElapsed{ compareMs, compareStart };
						// Only re-deserialise components that play actually changed.
						// Deserialising an unchanged component is not free and not
						// always harmless: the volumetric terrain tore down and
						// recooked every chunk collider (a ~6 s stall on stop, and
						// bodies resting on it fell through while the ground was
						// gone). Transform is always restored; bodies are teleported
						// to it below. Entity::Deserialize never removes components
						// that are absent from the data.
						auto comps = data.find("components");
						if (comps != data.end() && comps->is_array())
						{
							json changed = json::array();
							for (auto& snap : *comps)
							{
								const std::string compName = snap.value("name", std::string());
								HexEngine::BaseComponent* current =
									compName.empty() || compName == "Transform" ? nullptr : existing->GetComponentByClassName(compName);
								if (current != nullptr)
								{
									json now = json::object();
									now["name"] = compName;
									current->Serialize(now, f);
									if (now == snap)
										continue;
								}
								changed.push_back(snap);
							}
							*comps = std::move(changed);
						}
						return existing;
					}
					return HexEngine::Entity::LoadFromFile(data, name, s, f);
				});

			load.Load(scene);
			const double loadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - restoreStart).count();

			scene->SetName(sceneName);

			// The restore deserialises transforms with the NoNotify setters, so no
			// TransformChanged reaches RigidBody: a dynamic or kinematic body kept
			// its play-time pose and wrote it straight back (a bike that fell stayed
			// fallen, a door opened in play stayed open). Move every body to its
			// restored transform explicitly.
			std::vector<HexEngine::EntityId> ids;
			scene->GetLiveEntityIds(ids);
			for (const HexEngine::EntityId& id : ids)
			{
				if (HexEngine::Entity* e = scene->TryGetEntity(id); e != nullptr && !e->IsPendingDeletion())
				{
					if (auto* body = e->GetComponent<HexEngine::RigidBody>(); body != nullptr)
						body->TeleportToTransform();
				}
			}
			LOG_INFO("Play-mode restore: %.0f ms (load %.0f ms, of which change detection %.0f ms)",
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - restoreStart).count(), loadMs, compareMs);
		}

		std::error_code ec;
		fs::remove(_playSnapshotPath, ec);
		_playSnapshotPath.clear();
	}

	GameTestState GameIntegrator::GetState() const
	{
		return _state;
	}

	void GameIntegrator::OnAddEntity(HexEngine::Entity* entity)
	{
		_tempEntitiesCreated.push_back(entity);
	}

	void GameIntegrator::OnRemoveEntity(HexEngine::Entity* entity)
	{
		_tempEntitiesCreated.erase(std::remove(_tempEntitiesCreated.begin(), _tempEntitiesCreated.end(), entity), _tempEntitiesCreated.end());
	}

	void GameIntegrator::EnsureCodeWatcher()
	{
		if (_isWatchingCode || !g_pEditor || !g_pEditor->_projectFS)
			return;

		_codeDirectory = g_pEditor->_projectFS->GetBaseDirectory() / L"Code";
		if (!fs::is_directory(_codeDirectory))
			return;

		_isWatchingCode = g_pEditor->_projectFS->CreateChangeNotifier(
			_codeDirectory,
			std::bind(&GameIntegrator::OnCodeFileChangeEvent, this, std::placeholders::_1, std::placeholders::_2));
	}

	void GameIntegrator::OnCodeFileChangeEvent(const HexEngine::DirectoryWatchInfo& info, const HexEngine::FileChangeActionMap& actionMap)
	{
		for (const auto& action : actionMap)
		{
			for (const auto& fileInfo : action.second)
			{
				if (!IsWatchedCodeFile(fileInfo.path) || IsIntermediateCodePath(fileInfo.path))
					continue;

				std::scoped_lock lock(_reloadMutex);
				_reloadRequested = true;
				_lastCodeChange = std::chrono::steady_clock::now();
				LOG_INFO("Queued hot reload for game code change: %S", fileInfo.path.wstring().c_str());
				return;
			}
		}
	}

	bool GameIntegrator::HotReloadGame()
	{
		if (_gameDll == nullptr && _gameExtension == nullptr)
			return false;

		// Build BEFORE unloading: the loaded module is a staged copy
		// (Build/HotReload/Game_Loaded_N.dll), so Build/Game.dll can be rebuilt
		// under it - and a compile error then leaves the old game fully working
		// instead of unloaded.
		if (!BuildGame(_lastBuildProjectFileName))
			return false;

		const bool wasStarted = (_state == GameTestState::Started);
		if (wasStarted)
			StopGame();

		if (!UnloadGame(true))
			return false;

		if (!LoadGame())
			return false;

		if (wasStarted)
			return RunGame();

		return true;
	}

	bool GameIntegrator::BuildGameExclusive(std::string& error)
	{
		const auto buildStart = std::chrono::steady_clock::now();
		{
			std::scoped_lock lock(_reloadMutex);
			if (_isReloading)
			{
				error = "a game build or hot reload is already running";
				return false;
			}
			_isReloading = true;
		}

		const bool ok = BuildGame(_lastBuildProjectFileName);

		{
			std::scoped_lock lock(_reloadMutex);
			_isReloading = false;
			// Code changes the watcher queued before this build started are in it;
			// don't rebuild for them again.
			if (_reloadRequested && _lastCodeChange <= buildStart)
				_reloadRequested = false;
		}

		if (!ok)
			error = "the game build failed (see Build/GameBuild.log)";
		return ok;
	}

	bool GameIntegrator::ReloadBuiltGame(std::string& error)
	{
		{
			std::scoped_lock lock(_reloadMutex);
			if (_isReloading)
			{
				error = "a game build or hot reload is running";
				return false;
			}
		}

		const bool wasStarted = (_state == GameTestState::Started);
		if ((_gameDll != nullptr || _gameExtension != nullptr) && !UnloadGame(true))
		{
			error = "unloading the previous game module failed";
			return false;
		}
		if (!LoadGame())
		{
			error = "loading Build/Game.dll failed (see engine logs)";
			return false;
		}
		if (wasStarted && !RunGame())
		{
			error = "the new game module loaded, but play mode did not restart";
			return false;
		}
		return true;
	}

	bool GameIntegrator::UnloadGame(bool preserveSceneComponents)
	{
		if (_state == GameTestState::Started)
			StopGame();

		if (_gameDll != nullptr)
		{
			// Everything below runs game code, so it must happen while the module
			// is still mapped: serialising/destroying its components, deleting
			// inspector widgets whose callbacks were built in it, and destroying
			// the registry's std::function factories it created.
			if (preserveSceneComponents)
				StashGameComponents();

			if (g_pUIManager != nullptr)
			{
				if (auto* inspector = g_pUIManager->GetInspector(); inspector != nullptr)
				{
					auto* inspected = inspector->GetInspectingEntity();
					inspector->InspectEntity(nullptr);
					if (inspected != nullptr)
						inspector->RequestForcedRefresh(inspected);   // rebuilt next frame, from the new module
				}
			}
			HexEngine::g_pEnv->GetUIManager().FlushPendingDeletions();
		}

		if (_runtimeFS)
		{
			delete _runtimeFS;
			_runtimeFS = nullptr;
		}

		if (_gameExtension)
		{
			using tDestroyGame = void (*)(HexEngine::IGameExtension*);
			auto DestroyGame = reinterpret_cast<tDestroyGame>(GetProcAddress(_gameDll, "DestroyGame"));
			if (DestroyGame)
				DestroyGame(_gameExtension);
			else
				delete _gameExtension;

			_gameExtension = nullptr;
		}

		if (_gameDll)
		{
			HexEngine::g_pEnv->_classRegistry->ReleaseModuleClasses(_gameDll);
			FreeLibrary(_gameDll);
			_gameDll = nullptr;
		}

		if (!_loadedGameDllPath.empty())
		{
			std::error_code ec;
			fs::remove(_loadedGameDllPath, ec);
			_loadedGameDllPath.clear();
		}

		_state = GameTestState::None;
		return true;
	}

	void GameIntegrator::StashGameComponents()
	{
		if (_gameDll == nullptr)
			return;

		const auto names = HexEngine::g_pEnv->_classRegistry->GetModuleClassNames(_gameDll);
		if (names.empty())
			return;
		const std::unordered_set<std::string> gameClasses(names.begin(), names.end());

		std::error_code ec;
		const fs::path codecPath = fs::temp_directory_path(ec) / L"HexEngine_HotReloadComponents.json";
		HexEngine::JsonFile codec(codecPath, std::ios::out | std::ios::trunc);

		int32_t stashed = 0;
		for (const auto& scene : HexEngine::g_pEnv->_sceneManager->GetAllScenes())
		{
			if (!scene)
				continue;
			std::vector<HexEngine::EntityId> ids;
			scene->GetLiveEntityIds(ids);
			for (const HexEngine::EntityId& id : ids)
			{
				HexEngine::Entity* e = scene->TryGetEntity(id);
				if (e == nullptr || e->IsPendingDeletion())
					continue;
				for (HexEngine::BaseComponent* comp : e->GetAllComponents())
				{
					if (comp == nullptr || gameClasses.find(comp->GetComponentName()) == gameClasses.end())
						continue;
					StashedGameComponent entry;
					entry.scene = scene;
					entry.entity = id;
					entry.entityName = e->GetName();
					entry.data = json::object();
					entry.data["name"] = comp->GetComponentName();
					comp->Serialize(entry.data, &codec);
					_stashedGameComponents.push_back(std::move(entry));
					e->RemoveComponent(comp);
					++stashed;
				}
			}
		}
		fs::remove(codecPath, ec);
		LOG_INFO("Hot reload: stashed %d game components (%d game classes)", stashed, (int32_t)gameClasses.size());
	}

	void GameIntegrator::RestoreGameComponents()
	{
		if (_stashedGameComponents.empty())
			return;

		std::error_code ec;
		const fs::path codecPath = fs::temp_directory_path(ec) / L"HexEngine_HotReloadComponents.json";
		HexEngine::JsonFile codec(codecPath, std::ios::out | std::ios::trunc);

		int32_t restored = 0, lost = 0;
		for (auto& entry : _stashedGameComponents)
		{
			auto scene = entry.scene.lock();
			HexEngine::Entity* e = scene ? scene->TryGetEntity(entry.entity) : nullptr;
			if (e == nullptr || e->IsPendingDeletion() || e->GetName() != entry.entityName)
			{
				++lost;
				continue;
			}
			const std::string name = entry.data.value("name", std::string());
			auto* cls = HexEngine::g_pEnv->_classRegistry->Find(name);
			if (cls == nullptr || !cls->newInstanceFn)
			{
				LOG_WARN("Hot reload: the new game module no longer registers '%s'; dropped it from '%s'", name.c_str(), entry.entityName.c_str());
				++lost;
				continue;
			}
			HexEngine::BaseComponent* comp = e->AddComponent(cls->newInstanceFn(e));
			if (comp == nullptr)
			{
				++lost;
				continue;
			}
			comp->Deserialize(entry.data, &codec);
			++restored;
		}
		_stashedGameComponents.clear();
		fs::remove(codecPath, ec);
		LOG_INFO("Hot reload: restored %d game components (%d lost)", restored, lost);
	}

	fs::path GameIntegrator::StageRuntimeGameDllCopy(const fs::path& sourceDllPath)
	{
		if (!fs::exists(sourceDllPath))
			return {};

		const fs::path hotReloadDir = sourceDllPath.parent_path() / L"HotReload";
		std::error_code ec;
		fs::create_directories(hotReloadDir, ec);
		if (ec)
			return {};

		const fs::path stagedDllPath = hotReloadDir / std::format(L"Game_Loaded_{:06}.dll", _reloadGeneration);
		fs::copy_file(sourceDllPath, stagedDllPath, fs::copy_options::overwrite_existing, ec);
		if (ec)
			return {};

		return stagedDllPath;
	}

	fs::path GameIntegrator::ResolveBuildProjectPath(const std::wstring& projectFileName) const
	{
		if (!g_pEditor || !g_pEditor->_projectFS)
			return {};

		const fs::path codeDir = g_pEditor->_projectFS->GetBaseDirectory() / L"Code";
		if (!fs::is_directory(codeDir))
			return {};

		if (!projectFileName.empty())
		{
			fs::path directPath = codeDir / projectFileName;
			if (fs::exists(directPath))
				return directPath;
		}

		for (const auto& entry : fs::directory_iterator(codeDir))
		{
			if (entry.path().extension() == L".sln")
				return entry.path();
		}

		for (const auto& entry : fs::recursive_directory_iterator(codeDir))
		{
			if (entry.path().extension() == L".vcxproj")
				return entry.path();
		}

		return {};
	}

	namespace
	{
		// Ask the Visual Studio Installer's vswhere.exe for the newest MSBuild
		// (any edition, any install location, Build Tools included). Returns an
		// empty path if vswhere is absent or finds nothing.
		fs::path FindMSBuildViaVsWhere()
		{
			wchar_t programFilesX86[MAX_PATH] = {};
			if (GetEnvironmentVariableW(L"ProgramFiles(x86)", programFilesX86, MAX_PATH) == 0)
				return {};
			const fs::path vswhere = fs::path(programFilesX86) / L"Microsoft Visual Studio/Installer/vswhere.exe";
			std::error_code ec;
			if (!fs::exists(vswhere, ec))
				return {};

			SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
			HANDLE readPipe = nullptr, writePipe = nullptr;
			if (!CreatePipe(&readPipe, &writePipe, &sa, 0))
				return {};
			SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

			std::wstring cmd = L"\"" + vswhere.wstring() +
				L"\" -latest -products * -requires Microsoft.Component.MSBuild -find MSBuild\\**\\Bin\\MSBuild.exe";
			STARTUPINFOW si = { sizeof(si) };
			si.dwFlags = STARTF_USESTDHANDLES;
			si.hStdOutput = writePipe;
			si.hStdError = writePipe;
			PROCESS_INFORMATION pi = {};
			const BOOL started = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
			CloseHandle(writePipe);
			if (!started)
			{
				CloseHandle(readPipe);
				return {};
			}

			std::string output;
			char buffer[512];
			DWORD bytesRead = 0;
			while (ReadFile(readPipe, buffer, sizeof(buffer), &bytesRead, nullptr) && bytesRead > 0)
				output.append(buffer, bytesRead);
			WaitForSingleObject(pi.hProcess, 10000);
			CloseHandle(pi.hProcess);
			CloseHandle(pi.hThread);
			CloseHandle(readPipe);

			// First non-empty line is the newest match.
			std::istringstream lines(output);
			std::string line;
			while (std::getline(lines, line))
			{
				while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
					line.pop_back();
				if (!line.empty() && fs::exists(fs::path(line), ec))
					return fs::path(line);
			}
			return {};
		}
	}

	fs::path GameIntegrator::FindMSBuildExecutable() const
	{
		// vswhere first: it knows every edition and install location, including
		// Build Tools (which lives under Program Files (x86)) and newer VS
		// versions. The fixed paths remain as a fallback for machines where the
		// installer isn't present.
		if (fs::path found = FindMSBuildViaVsWhere(); !found.empty())
			return found;

		static const std::array<fs::path, 5> candidates = {
			fs::path(L"C:/Program Files/Microsoft Visual Studio/2022/Enterprise/MSBuild/Current/Bin/MSBuild.exe"),
			fs::path(L"C:/Program Files/Microsoft Visual Studio/2022/Professional/MSBuild/Current/Bin/MSBuild.exe"),
			fs::path(L"C:/Program Files/Microsoft Visual Studio/2022/Community/MSBuild/Current/Bin/MSBuild.exe"),
			fs::path(L"C:/Program Files/Microsoft Visual Studio/2022/BuildTools/MSBuild/Current/Bin/MSBuild.exe"),
			fs::path(L"C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/MSBuild/Current/Bin/MSBuild.exe")
		};

		for (const auto& candidate : candidates)
		{
			if (fs::exists(candidate))
				return candidate;
		}

		return {};
	}

	bool GameIntegrator::IsWatchedCodeFile(const fs::path& path)
	{
		const auto ext = path.extension().wstring();
		return ext == L".cpp" || ext == L".cxx" || ext == L".cc" || ext == L".h" || ext == L".hpp" || ext == L".inl";
	}

	bool GameIntegrator::IsIntermediateCodePath(const fs::path& path)
	{
		std::wstring lowered = path.wstring();
		std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](wchar_t c) { return static_cast<wchar_t>(::towlower(c)); });
		return lowered.find(L"\\x64\\") != std::wstring::npos
			|| lowered.find(L"\\win32\\") != std::wstring::npos
			|| lowered.find(L"\\.vs\\") != std::wstring::npos
			|| lowered.find(L"\\build\\") != std::wstring::npos;
	}
}
