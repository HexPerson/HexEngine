
#include "Streamline.hpp"

#include <sl_security.h>

namespace HexEngine { extern HEX_API HVar r_renderer; bool ShouldActivateBackend(GraphicsBackend, int); }

void LogCallback(sl::LogType type, const char* msg)
{
	LOG_DEBUG(msg);
}

// ---------------------------------------------------------------------------
// CUDA preflight.
//
// DLSS on D3D11 runs its kernels through CUDA: NGX initialises inside the first
// CreateSwapChain (via the Streamline interposer). When CUDA has no usable
// device, the NVIDIA stack does not fail that init - it takes an access
// violation in nvcuda64 and the app dies. So before Streamline is allowed to
// load, make sure CUDA can see a GPU.
//
// The classic way to end up with no CUDA device on a working NVIDIA card is a
// stale CUDA_VISIBLE_DEVICES (seen 2026-12-01: the variable still named a GPU
// that had been removed from the machine; CUDA stops reading the list at the
// first entry that doesn't exist, so the card that IS fitted became invisible).
// Entries naming GPUs that aren't installed are dropped for this process only
// (the user's setting is not touched); a list that keeps none is cleared.
// ---------------------------------------------------------------------------
namespace
{
	std::string TrimCopy(const std::string& s)
	{
		const size_t a = s.find_first_not_of(" \t");
		if (a == std::string::npos)
			return std::string();
		const size_t b = s.find_last_not_of(" \t");
		return s.substr(a, b - a + 1);
	}

	// Installed NVIDIA GPUs by NVML index -> UUID ("GPU-xxxxxxxx-..."). NVML
	// ignores CUDA_VISIBLE_DEVICES, so it sees the real hardware. Empty when
	// NVML isn't there (no NVIDIA driver).
	std::vector<std::string> InstalledGpuUuids()
	{
		std::vector<std::string> uuids;
		HMODULE nvml = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (nvml == nullptr)
			return uuids;
		using FnInit = int(__cdecl*)();
		using FnCount = int(__cdecl*)(unsigned int*);
		using FnHandle = int(__cdecl*)(unsigned int, void**);
		using FnUuid = int(__cdecl*)(void*, char*, unsigned int);
		using FnShutdown = int(__cdecl*)();
		auto init = reinterpret_cast<FnInit>(GetProcAddress(nvml, "nvmlInit_v2"));
		auto count = reinterpret_cast<FnCount>(GetProcAddress(nvml, "nvmlDeviceGetCount_v2"));
		auto handle = reinterpret_cast<FnHandle>(GetProcAddress(nvml, "nvmlDeviceGetHandleByIndex_v2"));
		auto uuid = reinterpret_cast<FnUuid>(GetProcAddress(nvml, "nvmlDeviceGetUUID"));
		auto shutdown = reinterpret_cast<FnShutdown>(GetProcAddress(nvml, "nvmlShutdown"));
		if (init != nullptr && count != nullptr && handle != nullptr && uuid != nullptr && init() == 0)
		{
			unsigned int n = 0;
			if (count(&n) == 0)
			{
				for (unsigned int i = 0; i < n; ++i)
				{
					void* dev = nullptr;
					char buf[96] = {};
					if (handle(i, &dev) == 0 && uuid(dev, buf, sizeof(buf)) == 0)
						uuids.emplace_back(buf);
				}
			}
			if (shutdown != nullptr)
				shutdown();
		}
		FreeLibrary(nvml);
		return uuids;
	}

