

#include "GraphicsDeviceD3D11.hpp"
#include "FormatsD3D11.hpp"
#include "Texture3D.hpp"
#include "Shader.hpp"
// After the project headers: dxgidebug.h pulls in windows.h, and placed first
// its min/max macros break std::max below.
#include <dxgidebug.h>
#include <HexEngine.Core/HexEngine.hpp>
#include <HexEngine.Core/Entity/Component/Transform.hpp>
#include <HexEngine.Core/Entity/Component/DirectionalLight.hpp>
#include <HexEngine.Core/Entity/Component/PointLight.hpp>
#include <HexEngine.Core/Entity/Component/SpotLight.hpp>
#include <HexEngine.Core/Graphics/IStreamlineProvider.hpp>

#include <DirectXTex\DirectXTex.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")

HexEngine::HVar r_vsync("r_vsync", "The type of V-Sync to use. 0 = Off, 1 = Full, 2 = Half", 0, 0, 2);
HexEngine::HVar r_hdrOutput("r_hdrOutput", "Enable HDR scRGB output when supported by the active display", true, false, true);

/*GraphicsSystemD3D11::GraphicsSystemD3D11() :
	_device(nullptr),
	_deviceContext(nullptr),
	_featureLevelSupported(D3D_FEATURE_LEVEL_1_0_CORE),
	_swapChain(nullptr),
	_renderTargetView(nullptr)
{}*/

const int32_t MsaaLevel = 1;

namespace
{
	DXGI_FORMAT GetPresentationFormat(bool hdrOutputActive)
	{
		return hdrOutputActive ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
	}

	bool IsHdrOutputColorSpace(DXGI_COLOR_SPACE_TYPE colorSpace)
	{
		switch (colorSpace)
		{
		case DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020:
		case DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020:
			return true;
		default:
			return false;
		}
	}

	struct DisplayHdrInfo
	{
		bool hdrSupported = false;
		float maxLuminance = 0.0f;  // peak nits the display can hit, from IDXGIOutput6::GetDesc1
	};

	DisplayHdrInfo QueryDisplayHdrInfo(IDXGIAdapter* adapter, HWND hwnd)
	{
		DisplayHdrInfo info;
		if (!adapter || !hwnd)
			return info;

		const HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
		if (!monitor)
			return info;

		for (UINT outputIndex = 0;; ++outputIndex)
		{
			IDXGIOutput* output = nullptr;
			const HRESULT hr = adapter->EnumOutputs(outputIndex, &output);
			if (hr == DXGI_ERROR_NOT_FOUND)
				break;
			if (FAILED(hr) || !output)
				break;

			DXGI_OUTPUT_DESC outputDesc = {};
			const bool isMatchingOutput = SUCCEEDED(output->GetDesc(&outputDesc)) && outputDesc.Monitor == monitor;
			if (!isMatchingOutput)
			{
				SAFE_RELEASE(output);
				continue;
			}

			IDXGIOutput6* output6 = nullptr;
			if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput6), reinterpret_cast<void**>(&output6))) && output6)
			{
				DXGI_OUTPUT_DESC1 outputDesc1 = {};
				if (SUCCEEDED(output6->GetDesc1(&outputDesc1)))
				{
					info.hdrSupported = IsHdrOutputColorSpace(outputDesc1.ColorSpace) && outputDesc1.MaxLuminance > 0.0f;
					info.maxLuminance = outputDesc1.MaxLuminance;
				}
			}

			SAFE_RELEASE(output6);
			SAFE_RELEASE(output);
			return info;
		}

		return info;
	}

	// Backwards-compat thin wrapper - keeps the existing AttachToWindow
	// callsite readable. Callers that need MaxLuminance use the struct directly.
	bool WindowSupportsHDR(IDXGIAdapter* adapter, HWND hwnd)
	{
		return QueryDisplayHdrInfo(adapter, hwnd).hdrSupported;
	}

	void ConfigureSwapChainColorSpace(IDXGISwapChain* swapchain, bool hdrOutputActive)
	{
		if (!swapchain)
			return;

		IDXGISwapChain3* swapchain3 = nullptr;
		if (FAILED(swapchain->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&swapchain3))) || !swapchain3)
			return;

		const DXGI_COLOR_SPACE_TYPE targetColorSpace = hdrOutputActive
			? DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709
			: DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;

		UINT colorSpaceSupport = 0;
		if (SUCCEEDED(swapchain3->CheckColorSpaceSupport(targetColorSpace, &colorSpaceSupport))
			&& (colorSpaceSupport & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT))
		{
			swapchain3->SetColorSpace1(targetColorSpace);
		}

		SAFE_RELEASE(swapchain3);
	}
}

bool GraphicsDeviceD3D11::Create()
{
	//g_pEnv->_commandManager->RegisterVar(&r_vsync);

	g_pGraphics = this;

	UINT createDeviceFlags = 0;

#ifdef _DEBUG
	// OPT-IN, not automatic. For months this flag was a silent no-op because
	// the machine lacked the Windows "Graphics Tools" optional feature - the
	// day that feature was installed (for a DXGI diagnosis), every Debug
	// session silently became a fully-validated run: <20 fps across every
	// scene with CPU and GPU both near idle (per-call validation overhead is
	// wait-shaped, it doesn't peg anything), plus break-on-severity turning
	// routine validation warnings into unattended process kills. Set
	// HEXENGINE_D3D_DEBUG=1 to arm the layer when actually chasing a D3D bug.
	{
		char dbgEnv[8] = {};
		if (GetEnvironmentVariableA("HEXENGINE_D3D_DEBUG", dbgEnv, sizeof(dbgEnv)) > 0 && dbgEnv[0] == '1')
			createDeviceFlags |= D3D11_CREATE_DEVICE_DEBUG;
	}
#endif
	D3D_FEATURE_LEVEL featureLevels[] =
	{
		//D3D_FEATURE_LEVEL_11_1,
		D3D_FEATURE_LEVEL_11_0,
		D3D_FEATURE_LEVEL_10_1,
		D3D_FEATURE_LEVEL_10_0,
	};

	UINT numFeatureLevels = ARRAYSIZE(featureLevels);

	HRESULT hr;

	if (HexEngine::g_pEnv->_streamlineProvider && HexEngine::g_pEnv->_streamlineProvider->IsEnabled())
	{
		hr = HexEngine::g_pEnv->_streamlineProvider->D3D11CreateDevice(
			nullptr,
			D3D_DRIVER_TYPE_HARDWARE,
			nullptr,
			createDeviceFlags,
			featureLevels,
			numFeatureLevels,
			D3D11_SDK_VERSION,
			&_device,
			&_featureLevelSupported,
			&_deviceContext);
	}
	else
	{
		hr = D3D11CreateDevice(
			nullptr,
			D3D_DRIVER_TYPE_HARDWARE,
			nullptr,
			createDeviceFlags,
			featureLevels,
			numFeatureLevels,
			D3D11_SDK_VERSION,
			&_device,
			&_featureLevelSupported,
			&_deviceContext);
	}

	if (FAILED(hr))
	{
		LOG_CRIT("D3D11CreateDevice failed: 0x%X", hr);
		return false;
	}

	if (CreateFactory() == false)
	{
		LOG_CRIT("CreateFactory() failed");
		return false;
	}

#ifdef _DEBUG
	ID3D11Debug* d3dDebug = nullptr;
	if (SUCCEEDED(_device->QueryInterface(__uuidof(ID3D11Debug), (void**)&d3dDebug)))
	{
		ID3D11InfoQueue* d3dInfoQueue = nullptr;
		if (SUCCEEDED(d3dDebug->QueryInterface(__uuidof(ID3D11InfoQueue), (void**)&d3dInfoQueue)))
		{
			// CORRUPTION only. Break-on-WARNING killed the process on routine
			// validation chatter (e.g. SSR's intentionally-unbound voxel SRVs
			// when GI is off) the moment the debug layer became real - outside
			// a debugger, the break is an unhandled RaiseException and the app
			// just dies (crash dumps 30/07: 00:22, 11:18, 11:44). Errors and
			// warnings still land in the info queue for the failure-path drain.
			d3dInfoQueue->SetBreakOnSeverity(D3D11_MESSAGE_SEVERITY_CORRUPTION, true);
			d3dInfoQueue->SetBreakOnSeverity(D3D11_MESSAGE_SEVERITY_ERROR, false);
			d3dInfoQueue->SetBreakOnSeverity(D3D11_MESSAGE_SEVERITY_WARNING, false);


			D3D11_MESSAGE_ID hide[] =
			{
			D3D11_MESSAGE_ID_SETPRIVATEDATA_CHANGINGPARAMS,
			D3D11_MESSAGE_ID_DEVICE_DRAW_RENDERTARGETVIEW_NOT_SET,
			D3D11_MESSAGE_ID_DEVICE_DRAW_VIEW_DIMENSION_MISMATCH,
			// Add more message IDs here as needed
			};

			D3D11_INFO_QUEUE_FILTER filter = {};
			filter.DenyList.NumIDs = _countof(hide);
			filter.DenyList.pIDList = hide;
			d3dInfoQueue->AddStorageFilterEntries(&filter);
			d3dInfoQueue->Release();
		}
		d3dDebug->Release();
	}
#endif

	_engineConstantBuffers[(uint32_t)HexEngine::EngineConstantBuffer::PerFrameBuffer] = CreateConstantBuffer(sizeof(HexEngine::PerFrameConstantBuffer));
	_engineConstantBuffers[(uint32_t)HexEngine::EngineConstantBuffer::PerObjectBuffer] = CreateConstantBuffer(sizeof(HexEngine::PerObjectBuffer));
	_engineConstantBuffers[(uint32_t)HexEngine::EngineConstantBuffer::PerShadowCasterBuffer] = CreateConstantBuffer(sizeof(HexEngine::PerShadowCasterBuffer));
	_engineConstantBuffers[(uint32_t)HexEngine::EngineConstantBuffer::PerAnimationBuffer] = CreateConstantBuffer(sizeof(HexEngine::PerAnimationBuffer));

	_textureLoader = new TextureImporter;

	_states = new dx::CommonStates(_device);

	return true;
}

bool GraphicsDeviceD3D11::CreateFactory()
{


	//_dxgiFactory->EnumAdapters()

	HRESULT hr = _device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&_dxgiDevice));
	if (FAILED(hr))
	{
		LOG_CRIT("Could not obtain IDXGIDevice interface (0x%X)", hr);
		return false;
	}

	hr = _dxgiDevice->GetAdapter(&_dxgiAdapter);

	if (FAILED(hr))
	{
		LOG_CRIT("Could not obtain IDXGIAdapter interface (0x%X)", hr);
		return false;
	}

	if (HexEngine::g_pEnv->_streamlineProvider && HexEngine::g_pEnv->_streamlineProvider->IsEnabled())
	{
		CHECK_HR(HexEngine::g_pEnv->_streamlineProvider->CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&_dxgiFactory)));
	}
	else
	{
		CHECK_HR(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&_dxgiFactory)));
	}

	//hr = _dxgiAdapter->GetParent(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&_dxgiFactory));

	if (FAILED(hr))
	{
		LOG_CRIT("Could not obtain IDXGIFactory1 (0x%X)", hr);
		return false;
	}

	hr = _dxgiAdapter->EnumOutputs(0, &_dxgiOutput);

	if (FAILED(hr))
	{
		LOG_CRIT("Could not obtain IDXGIOutput (0x%X)", hr);
		return false;
	}

	return true;
}

bool GraphicsDeviceD3D11::GetSupportedDisplayModes(std::vector<HexEngine::ScreenDisplayMode>& modes)
{
	uint32_t numModes = 0;

	// Get the number of modes that fit the DXGI_FORMAT_R8G8B8A8_UNORM display format for the adapter output (monitor).
	HRESULT hr = _dxgiOutput->GetDisplayModeList(DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_ENUM_MODES_INTERLACED, &numModes, NULL);

	if (FAILED(hr))
	{
		return false;
	}

	if (numModes <= 0)
	{
		LOG_DEBUG("The graphicss device reports no supported display modes!");
		return false;
	}

	DXGI_MODE_DESC* supportedModes = new DXGI_MODE_DESC[numModes];

	hr = _dxgiOutput->GetDisplayModeList(DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_ENUM_MODES_INTERLACED, &numModes, supportedModes);

	if (FAILED(hr))
	{
		delete[] supportedModes;
		return false;
	}

	for (uint32_t i = 0; i < numModes; ++i)
	{
		HexEngine::ScreenDisplayMode mode;

		mode.width = supportedModes[i].Width;
		mode.height = supportedModes[i].Height;
		mode.refresh.numerator = supportedModes[i].RefreshRate.Numerator;
		mode.refresh.denominator = supportedModes[i].RefreshRate.Denominator;

		modes.push_back(mode);
	}

	_supportedScreenDisplayModes = modes;

	delete[] supportedModes;

	return modes.size() > 0;
}

void GraphicsDeviceD3D11::Destroy()
{
	SAFE_DELETE(_states);

	for (int i = 0; i < (int32_t)HexEngine::EngineConstantBuffer::NumEngineConstantBuffers; ++i)
	{
		SAFE_DELETE(_engineConstantBuffers[i]);
	}

	SAFE_RELEASE(_subtractivetBlendState);
	SAFE_RELEASE(_additivePreserveAlphaBlendState);
	SAFE_RELEASE(_transparencyPreserveAlphaBlendState);
	SAFE_RELEASE(_multiplicativeBlendState);
	SAFE_RELEASE(_velocityMrtSubtractive);
	SAFE_RELEASE(_velocityMrtAdditive);
	SAFE_RELEASE(_velocityMrtPremultiplied);
	SAFE_RELEASE(_velocityMrtTransparencyPreserve);
	SAFE_RELEASE(_velocityMrtMultiplicative);
	SAFE_RELEASE(_velocityMrtTransparency);
	for (auto*& keep : _velocityKeep)
		SAFE_RELEASE(keep);
	SAFE_DELETE_ARRAY(_emptyShaderResources);
	SAFE_RELEASE(_texSamplerComparison);
	SAFE_RELEASE(_texSamplerBiased);
	SAFE_DELETE(_textureLoader);
	SAFE_RELEASE(_deviceContext);

	for (auto& device : _deviceData)
	{
		SAFE_DELETE(device.second.backbuffer);
		// A swap chain must not be released in exclusive fullscreen (DXGI raises an
		// exception and the monitor can stay in the game's mode).
		if (device.second.swapchain != nullptr)
		{
			BOOL fullscreen = FALSE;
			if (SUCCEEDED(device.second.swapchain->GetFullscreenState(&fullscreen, nullptr)) && fullscreen)
				device.second.swapchain->SetFullscreenState(FALSE, nullptr);
		}
		SAFE_RELEASE(device.second.swapchain);
	}

	SAFE_RELEASE(_dxgiOutput);
	SAFE_RELEASE(_dxgiFactory);
	SAFE_RELEASE(_dxgiAdapter);
	SAFE_RELEASE(_dxgiDevice);

#if 0//def _DEBUG
	ID3D11Debug* debugDev;
	_device->QueryInterface(__uuidof(ID3D11Debug), reinterpret_cast<void**>(&debugDev));

	debugDev->ReportLiveDeviceObjects(D3D11_RLDO_DETAIL | D3D11_RLDO_IGNORE_INTERNAL);
	debugDev->Release();
#endif

	SAFE_RELEASE(_device);
}

void GraphicsDeviceD3D11::DestroyInternal()
{

}