	// Drop CUDA_VISIBLE_DEVICES entries that name GPUs which aren't installed.
	// Must run before anything in the process calls cuInit (it reads the
	// variable once).
	void SanitizeCudaVisibleDevices()
	{
		char raw[1024] = {};
		const DWORD len = GetEnvironmentVariableA("CUDA_VISIBLE_DEVICES", raw, sizeof(raw));
		if (len == 0 || len >= sizeof(raw))
			return;
		const std::vector<std::string> installed = InstalledGpuUuids();
		if (installed.empty())
			return;	// can't tell what's fitted: leave it alone

		std::vector<std::string> kept, dropped;
		std::string list(raw);
		size_t start = 0;
		while (start <= list.size())
		{
			size_t end = list.find(',', start);
			if (end == std::string::npos)
				end = list.size();
			const std::string entry = TrimCopy(list.substr(start, end - start));
			start = end + 1;
			if (entry.empty())
				continue;
			bool valid = false;
			if (entry.find_first_not_of("0123456789") == std::string::npos)
				valid = entry.size() < 6 && std::stoul(entry) < installed.size();	// an index
			else
				for (const auto& u : installed)	// a UUID (CUDA accepts a unique prefix)
					if (u.compare(0, entry.size(), entry) == 0)
						valid = true;
			(valid ? kept : dropped).push_back(entry);
		}
		if (dropped.empty())
			return;

		std::string rebuilt;
		for (const auto& k : kept)
			rebuilt += (rebuilt.empty() ? "" : ",") + k;
		std::string droppedText;
		for (const auto& d : dropped)
			droppedText += (droppedText.empty() ? "" : ", ") + d;
		if (rebuilt.empty())
		{
			SetEnvironmentVariableA("CUDA_VISIBLE_DEVICES", nullptr);
			LOG_WARN("CUDA_VISIBLE_DEVICES names no installed GPU (%s); ignoring it for this run. Remove or fix the variable "
				"(System Properties > Environment Variables) - other CUDA apps are affected too.", droppedText.c_str());
		}
		else
		{
			SetEnvironmentVariableA("CUDA_VISIBLE_DEVICES", rebuilt.c_str());
			LOG_WARN("CUDA_VISIBLE_DEVICES names GPUs that aren't installed (%s); using '%s' for this run. Fix the variable "
				"(System Properties > Environment Variables) - other CUDA apps are affected too.", droppedText.c_str(), rebuilt.c_str());
		}
	}