bool GraphicsDeviceD3D11::AttachToWindow(HexEngine::Window* window)
{
	auto& device = _deviceData[window];

	_bbufferWidth = window->GetClientWidth();
	_bbufferHeight = window->GetClientHeight();

	HRESULT hr;

	const DisplayHdrInfo displayHdr = QueryDisplayHdrInfo(_dxgiAdapter, window->GetHandle());
	bool hdrOutputActive = r_hdrOutput._val.b && displayHdr.hdrSupported;
	_displayPeakNits = displayHdr.maxLuminance;  // cached for GetDisplayPeakNits()
	DXGI_FORMAT backbufferFormat = GetPresentationFormat(hdrOutputActive);

	UINT quality = 0;
	_device->CheckMultisampleQualityLevels(backbufferFormat, MsaaLevel, &quality);

	std::reverse(_supportedScreenDisplayModes.begin(), _supportedScreenDisplayModes.end());

	HexEngine::ScreenDisplayMode* pDm = nullptr;

	/*for (auto&& dm : _supportedScreenDisplayModes)
	{
		if (dm.width == window->GetWidth() && dm.height == window->GetHeight())
		{
			pDm = &dm;
			break;
		}
	}*/

	bool fullscreen = (window->GetDisplayMode() == HexEngine::DisplayMode::Fullscreen);

	DXGI_SWAP_CHAIN_DESC sd;
	ZeroMemory(&sd, sizeof(sd));
	sd.BufferCount = 2;
	sd.BufferDesc.Width = window->GetClientWidth();
	sd.BufferDesc.Height = window->GetClientHeight();
	sd.BufferDesc.Format = backbufferFormat;
	sd.BufferDesc.RefreshRate.Numerator = pDm ? pDm->refresh.numerator : 0;
	sd.BufferDesc.RefreshRate.Denominator = pDm ? pDm->refresh.denominator : 1;
	sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT | DXGI_USAGE_SHADER_INPUT;
	sd.OutputWindow = window->GetHandle();
	sd.SampleDesc.Count = hdrOutputActive ? 1 : MsaaLevel;
	sd.SampleDesc.Quality = hdrOutputActive || quality == 0 ? 0 : quality - 1;
	sd.Windowed = !fullscreen;
	sd.SwapEffect = hdrOutputActive ? DXGI_SWAP_EFFECT_FLIP_DISCARD : DXGI_SWAP_EFFECT_DISCARD;
	// ALLOW_MODE_SWITCH on windowed swap chains too: the game can switch to
	// exclusive fullscreen at runtime (SetExclusiveFullscreen), and the flag is
	// what lets that change the monitor's mode. Harmless while windowed (Alt+Enter
	// is off, MakeWindowAssociation below), and ResizeBuffers keeps the live flags.
	sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;

	// Create the swap chain, falling back step by step rather than carrying on
	// with a null one (which crashed straight after, at GetBuffer). A GPU or
	// driver swap changes what the display path accepts - HDR flip model,
	// exclusive fullscreen - and DXGI only says no with an HRESULT.
	auto describe = [](const DXGI_SWAP_CHAIN_DESC& d)
	{
		char text[192];
		snprintf(text, sizeof(text), "%ux%u fmt %d, %s, %s, msaa %u, flags 0x%X",
			d.BufferDesc.Width, d.BufferDesc.Height, (int)d.BufferDesc.Format,
			d.SwapEffect == DXGI_SWAP_EFFECT_FLIP_DISCARD ? "flip-discard" : "discard",
			d.Windowed ? "windowed" : "fullscreen", d.SampleDesc.Count, d.Flags);
		return std::string(text);
	};
	// (With Streamline loaded, DLSS / NGX initialises inside this first call;
	// Streamline::Create checks CUDA is usable beforehand, since NGX crashes
	// in the driver without it.)
	hr = _dxgiFactory->CreateSwapChain(_device, &sd, &device.swapchain);
	if (FAILED(hr) && hdrOutputActive)
	{
		// 1) HDR flip model refused: plain SDR blt model.
		LOG_WARN("CreateSwapChain failed (0x%X) for HDR output [%s]; retrying in SDR", hr, describe(sd).c_str());
		hdrOutputActive = false;
		backbufferFormat = GetPresentationFormat(false);
		quality = 0;
		_device->CheckMultisampleQualityLevels(backbufferFormat, MsaaLevel, &quality);
		sd.BufferDesc.Format = backbufferFormat;
		sd.SampleDesc.Count = MsaaLevel;
		sd.SampleDesc.Quality = quality == 0 ? 0 : quality - 1;
		sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
		hr = _dxgiFactory->CreateSwapChain(_device, &sd, &device.swapchain);
	}
	if (FAILED(hr) && sd.Windowed == FALSE)
	{
		// 2) Exclusive fullscreen refused: windowed.
		LOG_WARN("CreateSwapChain failed (0x%X) [%s]; retrying windowed", hr, describe(sd).c_str());
		sd.Windowed = TRUE;
		sd.Flags = 0;
		hr = _dxgiFactory->CreateSwapChain(_device, &sd, &device.swapchain);
	}
	if (FAILED(hr))
	{
		// 3) The factory that owns the device's adapter (DXGI requires a swap
		// chain's factory to be the adapter's parent; a separately created one
		// usually works, but not on every driver / interposer combination).
		LOG_WARN("CreateSwapChain failed (0x%X) [%s]; retrying with the adapter's own factory", hr, describe(sd).c_str());
		IDXGIFactory1* adapterFactory = nullptr;
		if (_dxgiAdapter != nullptr &&
			SUCCEEDED(_dxgiAdapter->GetParent(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&adapterFactory))) && adapterFactory != nullptr)
		{
			hr = adapterFactory->CreateSwapChain(_device, &sd, &device.swapchain);
			if (SUCCEEDED(hr))
			{
				SAFE_RELEASE(_dxgiFactory);
				_dxgiFactory = adapterFactory;	// keep using it (MakeWindowAssociation, resize)
				adapterFactory = nullptr;
			}
			SAFE_RELEASE(adapterFactory);
		}
	}
	if (FAILED(hr) || device.swapchain == nullptr)
	{
		DXGI_ADAPTER_DESC adapterDesc = {};
		if (_dxgiAdapter != nullptr)
			_dxgiAdapter->GetDesc(&adapterDesc);
		char adapterName[128] = {};
		WideCharToMultiByte(CP_UTF8, 0, adapterDesc.Description, -1, adapterName, sizeof(adapterName) - 1, nullptr, nullptr);
		LOG_CRIT("CreateSwapChain failed: 0x%X [%s] on '%s' (device removed reason 0x%X)", hr, describe(sd).c_str(),
			adapterName, _device != nullptr ? _device->GetDeviceRemovedReason() : 0);
		return false;
	}
	LOG_INFO("Swap chain: %s%s", describe(sd).c_str(), hdrOutputActive ? ", HDR scRGB" : "");

	if (sd.Windowed == FALSE)
	{
		device.swapchain->SetFullscreenState(TRUE, NULL);
	}

	memcpy(&device.swapchainDesc, &sd, sizeof(sd));
	device.backbufferFormat = backbufferFormat;
	device.hdrOutputActive = hdrOutputActive;

	ConfigureSwapChainColorSpace(device.swapchain, hdrOutputActive);

	CHECK_HR(_dxgiFactory->MakeWindowAssociation(window->GetHandle(), DXGI_MWA_NO_ALT_ENTER));

	ID3D11Texture2D* pBackBuffer = nullptr;
	hr = device.swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&pBackBuffer));
	if (FAILED(hr))
	{
		// Was `return hr;` - AttachToWindow returns bool, and a failure HRESULT
		// is negative, i.e. converts to TRUE: a failed GetBuffer reported success.
		return false;
	}

	D3D11_RENDER_TARGET_VIEW_DESC rtvDesc = {};
	rtvDesc.Format = device.backbufferFormat;
	rtvDesc.ViewDimension = sd.SampleDesc.Count > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;

	ID3D11RenderTargetView* renderTargetView = nullptr;
	CHECK_HR(_device->CreateRenderTargetView(pBackBuffer, &rtvDesc, &renderTargetView));

	device.backbuffer = new Texture2D;
	device.backbuffer->_renderTargetView = renderTargetView;
	// No AddRef: Create* already returned the one reference the wrapper owns, and
	// Texture2D::Destroy releases once. The extra AddRef leaked every back-buffer
	// view, which kept the swap chain's buffer referenced so ResizeBuffers always
	// failed with DXGI_ERROR_INVALID_CALL (and the exclusive-fullscreen picture froze).

	device.backbuffer->_format = rtvDesc.Format;
	device.backbuffer->_width = sd.BufferDesc.Width;
	device.backbuffer->_height = sd.BufferDesc.Height;

	D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
	srvDesc.Format = device.backbufferFormat;
	srvDesc.ViewDimension = sd.SampleDesc.Count > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
	if (srvDesc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D)
	{
		srvDesc.Texture2D.MostDetailedMip = 0;
		srvDesc.Texture2D.MipLevels = 1;
	}

	ID3D11ShaderResourceView* renderTargetSRV = nullptr;
	CHECK_HR(_device->CreateShaderResourceView(pBackBuffer, &srvDesc, &renderTargetSRV));

	device.backbuffer->_shaderResourceView = renderTargetSRV;
	// (no AddRef: see the render-target view above)

	pBackBuffer->Release();

	return CreateInternal();
}

// After SetFullscreenState / a fullscreen mode change, ResizeBuffers to the
// window's client size even when it did not change (see ResizeSwapChain).
// Runs on the main thread from Window::Update, between frames.
static void GetWindowClientSize(HexEngine::Window* window, uint32_t& w, uint32_t& h)
{
	RECT rc = {};
	w = h = 0;
	if (window != nullptr && GetClientRect(window->GetHandle(), &rc))
	{
		w = (uint32_t)std::max<LONG>(0, rc.right - rc.left);
		h = (uint32_t)std::max<LONG>(0, rc.bottom - rc.top);
	}
	// Borderless below the desktop resolution: the buffers are the render size.
	int32_t renderW = 0, renderH = 0;
	if (window != nullptr && window->GetRenderSizeOverride(renderW, renderH))
	{
		w = (uint32_t)renderW;
		h = (uint32_t)renderH;
	}
}

void GraphicsDeviceD3D11::RebuildBuffersAfterTransition(HexEngine::Window* window)
{
	uint32_t w = 0, h = 0;
	GetWindowClientSize(window, w, h);
	if (w == 0 || h == 0)
	{
		LOG_WARN("Fullscreen transition: window has no client area; buffers not rebuilt");
		return;
	}
	ResizeSwapChain(window, w, h, true);
	auto it = _deviceData.find(window);
	if (it != _deviceData.end() && !it->second.rebuildPending && it->second.rebuildAttempts == 0)
		LOG_INFO("Fullscreen transition: swap chain buffers rebuilt at %ux%u", w, h);
}

bool GraphicsDeviceD3D11::IsExclusiveFullscreen(HexEngine::Window* window)
{
	auto it = _deviceData.find(window);
	if (it == _deviceData.end() || it->second.swapchain == nullptr)
		return false;
	BOOL fullscreen = FALSE;
	return SUCCEEDED(it->second.swapchain->GetFullscreenState(&fullscreen, nullptr)) && fullscreen == TRUE;
}

bool GraphicsDeviceD3D11::SetExclusiveFullscreen(HexEngine::Window* window, bool exclusive, uint32_t width, uint32_t height)
{
	auto it = _deviceData.find(window);
	if (it == _deviceData.end() || it->second.swapchain == nullptr)
	{
		LOG_WARN("SetExclusiveFullscreen: no swap chain for this window");
		return false;
	}
	IDXGISwapChain* swapchain = it->second.swapchain;

	BOOL isFullscreen = FALSE;
	swapchain->GetFullscreenState(&isFullscreen, nullptr);

	if (!exclusive)
	{
		if (!isFullscreen)
			return true;
		// DXGI restores the desktop mode; the WM_SIZE it sends resizes the buffers.
		const HRESULT hr = swapchain->SetFullscreenState(FALSE, nullptr);
		if (FAILED(hr))
		{
			LOG_WARN("Leaving exclusive fullscreen failed (0x%X)", (uint32_t)hr);
			return false;
		}
		RebuildBuffersAfterTransition(window);
		LOG_INFO("Left exclusive fullscreen");
		return true;
	}

	if (width == 0 || height == 0)
		return false;

	// The monitor mode: this size at the highest refresh rate the output offers.
	// Format UNKNOWN keeps the swap chain's own (scRGB under HDR).
	DXGI_MODE_DESC mode = {};
	mode.Width = width;
	mode.Height = height;
	mode.Format = DXGI_FORMAT_UNKNOWN;
	{
		std::vector<HexEngine::ScreenDisplayMode> modes;
		double best = 0.0;
		if (GetSupportedDisplayModes(modes))
		{
			for (const auto& m : modes)
			{
				if ((uint32_t)m.width != width || (uint32_t)m.height != height || m.refresh.denominator <= 0)
					continue;
				const double hz = (double)m.refresh.numerator / (double)m.refresh.denominator;
				if (hz > best)
				{
					best = hz;
					mode.RefreshRate.Numerator = (UINT)m.refresh.numerator;
					mode.RefreshRate.Denominator = (UINT)m.refresh.denominator;
				}
			}
		}
		if (best <= 0.0)
			LOG_WARN("The monitor lists no %ux%u mode; DXGI picks the closest", width, height);
	}

	// Windowed, ResizeTarget sizes the window's client area to the mode;
	// fullscreen, it switches the monitor's mode. So: once before (the window
	// matches), and once after entering (the mode is exactly this one, not
	// whatever DXGI derived from the window).
	HRESULT hr = swapchain->ResizeTarget(&mode);
	if (FAILED(hr))
		LOG_WARN("ResizeTarget(%ux%u) failed (0x%X)", width, height, (uint32_t)hr);

	if (!isFullscreen)
	{
		// Fails with DXGI_ERROR_NOT_CURRENTLY_AVAILABLE when the window isn't in
		// the foreground or another app holds the output.
		hr = swapchain->SetFullscreenState(TRUE, nullptr);
		if (FAILED(hr))
		{
			LOG_WARN("SetFullscreenState(TRUE) failed (0x%X)", (uint32_t)hr);
			return false;
		}
		hr = swapchain->ResizeTarget(&mode);
		if (FAILED(hr))
			LOG_WARN("ResizeTarget(%ux%u) in fullscreen failed (0x%X)", width, height, (uint32_t)hr);
	}

	// Always, including a mode change while already exclusive: the WM_SIZE
	// path skips a same-size resize, and flip model needs the ResizeBuffers.
	RebuildBuffersAfterTransition(window);

	IDXGIOutput* output = nullptr;
	if (SUCCEEDED(swapchain->GetContainingOutput(&output)) && output != nullptr)
	{
		DXGI_OUTPUT_DESC desc = {};
		if (SUCCEEDED(output->GetDesc(&desc)))
		{
			LOG_INFO("Exclusive fullscreen: output %ldx%ld (asked %ux%u @ %.2f Hz)",
				desc.DesktopCoordinates.right - desc.DesktopCoordinates.left,
				desc.DesktopCoordinates.bottom - desc.DesktopCoordinates.top, width, height,
				mode.RefreshRate.Denominator > 0 ? (double)mode.RefreshRate.Numerator / (double)mode.RefreshRate.Denominator : 0.0);
		}
		output->Release();
	}
	return true;
}

void GraphicsDeviceD3D11::Resize(HexEngine::Window* window, uint32_t width, uint32_t height)
{
	ResizeSwapChain(window, width, height, false);
}

void GraphicsDeviceD3D11::ResizeSwapChain(HexEngine::Window* window, uint32_t width, uint32_t height, bool force)
{
	auto it = _deviceData.find(window);

	if (it == _deviceData.end())
	{
		LOG_CRIT("Trying to resize and unknown device");
		return;
	}

	auto& device = it->second;

	// Zero dimensions happen on minimize (Windows sends WM_SIZE 0x0). DXGI
	// either no-ops or fails the resize - either way there's nothing useful
	// to do. Also catches RenderDoc / PIX sending a probe resize during
	// their attach handshake.
	if (width == 0 || height == 0)
		return;

	_bbufferWidth = width;
	_bbufferHeight = height;

	// Same-size resize: skip entirely. A ResizeBuffers to the swapchain's
	// current dimensions is semantically a no-op but still requires ZERO
	// outstanding backbuffer references - and during startup Streamline's
	// interposer still holds its init-time refs, so the app's initial
	// WM_SIZE (fired at the size the swapchain was created at) raced SL's
	// first release and died with DXGI_ERROR_INVALID_CALL. Intermittently:
	// under a debugger startup is slow enough that the first Present wins
	// the race, which is why the crash only reproduced on cold launches.
	//
	// Not after a fullscreen transition (force): a flip-model swap chain must
	// ResizeBuffers after SetFullscreenState, same size or not, or its buffers
	// are never scanned out - the picture freezes while the game runs on
	// (borderless 3840x2160 -> exclusive 3840x2160 did exactly that).
	if (!force)
	{
		DXGI_SWAP_CHAIN_DESC currentDesc = {};
		if (device.backbuffer != nullptr &&
			SUCCEEDED(device.swapchain->GetDesc(&currentDesc)) &&
			currentDesc.BufferDesc.Width == (UINT)width &&
			currentDesc.BufferDesc.Height == (UINT)height)
		{
			LOG_DEBUG("Resize to %dx%d skipped - swapchain already that size", width, height);
			return;
		}
	}

	// IDXGISwapChain::ResizeBuffers fails with DXGI_ERROR_INVALID_CALL
	// (0x887A0001) if anything still holds an outstanding reference to the
	// existing backbuffer - including the device context's bound RTV/SRV/
	// UAV slots in ANY shader stage, plus any cached pipeline state. Tooling
	// like RenderDoc / PIX triggers an unscheduled Resize while the context
	// still has the old backbuffer bound from the previous frame's last
	// draw, hitting this crash.
	//
	// ClearState() is the nuclear option that drops every binding in one
	// call: render targets, shader resources for all stages (VS/HS/DS/GS/
	// PS/CS), UAVs, samplers, shaders, constants. After Flush() the GPU
	// has no in-flight references either. Then we drop our own backbuffer
	// wrapper (which releases the RTV/SRV via Texture2D's destructor),
	// leaving zero refs at the moment of ResizeBuffers.
	if (_deviceContext != nullptr)
	{
		_deviceContext->ClearState();
		_deviceContext->Flush();
	}

	SAFE_DELETE(device.backbuffer);

	LOG_DEBUG("Resizing graphics device to %dx%d", width, height);

	device.swapchainDesc.BufferDesc.Width = width;
	device.swapchainDesc.BufferDesc.Height = height;

	// Resize with the swapchain's LIVE desc, not the cached creation request.
	//
	// The cache (memcpy'd from `sd` at creation) records what the engine ASKED
	// for. With Streamline loaded, the swapchain the engine talks to is SL's
	// interposer proxy, and SL is free to create the real swapchain with an
	// upgraded desc - flip-model swap effect, different buffer count, extra
	// flags for DLSS frame generation. ResizeBuffers validates Flags/BufferCount
	// against what the swapchain was ACTUALLY created with, and a mismatch is an
	// immediate DXGI_ERROR_INVALID_CALL before reference counting even enters
	// into it - which is how the Launcher/Studio app crashed deterministically
	// ~5s into startup (its first window resize) with Streamline's proxy in the
	// failure trace, while the editor - which never resizes - ran fine all day.
	// GetDesc through the proxy returns the truth; use it and keep the cache
	// honest for the RTV/SRV dimension checks below.
	DXGI_SWAP_CHAIN_DESC liveDesc = {};
	if (SUCCEEDED(device.swapchain->GetDesc(&liveDesc)))
	{
		device.swapchainDesc.BufferCount = liveDesc.BufferCount;
		device.swapchainDesc.BufferDesc.Format = liveDesc.BufferDesc.Format;
		device.swapchainDesc.Flags = liveDesc.Flags;
		device.swapchainDesc.SwapEffect = liveDesc.SwapEffect;
		device.swapchainDesc.SampleDesc = liveDesc.SampleDesc;
	}

	const HRESULT resizeHr = device.swapchain->ResizeBuffers(device.swapchainDesc.BufferCount, width, height, device.swapchainDesc.BufferDesc.Format, device.swapchainDesc.Flags);
	if (force)
	{
		if (SUCCEEDED(resizeHr))
		{
			device.rebuildPending = false;
			device.rebuildAttempts = 0;
		}
		else
		{
			// Not fatal: the old buffers are intact. Re-wrap them (below, at their
			// real size) and try again after the next Present (EndFrame).
			++device.rebuildAttempts;
			device.rebuildPending = device.rebuildAttempts < 30;
			if (device.rebuildPending)
			{
				LOG_WARN("Forced ResizeBuffers(%ux%u) refused (0x%08X, attempt %d); retrying after the next Present",
						 width, height, (uint32_t)resizeHr, device.rebuildAttempts);
			}
			else
			{
				LOG_WARN("Forced ResizeBuffers(%ux%u) still refused (0x%08X) after %d attempts; giving up",
						 width, height, (uint32_t)resizeHr, device.rebuildAttempts);
			}

			if (liveDesc.BufferDesc.Width > 0 && liveDesc.BufferDesc.Height > 0)
			{
				width = liveDesc.BufferDesc.Width;
				height = liveDesc.BufferDesc.Height;
				device.swapchainDesc.BufferDesc.Width = width;
				device.swapchainDesc.BufferDesc.Height = height;
				_bbufferWidth = width;
				_bbufferHeight = height;
			}
		}
	}
	else if (FAILED(resizeHr))
	{
		// DXGI_ERROR_INVALID_CALL here means something STILL holds a backbuffer
		// reference despite the ClearState/Flush/wrapper-release above - i.e. a
		// holder outside the context's bound state: a second wrapper, a plugin
		// caching a native pointer, an in-flight capture. The debug layer can
		// name it: dump every live object with its refcount to the debugger
		// output before dying, so the crash carries its own diagnosis instead of
		// just an HRESULT. (D3D11_CREATE_DEVICE_DEBUG is set in _DEBUG builds;
		// on release the QI simply fails and this is a no-op.)
		LOG_CRIT("ResizeBuffers(%ux%u) failed with 0x%08X - dumping live D3D objects (see debugger output; look for ID3D11Texture2D with Refcount > 0 outside the device's internal objects)",
			width, height, (uint32_t)resizeHr);
		// Process-wide DXGI debug interface, independent of how the device
		// was created. This matters because with Streamline's interposer in
		// the chain the NATIVE device appears to lack the debug layer (SL's
		// own log suggests enabling it even in _DEBUG builds), so the
		// device-level queue below stays empty - measured: a field crash
		// with the drain in place produced zero stored messages. dxgidebug
		// sees live DXGI/D3D objects regardless.
		typedef HRESULT (WINAPI* PFN_GetDebugInterface)(REFIID, void**);
		static const GUID kDxgiDebugAll =
			{ 0xe48ae283, 0xda80, 0x490b, { 0x87, 0xe6, 0x43, 0xe9, 0xa9, 0xcf, 0xda, 0x08 } };
		if (HMODULE dxgidebug = LoadLibraryA("dxgidebug.dll"))
		{
			auto getDebug = reinterpret_cast<PFN_GetDebugInterface>(
				GetProcAddress(dxgidebug, "DXGIGetDebugInterface"));
			IDXGIDebug* dxgiDbg = nullptr;
			if (getDebug != nullptr && SUCCEEDED(getDebug(__uuidof(IDXGIDebug), reinterpret_cast<void**>(&dxgiDbg))))
			{
				dxgiDbg->ReportLiveObjects(kDxgiDebugAll, DXGI_DEBUG_RLO_ALL);
				dxgiDbg->Release();
			}
			IDXGIInfoQueue* dxgiQueue = nullptr;
			if (getDebug != nullptr && SUCCEEDED(getDebug(__uuidof(IDXGIInfoQueue), reinterpret_cast<void**>(&dxgiQueue))))
			{
				const UINT64 n = dxgiQueue->GetNumStoredMessages(kDxgiDebugAll);
				LOG_CRIT("DXGI debug: %llu stored messages follow", (unsigned long long)n);
				for (UINT64 i = 0; i < n; ++i)
				{
				SIZE_T length = 0;
				if (FAILED(dxgiQueue->GetMessage(kDxgiDebugAll, i, nullptr, &length)) || length == 0)
					continue;
				std::vector<uint8_t> storage(length);
				DXGI_INFO_QUEUE_MESSAGE* message = reinterpret_cast<DXGI_INFO_QUEUE_MESSAGE*>(storage.data());
				if (SUCCEEDED(dxgiQueue->GetMessage(kDxgiDebugAll, i, message, &length)))
					LOG_CRIT("DXGI live: %.*s", (int)message->DescriptionByteLength, message->pDescription);
				}
				dxgiQueue->Release();
			}
		}


		ID3D11Debug* d3dDebug = nullptr;
		if (_device != nullptr && SUCCEEDED(_device->QueryInterface(__uuidof(ID3D11Debug), reinterpret_cast<void**>(&d3dDebug))))
		{
			d3dDebug->ReportLiveDeviceObjects(D3D11_RLDO_DETAIL | D3D11_RLDO_IGNORE_INTERNAL);
			d3dDebug->Release();

			// ReportLiveDeviceObjects writes to the DEBUGGER output, which is
			// lost on any launch outside one - exactly how the crash was hit in
			// the field. The same report also lands in the device's info queue,
			// so drain it into the engine log: the culprit gets named in
			// LogFile_*.txt on every run. (First occurrence showed the failure
			// surfacing through Streamline's swapchain proxy, whose backbuffer
			// references ClearState cannot release - this dump is what will say
			// which object.)
			ID3D11InfoQueue* infoQueue = nullptr;
			if (SUCCEEDED(_device->QueryInterface(__uuidof(ID3D11InfoQueue), reinterpret_cast<void**>(&infoQueue))))
			{
				const UINT64 messageCount = infoQueue->GetNumStoredMessages();
				for (UINT64 i = 0; i < messageCount; ++i)
				{
					SIZE_T length = 0;
					if (FAILED(infoQueue->GetMessage(i, nullptr, &length)) || length == 0)
						continue;
					std::vector<uint8_t> storage(length);
					D3D11_MESSAGE* message = reinterpret_cast<D3D11_MESSAGE*>(storage.data());
					if (SUCCEEDED(infoQueue->GetMessage(i, message, &length)))
						LOG_CRIT("D3D11 live object: %.*s", (int)message->DescriptionByteLength, message->pDescription);
				}
				infoQueue->Release();
			}
		}
	}
	if (!force)
	{
		CHECK_HR(resizeHr);
	}
	ConfigureSwapChainColorSpace(device.swapchain, device.hdrOutputActive);

	ID3D11Texture2D* pBackBuffer = nullptr;
	HRESULT hr = device.swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&pBackBuffer));
	if (FAILED(hr))
	{
		return;
	}

	D3D11_RENDER_TARGET_VIEW_DESC rtvDesc = {};
	rtvDesc.Format = device.backbufferFormat;
	rtvDesc.ViewDimension = device.swapchainDesc.SampleDesc.Count > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;

	ID3D11RenderTargetView* renderTargetView = nullptr;
	CHECK_HR(_device->CreateRenderTargetView(pBackBuffer, &rtvDesc, &renderTargetView));

	device.backbuffer = new Texture2D;
	device.backbuffer->_renderTargetView = renderTargetView;
	// No AddRef: Create* already returned the one reference the wrapper owns, and
	// Texture2D::Destroy releases once. The extra AddRef leaked every back-buffer
	// view, which kept the swap chain's buffer referenced so ResizeBuffers always
	// failed with DXGI_ERROR_INVALID_CALL (and the exclusive-fullscreen picture froze).

	device.backbuffer->_format = rtvDesc.Format;
	device.backbuffer->_width = width;
	device.backbuffer->_height = height;

	D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
	srvDesc.Format = device.backbufferFormat;
	srvDesc.ViewDimension = device.swapchainDesc.SampleDesc.Count > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
	if (srvDesc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D)
	{
		srvDesc.Texture2D.MostDetailedMip = 0;
		srvDesc.Texture2D.MipLevels = 1;
	}

	ID3D11ShaderResourceView* renderTargetSRV = nullptr;
	CHECK_HR(_device->CreateShaderResourceView(pBackBuffer, &srvDesc, &renderTargetSRV));

	device.backbuffer->_shaderResourceView = renderTargetSRV;
	// (no AddRef: see the render-target view above)

	pBackBuffer->Release();

	_bbufferViewport.Width = (FLOAT)_bbufferWidth;
	_bbufferViewport.Height = (FLOAT)_bbufferHeight;
	_bbufferViewport.MinDepth = 0.0f;
	_bbufferViewport.MaxDepth = 1.0f;
	_bbufferViewport.TopLeftX = 0;
	_bbufferViewport.TopLeftY = 0;
	_deviceContext->RSSetViewports(1, &_bbufferViewport);
}

bool GraphicsDeviceD3D11::CreateInternal()
{
	HRESULT hr;

	_bbufferViewport.Width = (FLOAT)_bbufferWidth;
	_bbufferViewport.Height = (FLOAT)_bbufferHeight;
	_bbufferViewport.MinDepth = 0.0f;
	_bbufferViewport.MaxDepth = 1.0f;
	_bbufferViewport.TopLeftX = 0;
	_bbufferViewport.TopLeftY = 0;
	_deviceContext->RSSetViewports(1, &_bbufferViewport);

	D3D11_RASTERIZER_DESC rasterDesc;
	rasterDesc.AntialiasedLineEnable = false;
	rasterDesc.CullMode = D3D11_CULL_BACK;
	rasterDesc.DepthBias = -1000;
	rasterDesc.DepthBiasClamp = 0.0f;
	rasterDesc.DepthClipEnable = false;
	rasterDesc.FillMode = D3D11_FILL_SOLID;
	rasterDesc.FrontCounterClockwise = true;
	rasterDesc.MultisampleEnable = true;
	rasterDesc.ScissorEnable = false;
	rasterDesc.SlopeScaledDepthBias = 0.01f;

	// Create the rasterizer state from the description we just filled out.
	//hr = _device->CreateRasterizerState(&rasterDesc, &_rasterState);
	//_deviceContext->RSSetState(_rasterState);

	//rasterDesc.CullMode = D3D11_CULL_FRONT;
	//hr = _device->CreateRasterizerState(&rasterDesc, &_rasterStateCullFront);

	//rasterDesc.CullMode = D3D11_CULL_NONE;
	//hr = _device->CreateRasterizerState(&rasterDesc, &_rasterStateCullNone);

	CD3D11_DEFAULT def;
	CD3D11_BLEND_DESC transparentDesc(def);
	transparentDesc.RenderTarget[0].BlendEnable = true;
	transparentDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
	transparentDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
	transparentDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
	transparentDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
	transparentDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_SUBTRACT;

	_device->CreateBlendState(&transparentDesc, &_subtractivetBlendState);

	CD3D11_BLEND_DESC additivePreserveAlphaDesc(def);
	additivePreserveAlphaDesc.RenderTarget[0].BlendEnable = true;
	additivePreserveAlphaDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
	additivePreserveAlphaDesc.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
	additivePreserveAlphaDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
	// Keep destination alpha intact while additively accumulating RGB.
	additivePreserveAlphaDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
	additivePreserveAlphaDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
	additivePreserveAlphaDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	_device->CreateBlendState(&additivePreserveAlphaDesc, &_additivePreserveAlphaBlendState);

	// src + dst * (1 - src.a). See BlendState::PremultipliedAlpha.
	CD3D11_BLEND_DESC premultipliedAlphaDesc(def);
	premultipliedAlphaDesc.RenderTarget[0].BlendEnable = true;
	premultipliedAlphaDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
	premultipliedAlphaDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
	premultipliedAlphaDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
	// Keep destination alpha intact - alpha here is a blend weight, not coverage.
	premultipliedAlphaDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
	premultipliedAlphaDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
	premultipliedAlphaDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	_device->CreateBlendState(&premultipliedAlphaDesc, &_premultipliedAlphaBlendState);

	CD3D11_BLEND_DESC transparencyPreserveAlphaDesc(def);
	transparencyPreserveAlphaDesc.RenderTarget[0].BlendEnable = true;
	transparencyPreserveAlphaDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
	transparencyPreserveAlphaDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
	transparencyPreserveAlphaDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
	// Keep destination alpha intact. Post-process passes use scene alpha for other data.
	transparencyPreserveAlphaDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
	transparencyPreserveAlphaDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
	transparencyPreserveAlphaDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	_device->CreateBlendState(&transparencyPreserveAlphaDesc, &_transparencyPreserveAlphaBlendState);

	// Multiplicative: dst = src * dst. Used by AO modulation passes - source
	// colour is the AO factor (1.0 = no occlusion, 0.0 = fully occluded), so
	// (src * dst) darkens the existing beauty by the AO amount. Alpha is left
	// alone to preserve scene-alpha state for downstream passes.
	CD3D11_BLEND_DESC multiplicativeDesc(def);
	multiplicativeDesc.RenderTarget[0].BlendEnable = true;
	multiplicativeDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ZERO;
	multiplicativeDesc.RenderTarget[0].DestBlend = D3D11_BLEND_SRC_COLOR;
	multiplicativeDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
	multiplicativeDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
	multiplicativeDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
	multiplicativeDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	_device->CreateBlendState(&multiplicativeDesc, &_multiplicativeBlendState);

	// P4.4 velocity-MRT variants: identical RT0 colour blend, but with
	// IndependentBlendEnable so every OTHER render target falls back to its
	// CD3D11_DEFAULT per-RT desc (blend DISABLED, full write mask). During
	// the transparent pass the gbuffer velocity RT (R32G32_FLOAT) is bound at
	// slot 4: alpha-blending a velocity is meaningless and additive/
	// multiplicative blends would corrupt the background velocity, so slot 4
	// must OVERWRITE while slot 0 keeps the material's blend.
	{
		// Each variant also gets a "keep velocity" twin: same RT0 blend, RT4
		// write mask 0. Glass and other non-water transparents draw with it
		// (SetVelocityMrtWrite(false)) so the motion vectors of whatever is
		// BEHIND them survive - a pane writing its own (static) velocity told
		// DLSS/TAA that the NPC walking past behind a shop window was still,
		// and it ghosted. Only water owns its pixels' motion.
		auto createKeepVelocity = [&](CD3D11_BLEND_DESC d, HexEngine::BlendState state)
		{
			d.IndependentBlendEnable = TRUE;
			d.RenderTarget[4].RenderTargetWriteMask = 0;
			_device->CreateBlendState(&d, &_velocityKeep[(int32_t)state]);
		};
		createKeepVelocity(CD3D11_BLEND_DESC(def), HexEngine::BlendState::Opaque);
		createKeepVelocity(transparentDesc, HexEngine::BlendState::Subtractive);
		createKeepVelocity(additivePreserveAlphaDesc, HexEngine::BlendState::Additive);
		createKeepVelocity(premultipliedAlphaDesc, HexEngine::BlendState::PremultipliedAlpha);
		createKeepVelocity(transparencyPreserveAlphaDesc, HexEngine::BlendState::TransparencyPreserveAlpha);
		createKeepVelocity(multiplicativeDesc, HexEngine::BlendState::Multiplicative);

		CD3D11_BLEND_DESC d = transparentDesc;
		d.IndependentBlendEnable = TRUE;
		_device->CreateBlendState(&d, &_velocityMrtSubtractive);

		d = additivePreserveAlphaDesc;
		d.IndependentBlendEnable = TRUE;
		_device->CreateBlendState(&d, &_velocityMrtAdditive);

		d = premultipliedAlphaDesc;
		d.IndependentBlendEnable = TRUE;
		_device->CreateBlendState(&d, &_velocityMrtPremultiplied);

		d = transparencyPreserveAlphaDesc;
		d.IndependentBlendEnable = TRUE;
		_device->CreateBlendState(&d, &_velocityMrtTransparencyPreserve);

		d = multiplicativeDesc;
		d.IndependentBlendEnable = TRUE;
		_device->CreateBlendState(&d, &_velocityMrtMultiplicative);

		// BlendState::Transparency normally maps to DXTK NonPremultiplied -
		// rebuild that desc explicitly since DXTK doesn't expose it.
		CD3D11_BLEND_DESC np(def);
		np.RenderTarget[0].BlendEnable = true;
		np.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
		np.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
		np.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
		np.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
		np.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
		np.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
		np.IndependentBlendEnable = TRUE;
		_device->CreateBlendState(&np, &_velocityMrtTransparency);
		createKeepVelocity(np, HexEngine::BlendState::Transparency);
	}

	D3D11_SAMPLER_DESC sampDesc;
	ZeroMemory(&sampDesc, sizeof(sampDesc));
	sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	sampDesc.MaxAnisotropy = 16;
	//sampDesc.MipLODBias = 0;
	sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
	sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
	sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	sampDesc.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
	//sampDesc.MinLOD = 0;
	sampDesc.MaxLOD = D3D11_FLOAT32_MAX;

	//hr = _device->CreateSamplerState(&sampDesc, &_texSamplerClamp);

	sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
	sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
	sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;

	//hr = _device->CreateSamplerState(&sampDesc, &_texSamplerWrap);

	sampDesc.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
	sampDesc.ComparisonFunc = D3D11_COMPARISON_LESS;
	sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_MIRROR;
	sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_MIRROR;

	hr = _device->CreateSamplerState(&sampDesc, &_texSamplerComparison);

	sampDesc.Filter = D3D11_FILTER_ANISOTROPIC;
	sampDesc.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
	sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_MIRROR;
	sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_MIRROR;
	sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_MIRROR;

	hr = _device->CreateSamplerState(&sampDesc, &_texSamplerMirrored);


	//D3D11_FILTER_MIN_MAG_MIP_POINT


	_clearColour = math::Color(HEX_RGBA_TO_FLOAT4(44, 44, 45, 255));

	ClearScissorRect();

	return true;
}