	// True when CUDA can see at least one device. `why` explains a false.
	bool CudaUsable(std::string& why)
	{
		HMODULE cuda = LoadLibraryExW(L"nvcuda.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (cuda == nullptr)
		{
			why = "nvcuda.dll not found (no NVIDIA driver)";
			return false;
		}
		using FnInit = int(__stdcall*)(unsigned int);
		using FnCount = int(__stdcall*)(int*);
		auto init = reinterpret_cast<FnInit>(GetProcAddress(cuda, "cuInit"));
		auto count = reinterpret_cast<FnCount>(GetProcAddress(cuda, "cuDeviceGetCount"));
		bool ok = false;
		if (init == nullptr || count == nullptr)
			why = "nvcuda.dll is missing cuInit / cuDeviceGetCount";
		else if (const int r = init(0); r != 0)
			why = "cuInit failed with CUDA error " + std::to_string(r) + (r == 100 ? " (no CUDA-capable device visible)" : "");
		else
		{
			int n = 0;
			if (count(&n) != 0 || n <= 0)
				why = "CUDA reports no devices";
			else
				ok = true;
		}
		// Deliberately not FreeLibrary'd: NGX uses the same nvcuda.dll later.
		return ok;
	}
}

bool Streamline::IsEnabled()
{
	// Backend re-check on each query. Create() runs at Game3DEnvironment line
	// 189 - BEFORE CreateGraphicsSystem at line 217 - so _graphicsDevice is
	// null at the time Create() looks at it and the original gate falls
	// through. By the time IsEnabled() is called from SceneRenderer the
	// device is up, so this is the actual chokepoint.
	if (!_enabled)
		return false;
	if (HexEngine::g_pEnv != nullptr && HexEngine::g_pEnv->_graphicsDevice != nullptr &&
		HexEngine::g_pEnv->_graphicsDevice->GetBackend() != HexEngine::GraphicsBackend::D3D11)
	{
		static bool warnedNonD3D11Backend = false;
		if (!warnedNonD3D11Backend)
		{
			LOG_WARN("HexEngine.StreamlinePlugin: disabled (active backend is not D3D11; per-backend port pending)");
			warnedNonD3D11Backend = true;
		}
		return false;
	}
	return true;
}

bool Streamline::Create()
{
	// Backend gate via the r_renderer cvar rather than _graphicsDevice (which
	// hasn't been created yet at this point - Game3DEnvironment runs
	// Streamline::Create at line 189, CreateGraphicsSystem at line 217). The
	// device-pointer check we had before was a no-op for exactly this reason
	// and `slInit` ran unconditionally, installing the interposer hooks. The
	// interposer then intercepted D3D12 calls (GetPrivateData with bad args)
	// and eventually caused DXGI_ERROR_DEVICE_REMOVED.
	if (!HexEngine::ShouldActivateBackend(HexEngine::GraphicsBackend::D3D11, HexEngine::r_renderer._val.i32))
	{
		LOG_WARN("HexEngine.StreamlinePlugin: r_renderer=%d selected a non-D3D11 backend; standing down (per-backend port pending).",
			HexEngine::r_renderer._val.i32);
		return false;
	}

	// Developer opt-out.
	{
		wchar_t env[8] = {};
		if (GetEnvironmentVariableW(L"HEXENGINE_STREAMLINE", env, 8) > 0 && env[0] == L'0')
		{
			LOG_WARN("HexEngine.StreamlinePlugin: disabled by HEXENGINE_STREAMLINE=0 (no DLSS this run)");
			return false;
		}
	}

	// DLSS needs a working CUDA device (see the preflight above): repair a
	// stale CUDA_VISIBLE_DEVICES for this process, then check. Without CUDA,
	// Streamline stays unloaded and the game runs on TAA / FSR instead of
	// crashing in the driver.
	SanitizeCudaVisibleDevices();
	{
		std::string why;
		if (!CudaUsable(why))
		{
			LOG_WARN("HexEngine.StreamlinePlugin: CUDA is unavailable (%s); DLSS needs it, so Streamline is not loaded this run.",
				why.c_str());
			return false;
		}
	}

	_dlssOptions.mode = (sl::DLSSMode)-1;

	auto binaryPath = HexEngine::g_pEnv->GetFileSystem().GetBinaryDirectory();

	auto interposerPath = (binaryPath / L"sl.interposer.dll").wstring();

	if (!sl::security::verifyEmbeddedSignature(interposerPath.c_str()))
	{
		LOG_WARN("Streamline interposer DLL not present or unsigned at '%S'; DLSS / NRD disabled this run", interposerPath.c_str());
		return false;
	}

	_interposerModule = LoadLibraryW(interposerPath.c_str());
	if (_interposerModule == nullptr)
	{
		LOG_WARN("LoadLibraryW failed for Streamline interposer (gle=%lu); DLSS / NRD disabled this run", GetLastError());
		return false;
	}

	// Map functions from SL and use them instead of standard DXGI/D3D12 API
	_importedFuncs._createFactory = reinterpret_cast<PFunCreateDXGIFactory>(GetProcAddress(_interposerModule, "CreateDXGIFactory"));
	_importedFuncs._createFactory1 = reinterpret_cast<PFunCreateDXGIFactory1>(GetProcAddress(_interposerModule, "CreateDXGIFactory1"));
	_importedFuncs._createFactory2 = reinterpret_cast<PFunCreateDXGIFactory2>(GetProcAddress(_interposerModule, "CreateDXGIFactory2"));
	_importedFuncs._getDebugInterface1 = reinterpret_cast<PFunDXGIGetDebugInterface1>(GetProcAddress(_interposerModule, "DXGIGetDebugInterface1"));
	_importedFuncs._d3d11CreateDevice = reinterpret_cast<PFunD3D11CreateDevice>(GetProcAddress(_interposerModule, "D3D11CreateDevice"));

	// The destination buffer's element count (MAX_PATH wide chars), NOT the
	// source's narrow-char length - the previous count derivation
	// (binaryPath.string().length() + 1) was the source byte count and bypassed
	// wcscpy_s's buffer-overflow check entirely for UTF-8 paths with multi-byte
	// chars.
	wchar_t binaryPathStr[MAX_PATH] = {};
	wcscpy_s(binaryPathStr, MAX_PATH, binaryPath.wstring().c_str());

	const wchar_t* binaryPathList[1] = {
		binaryPathStr
	};

	sl::Preferences pref;
#if defined(_DEBUG)
	pref.showConsole = true;
	pref.logLevel = sl::LogLevel::eDefault;
#else
	pref.showConsole = false;
	pref.logLevel = sl::LogLevel::eDefault;
#endif
	pref.pathsToPlugins = binaryPathList;
	pref.numPathsToPlugins = 1;
	pref.pathToLogsAndData = {};
	pref.logMessageCallback = LogCallback;
	pref.applicationId = 531313132;
	pref.renderAPI = sl::RenderAPI::eD3D11;
	pref.engine = sl::EngineType::eCustom;

	sl::Feature myFeatures[] = {
		//sl::kFeatureNRD,
		sl::kFeatureDLSS,
		sl::kFeatureDLSS_RR
	};
	pref.featuresToLoad = myFeatures;
	pref.numFeaturesToLoad = _countof(myFeatures);

	if (SL_FAILED(result, slInit(pref)))
	{
		LOG_WARN("slInit failed (code %d); DLSS / NRD disabled this run", result);
		FreeLibrary(_interposerModule);
		_interposerModule = nullptr;
		return false;
	}

	_enabled = true;

	return true;
}

void Streamline::Destroy()
{
	// Only call slShutdown when slInit actually succeeded; calling it against
	// an uninitialised SL state can crash inside the SDK on some driver
	// versions. _enabled is the same flag the Create-success path sets.
	if (_enabled)
	{
		slShutdown();
		_enabled = false;
	}
	if (_interposerModule != nullptr)
	{
		FreeLibrary(_interposerModule);
		_interposerModule = nullptr;
	}
}

HRESULT Streamline::D3D11CreateDevice(
	IDXGIAdapter* pAdapter,
	D3D_DRIVER_TYPE DriverType,
	HMODULE Software,
	UINT Flags,
	const D3D_FEATURE_LEVEL* pFeatureLevels,
	UINT FeatureLevels,
	UINT SDKVersion,
	ID3D11Device** ppDevice,
	D3D_FEATURE_LEVEL* pFeatureLevel,
	ID3D11DeviceContext** ppImmediateContext)
{
	if (!_enabled)
		return S_FALSE;

	auto result = _importedFuncs._d3d11CreateDevice(
		pAdapter,
		DriverType,
		Software,
		Flags, 
		pFeatureLevels,
		FeatureLevels,
		SDKVersion,
		ppDevice,
		pFeatureLevel,
		ppImmediateContext);

	if (result == S_OK)
	{
		//slSetD3DDevice(*ppDevice);
	}
	else
	{
		LOG_CRIT("Failed to create D3D device via Streamline");
	}

	return result;
}

HRESULT Streamline::CreateDXGIFactory1(REFIID riid, _COM_Outptr_ void** ppFactory)
{
	if (!_enabled)
		return S_FALSE;

	auto res = _importedFuncs._createFactory1(riid, ppFactory);

	if (res != S_OK)
		return res;

	IDXGIFactory1* pFactory = reinterpret_cast<IDXGIFactory1*>(*ppFactory);

	IDXGIAdapter* adapter = nullptr;
	uint32_t i = 0;
	while (pFactory->EnumAdapters(i, &adapter) != DXGI_ERROR_NOT_FOUND)
	{
		DXGI_ADAPTER_DESC desc{};
		if (SUCCEEDED(adapter->GetDesc(&desc)))
		{
			// Copy the LUID into a local with a stable address before handing a pointer to
			// Streamline. The original code pointed at desc.AdapterLuid directly which is
			// safe only as long as slIsFeatureSupported is synchronous; copying decouples
			// us from that assumption.
			LUID luid = desc.AdapterLuid;
			sl::AdapterInfo adapterInfo{};
			adapterInfo.deviceLUID = reinterpret_cast<uint8_t*>(&luid);
			adapterInfo.deviceLUIDSizeInBytes = sizeof(LUID);

			if (SL_FAILED(result, slIsFeatureSupported(sl::kFeatureDLSS, adapterInfo)))
			{
				LOG_WARN("DLSS Is NOT supported on adapter %s. Code: %d", desc.Description, result);
			}
			else
			{
				LOG_WARN("DLSS IS supported on adapter %s", desc.Description);
				_supportedFeatures |= HexEngine::StreamlineFeature::DLSS;
			}

			if (SL_FAILED(result, slIsFeatureSupported(sl::kFeatureNRD, adapterInfo)))
			{
				LOG_WARN("NRD Is NOT supported on adapter %s. Code: %d", desc.Description, result);
			}
			else
			{
				LOG_WARN("NRD IS supported on adapter %s", desc.Description);
				_supportedFeatures |= HexEngine::StreamlineFeature::NRD;
			}
		}

		// EnumAdapters returns an implicit-AddRef'd pointer; release it before next iteration.
		adapter->Release();
		adapter = nullptr;
		i++;
	}

	return res;
}

bool Streamline::QueryOptimalDLSSSettings(
	int32_t desiredWidth,
	int32_t desiredHeight,
	HexEngine::DLSSMode mode,
	int32_t& optimalWidth,
	int32_t& optimalHeight)
{
	sl::DLSSOptimalSettings dlssSettings;

	sl::DLSSOptions opts;
	memcpy(&opts, &_dlssOptions, sizeof(sl::DLSSOptions));

	// These are populated based on user selection in the UI
	opts.mode = (sl::DLSSMode)mode;
	opts.outputWidth = desiredWidth;    // e.g 1920;
	opts.outputHeight = desiredHeight; // e.g. 1080;
	opts.colorBuffersHDR = sl::Boolean::eTrue;



	// Now let's check what should our rendering resolution be
	if (SL_FAILED(result, slDLSSGetOptimalSettings(opts, dlssSettings)))
	{
		LOG_CRIT("Failed to get optimal DLSS settings");
		return false;
	}
	
	optimalWidth = dlssSettings.optimalRenderWidth;
	optimalHeight = dlssSettings.optimalRenderHeight;

	_renderExtent.width = optimalWidth;
	_renderExtent.height = optimalHeight;

	_outputExtent.width = desiredWidth;
	_outputExtent.height = desiredHeight;

	return true;
}

uint32_t Streamline::GetSupportedFeaturesMask()
{
	return _supportedFeatures;
}

void Streamline::SetDLSSOptions(float sharpness, bool hdr, bool autoExposure, HexEngine::DLSSMode mode, int32_t outputWidth, int32_t outputHeight)
{
	// Same mode AND same output size: nothing to do. The size has to count too:
	// a resolution change keeps the mode, and returning early left the NGX
	// feature built for the old output (3840x2160 -> 2560x1600 failed every
	// evaluate with 0xbad00005 "RenderSubrect outside min/max": black scene).
	const bool outputChanged = _dlssOptions.outputWidth != (uint32_t)outputWidth || _dlssOptions.outputHeight != (uint32_t)outputHeight;
	if (_dlssOptions.mode == (sl::DLSSMode)mode && !outputChanged)
		return;

	// A new output size needs a new DLSS feature: drop the old one so the next
	// evaluate creates it for this size (SL's documented resolution-change path).
	if (outputChanged && _dlssOptions.mode != sl::DLSSMode::eOff &&
		_dlssOptions.outputWidth != 0 && _dlssOptions.outputWidth != sl::INVALID_UINT)
	{
		LOG_INFO("DLSS output %ux%u -> %dx%d: recreating the DLSS feature",
			_dlssOptions.outputWidth, _dlssOptions.outputHeight, outputWidth, outputHeight);
		slFreeResources(sl::kFeatureDLSS, _viewport);
	}

	_dlssOptions.mode = (sl::DLSSMode)mode;
	_dlssOptions.sharpness = sharpness;
	_dlssOptions.colorBuffersHDR = hdr ? sl::Boolean::eTrue : sl::Boolean::eFalse; // assuming HDR pipeline
	_dlssOptions.useAutoExposure = autoExposure ? sl::Boolean::eTrue : sl::Boolean::eFalse; // autoexposure is not to be used if a proper exposure texture is available
	_dlssOptions.outputWidth = outputWidth;
	_dlssOptions.outputHeight = outputHeight;

	ApplyDLSSPresets();

	if (SL_FAILED(result, slDLSSSetOptions(_viewport, _dlssOptions)))
	{
		LOG_CRIT("Failed to set DLSS options");
	}

	if (mode == HexEngine::DLSSMode::Off)
	{
		slFreeResources(sl::kFeatureDLSS, _viewport);
	}
}

void Streamline::ApplyDLSSPresets()
{
	// Presets used to be forced to D (A for DLAA / ultra performance). D is the
	// "favours image stability" model: it keeps history the longest, so with a
	// still camera a walking NPC left a fading trail of itself over busy
	// textures (lawns). The DLL's own default (eDefault) is NVIDIA's current
	// recommendation for the shipped DLL - Preset E on 3.7, the improved
	// anti-ghosting model - and follows the DLL when it is upgraded.
	const sl::DLSSPreset preset = (_dlssPreset >= 1 && _dlssPreset <= 7)
		? (sl::DLSSPreset)((uint32_t)sl::DLSSPreset::ePresetA + (uint32_t)(_dlssPreset - 1))
		: sl::DLSSPreset::eDefault;
	_dlssOptions.dlaaPreset = preset;
	_dlssOptions.qualityPreset = preset;
	_dlssOptions.balancedPreset = preset;
	_dlssOptions.performancePreset = preset;
	_dlssOptions.ultraPerformancePreset = preset;
	_dlssOptions.ultraQualityPreset = preset;
}

void Streamline::SetDLSSPreset(int32_t preset)
{
	if (preset == _dlssPreset)
		return;
	_dlssPreset = preset;

	// Not running: the next SetDLSSOptions applies it.
	if (!_enabled || _dlssOptions.mode == sl::DLSSMode::eOff)
		return;

	ApplyDLSSPresets();
	LOG_INFO("DLSS preset -> %s", preset >= 1 && preset <= 7 ? std::string(1, (char)('A' + preset - 1)).c_str() : "DLL default");
	if (SL_FAILED(result, slDLSSSetOptions(_viewport, _dlssOptions)))
	{
		LOG_WARN("Failed to apply DLSS preset %d (Streamline result %d)", preset, (int32_t)result);
	}
}

void Streamline::PrepareFrameResources(void* colourIn, void* colourOut, void* motionVectors, void* depthBuffer, void* cmdList)
{
	// Prepare resources (assuming d3d11/d3d12 integration so leaving Vulkan view and device memory as null pointers)
	sl::Resource colorIn = { sl::ResourceType::eTex2d, colourIn, 0, 0, 0};
	sl::Resource colorOut = { sl::ResourceType::eTex2d, colourOut, 0, 0, 0 };
	sl::Resource depth = { sl::ResourceType::eTex2d, depthBuffer, 0, 0, 0 };
	sl::Resource mvec = { sl::ResourceType::eTex2d, motionVectors, 0, 0, 0 };
	//sl::Resource exposure = { sl::ResourceType::eTex2d, myExposureBuffer, nullptr, nullptr, nullptr };

	sl::ResourceTag colorInTag = sl::ResourceTag{ &colorIn, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eOnlyValidNow , &_renderExtent };
	sl::ResourceTag colorOutTag = sl::ResourceTag{ &colorOut, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eOnlyValidNow , &_outputExtent };
	sl::ResourceTag depthTag = sl::ResourceTag{ &depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eOnlyValidNow , &_renderExtent };
	sl::ResourceTag mvecTag = sl::ResourceTag{ &mvec, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eOnlyValidNow , &_renderExtent };
	//sl::ResourceTag exposureTag = sl::ResourceTag{ &exposure, sl::kBufferTypeExposure, sl::ResourceLifecycle::eOnlyValidNow, &my1x1Extent };

	// Tag in group
	sl::ResourceTag inputs[] = { colorInTag, colorOutTag, depthTag, mvecTag };
	slSetTag(_viewport, inputs, _countof(inputs), cmdList);
}

void Streamline::SetCommonConstants(const HexEngine::StreamlineConstants& constants)
{
	sl::Constants consts = {};

	// Motion vector scaling.
	//
	// CalcVelocity (Utils.shader) writes per-pixel velocity as a UV-space delta:
	//     (oldClipPos.xy / oldClipPos.w) * 0.5 + 0.5  -  (newClip.xy / newClip.w) * 0.5 + 0.5
	// so the values are already roughly in [-1, 1] across the screen. Streamline
	// expects mvecScale to bring the buffer into [-1, 1], which for our convention
	// means an identity scale on X.
	//
	// The Y sign is flipped because CalcVelocity skips the Y flip when going
	// NDC -> UV - the resulting Y component is in clip-Y-up space while DLSS
	// samples motion in screen-UV-Y-down. The NRD plugin documents the same
	// inversion (NRDInterface.cpp: motionVectorScale[1] = -1.0f).
	consts.mvecScale = { 1.0f, -1.0f };

	consts.cameraViewToClip = *(sl::float4x4*)&constants.cameraViewToClip.m[0][0];
	consts.clipToCameraView = *(sl::float4x4*)&constants.clipToCameraView.m[0][0];
	consts.clipToLensClip = *(sl::float4x4*)&constants.clipToLensClip.m[0][0];
	consts.clipToPrevClip = *(sl::float4x4*)&constants.clipToPrevClip.m[0][0];
	consts.prevClipToClip = *(sl::float4x4*)&constants.prevClipToClip.m[0][0];

	// Jitter offset units: Streamline (sl_consts.h) wants this in *pixel space*,
	// roughly [-0.5, 0.5]. TAA::GetJitterOffset divides by half-resolution and
	// returns NDC-space jitter; pre-converting here means at 1080p we were
	// sending ~0.0005 instead of ~0.5, so DLSS effectively saw "no jitter" and
	// could not resolve sub-pixel detail.
	//
	// Y sign matches the mvecScale rationale - clip-Y-up -> screen-UV-Y-down.
	const float halfW = static_cast<float>(_renderExtent.width)  * 0.5f;
	const float halfH = static_cast<float>(_renderExtent.height) * 0.5f;
	consts.jitterOffset.x =  constants.jitterOffset.x * halfW;
	consts.jitterOffset.y = -constants.jitterOffset.y * halfH;
	consts.cameraPinholeOffset = *(sl::float2*)&constants.cameraPinholeOffset.x;

	consts.cameraPos = *(sl::float3*)&constants.cameraPos.x;
	consts.cameraUp = *(sl::float3*)&constants.cameraUp.x;
	consts.cameraRight = *(sl::float3*)&constants.cameraRight.x;
	consts.cameraFwd = *(sl::float3*)&constants.cameraFwd.x;

	consts.cameraNear = constants.cameraNear;
	consts.cameraFar = constants.cameraFar;
	consts.cameraFOV = constants.cameraFOV;
	consts.cameraAspectRatio = constants.cameraAspectRatio;
	consts.motionVectorsInvalidValue = constants.motionVectorsInvalidValue;

	consts.depthInverted = constants.depthInverted ? sl::Boolean::eTrue : sl::Boolean::eFalse;
	consts.cameraMotionIncluded = constants.cameraMotionIncluded ? sl::Boolean::eTrue : sl::Boolean::eFalse;
	consts.motionVectors3D = constants.motionVectors3D ? sl::Boolean::eTrue : sl::Boolean::eFalse;
	consts.reset = constants.reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
	consts.orthographicProjection = constants.orthographicProjection ? sl::Boolean::eTrue : sl::Boolean::eFalse;
	consts.motionVectorsDilated = constants.motionVectorsDilated ? sl::Boolean::eTrue : sl::Boolean::eFalse;
	consts.motionVectorsJittered = constants.motionVectorsJittered ? sl::Boolean::eTrue : sl::Boolean::eFalse;

	consts.minRelativeLinearDepthObjectSeparation = constants.minRelativeLinearDepthObjectSeparation;

	// Frame token must exist before per-frame constants are submitted. The
	// renderer calls BeginFrame() to allocate one each frame; if a caller
	// hits SetCommonConstants without that ordering (e.g. uninitialised SL
	// state) the deref of _frameToken below would crash. Bail quietly.
	if (!_enabled || _frameToken == nullptr)
		return;

	if (SL_FAILED(result, slSetConstants(consts, *_frameToken, _viewport))) // constants are changing per frame so frame index is required
	{
		LOG_CRIT("Failed to set Streamline constants: %d", result);
	}
}

void Streamline::BeginFrame()
{
	slGetNewFrameToken(_frameToken, nullptr);
}

void Streamline::EvaluateFeature(HexEngine::StreamlineFeature feature, void* cmdList)
{
	sl::ViewportHandle view(_viewport);
	const sl::BaseStructure* inputs[] = { &view };

	/*if (SL_FAILED(result, slEvaluateFeature(sl::kFeatureDLSS_RR, *_frameToken, inputs, _countof(inputs), cmdList)))
	{
		LOG_CRIT("Failed to evaluate Streamline feature: %d", result);
	}*/

	if (SL_FAILED(result, slEvaluateFeature(sl::kFeatureDLSS, *_frameToken, inputs, _countof(inputs), cmdList)))
	{
		// Per-frame path: LOG_CRIT pops a modal message box, which would come
		// up every frame. Warn once per failure code instead.
		static int32_t s_lastLogged = 0;
		if ((int32_t)result != s_lastLogged)
		{
			s_lastLogged = (int32_t)result;
			LOG_WARN("DLSS evaluate failed (Streamline result %d); further failures with this code are not logged", (int32_t)result);
		}
	}
}