//void GraphicsDeviceD3D11::BeginScene()
//{
//	//_deviceContext->OMSetDepthStencilState(_depthStencilState, 1);
//	//_deviceContext->OMSetRenderTargets(1, &_renderTargetView, _depthStencilView);

//	float blendFactor[4] = { 1.0f };
//	_deviceContext->OMSetBlendState(_transparentBlendState, 0/*blendFactor*/, 0xFFFFFFFF);

//	float clearCol[] = { 0.5f, 0.63f, 0.78f, 1.0f };

//	//_deviceContext->ClearRenderTargetView(_renderTargetView, clearCol);
//	//_deviceContext->ClearDepthStencilView(_depthStencilView, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
//}

//void GraphicsDeviceD3D11::EndScene()
//{
//	bool halfVSync = false;// g_pEnv->_timeManager->_frameCount % 2 == 0;

//	HRESULT hr = _swapChain->Present(0/*halfVSync ? 1 : 0*/, 0/*DXGI_PRESENT_DO_NOT_WAIT*/);

//	if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET)
//	{
//		//rfx::gResourceManager.OnLostDevice();
//	}
//}

Texture2D* GraphicsDeviceD3D11::GetBackBuffer(HexEngine::Window* window)
{
	// if no window is specified use the first back buffer that was created
	if (window == nullptr)
	{
		if (_deviceData.size() > 0)
			return _deviceData.begin()->second.backbuffer;
	}
	else
	{
		auto it = _deviceData.find(window);

		if (it == _deviceData.end())
			return nullptr;

		return it->second.backbuffer;
	}
	return nullptr;
}

Texture2D* GraphicsDeviceD3D11::CreateTexture(HexEngine::ITexture2D* clone)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	auto d3d11Clone = reinterpret_cast<Texture2D*>(clone);

	ID3D11Texture2D* nativeClone = reinterpret_cast<ID3D11Texture2D*>(d3d11Clone->GetNativePtr());

	assert(nativeClone != nullptr && "Texture to clone from doesn't have a valid native pointer");

	D3D11_TEXTURE2D_DESC desc;
	nativeClone->GetDesc(&desc);

	ID3D11Texture2D* nativeTex;
	CHECK_HR(_device->CreateTexture2D(&desc, nullptr, &nativeTex));

	Texture2D* texture = new Texture2D;

	texture->_width = d3d11Clone->_width;
	texture->_height = d3d11Clone->_height;
	texture->_texture = nativeTex;
	texture->_format = d3d11Clone->_format;
	texture->_rtvDimension = d3d11Clone->_rtvDimension;
	texture->_srvDimension = d3d11Clone->_srvDimension;
	texture->_dsvDimension = d3d11Clone->_dsvDimension;

	// If its a render target
	//
	if (desc.BindFlags & D3D11_BIND_RENDER_TARGET)
	{
		for (auto i = 0; i < desc.ArraySize; ++i)
		{
			CD3D11_RENDER_TARGET_VIEW_DESC rtvDesc(
				(D3D11_RTV_DIMENSION)d3d11Clone->_rtvDimension,
				(DXGI_FORMAT)desc.Format,
				0,
				i,
				1);

			ID3D11RenderTargetView* renderTargetView;
			CHECK_HR(_device->CreateRenderTargetView(texture->_texture, &rtvDesc, &renderTargetView));

			texture->_renderTargetView = renderTargetView;
		}
	}

	if (desc.BindFlags & D3D11_BIND_SHADER_RESOURCE)
	{
		for (auto i = 0; i < desc.ArraySize; ++i)
		{
			CD3D11_SHADER_RESOURCE_VIEW_DESC rtvDesc(
				(D3D11_SRV_DIMENSION)d3d11Clone->_srvDimension,
				(DXGI_FORMAT)desc.Format,
				0,
				1,
				i,
				1);

			ID3D11ShaderResourceView* shaderResourceView;
			CHECK_HR(_device->CreateShaderResourceView(texture->_texture, &rtvDesc, &shaderResourceView));

			texture->_shaderResourceView = shaderResourceView;
		}
	}

	if (desc.BindFlags & D3D11_BIND_DEPTH_STENCIL)
	{
		for (auto i = 0; i < desc.ArraySize; ++i)
		{
			CD3D11_DEPTH_STENCIL_VIEW_DESC dsvDesc(
				(D3D11_DSV_DIMENSION)d3d11Clone->_dsvDimension,
				(DXGI_FORMAT)desc.Format,
				0,
				i,
				1,
				0);

			ID3D11DepthStencilView* depthStencilView;
			CHECK_HR(_device->CreateDepthStencilView(texture->_texture, &dsvDesc, &depthStencilView));

			texture->_depthStencilView = depthStencilView;
		}
	}

	return texture;
}

Texture2D* GraphicsDeviceD3D11::CreateTexture2D(const HexEngine::TextureDesc& d, const HexEngine::SubresourceData* initial)
{
	D3D11_SUBRESOURCE_DATA subres = {};
	D3D11_SUBRESOURCE_DATA* subresPtr = nullptr;
	if (initial != nullptr && initial->data != nullptr)
	{
		subres.pSysMem          = initial->data;
		subres.SysMemPitch      = initial->rowPitchBytes;
		subres.SysMemSlicePitch = initial->slicePitchBytes;
		subresPtr = &subres;
	}

	return CreateTexture2D_Internal(
		d.width,
		d.height,
		HexEngine::ToDXGI(d.format),
		d.arraySize,
		HexEngine::ToD3D11BindFlags(d.bindFlags),
		d.mipLevels,
		d.sampleCount,
		d.sampleQuality,
		subresPtr,
		static_cast<D3D11_CPU_ACCESS_FLAG>(HexEngine::ToD3D11CpuAccessFlags(d.cpuAccess)),
		HexEngine::ToD3D11RtvDim(d.dimension, d.sampleCount),
		HexEngine::ToD3D11UavDim(d.dimension),
		HexEngine::ToD3D11SrvDim(d.dimension, d.arraySize, d.sampleCount),
		HexEngine::ToD3D11DsvDim(d.dimension, d.sampleCount),
		HexEngine::ToD3D11Usage(d.usage),
		HexEngine::ToD3D11MiscFlags(d.miscFlags));
}

Texture2D* GraphicsDeviceD3D11::CreateTexture2D_Internal(
	int32_t width,
	int32_t height,
	DXGI_FORMAT format,
	int32_t arraySize,
	uint32_t bindFlags,
	int32_t mipLevels,
	int32_t sampleCount,
	int32_t sampleQuality,
	D3D11_SUBRESOURCE_DATA* initialData,
	D3D11_CPU_ACCESS_FLAG access,
	D3D11_RTV_DIMENSION rtvDimension,
	D3D11_UAV_DIMENSION uavDimension,
	D3D11_SRV_DIMENSION srvDimension,
	D3D11_DSV_DIMENSION dsvDimension,
	D3D11_USAGE usage,
	uint32_t miscFlags)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	// Create the texture2D description
	//
	D3D11_TEXTURE2D_DESC desc = {};
	desc.Format = format;
	desc.BindFlags = bindFlags;
	desc.Width = width;
	desc.Height = height;
	// MipLevels semantics. D3D11 native: 0 = "generate full chain" (but only
	// if BIND_RENDER_TARGET is also set so the runtime can populate it),
	// positive N = exactly N explicit mips.
	//
	// HexEngine convention is different: nearly every existing call site
	// passes mipLevels=0 to mean "just one mip, no chain". The old impl of
	// this line accidentally clamped 0 -> 1 via a nonsense comparison
	// against D3D11_RESOURCE_MISC_GENERATE_MIPS (a misc-flag, not a count),
	// which is why call sites have stayed working for years. Passing
	// mipLevels through verbatim broke SHADER_RESOURCE-only textures (like
	// FreeType's font atlas) that pass 0 but never set BIND_RENDER_TARGET -
	// D3D11 rejects "MipLevels=0 without RENDER_TARGET" because it can't
	// auto-generate the chain without the RTV.
	//
	// Honour the engine convention: 0 -> 1. Callers that genuinely want
	// auto-mip-gen should pass a real count AND set RENDER_TARGET +
	// ResourceMiscFlags::GenerateMips.
	desc.MipLevels = mipLevels <= 0 ? 1 : mipLevels;
	desc.ArraySize = arraySize;
	desc.SampleDesc.Count = sampleCount;
	desc.SampleDesc.Quality = sampleQuality;
	desc.Usage = usage;
	desc.CPUAccessFlags = access;//(usage == D3D11_USAGE_STAGING ? (D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE) : 0);
	desc.MiscFlags = miscFlags;
	// D3D11 requires the TEXTURECUBE misc flag whenever the SRV is going
	// to be created as TEXTURECUBE / TEXTURECUBEARRAY. Auto-add it based
	// on the SRV dimension since the abstract layer doesn't surface this
	// flag (caller would have to know the D3D11 quirk). D3D12 derives
	// cubemap-ness purely from the SRV desc, so this is D3D11-specific.
	if (srvDimension == D3D11_SRV_DIMENSION_TEXTURECUBE ||
	    srvDimension == D3D11_SRV_DIMENSION_TEXTURECUBEARRAY)
	{
		desc.MiscFlags |= D3D11_RESOURCE_MISC_TEXTURECUBE;
	}

	ID3D11Texture2D* d3dTexture;
	CHECK_HR(_device->CreateTexture2D(&desc, initialData, &d3dTexture));

	Texture2D* texture = new Texture2D;

	// Set the initial texture data
	//
	texture->_width = width;
	texture->_height = height;
	texture->_texture = d3dTexture;
	texture->_format = format;
	texture->_rtvDimension = rtvDimension;
	texture->_srvDimension = srvDimension;
	texture->_dsvDimension = dsvDimension;

	// If its a render target
	//
	if (bindFlags & D3D11_BIND_RENDER_TARGET)
	{
		for (auto i = 0; i < arraySize; ++i)
		{
			CD3D11_RENDER_TARGET_VIEW_DESC rtvDesc((D3D11_RTV_DIMENSION)rtvDimension, (DXGI_FORMAT)format, 0, i, 1);

			ID3D11RenderTargetView* renderTargetView;
			CHECK_HR(_device->CreateRenderTargetView(texture->_texture, &rtvDesc, &renderTargetView));

			texture->_renderTargetView = renderTargetView;
		}
	}

	if (bindFlags & D3D11_BIND_SHADER_RESOURCE)
	{
		auto srvFormat = format;
		if (srvFormat == DXGI_FORMAT_R32_TYPELESS)
			srvFormat = DXGI_FORMAT_R32_FLOAT;
		else if (srvFormat == DXGI_FORMAT_R16_TYPELESS)
			srvFormat = DXGI_FORMAT_R16_FLOAT;
		else if (srvFormat == DXGI_FORMAT_R24G8_TYPELESS)
			srvFormat = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
		else if (srvFormat == DXGI_FORMAT_R32G8X24_TYPELESS)
			srvFormat = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;

		// Create a SINGLE SRV that views the entire texture (all slices,
		// all mips). The previous loop created per-slice SRVs but
		// overwrote `_shaderResourceView` each iteration, so for any
		// arraySize > 1 only the last slice was reachable - broken for
		// Texture2DArray and TextureCubeArray. Array textures need one
		// SRV viewing the whole array so the shader can index into it.
		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
		srvDesc.Format = srvFormat;
		srvDesc.ViewDimension = (D3D11_SRV_DIMENSION)srvDimension;
		switch (srvDimension)
		{
		case D3D11_SRV_DIMENSION_TEXTURE2D:
			srvDesc.Texture2D.MostDetailedMip = 0;
			srvDesc.Texture2D.MipLevels = static_cast<UINT>(desc.MipLevels);
			break;
		case D3D11_SRV_DIMENSION_TEXTURE2DMS:
			// No fields needed for MS - dimension alone is enough.
			break;
		case D3D11_SRV_DIMENSION_TEXTURE2DARRAY:
			srvDesc.Texture2DArray.MostDetailedMip = 0;
			srvDesc.Texture2DArray.MipLevels = static_cast<UINT>(desc.MipLevels);
			srvDesc.Texture2DArray.FirstArraySlice = 0;
			srvDesc.Texture2DArray.ArraySize = static_cast<UINT>(arraySize);
			break;
		case D3D11_SRV_DIMENSION_TEXTURECUBE:
			srvDesc.TextureCube.MostDetailedMip = 0;
			srvDesc.TextureCube.MipLevels = static_cast<UINT>(desc.MipLevels);
			break;
		case D3D11_SRV_DIMENSION_TEXTURECUBEARRAY:
			srvDesc.TextureCubeArray.MostDetailedMip = 0;
			srvDesc.TextureCubeArray.MipLevels = static_cast<UINT>(desc.MipLevels);
			srvDesc.TextureCubeArray.First2DArrayFace = 0;
			// arraySize for a cubemap array is total faces (6 * cubes);
			// NumCubes is the cube count.
			srvDesc.TextureCubeArray.NumCubes = static_cast<UINT>(arraySize / 6);
			break;
		default:
			// Let runtime infer for unknown dimensions.
			break;
		}

		ID3D11ShaderResourceView* shaderResourceView = nullptr;
		CHECK_HR(_device->CreateShaderResourceView(texture->_texture, &srvDesc, &shaderResourceView));
		texture->_shaderResourceView = shaderResourceView;
	}

	if (bindFlags & D3D11_BIND_DEPTH_STENCIL)
	{
		for (auto i = 0; i < arraySize; ++i)
		{
			auto dsvFormat = format;

			/*if (dsvFormat == DXGI_FORMAT_R32_TYPELESS)
				dsvFormat = DXGI_FORMAT_D32_FLOAT;*/

			if (dsvFormat == DXGI_FORMAT_R32_TYPELESS)
				dsvFormat = DXGI_FORMAT_D32_FLOAT;
			else if (dsvFormat == DXGI_FORMAT_R16_TYPELESS)
				dsvFormat = DXGI_FORMAT_D16_UNORM;
			else if (dsvFormat == DXGI_FORMAT_R24G8_TYPELESS)
				dsvFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
			else if (dsvFormat == DXGI_FORMAT_R32G8X24_TYPELESS)
				dsvFormat = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;


			CD3D11_DEPTH_STENCIL_VIEW_DESC dsvDesc(
				(D3D11_DSV_DIMENSION)dsvDimension,
				dsvFormat,
				0,
				i,
				1,
				0);

			ID3D11DepthStencilView* depthStencilView;
			CHECK_HR(_device->CreateDepthStencilView(texture->_texture, &dsvDesc, &depthStencilView));

			texture->_depthStencilView = depthStencilView;
		}
	}

	return texture;
}

//Texture2D* GraphicsDeviceD3D11::CreateTexture2D(
//	int32_t width,
//	int32_t height,
//	DXGI_FORMAT format,
//	int32_t arraySize,
//	uint32_t bindFlags,
//	int32_t mipLevels,
//	int32_t sampleCount,
//	int32_t sampleQuality,
//	D3D11_SUBRESOURCE_DATA* initialData,
//	D3D11_RTV_DIMENSION rtvDimension,
//	D3D11_UAV_DIMENSION uavDimension,
//	D3D11_SRV_DIMENSION srvDimension,
//	D3D11_DSV_DIMENSION dsvDimension)
//{
//	std::lock_guard<std::recursive_mutex> lock(_lock);

//	// Create the texture2D description
//	//
//	D3D11_TEXTURE2D_DESC desc = {};
//	desc.Format = static_cast<DXGI_FORMAT>(format); // the format structure is 1:1
//	desc.BindFlags = bindFlags;
//	desc.Width = width;
//	desc.Height = height;
//	desc.MipLevels = mipLevels != 1 ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
//	desc.ArraySize = arraySize;
//	desc.SampleDesc.Count = sampleCount;
//	desc.SampleDesc.Quality = sampleQuality;
//	desc.Usage = D3D11_USAGE_DEFAULT;
//	desc.CPUAccessFlags = 0;
//	desc.MiscFlags = 0;

//	/*D3D11_SUBRESOURCE_DATA data;
//	data.pSysMem = initialData.data();
//	data.SysMemPitch = initialData.size();
//	data.SysMemSlicePitch = 0;*/

//	ID3D11Texture2D* d3dTexture;
//	CHECK_HR(_device->CreateTexture2D(&desc, initialData, &d3dTexture));

//	Texture2D* texture = new Texture2D;

//	// Set the initial texture data
//	//
//	texture->_width = width;
//	texture->_height = height;
//	texture->_texture = d3dTexture;
//	texture->_format = format;
//	texture->_rtvDimension = rtvDimension;
//	texture->_srvDimension = srvDimension;
//	texture->_dsvDimension = dsvDimension;

//	// If its a render target
//	//
//	if (bindFlags & D3D11_BIND_RENDER_TARGET)
//	{
//		for (auto i = 0; i < arraySize; ++i)
//		{
//			CD3D11_RENDER_TARGET_VIEW_DESC rtvDesc((D3D11_RTV_DIMENSION)rtvDimension, (DXGI_FORMAT)format, 0, i, 1);

//			ID3D11RenderTargetView* renderTargetView;
//			CHECK_HR(_device->CreateRenderTargetView(texture->_texture, &rtvDesc, &renderTargetView));

//			texture->_renderTargetView = renderTargetView;
//		}
//	}

//	if (bindFlags & D3D11_BIND_SHADER_RESOURCE)
//	{
//		for (auto i = 0; i < arraySize; ++i)
//		{
//			CD3D11_SHADER_RESOURCE_VIEW_DESC rtvDesc((D3D11_SRV_DIMENSION)srvDimension, (DXGI_FORMAT)format, 0, 1, i, 1);

//			ID3D11ShaderResourceView* shaderResourceView;
//			CHECK_HR(_device->CreateShaderResourceView(texture->_texture, &rtvDesc, &shaderResourceView));

//			texture->_shaderResourceView = shaderResourceView;
//		}
//	}

//	if (bindFlags & D3D11_BIND_DEPTH_STENCIL)
//	{
//		for (auto i = 0; i < arraySize; ++i)
//		{
//			CD3D11_DEPTH_STENCIL_VIEW_DESC dsvDesc(
//				(D3D11_DSV_DIMENSION)dsvDimension,
//				(DXGI_FORMAT)format,
//				0,
//				i,
//				1,
//				0);

//			ID3D11DepthStencilView* depthStencilView;
//			CHECK_HR(_device->CreateDepthStencilView(texture->_texture, &dsvDesc, &depthStencilView));

//			texture->_depthStencilView = depthStencilView;
//		}
//	}

//	return texture;
//}

Texture3D* GraphicsDeviceD3D11::CreateTexture3D(const HexEngine::TextureDesc& d, const HexEngine::SubresourceData* initial)
{
	D3D11_SUBRESOURCE_DATA subres = {};
	D3D11_SUBRESOURCE_DATA* subresPtr = nullptr;
	if (initial != nullptr && initial->data != nullptr)
	{
		subres.pSysMem          = initial->data;
		subres.SysMemPitch      = initial->rowPitchBytes;
		subres.SysMemSlicePitch = initial->slicePitchBytes;
		subresPtr = &subres;
	}

	return CreateTexture3D_Internal(
		d.width,
		d.height,
		d.depth,
		HexEngine::ToDXGI(d.format),
		d.arraySize,
		HexEngine::ToD3D11BindFlags(d.bindFlags),
		d.mipLevels,
		d.sampleCount,
		d.sampleQuality,
		subresPtr,
		HexEngine::ToD3D11RtvDim(d.dimension == HexEngine::ResourceDimension::Unknown ? HexEngine::ResourceDimension::Texture3D : d.dimension, d.sampleCount),
		HexEngine::ToD3D11UavDim(d.dimension == HexEngine::ResourceDimension::Unknown ? HexEngine::ResourceDimension::Texture3D : d.dimension),
		HexEngine::ToD3D11SrvDim(d.dimension == HexEngine::ResourceDimension::Unknown ? HexEngine::ResourceDimension::Texture3D : d.dimension, d.arraySize, d.sampleCount),
		HexEngine::ToD3D11DsvDim(d.dimension, d.sampleCount));
}

Texture3D* GraphicsDeviceD3D11::CreateTexture3D_Internal(
	int32_t width,
	int32_t height,
	int32_t depth,
	DXGI_FORMAT format,
	int32_t arraySize,
	uint32_t bindFlags,
	int32_t mipLevels,
	int32_t sampleCount,
	int32_t sampleQuality,
	D3D11_SUBRESOURCE_DATA* initialData,
	D3D11_RTV_DIMENSION rtvDimension,
	D3D11_UAV_DIMENSION uavDimension,
	D3D11_SRV_DIMENSION srvDimension,
	D3D11_DSV_DIMENSION dsvDimension)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	// Create the texture2D description
	//
	D3D11_TEXTURE3D_DESC desc = {};
	desc.Format = static_cast<DXGI_FORMAT>(format); // the format structure is 1:1
	desc.BindFlags = bindFlags;
	desc.Width = width;
	desc.Height = height;
	desc.Depth = depth;
	desc.MipLevels = std::max(1, mipLevels);
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.CPUAccessFlags = 0;
	const bool supportsAutoMipGen =
		(desc.MipLevels != 1) &&
		((bindFlags & D3D11_BIND_RENDER_TARGET) != 0) &&
		((bindFlags & D3D11_BIND_SHADER_RESOURCE) != 0);
	desc.MiscFlags = supportsAutoMipGen ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;

	/*D3D11_SUBRESOURCE_DATA data;
	data.pSysMem = initialData.data();
	data.SysMemPitch = initialData.size();
	data.SysMemSlicePitch = 0;*/

	ID3D11Texture3D* d3dTexture;
	CHECK_HR(_device->CreateTexture3D(&desc, initialData, &d3dTexture));

	Texture3D* texture = new Texture3D;

	// Set the initial texture data
	//
	texture->_width = width;
	texture->_height = height;
	texture->_depth = depth;
	texture->_texture = d3dTexture;
	texture->_format = format;
	texture->_rtvDimension = rtvDimension;
	texture->_srvDimension = srvDimension;
	texture->_dsvDimension = dsvDimension;

	// If its a render target
	//
	if (bindFlags & D3D11_BIND_RENDER_TARGET)
	{
		for (auto i = 0; i < arraySize; ++i)
		{
			CD3D11_RENDER_TARGET_VIEW_DESC rtvDesc((D3D11_RTV_DIMENSION)rtvDimension, (DXGI_FORMAT)format, 0, i, 1);

			ID3D11RenderTargetView* renderTargetView;
			CHECK_HR(_device->CreateRenderTargetView(texture->_texture, &rtvDesc, &renderTargetView));

			texture->_renderTargetView = renderTargetView;
		}
	}

	if (bindFlags & D3D11_BIND_SHADER_RESOURCE)
	{
		for (auto i = 0; i < arraySize; ++i)
		{
			CD3D11_SHADER_RESOURCE_VIEW_DESC rtvDesc((D3D11_SRV_DIMENSION)srvDimension, (DXGI_FORMAT)format, 0, 1, i, 1);

			ID3D11ShaderResourceView* shaderResourceView;
			CHECK_HR(_device->CreateShaderResourceView(texture->_texture, &rtvDesc, &shaderResourceView));

			texture->_shaderResourceView = shaderResourceView;
		}
	}

	if (bindFlags & D3D11_BIND_UNORDERED_ACCESS)
	{
		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
		uavDesc.Format = format;
		uavDesc.ViewDimension = uavDimension == D3D11_UAV_DIMENSION_UNKNOWN ? D3D11_UAV_DIMENSION_TEXTURE3D : uavDimension;
		uavDesc.Texture3D.MipSlice = 0;
		uavDesc.Texture3D.FirstWSlice = 0;
		uavDesc.Texture3D.WSize = static_cast<UINT>(depth);

		ID3D11UnorderedAccessView* unorderedAccessView = nullptr;
		CHECK_HR(_device->CreateUnorderedAccessView(texture->_texture, &uavDesc, &unorderedAccessView));
		texture->_unorderedAccessView = unorderedAccessView;
	}

	if (bindFlags & D3D11_BIND_DEPTH_STENCIL)
	{
		for (auto i = 0; i < arraySize; ++i)
		{
			CD3D11_DEPTH_STENCIL_VIEW_DESC dsvDesc(
				(D3D11_DSV_DIMENSION)dsvDimension,
				(DXGI_FORMAT)format,
				0,
				i,
				1,
				0);

			ID3D11DepthStencilView* depthStencilView;
			CHECK_HR(_device->CreateDepthStencilView(texture->_texture, &dsvDesc, &depthStencilView));

			texture->_depthStencilView = depthStencilView;
		}
	}

	return texture;
}

void GraphicsDeviceD3D11::GetBackBufferDimensions(uint32_t& width, uint32_t& height)
{
	width = _bbufferWidth;
	height = _bbufferHeight;
}

VertexBuffer* GraphicsDeviceD3D11::CreateVertexBuffer(const HexEngine::BufferDesc& d, const void* initialData)
{
	return CreateVertexBuffer_Internal(
		static_cast<int32_t>(d.byteWidth),
		d.byteStride,
		HexEngine::ToD3D11Usage(d.usage),
		HexEngine::ToD3D11CpuAccessFlags(d.cpuAccess),
		initialData);
}

VertexBuffer* GraphicsDeviceD3D11::CreateVertexBuffer_Internal(int32_t byteWidth, uint32_t byteStride, D3D11_USAGE usage, uint32_t cpuAccessFlags, const void* vertices)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	D3D11_BUFFER_DESC desc;
	desc.ByteWidth = byteWidth;
	desc.StructureByteStride = byteStride;
	desc.Usage = usage;
	desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
	desc.CPUAccessFlags = cpuAccessFlags;
	desc.MiscFlags = 0;

	D3D11_SUBRESOURCE_DATA vertexData = { 0 };
	D3D11_SUBRESOURCE_DATA* initPtr = nullptr;
	if (vertices != nullptr)
	{
		vertexData.pSysMem = vertices;
		vertexData.SysMemPitch = 0;
		vertexData.SysMemSlicePitch = 0;
		initPtr = &vertexData;
	}

	ID3D11Buffer* d3dBuffer;
	CHECK_HR(_device->CreateBuffer(&desc, initPtr, &d3dBuffer));

	VertexBuffer* buffer = new VertexBuffer;
	buffer->_buffer = d3dBuffer;
	buffer->_stride = byteStride;

	return buffer;
}

IndexBuffer* GraphicsDeviceD3D11::CreateIndexBuffer(const HexEngine::BufferDesc& d, const void* initialData)
{
	return CreateIndexBuffer_Internal(
		static_cast<int32_t>(d.byteWidth),
		d.byteStride,
		HexEngine::ToD3D11Usage(d.usage),
		HexEngine::ToD3D11CpuAccessFlags(d.cpuAccess),
		initialData);
}

IndexBuffer* GraphicsDeviceD3D11::CreateIndexBuffer_Internal(int32_t byteWidth, uint32_t byteStride, D3D11_USAGE usage, uint32_t cpuAccessFlags, const void* indices)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (indices != nullptr && cpuAccessFlags != 0)
	{
		LOG_CRIT("An index buffer must have CPU access flags with 0 when created with initial data. CPUAccessFlags = 0x%X", cpuAccessFlags);
		return nullptr;
	}

	D3D11_BUFFER_DESC desc;
	desc.ByteWidth = byteWidth;
	desc.StructureByteStride = byteStride;
	desc.Usage = usage;
	desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
	desc.CPUAccessFlags = cpuAccessFlags;
	desc.MiscFlags = 0;

	D3D11_SUBRESOURCE_DATA indexData = { 0 };
	D3D11_SUBRESOURCE_DATA* initPtr = nullptr;
	if (indices != nullptr)
	{
		indexData.pSysMem = indices;
		initPtr = &indexData;
	}

	ID3D11Buffer* d3dBuffer;
	CHECK_HR(_device->CreateBuffer(&desc, initPtr, &d3dBuffer));

	IndexBuffer* buffer = new IndexBuffer;
	buffer->_buffer = d3dBuffer;

	return buffer;
}

ShaderStageImpl<ID3D11VertexShader>* GraphicsDeviceD3D11::CreateVertexShader(std::vector<uint8_t>& shaderCode)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	ID3D11VertexShader* d3dShader;
	CHECK_HR(_device->CreateVertexShader(shaderCode.data(), shaderCode.size(), nullptr, &d3dShader));

	ShaderStageImpl<ID3D11VertexShader>* shader = new ShaderStageImpl<ID3D11VertexShader>;
	shader->_shader = d3dShader;
	shader->_shaderCode = shaderCode;

	return shader;
}

ShaderStageImpl<ID3D11PixelShader>* GraphicsDeviceD3D11::CreatePixelShader(std::vector<uint8_t>& shaderCode)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	ID3D11PixelShader* d3dShader;
	CHECK_HR(_device->CreatePixelShader((void*)shaderCode.data(), shaderCode.size(), nullptr, &d3dShader));

	ShaderStageImpl<ID3D11PixelShader>* shader = new ShaderStageImpl<ID3D11PixelShader>;
	shader->_shader = d3dShader;
	shader->_shaderCode = shaderCode;

	return shader;
}

ShaderStageImpl<ID3D11HullShader>* GraphicsDeviceD3D11::CreateHullShader(std::vector<uint8_t>& shaderCode)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	ID3D11HullShader* d3dShader = nullptr;
	CHECK_HR(_device->CreateHullShader(shaderCode.data(), shaderCode.size(), nullptr, &d3dShader));

	auto* shader = new ShaderStageImpl<ID3D11HullShader>;
	shader->_shader = d3dShader;
	shader->_shaderCode = shaderCode;
	return shader;
}

ShaderStageImpl<ID3D11DomainShader>* GraphicsDeviceD3D11::CreateDomainShader(std::vector<uint8_t>& shaderCode)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	ID3D11DomainShader* d3dShader = nullptr;
	CHECK_HR(_device->CreateDomainShader(shaderCode.data(), shaderCode.size(), nullptr, &d3dShader));

	auto* shader = new ShaderStageImpl<ID3D11DomainShader>;
	shader->_shader = d3dShader;
	shader->_shaderCode = shaderCode;
	return shader;
}

ShaderStageImpl<ID3D11ComputeShader>* GraphicsDeviceD3D11::CreateComputeShader(std::vector<uint8_t>& shaderCode)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	ID3D11ComputeShader* d3dShader = nullptr;
	CHECK_HR(_device->CreateComputeShader(shaderCode.data(), shaderCode.size(), nullptr, &d3dShader));

	auto* shader = new ShaderStageImpl<ID3D11ComputeShader>;
	shader->_shader = d3dShader;
	shader->_shaderCode = shaderCode;
	return shader;
}

ShaderStageImpl<ID3D11GeometryShader>* GraphicsDeviceD3D11::CreateGeometryShader(std::vector<uint8_t>& shaderCode)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	ID3D11GeometryShader* d3dShader = nullptr;
	CHECK_HR(_device->CreateGeometryShader(shaderCode.data(), shaderCode.size(), nullptr, &d3dShader));

	auto* shader = new ShaderStageImpl<ID3D11GeometryShader>;
	shader->_shader = d3dShader;
	shader->_shaderCode = shaderCode;
	return shader;
}

ShaderStageImpl<ID3D11ComputeShader>* GraphicsDeviceD3D11::CreateComputeShaderFromSource(const std::string& shaderSource, const std::string& entryPoint)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	ID3DBlob* shaderBlob = nullptr;
	ID3DBlob* errorBlob = nullptr;
	const HRESULT compileHr = D3DCompile(
		shaderSource.data(),
		shaderSource.size(),
		"RuntimeComputeShader",
		nullptr,
		nullptr,
		entryPoint.c_str(),
		"cs_5_0",
		0,
		0,
		&shaderBlob,
		&errorBlob);

	if (FAILED(compileHr) || shaderBlob == nullptr)
	{
		if (errorBlob != nullptr)
		{
			LOG_CRIT("CreateComputeShaderFromSource compile failed: %s", reinterpret_cast<const char*>(errorBlob->GetBufferPointer()));
			errorBlob->Release();
		}
		SAFE_RELEASE(shaderBlob);
		return nullptr;
	}

	std::vector<uint8_t> shaderCode(shaderBlob->GetBufferSize());
	memcpy(shaderCode.data(), shaderBlob->GetBufferPointer(), shaderBlob->GetBufferSize());
	SAFE_RELEASE(shaderBlob);
	SAFE_RELEASE(errorBlob);
	return CreateComputeShader(shaderCode);
}

InputLayout* GraphicsDeviceD3D11::CreateInputLayout(const HexEngine::InputElement* elements, uint32_t numElements, const std::vector<uint8_t>& vertexShaderBinary)
{
	if (elements == nullptr || numElements == 0)
		return nullptr;

	// Convert each HexEngine::InputElement to D3D11_INPUT_ELEMENT_DESC.
	// We keep the semantic-name strings alive via a local vector since
	// D3D11_INPUT_ELEMENT_DESC stores raw const char* pointers.
	std::vector<D3D11_INPUT_ELEMENT_DESC> d3dElems(numElements);
	for (uint32_t i = 0; i < numElements; ++i)
	{
		const auto& e = elements[i];
		auto& out = d3dElems[i];
		out.SemanticName         = e.semanticName.c_str();
		out.SemanticIndex        = e.semanticIndex;
		out.Format               = HexEngine::ToDXGI(e.format);
		out.InputSlot            = e.inputSlot;
		out.AlignedByteOffset    = (e.alignedByteOffset == 0xFFFFFFFFu) ? D3D11_APPEND_ALIGNED_ELEMENT : e.alignedByteOffset;
		out.InputSlotClass       = e.perInstance ? D3D11_INPUT_PER_INSTANCE_DATA : D3D11_INPUT_PER_VERTEX_DATA;
		out.InstanceDataStepRate = e.instanceDataStepRate;
	}

	return CreateInputLayout_Internal(d3dElems.data(), numElements, vertexShaderBinary);
}

InputLayout* GraphicsDeviceD3D11::CreateInputLayout_Internal(D3D11_INPUT_ELEMENT_DESC* desc, uint32_t numElements, const std::vector<uint8_t>& vertexShaderBinary)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	ID3D11InputLayout* d3dLayout;
	CHECK_HR(_device->CreateInputLayout(desc, numElements, vertexShaderBinary.data(), vertexShaderBinary.size(), &d3dLayout));

	InputLayout* layout = new InputLayout;
	layout->_inputLayout = d3dLayout;

	return layout;
}

ConstantBuffer* GraphicsDeviceD3D11::CreateConstantBuffer(uint32_t size)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	D3D11_BUFFER_DESC desc = {};
	desc.ByteWidth = size;
	desc.Usage = D3D11_USAGE_DYNAMIC;
	desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	desc.MiscFlags = 0;
	desc.StructureByteStride = 0;

	ID3D11Buffer* d3dBuffer;
	CHECK_HR(_device->CreateBuffer(&desc, nullptr, &d3dBuffer));

	ConstantBuffer* buffer = new ConstantBuffer(size);
	buffer->_buffer = d3dBuffer;

	return buffer;
}

StructuredBuffer* GraphicsDeviceD3D11::CreateStructuredBuffer(
	uint32_t elementStride,
	uint32_t elementCount,
	HexEngine::StructuredBufferFlags flags,
	HexEngine::ResourceUsage usageNeutral,
	HexEngine::CpuAccess cpuAccessNeutral,
	const void* initialData)
{
	const D3D11_USAGE usage = HexEngine::ToD3D11Usage(usageNeutral);
	const uint32_t cpuAccessFlags = HexEngine::ToD3D11CpuAccessFlags(cpuAccessNeutral);
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (elementStride == 0 || elementCount == 0)
	{
		return nullptr;
	}

	D3D11_BUFFER_DESC desc = {};
	desc.ByteWidth = elementStride * elementCount;
	desc.Usage = usage;
	desc.BindFlags = 0;
	if (HEX_HASFLAG(flags, HexEngine::StructuredBufferFlags::ShaderResource))
	{
		desc.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
	}
	if (HEX_HASFLAG(flags, HexEngine::StructuredBufferFlags::UnorderedAccess))
	{
		desc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
	}
	desc.CPUAccessFlags = cpuAccessFlags;
	desc.MiscFlags = HEX_HASFLAG(flags, HexEngine::StructuredBufferFlags::DrawIndirectArgs) ?
		D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS :
		D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
	desc.StructureByteStride = HEX_HASFLAG(flags, HexEngine::StructuredBufferFlags::DrawIndirectArgs) ? 0u : elementStride;

	D3D11_SUBRESOURCE_DATA initial = {};
	D3D11_SUBRESOURCE_DATA* initialPtr = nullptr;
	if (initialData != nullptr)
	{
		initial.pSysMem = initialData;
		initialPtr = &initial;
	}

	ID3D11Buffer* d3dBuffer = nullptr;
	CHECK_HR(_device->CreateBuffer(&desc, initialPtr, &d3dBuffer));

	auto* buffer = new StructuredBuffer;
	buffer->_buffer = d3dBuffer;
	buffer->_elementStride = elementStride;
	buffer->_elementCount = elementCount;
	buffer->_cpuAccessFlags = cpuAccessFlags;
	buffer->_usage = usage;
	buffer->_flags = flags;

	if (HEX_HASFLAG(flags, HexEngine::StructuredBufferFlags::ShaderResource))
	{
		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
		srvDesc.Format = DXGI_FORMAT_UNKNOWN;
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		srvDesc.Buffer.FirstElement = 0;
		srvDesc.Buffer.NumElements = elementCount;
		CHECK_HR(_device->CreateShaderResourceView(d3dBuffer, &srvDesc, &buffer->_shaderResourceView));
	}

	if (HEX_HASFLAG(flags, HexEngine::StructuredBufferFlags::UnorderedAccess))
	{
		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
		uavDesc.Format = DXGI_FORMAT_UNKNOWN;
		uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
		uavDesc.Buffer.FirstElement = 0;
		uavDesc.Buffer.NumElements = elementCount;
		if (HEX_HASFLAG(flags, HexEngine::StructuredBufferFlags::AppendConsume))
		{
			uavDesc.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_APPEND;
		}
		CHECK_HR(_device->CreateUnorderedAccessView(d3dBuffer, &uavDesc, &buffer->_unorderedAccessView));
	}

	return buffer;
}

ConstantBuffer* GraphicsDeviceD3D11::GetEngineConstantBuffer(HexEngine::EngineConstantBuffer buffer)
{
	uint32_t idx = static_cast<uint32_t>(buffer);

	if (idx < 0 || idx >= (uint32_t)HexEngine::EngineConstantBuffer::NumEngineConstantBuffers)
		return nullptr;

	return _engineConstantBuffers[idx];
}

/*ID3D11Device*/void* GraphicsDeviceD3D11::GetNativeDevice()
{
	return _device;
}

/*ID3D11DeviceContext*/void* GraphicsDeviceD3D11::GetNativeDeviceContext()
{
	return _deviceContext;
}

void GraphicsDeviceD3D11::SetVertexBuffer(uint32_t slot, HexEngine::IVertexBuffer* buffer)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (buffer)
	{
		if (buffer != _prevRenderState._vbuffer)
		{
			ID3D11Buffer* nativeBuffer = reinterpret_cast<ID3D11Buffer*>(buffer->GetNativePtr());
			uint32_t stride = buffer->GetStride();
			uint32_t offset = 0;

			_deviceContext->IASetVertexBuffers(slot, 1, &nativeBuffer, &stride, &offset);

			_prevRenderState._vbuffer = buffer;
		}
	}
	else
	{
		ID3D11Buffer* nativeBuffer = nullptr;
		uint32_t stride = 0;
		uint32_t offset = 0;

		_deviceContext->IASetVertexBuffers(slot, 1, &nativeBuffer, &stride, &offset);
	}
}

void GraphicsDeviceD3D11::SetIndexBuffer(HexEngine::IIndexBuffer* buffer)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	assert(buffer != nullptr && "IIndexBuffer cannot be null");

	if (buffer != _prevRenderState._ibuffer)
	{
		ID3D11Buffer* nativeBuffer = reinterpret_cast<ID3D11Buffer*>(buffer->GetNativePtr());

		auto dxgiFormat = sizeof(HexEngine::MeshIndexFormat) == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;

		_deviceContext->IASetIndexBuffer(nativeBuffer, dxgiFormat, 0);

		_prevRenderState._ibuffer = buffer;
	}
}

void GraphicsDeviceD3D11::SetTopology(HexEngine::PrimitiveTopology topologyNeutral)
{
	const D3D_PRIMITIVE_TOPOLOGY topology = HexEngine::ToD3D11Topology(topologyNeutral);
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (topology != _prevRenderState._topology)
	{
		_deviceContext->IASetPrimitiveTopology(topology);

		_prevRenderState._topology = topology;
	}
}

void GraphicsDeviceD3D11::SetVertexShader(HexEngine::IShaderStage* shader)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (shader != _prevRenderState._vertexShader)
	{
		if (shader)
		{
			_deviceContext->VSSetShader(reinterpret_cast<ID3D11VertexShader*>(shader->GetNativePtr()), nullptr, 0);
		}
		else
		{
			_deviceContext->VSSetShader(nullptr, nullptr, 0);
		}

		_prevRenderState._vertexShader = shader;
	}
}

void GraphicsDeviceD3D11::SetPixelShader(HexEngine::IShaderStage* shader)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (shader != _prevRenderState._pixelShader)
	{
		if (shader)
		{
			_deviceContext->PSSetShader(reinterpret_cast<ID3D11PixelShader*>(shader->GetNativePtr()), nullptr, 0);
		}
		else
		{
			_deviceContext->PSSetShader(nullptr, nullptr, 0);
		}

		_prevRenderState._pixelShader = shader;
	}
}

void GraphicsDeviceD3D11::SetGeometryShader(HexEngine::IShaderStage* shader)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (shader != _prevRenderState._geometryShader)
	{
		_deviceContext->GSSetShader(shader ? reinterpret_cast<ID3D11GeometryShader*>(shader->GetNativePtr()) : nullptr, nullptr, 0);
		_prevRenderState._geometryShader = shader;
	}
}

void GraphicsDeviceD3D11::SetHullShader(HexEngine::IShaderStage* shader)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (shader != _prevRenderState._hullShader)
	{
		_deviceContext->HSSetShader(shader ? reinterpret_cast<ID3D11HullShader*>(shader->GetNativePtr()) : nullptr, nullptr, 0);
		_prevRenderState._hullShader = shader;
	}
}

void GraphicsDeviceD3D11::SetDomainShader(HexEngine::IShaderStage* shader)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (shader != _prevRenderState._domainShader)
	{
		_deviceContext->DSSetShader(shader ? reinterpret_cast<ID3D11DomainShader*>(shader->GetNativePtr()) : nullptr, nullptr, 0);
		_prevRenderState._domainShader = shader;
	}
}

void GraphicsDeviceD3D11::SetComputeShader(HexEngine::IShaderStage* shader)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	_deviceContext->CSSetShader(shader ? reinterpret_cast<ID3D11ComputeShader*>(shader->GetNativePtr()) : nullptr, nullptr, 0);
}

void GraphicsDeviceD3D11::SetInputLayout(HexEngine::IInputLayout* layout)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	_deviceContext->IASetInputLayout(layout ? reinterpret_cast<ID3D11InputLayout*>(layout->GetNativePtr()) : nullptr);
}

void GraphicsDeviceD3D11::SetConstantBufferVS(uint32_t slot, HexEngine::IConstantBuffer* buffer)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (_prevRenderState._vsConstant != buffer)
	{
		ID3D11Buffer* bufferArray[] = { buffer ? reinterpret_cast<ID3D11Buffer*>(buffer->GetNativePtr()) : nullptr };

		_deviceContext->VSSetConstantBuffers(slot, 1, bufferArray);

		_prevRenderState._vsConstant = buffer;
	}
}

void GraphicsDeviceD3D11::SetConstantBufferPS(uint32_t slot, HexEngine::IConstantBuffer* buffer)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (_prevRenderState._psConstant != buffer)
	{
		ID3D11Buffer* bufferArray[] = { buffer ? reinterpret_cast<ID3D11Buffer*>(buffer->GetNativePtr()) : nullptr };

		_deviceContext->PSSetConstantBuffers(slot, 1, bufferArray);

		_prevRenderState._psConstant = buffer;
	}
}

void GraphicsDeviceD3D11::SetConstantBufferGS(uint32_t slot, HexEngine::IConstantBuffer* buffer)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (_prevRenderState._gsConstant != buffer)
	{
		ID3D11Buffer* bufferArray[] = { buffer ? reinterpret_cast<ID3D11Buffer*>(buffer->GetNativePtr()) : nullptr };
		_deviceContext->GSSetConstantBuffers(slot, 1, bufferArray);
		_prevRenderState._gsConstant = buffer;
	}
}

void GraphicsDeviceD3D11::SetConstantBufferHS(uint32_t slot, HexEngine::IConstantBuffer* buffer)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	ID3D11Buffer* bufferArray[] = { buffer ? reinterpret_cast<ID3D11Buffer*>(buffer->GetNativePtr()) : nullptr };
	_deviceContext->HSSetConstantBuffers(slot, 1, bufferArray);
}

void GraphicsDeviceD3D11::SetConstantBufferDS(uint32_t slot, HexEngine::IConstantBuffer* buffer)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	ID3D11Buffer* bufferArray[] = { buffer ? reinterpret_cast<ID3D11Buffer*>(buffer->GetNativePtr()) : nullptr };
	_deviceContext->DSSetConstantBuffers(slot, 1, bufferArray);
}

void GraphicsDeviceD3D11::SetConstantBufferCS(uint32_t slot, HexEngine::IConstantBuffer* buffer)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	ID3D11Buffer* bufferArray[] = { buffer ? reinterpret_cast<ID3D11Buffer*>(buffer->GetNativePtr()) : nullptr };
	_deviceContext->CSSetConstantBuffers(slot, 1, bufferArray);
}

void GraphicsDeviceD3D11::SetTexture2D(uint32_t slot, HexEngine::ITexture2D* texture)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (texture)
	{
		const auto hasOutputHazard = [this, texture]()
		{
			if (texture == _boundDepthStencil)
			{
				return true;
			}

			for (HexEngine::ITexture2D* boundTarget : _boundRenderTargets)
			{
				if (texture == boundTarget)
				{
					return true;
				}
			}

			return false;
		};

		if (hasOutputHazard())
		{
			// SRV/RTV-DSV overlap is invalid in D3D11; unbind outputs first.
			_deviceContext->OMSetRenderTargets(0, nullptr, nullptr);
			_boundRenderTargets.clear();
			_boundDepthStencil = nullptr;
		}

		auto tex = reinterpret_cast<Texture2D*>(texture);

		SetPixelShaderResourceRaw(slot, tex->_shaderResourceView);
	}
	else
	{
		SetPixelShaderResourceRaw(slot, (ID3D11ShaderResourceView*)nullptr);
	}

	//if (texture)
	//{
	//	auto tex = reinterpret_cast<Texture2D*>(texture);

	//	if (tex->_shaderResourceView.size() > 0)
	//	{
	//		ID3D11ShaderResourceView* srv[] = { tex->_shaderResourceView.at(0)/*, _gbuffer._depth->_shaderResourceView.at(0)*/ };
	//		_deviceContext->PSSetShaderResources(slot, 1, srv);
	//	}
	//}
	/*else
	{
		ID3D11ShaderResourceView* null = nullptr;
		_deviceContext->PSSetShaderResources(slot, 1, &null);
	}*/
}

void GraphicsDeviceD3D11::SetTexture2D(HexEngine::ITexture2D* texture)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (texture == nullptr)
	{
		SetPixelShaderResourceRaw((ID3D11ShaderResourceView*)nullptr);
		return;
	}
	auto tex = reinterpret_cast<Texture2D*>(texture);

	if (!tex->_shaderResourceView)
	{
		LOG_CRIT("tex->_shaderResourceView cannot be NULL!");
		return;
	}

	const auto hasOutputHazard = [this, texture]()
	{
		if (texture == _boundDepthStencil)
		{
			return true;
		}

		for (HexEngine::ITexture2D* boundTarget : _boundRenderTargets)
		{
			if (texture == boundTarget)
			{
				return true;
			}
		}

		return false;
	};

	if (hasOutputHazard())
	{
		// SRV/RTV-DSV overlap is invalid in D3D11; unbind outputs first.
		_deviceContext->OMSetRenderTargets(0, nullptr, nullptr);
		_boundRenderTargets.clear();
		_boundDepthStencil = nullptr;
	}

	SetPixelShaderResourceRaw(tex->_shaderResourceView);
}

void GraphicsDeviceD3D11::SetTexture3D(HexEngine::ITexture3D* texture)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (texture == nullptr)
	{
		SetPixelShaderResourceRaw((ID3D11ShaderResourceView*)nullptr);
		return;
	}
	auto tex = reinterpret_cast<Texture3D*>(texture);

	if (!tex->_shaderResourceView)
	{
		LOG_CRIT("tex->_shaderResourceView cannot be NULL!");
		return;
	}

	SetPixelShaderResourceRaw(tex->_shaderResourceView);
}

void GraphicsDeviceD3D11::SetGeometryTexture3D(uint32_t slot, HexEngine::ITexture3D* texture)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	auto* tex = reinterpret_cast<Texture3D*>(texture);
	ID3D11ShaderResourceView* srv = tex ? tex->_shaderResourceView : nullptr;
	_deviceContext->GSSetShaderResources(slot, 1, &srv);
}

void GraphicsDeviceD3D11::SetDomainTexture2D(uint32_t slot, HexEngine::ITexture2D* texture)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	auto* tex = reinterpret_cast<Texture2D*>(texture);
	ID3D11ShaderResourceView* srv = tex ? tex->_shaderResourceView : nullptr;
	_deviceContext->DSSetShaderResources(slot, 1, &srv);
}

void GraphicsDeviceD3D11::SetVertexStructuredBuffer(uint32_t slot, HexEngine::IStructuredBuffer* buffer)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	auto* structured = static_cast<StructuredBuffer*>(buffer);
	ID3D11ShaderResourceView* srv = structured ? structured->_shaderResourceView : nullptr;
	_deviceContext->VSSetShaderResources(slot, 1, &srv);
}

void GraphicsDeviceD3D11::SetGeometryStructuredBuffer(uint32_t slot, HexEngine::IStructuredBuffer* buffer)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	auto* structured = static_cast<StructuredBuffer*>(buffer);
	ID3D11ShaderResourceView* srv = structured ? structured->_shaderResourceView : nullptr;
	_deviceContext->GSSetShaderResources(slot, 1, &srv);
}

void GraphicsDeviceD3D11::SetComputeTexture3D(uint32_t slot, HexEngine::ITexture3D* texture)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	auto* tex = reinterpret_cast<Texture3D*>(texture);
	ID3D11ShaderResourceView* srv = tex ? tex->_shaderResourceView : nullptr;
	_deviceContext->CSSetShaderResources(slot, 1, &srv);
}

void GraphicsDeviceD3D11::SetComputeRwTexture3D(uint32_t slot, HexEngine::ITexture3D* texture)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	auto* tex = reinterpret_cast<Texture3D*>(texture);
	ID3D11UnorderedAccessView* uav = tex ? tex->_unorderedAccessView : nullptr;
	_deviceContext->CSSetUnorderedAccessViews(slot, 1, &uav, nullptr);
}

void GraphicsDeviceD3D11::SetComputeStructuredBuffer(uint32_t slot, HexEngine::IStructuredBuffer* buffer)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	auto* structured = static_cast<StructuredBuffer*>(buffer);
	ID3D11ShaderResourceView* srv = structured ? structured->_shaderResourceView : nullptr;
	_deviceContext->CSSetShaderResources(slot, 1, &srv);
}

void GraphicsDeviceD3D11::SetComputeRwStructuredBuffer(uint32_t slot, HexEngine::IStructuredBuffer* buffer, uint32_t initialCount)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	auto* structured = static_cast<StructuredBuffer*>(buffer);
	ID3D11UnorderedAccessView* uav = structured ? structured->_unorderedAccessView : nullptr;
	UINT count = initialCount;
	_deviceContext->CSSetUnorderedAccessViews(slot, 1, &uav, &count);
}

void GraphicsDeviceD3D11::ClearComputeTexture3D(uint32_t slot)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	ID3D11ShaderResourceView* srv = nullptr;
	_deviceContext->CSSetShaderResources(slot, 1, &srv);
}

void GraphicsDeviceD3D11::ClearComputeStructuredBuffer(uint32_t slot)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	ID3D11ShaderResourceView* srv = nullptr;
	_deviceContext->CSSetShaderResources(slot, 1, &srv);
}

void GraphicsDeviceD3D11::ClearGeometryTexture3D(uint32_t slot)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	ID3D11ShaderResourceView* srv = nullptr;
	_deviceContext->GSSetShaderResources(slot, 1, &srv);
}

void GraphicsDeviceD3D11::ClearVertexStructuredBuffer(uint32_t slot)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	ID3D11ShaderResourceView* srv = nullptr;
	_deviceContext->VSSetShaderResources(slot, 1, &srv);
}

void GraphicsDeviceD3D11::ClearGeometryStructuredBuffer(uint32_t slot)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	ID3D11ShaderResourceView* srv = nullptr;
	_deviceContext->GSSetShaderResources(slot, 1, &srv);
}

void GraphicsDeviceD3D11::ClearComputeRwTexture3D(uint32_t slot)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	ID3D11UnorderedAccessView* uav = nullptr;
	_deviceContext->CSSetUnorderedAccessViews(slot, 1, &uav, nullptr);
}

void GraphicsDeviceD3D11::ClearComputeRwStructuredBuffer(uint32_t slot)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	ID3D11UnorderedAccessView* uav = nullptr;
	_deviceContext->CSSetUnorderedAccessViews(slot, 1, &uav, nullptr);
}

void GraphicsDeviceD3D11::SetTexture2DArray(uint32_t slot, const std::vector<HexEngine::ITexture2D*>& textures)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	HEX_ASSERT(textures.size() < 32);

	const auto hasOutputHazard = [this, &textures]()
	{
		for (HexEngine::ITexture2D* texture : textures)
		{
			if (!texture)
			{
				continue;
			}

			if (texture == _boundDepthStencil)
			{
				return true;
			}

			for (HexEngine::ITexture2D* boundTarget : _boundRenderTargets)
			{
				if (texture == boundTarget)
				{
					return true;
				}
			}
		}

		return false;
	};

	if (hasOutputHazard())
	{
		// SRV/RTV-DSV overlap is invalid in D3D11; unbind outputs first.
		_deviceContext->OMSetRenderTargets(0, nullptr, nullptr);
		_boundRenderTargets.clear();
		_boundDepthStencil = nullptr;
	}

	ID3D11ShaderResourceView* array[32]; // this is a bad idea, what if there are more than 32 textures??!!

	for (auto i = 0; i < textures.size(); ++i)
	{
		auto tex = reinterpret_cast<Texture2D*>(textures[i]);

		array[i] = tex ? tex->_shaderResourceView : nullptr;
	}
	_deviceContext->PSSetShaderResources(slot, textures.size(), array);

	_currentlyBoundSRVIndex += textures.size();
}

void GraphicsDeviceD3D11::SetTexture2DArray(const std::vector<HexEngine::ITexture2D*>& textures)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	HEX_ASSERT(textures.size() < 32);

	const auto hasOutputHazard = [this, &textures]()
	{
		for (HexEngine::ITexture2D* texture : textures)
		{
			if (!texture)
			{
				continue;
			}

			if (texture == _boundDepthStencil)
			{
				return true;
			}

			for (HexEngine::ITexture2D* boundTarget : _boundRenderTargets)
			{
				if (texture == boundTarget)
				{
					return true;
				}
			}
		}

		return false;
	};

	if (hasOutputHazard())
	{
		// SRV/RTV-DSV overlap is invalid in D3D11; unbind outputs first.
		_deviceContext->OMSetRenderTargets(0, nullptr, nullptr);
		_boundRenderTargets.clear();
		_boundDepthStencil = nullptr;
	}

	ID3D11ShaderResourceView* array[32]; // this is a bad idea, what if there are more than 32 textures??!!

	for (auto i = 0; i < textures.size(); ++i)
	{
		auto tex = reinterpret_cast<Texture2D*>(textures[i]);

		array[i] = tex ? tex->_shaderResourceView : nullptr;
	}
	_deviceContext->PSSetShaderResources(_currentlyBoundSRVIndex, textures.size(), array);

	_currentlyBoundSRVIndex += textures.size();
}

void GraphicsDeviceD3D11::SetRenderTargets(uint32_t numTargets, const std::vector<HexEngine::ITexture2D*>& targets, HexEngine::ITexture2D* depthStencil)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	std::vector<ID3D11RenderTargetView*> rtv;

	for (auto& target : targets)
	{
		ID3D11RenderTargetView* view = nullptr;

		if (target)
		{
			view = ((Texture2D*)target)->_renderTargetView;
		}
		rtv.push_back(view);
	}
	_deviceContext->OMSetRenderTargets(numTargets, rtv.data(), depthStencil ? ((Texture2D*)depthStencil)->_depthStencilView : nullptr);
}

void GraphicsDeviceD3D11::SetRenderTarget(HexEngine::ITexture2D* renderTarget, HexEngine::ITexture2D* depthStencil)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	_boundRenderTargets.clear();
	_boundRenderTargets.push_back(renderTarget);

	_boundDepthStencil = depthStencil;

	ID3D11RenderTargetView* rtv[] = {
		((Texture2D*)renderTarget)->_renderTargetView
	};

	_deviceContext->OMSetRenderTargets(1, rtv, depthStencil ? ((Texture2D*)depthStencil)->_depthStencilView : nullptr);
}

void GraphicsDeviceD3D11::SetRenderTargets(const std::vector<HexEngine::ITexture2D*>& renderTargets, HexEngine::ITexture2D* depthStencil)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	_boundRenderTargets.clear();
	_boundRenderTargets = renderTargets;

	_boundDepthStencil = depthStencil;

	ID3D11RenderTargetView** rtv = new ID3D11RenderTargetView * [renderTargets.size()];

	for (auto i = 0; i < renderTargets.size(); ++i)
	{
		// Null entries are legal: a sparse MRT bind (e.g. colour at 0 +
		// velocity at 4, P4.4) leaves the middle slots unbound.
		rtv[i] = renderTargets[i] != nullptr ? ((Texture2D*)renderTargets[i])->_renderTargetView : nullptr;
	}

	_deviceContext->OMSetRenderTargets(renderTargets.size(), rtv, depthStencil ? ((Texture2D*)depthStencil)->_depthStencilView : nullptr);

	delete[] rtv;
}

void GraphicsDeviceD3D11::GetRenderTargets(std::vector<HexEngine::ITexture2D*>& renderTargets, HexEngine::ITexture2D** depthStencil)
{
	renderTargets = _boundRenderTargets;

	if (depthStencil)
		*depthStencil = _boundDepthStencil;
}

uint32_t GraphicsDeviceD3D11::GetBoundResourceIndex()
{
	return _currentlyBoundSRVIndex;
}

void GraphicsDeviceD3D11::SetBoundResourceIndex(uint32_t value)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	_currentlyBoundSRVIndex = value;
}

// ITexture2D* → SRV public wrappers. The Raw methods below do the actual D3D11
// PSSetShaderResources work; the wrappers extract the SRV from the engine
// texture wrapper.

void GraphicsDeviceD3D11::SetPixelShaderResource(uint32_t slot, HexEngine::ITexture2D* texture)
{
	ID3D11ShaderResourceView* srv = texture != nullptr
		? reinterpret_cast<Texture2D*>(texture)->_shaderResourceView
		: nullptr;
	SetPixelShaderResourceRaw(slot, srv);
}

void GraphicsDeviceD3D11::SetPixelShaderResource(HexEngine::ITexture2D* texture)
{
	ID3D11ShaderResourceView* srv = texture != nullptr
		? reinterpret_cast<Texture2D*>(texture)->_shaderResourceView
		: nullptr;
	SetPixelShaderResourceRaw(srv);
}

void GraphicsDeviceD3D11::SetPixelShaderResources(uint32_t slot, const std::vector<HexEngine::ITexture2D*>& textures)
{
	std::vector<ID3D11ShaderResourceView*> srvs;
	srvs.reserve(textures.size());
	for (auto* t : textures)
		srvs.push_back(t != nullptr ? reinterpret_cast<Texture2D*>(t)->_shaderResourceView : nullptr);
	SetPixelShaderResourcesRaw(slot, srvs);
}

void GraphicsDeviceD3D11::SetPixelShaderResources(const std::vector<HexEngine::ITexture2D*>& textures)
{
	std::vector<ID3D11ShaderResourceView*> srvs;
	srvs.reserve(textures.size());
	for (auto* t : textures)
		srvs.push_back(t != nullptr ? reinterpret_cast<Texture2D*>(t)->_shaderResourceView : nullptr);
	SetPixelShaderResourcesRaw(srvs);
}

void GraphicsDeviceD3D11::SetPixelShaderResourceRaw(uint32_t slot, ID3D11ShaderResourceView* resource)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (resource != nullptr)
	{
		const auto hasOutputHazard = [this, resource]()
		{
			if (_boundDepthStencil != nullptr)
			{
				auto* depth = reinterpret_cast<Texture2D*>(_boundDepthStencil);
				if (depth != nullptr && depth->_shaderResourceView == resource)
				{
					return true;
				}
			}

			for (HexEngine::ITexture2D* boundTarget : _boundRenderTargets)
			{
				if (boundTarget == nullptr)
					continue;

				auto* tex = reinterpret_cast<Texture2D*>(boundTarget);
				if (tex != nullptr && tex->_shaderResourceView == resource)
				{
					return true;
				}
			}

			return false;
		};

		if (hasOutputHazard())
		{
			// SRV/RTV-DSV overlap is invalid in D3D11; unbind outputs first.
			_deviceContext->OMSetRenderTargets(0, nullptr, nullptr);
			_boundRenderTargets.clear();
			_boundDepthStencil = nullptr;
		}
	}

	_deviceContext->PSSetShaderResources(slot, 1, &resource);

	_currentlyBoundSRVIndex = slot + 1;
}

void GraphicsDeviceD3D11::SetPixelShaderResourceRaw(ID3D11ShaderResourceView* resource)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (resource != nullptr)
	{
		const auto hasOutputHazard = [this, resource]()
		{
			if (_boundDepthStencil != nullptr)
			{
				auto* depth = reinterpret_cast<Texture2D*>(_boundDepthStencil);
				if (depth != nullptr && depth->_shaderResourceView == resource)
				{
					return true;
				}
			}

			for (HexEngine::ITexture2D* boundTarget : _boundRenderTargets)
			{
				if (boundTarget == nullptr)
					continue;

				auto* tex = reinterpret_cast<Texture2D*>(boundTarget);
				if (tex != nullptr && tex->_shaderResourceView == resource)
				{
					return true;
				}
			}

			return false;
		};

		if (hasOutputHazard())
		{
			// SRV/RTV-DSV overlap is invalid in D3D11; unbind outputs first.
			_deviceContext->OMSetRenderTargets(0, nullptr, nullptr);
			_boundRenderTargets.clear();
			_boundDepthStencil = nullptr;
		}
	}

	_deviceContext->PSSetShaderResources(_currentlyBoundSRVIndex, 1, &resource);
	++_currentlyBoundSRVIndex;
}

void GraphicsDeviceD3D11::UnbindAllPixelShaderResources()
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (_currentlyBoundSRVIndex == 0)
		return;

	if (!_emptyShaderResources || _currentlyBoundSRVIndex > _maxEmptyResources)
	{
		delete[] _emptyShaderResources;
		_emptyShaderResources = new ID3D11ShaderResourceView * [_currentlyBoundSRVIndex] {nullptr};

		_maxEmptyResources = _currentlyBoundSRVIndex;
	}

	_deviceContext->PSSetShaderResources(0, _currentlyBoundSRVIndex, _emptyShaderResources);

	_currentlyBoundSRVIndex = 0;
}

/*void GraphicsDeviceD3D11::BindGBuffer()
{
	_gbuffer.Bind();
}

void GraphicsDeviceD3D11::BindShadowMaps()
{
	if (_isInShadowMapGeneration)
		return;

	for (int32_t i = 0; i < _countof(_shadowMap); ++i)
	{
		_shadowMap[i]->Bind();
	}
}*/

void GraphicsDeviceD3D11::SetPixelShaderResourcesRaw(uint32_t slot, const std::vector<ID3D11ShaderResourceView*>& resources)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	_deviceContext->PSSetShaderResources(slot, resources.size(), resources.data());

	_currentlyBoundSRVIndex = slot + resources.size();
}

void GraphicsDeviceD3D11::SetPixelShaderResourcesRaw(const std::vector<ID3D11ShaderResourceView*>& resources)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	_deviceContext->PSSetShaderResources(_currentlyBoundSRVIndex, resources.size(), resources.data());

	_currentlyBoundSRVIndex += resources.size();
}

void GraphicsDeviceD3D11::DrawIndexed(uint32_t numIndices)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	SetConstantBufferVS(1, _engineConstantBuffers[(uint32_t)HexEngine::EngineConstantBuffer::PerObjectBuffer]);
	SetConstantBufferPS(1, _engineConstantBuffers[(uint32_t)HexEngine::EngineConstantBuffer::PerObjectBuffer]);

	_deviceContext->DrawIndexed(numIndices, 0, 0);
	HexEngine::g_pEnv->_graphicsDevice->UnbindAllPixelShaderResources();
}

void GraphicsDeviceD3D11::DrawIndexedInstanced(uint32_t numIndices, uint32_t instanceCount)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	SetConstantBufferVS(1, _engineConstantBuffers[(uint32_t)HexEngine::EngineConstantBuffer::PerObjectBuffer]);
	SetConstantBufferPS(1, _engineConstantBuffers[(uint32_t)HexEngine::EngineConstantBuffer::PerObjectBuffer]);

	_deviceContext->DrawIndexedInstanced(numIndices, instanceCount, 0, 0, 0);
	HexEngine::g_pEnv->_graphicsDevice->UnbindAllPixelShaderResources();
}

void GraphicsDeviceD3D11::DrawIndexedInstancedIndirect(void* argsBuffer, uint32_t alignedByteOffset)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	SetConstantBufferVS(1, _engineConstantBuffers[(uint32_t)HexEngine::EngineConstantBuffer::PerObjectBuffer]);
	SetConstantBufferPS(1, _engineConstantBuffers[(uint32_t)HexEngine::EngineConstantBuffer::PerObjectBuffer]);

	if (argsBuffer != nullptr)
	{
		_deviceContext->DrawIndexedInstancedIndirect(reinterpret_cast<ID3D11Buffer*>(argsBuffer), alignedByteOffset);
	}
	HexEngine::g_pEnv->_graphicsDevice->UnbindAllPixelShaderResources();
}

void GraphicsDeviceD3D11::Draw(uint32_t vertexCount, int32_t startVertexLocation)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	SetConstantBufferVS(1, _engineConstantBuffers[(uint32_t)HexEngine::EngineConstantBuffer::PerObjectBuffer]);
	SetConstantBufferPS(1, _engineConstantBuffers[(uint32_t)HexEngine::EngineConstantBuffer::PerObjectBuffer]);

	_deviceContext->Draw(vertexCount, startVertexLocation);
	HexEngine::g_pEnv->_graphicsDevice->UnbindAllPixelShaderResources();
}

void GraphicsDeviceD3D11::DrawInstancedIndirect(HexEngine::IStructuredBuffer* argsBuffer, uint32_t alignedByteOffset)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (argsBuffer == nullptr)
	{
		return;
	}

	SetConstantBufferVS(1, _engineConstantBuffers[(uint32_t)HexEngine::EngineConstantBuffer::PerObjectBuffer]);
	SetConstantBufferPS(1, _engineConstantBuffers[(uint32_t)HexEngine::EngineConstantBuffer::PerObjectBuffer]);
	_deviceContext->DrawInstancedIndirect(reinterpret_cast<ID3D11Buffer*>(argsBuffer->GetNativePtr()), alignedByteOffset);
	HexEngine::g_pEnv->_graphicsDevice->UnbindAllPixelShaderResources();
}

void GraphicsDeviceD3D11::Dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	_deviceContext->Dispatch(groupCountX, groupCountY, groupCountZ);
}

void GraphicsDeviceD3D11::DispatchIndirect(HexEngine::IStructuredBuffer* argsBuffer, uint32_t alignedByteOffset)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (argsBuffer == nullptr)
	{
		return;
	}

	_deviceContext->DispatchIndirect(reinterpret_cast<ID3D11Buffer*>(argsBuffer->GetNativePtr()), alignedByteOffset);
}

void GraphicsDeviceD3D11::CopyStructureCount(HexEngine::IStructuredBuffer* sourceBuffer, HexEngine::IStructuredBuffer* destinationBuffer, uint32_t destinationByteOffset)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	auto* src = static_cast<StructuredBuffer*>(sourceBuffer);
	auto* dst = static_cast<StructuredBuffer*>(destinationBuffer);
	if (src == nullptr || dst == nullptr || src->_unorderedAccessView == nullptr || dst->_buffer == nullptr)
	{
		return;
	}

	_deviceContext->CopyStructureCount(dst->_buffer, destinationByteOffset, src->_unorderedAccessView);
}

TextureImporter* GraphicsDeviceD3D11::GetTextureLoader()
{
	return _textureLoader;
}

void GraphicsDeviceD3D11::SetDepthBufferState(HexEngine::DepthBufferState state)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	if (_prevRenderState._depthState == state)
		return;

	switch (state)
	{
	case HexEngine::DepthBufferState::DepthNone:
		_deviceContext->OMSetDepthStencilState(_states->DepthNone(), 1);
		break;

	case HexEngine::DepthBufferState::DepthDefault:
		_deviceContext->OMSetDepthStencilState(_states->DepthDefault(), 1);
		break;

	case HexEngine::DepthBufferState::DepthRead:
		_deviceContext->OMSetDepthStencilState(_states->DepthRead(), 1);
		break;

	case HexEngine::DepthBufferState::DepthReverseZ:
		_deviceContext->OMSetDepthStencilState(_states->DepthReverseZ(), 1);
		break;

	case HexEngine::DepthBufferState::DepthReadReverseZ:
		_deviceContext->OMSetDepthStencilState(_states->DepthReadReverseZ(), 1);
		break;
	}

	_prevRenderState._depthState = state;
}

HexEngine::DepthBufferState GraphicsDeviceD3D11::GetDepthBufferState() const
{
	return _prevRenderState._depthState;
}

void GraphicsDeviceD3D11::SetClearColour(const math::Color& colour)
{
	_clearColour = colour;
}

void GraphicsDeviceD3D11::SetCullingMode(HexEngine::CullingMode mode)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	//if (_prevRenderState._cullMode == mode)
	//	return;

	switch (mode)
	{
	case HexEngine::CullingMode::NoCulling:
		_deviceContext->RSSetState(_states->CullNone());
		break;

	case HexEngine::CullingMode::BackFace:
		_deviceContext->RSSetState(_states->CullClockwise());
		break;

	case HexEngine::CullingMode::FrontFace:
		_deviceContext->RSSetState(_states->CullCounterClockwise());
		break;
	}

	_prevRenderState._cullMode = mode;
}

HexEngine::CullingMode GraphicsDeviceD3D11::GetCullingMode() const
{
	return _prevRenderState._cullMode;
}

ID3D11SamplerState* GraphicsDeviceD3D11::GetMaterialSampler() const
{
	return _texSamplerBiased != nullptr ? _texSamplerBiased : _states->AnisotropicWrap();
}

void GraphicsDeviceD3D11::SetTextureMipBias(float bias)
{
	bias = std::clamp(bias, -4.0f, 4.0f);
	if (std::abs(bias - _texMipBias) > 1e-3f)
	{
		_texMipBias = bias;
		SAFE_RELEASE(_texSamplerBiased);
		if (std::abs(bias) > 1e-3f)
		{
			// Same state as CommonStates::AnisotropicWrap, plus the bias.
			D3D11_SAMPLER_DESC desc = {};
			desc.Filter = D3D11_FILTER_ANISOTROPIC;
			desc.AddressU = desc.AddressV = desc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
			desc.MaxAnisotropy = D3D11_MAX_MAXANISOTROPY;
			desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
			desc.MaxLOD = D3D11_FLOAT32_MAX;
			desc.MipLODBias = bias;
			if (FAILED(_device->CreateSamplerState(&desc, &_texSamplerBiased)))
				_texSamplerBiased = nullptr;
		}
	}

	ID3D11SamplerState* sampler = GetMaterialSampler();
	_deviceContext->PSSetSamplers(0, 1, &sampler);
}

void GraphicsDeviceD3D11::ResetState()
{
	_prevRenderState.Reset();
	_deviceContext->ClearState();

	ID3D11SamplerState* samplers[] = { GetMaterialSampler(), _texSamplerComparison, _states->PointWrap(), _texSamplerMirrored, _states->LinearClamp() };
	_deviceContext->PSSetSamplers(0, 5, samplers);
}

void GraphicsDeviceD3D11::BeginFrame(HexEngine::Window* window, HexEngine::ITexture2D* depthBuffer)
{
	auto it = _deviceData.find(window);

	if (it == _deviceData.end())
		return;


	//std::lock_guard<std::recursive_mutex> lock(_lock);

	assert(_currentlyBoundSRVIndex == 0 && "There are unbound SRVs from the previous frame!");

	_currentlyBoundSRVIndex = 0;

	SetDepthBufferState(HexEngine::DepthBufferState::DepthDefault);

	ID3D11SamplerState* samplers[] = { GetMaterialSampler(), _texSamplerComparison, _states->PointWrap(), _texSamplerMirrored, _states->LinearWrap() };
	_deviceContext->PSSetSamplers(0, 5, samplers);

	it->second.backbuffer->ClearRenderTargetView(math::Color(HEX_RGBA_TO_FLOAT4(83, 92, 111, 255)));

	SetRenderTarget(it->second.backbuffer, depthBuffer);
}


bool GraphicsDeviceD3D11::RequestBackBufferCapture(const std::wstring& absolutePath)
{
	std::lock_guard<std::mutex> g(_bbCaptureLock);
	_bbCapturePath = absolutePath;
	_bbCaptureState = 0;
	return true;
}

void GraphicsDeviceD3D11::ServiceBackBufferCapture(IDXGISwapChain* swapchain)
{
	std::wstring path;
	{
		std::lock_guard<std::mutex> g(_bbCaptureLock);
		if (_bbCapturePath.empty())
			return;
		path.swap(_bbCapturePath);
	}
	bool ok = false;
	ID3D11Texture2D* bb = nullptr;
	ID3D11Texture2D* resolved = nullptr;
	if (swapchain != nullptr && SUCCEEDED(swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb)) && bb != nullptr)
	{
		D3D11_TEXTURE2D_DESC desc = {};
		bb->GetDesc(&desc);
		ID3D11Texture2D* src = bb;
		if (desc.SampleDesc.Count > 1)
		{
			// The editor swapchain is MSAA: resolve to a single-sample copy first.
			D3D11_TEXTURE2D_DESC rd = desc;
			rd.SampleDesc.Count = 1;
			rd.SampleDesc.Quality = 0;
			rd.BindFlags = 0;
			rd.Usage = D3D11_USAGE_DEFAULT;
			rd.CPUAccessFlags = 0;
			rd.MiscFlags = 0;
			if (SUCCEEDED(_device->CreateTexture2D(&rd, nullptr, &resolved)))
			{
				_deviceContext->ResolveSubresource(resolved, 0, bb, 0, desc.Format);
				src = resolved;
			}
			else
				src = nullptr;
		}
		if (src != nullptr)
		{
			DirectX::ScratchImage scratch;
			if (SUCCEEDED(DirectX::CaptureTexture(_device, _deviceContext, src, scratch)))
			{
				const DirectX::Image* img = scratch.GetImage(0, 0, 0);
				// ".dds" = the RAW back buffer (scRGB RGBA16F on an HDR swapchain).
				// The PNG path below clamps float swapchains at scRGB 1.0 (80 nits,
				// ~40% of a 200-nit paper white) and stores linear values, so it is
				// not what an HDR display shows; look work should decode the DDS
				// with the display mapping (r_hdrPaperWhiteNits) instead.
				std::wstring lower = path;
				for (auto& ch : lower) ch = (wchar_t)towlower(ch);
				const bool rawDds = lower.size() >= 4 && lower.compare(lower.size() - 4, 4, L".dds") == 0;
				if (rawDds)
				{
					ok = img != nullptr && SUCCEEDED(DirectX::SaveToDDSFile(*img, DirectX::DDS_FLAGS_NONE, path.c_str()));
				}
				else
				{
					DirectX::ScratchImage converted;
					// PNG wants 8-bit: convert float/10-bit swapchains down first.
					if (img != nullptr && img->format != DXGI_FORMAT_R8G8B8A8_UNORM && img->format != DXGI_FORMAT_B8G8R8A8_UNORM &&
						SUCCEEDED(DirectX::Convert(*img, DXGI_FORMAT_R8G8B8A8_UNORM, DirectX::TEX_FILTER_DEFAULT, DirectX::TEX_THRESHOLD_DEFAULT, converted)))
						img = converted.GetImage(0, 0, 0);
					ok = img != nullptr && SUCCEEDED(DirectX::SaveToWICFile(*img, DirectX::WIC_FLAGS_FORCE_SRGB,
						DirectX::GetWICCodec(DirectX::WIC_CODEC_PNG), path.c_str()));
				}
			}
		}
	}
	if (resolved) resolved->Release();
	if (bb) bb->Release();
	_bbCaptureState = ok ? 1 : -1;
	LOG_INFO("Back-buffer capture %s: %ls", ok ? "written" : "FAILED", path.c_str());
}

void GraphicsDeviceD3D11::EndFrame(HexEngine::Window* window)
{
	auto it = _deviceData.find(window);

	if (it == _deviceData.end())
		return;

	//std::lock_guard<std::recursive_mutex> lock(_lock);

	ServiceBackBufferCapture(it->second.swapchain);

	// Finally present the scene
	//
	UINT syncInterval = 0;
	if (r_vsync._val.i32 == 1)
		syncInterval = 1;
	else if (r_vsync._val.i32 == 2)
		syncInterval = HexEngine::g_pEnv->_timeManager->_frameCount % 2 == 0 ? 1 : 0;
	const HRESULT presentHr = it->second.swapchain->Present(syncInterval, 0);
	CHECK_HR(presentHr);
	// Status codes (DXGI_STATUS_OCCLUDED, MODE_CHANGE_IN_PROGRESS, ...) count as
	// success, yet mean nothing reached the screen: log each change of status so
	// a frozen picture says why.
	{
		static HRESULT s_lastPresentHr = S_OK;
		if (presentHr != s_lastPresentHr)
		{
			LOG_INFO("Present status 0x%X (was 0x%X)", (uint32_t)presentHr, (uint32_t)s_lastPresentHr);
			s_lastPresentHr = presentHr;
		}
	}
	UnbindAllPixelShaderResources();

	// A refused post-fullscreen ResizeBuffers: retry now, between frames, with
	// one more Present behind it.
	if (it->second.rebuildPending)
	{
		uint32_t w = 0, h = 0;
		GetWindowClientSize(window, w, h);
		if (w > 0 && h > 0)
		{
			ResizeSwapChain(window, w, h, true);
			if (!it->second.rebuildPending && it->second.rebuildAttempts == 0)
				LOG_INFO("Fullscreen transition: swap chain buffers rebuilt at %ux%u (retry)", w, h);
		}
	}
}

void GraphicsDeviceD3D11::SetViewports(const std::vector<HexEngine::Viewport>& viewports)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	std::vector<D3D11_VIEWPORT> d3dVps;
	d3dVps.reserve(viewports.size());
	for (const auto& v : viewports)
		d3dVps.push_back(HexEngine::ToD3D11Viewport(v));

	_deviceContext->RSSetViewports(static_cast<UINT>(d3dVps.size()), d3dVps.data());

	std::vector<HexEngine::ScissorRect> rects;
	rects.reserve(viewports.size());
	for (const auto& vp : viewports)
	{
		rects.push_back(HexEngine::ScissorRect(
			(int32_t)vp.x,
			(int32_t)vp.y,
			(int32_t)(vp.x + vp.width),
			(int32_t)(vp.y + vp.height)));
	}
	SetScissorRects(rects);
}

void GraphicsDeviceD3D11::SetViewport(const HexEngine::Viewport& viewport)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	const D3D11_VIEWPORT vp = HexEngine::ToD3D11Viewport(viewport);
	_deviceContext->RSSetViewports(1, &vp);
}

HexEngine::Viewport GraphicsDeviceD3D11::GetBackBufferViewport() const
{
	return HexEngine::FromD3D11Viewport(_bbufferViewport);
}

void GraphicsDeviceD3D11::SetBlendState(HexEngine::BlendState state)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);

	//if (_prevRenderState._blendState == state)
	//	return;

	float blend[4] = { 1.0f, 1.0f, 1.0f, 1.0f };

	// Transparent pass, draw that must not touch RT4 (glass etc.): the
	// "keep velocity" twin. Falls through to the normal states if missing.
	if (_velocityMrtPhase && !_velocityMrtWrite &&
		(int32_t)state >= 0 && (int32_t)state < (int32_t)_countof(_velocityKeep) &&
		_velocityKeep[(int32_t)state] != nullptr)
	{
		_deviceContext->OMSetBlendState(_velocityKeep[(int32_t)state], blend, 0xFFFFFFFF);
		_prevRenderState._blendState = state;
		return;
	}

	switch (state)
	{
	case HexEngine::BlendState::Invalid:
		_deviceContext->OMSetBlendState(_states->Opaque(), blend, 0xFFFFFFFF);
		state = HexEngine::BlendState::Opaque;
		break;

	case HexEngine::BlendState::Opaque:
		_deviceContext->OMSetBlendState(_states->Opaque(), blend, 0xFFFFFFFF);
		break;

	// Blending states: while the velocity-MRT phase is active, substitute the
	// IndependentBlendEnable variant so RT4 (velocity) overwrites while RT0
	// keeps the material's colour blend. Opaque needs no variant - it already
	// overwrites every target.
	case HexEngine::BlendState::Additive:
		_deviceContext->OMSetBlendState(
			(_velocityMrtPhase && _velocityMrtAdditive != nullptr) ? _velocityMrtAdditive :
			(_additivePreserveAlphaBlendState != nullptr ? _additivePreserveAlphaBlendState : _states->Additive()), blend, 0xFFFFFFFF);
		break;

	case HexEngine::BlendState::Subtractive:
		_deviceContext->OMSetBlendState(
			(_velocityMrtPhase && _velocityMrtSubtractive != nullptr) ? _velocityMrtSubtractive : _subtractivetBlendState, blend, 0xFFFFFFFF);
		break;

	case HexEngine::BlendState::Multiplicative:
		_deviceContext->OMSetBlendState(
			(_velocityMrtPhase && _velocityMrtMultiplicative != nullptr) ? _velocityMrtMultiplicative : _multiplicativeBlendState, blend, 0xFFFFFFFF);
		break;

	case HexEngine::BlendState::PremultipliedAlpha:
		_deviceContext->OMSetBlendState(
			(_velocityMrtPhase && _velocityMrtPremultiplied != nullptr) ? _velocityMrtPremultiplied :
			(_premultipliedAlphaBlendState != nullptr ? _premultipliedAlphaBlendState : _states->AlphaBlend()), blend, 0xFFFFFFFF);
		break;

	case HexEngine::BlendState::Transparency:
		_deviceContext->OMSetBlendState(
			(_velocityMrtPhase && _velocityMrtTransparency != nullptr) ? _velocityMrtTransparency : _states->NonPremultiplied(), blend, 0xFFFFFFFF);
		break;

	case HexEngine::BlendState::TransparencyPreserveAlpha:
		_deviceContext->OMSetBlendState(
			(_velocityMrtPhase && _velocityMrtTransparencyPreserve != nullptr) ? _velocityMrtTransparencyPreserve :
			(_transparencyPreserveAlphaBlendState != nullptr ? _transparencyPreserveAlphaBlendState : _states->NonPremultiplied()), blend, 0xFFFFFFFF);
		break;

	default:
		_deviceContext->OMSetBlendState(_states->Opaque(), blend, 0xFFFFFFFF);
		state = HexEngine::BlendState::Opaque;
		break;
	}

	_prevRenderState._blendState = state;
}

HexEngine::BlendState GraphicsDeviceD3D11::GetBlendState() const
{
	return _prevRenderState._blendState;
}

void GraphicsDeviceD3D11::SetVelocityMrtPhase(bool active)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	if (_velocityMrtPhase == active)
		return;
	_velocityMrtPhase = active;
	// Each phase starts writing velocity; draws opt out per material.
	_velocityMrtWrite = true;
	// Re-apply the current state so a blend set before the toggle picks up
	// (or drops) its velocity-MRT variant.
	if (_prevRenderState._blendState != HexEngine::BlendState::Invalid)
		SetBlendState(_prevRenderState._blendState);
}

void GraphicsDeviceD3D11::SetVelocityMrtWrite(bool write)
{
	std::lock_guard<std::recursive_mutex> lock(_lock);
	// Callers set this BEFORE SetBlendState for the draw (Scene's
	// PrepareMeshRender), so no re-apply here.
	_velocityMrtWrite = write;
}

int32_t GraphicsDeviceD3D11::GetCurrentMSAALevel() const
{
	return MsaaLevel;
}

void GraphicsDeviceD3D11::Lock()
{
	_lock.lock();
}

void GraphicsDeviceD3D11::Unlock()
{
	_lock.unlock();
}

void GraphicsDeviceD3D11::SetScissorRect(const HexEngine::ScissorRect& rect)
{
	const D3D11_RECT r = HexEngine::ToD3D11Rect(rect);
	_deviceContext->RSSetScissorRects(1, &r);
}

void GraphicsDeviceD3D11::SetScissorRects(const std::vector<HexEngine::ScissorRect>& rects)
{
	std::vector<D3D11_RECT> d3dRects;
	d3dRects.reserve(rects.size());
	for (const auto& r : rects)
		d3dRects.push_back(HexEngine::ToD3D11Rect(r));
	_deviceContext->RSSetScissorRects(static_cast<UINT>(d3dRects.size()), d3dRects.data());
}

void GraphicsDeviceD3D11::ClearScissorRect()
{
	const auto& vp = _bbufferViewport;
	SetScissorRect(HexEngine::ScissorRect(
		(int32_t)vp.TopLeftX,
		(int32_t)vp.TopLeftY,
		(int32_t)(vp.TopLeftX + vp.Width),
		(int32_t)(vp.TopLeftY + vp.Height)));
}
