

#include "Window.hpp"
#include "../HexEngine.hpp"
#include "LogWindowMessages.hpp"

EXTERN_C IMAGE_DOS_HEADER __ImageBase;
#define HINST_THISCOMPONENT ((HINSTANCE)&__ImageBase)

namespace HexEngine
{
	Window::Window() :
		_handle(nullptr),
		_width(0),
		_height(0)
	{}

	Window::~Window()
	{
		if (_displayMode == DisplayMode::Fullscreen)
		{
			ChangeDisplaySettings(NULL, 0);
		}
	}

	static LRESULT CALLBACK HexWndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
	{
		if(g_pEnv && g_pEnv->_inputSystem)
			return g_pEnv->_inputSystem->HandleWindowMessage(hWnd, message, wParam, lParam);

		return DefWindowProc(hWnd, message, wParam, lParam);
	}

	void Window::GetDesktopResolution(int& width, int& height)
	{
		width = GetSystemMetrics(SM_CXSCREEN);
		height = GetSystemMetrics(SM_CYSCREEN);
	}

	HWND HEX_API WindowCreate(int32_t xpos, int32_t ypos, int32_t width, int32_t height, DisplayMode displayMode, const std::string& windowTitle)
	{
		WNDCLASSEXA wcex = { sizeof(wcex) };

		wcex.style = 0;
		wcex.lpfnWndProc = HexWndProc;
		wcex.cbWndExtra = sizeof(LONG_PTR);
		wcex.hInstance = HINST_THISCOMPONENT;
		wcex.hCursor = LoadCursor(NULL, IDC_ARROW);
		// The host EXE's application icon (resource 1, which Common/HexVersion.rc
		// puts in every HexEngine EXE - the editor, the launcher and each game
		// copied from it), so the title bar, taskbar and Alt-Tab match Explorer.
		// Null if the EXE has none: Windows then falls back to its default icon.
		{
			HINSTANCE exeModule = GetModuleHandleW(nullptr);
			wcex.hIcon = (HICON)LoadImageW(exeModule, MAKEINTRESOURCEW(1), IMAGE_ICON,
				GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED);
			wcex.hIconSm = (HICON)LoadImageW(exeModule, MAKEINTRESOURCEW(1), IMAGE_ICON,
				GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED);
		}
		wcex.lpszClassName = "HexEngine";
		wcex.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
		wcex.style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC | CS_DBLCLKS;

		RegisterClassExA(&wcex);

		auto screenWidth = GetSystemMetrics(SM_CXSCREEN);
		auto screenHeight = GetSystemMetrics(SM_CYSCREEN);

		// Force the x and y position of the window to the top left if we're using any kind of fullscreen
		//
		if (displayMode == DisplayMode::Fullscreen || displayMode == DisplayMode::FullscreenBorderless)
			xpos = ypos = 0;

		// Handle switching to fullscreen
		//
		if (displayMode == DisplayMode::Fullscreen)
		{
			DEVMODE dmScreenSettings;

			// If full screen set the screen to maximum size of the users desktop and 32bit.
			//
			memset(&dmScreenSettings, 0, sizeof(dmScreenSettings));
			dmScreenSettings.dmSize = sizeof(dmScreenSettings);
			dmScreenSettings.dmPelsWidth = (unsigned long)screenWidth;
			dmScreenSettings.dmPelsHeight = (unsigned long)screenHeight;
			dmScreenSettings.dmBitsPerPel = 32;
			dmScreenSettings.dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT;

			// Change the display settings to full screen.
			//
			ChangeDisplaySettings(&dmScreenSettings, CDS_FULLSCREEN);
		}

		HWND wnd;

		if (displayMode == DisplayMode::Windowed)
		{
			wnd = CreateWindowExA(
				WS_EX_APPWINDOW,//WS_EX_CLIENTEDGE,
				"HexEngine",
				windowTitle.c_str(),
				WS_OVERLAPPEDWINDOW,//WS_CLIPSIBLINGS | WS_CLIPCHILDREN | WS_POPUP,
				0,//(screenWidth/2)-(width/2),
				0,//(screenHeight/2)-(height/2),
				width, height,
				nullptr,
				nullptr,
				wcex.hInstance,
				0);
		}
		else
		{
			wnd = CreateWindowExA(
				WS_EX_APPWINDOW,
				"HexEngine",
				windowTitle.c_str(),
				WS_CLIPSIBLINGS | WS_CLIPCHILDREN | WS_POPUP,
				xpos, ypos,
				width, height,
				nullptr,
				nullptr,
				wcex.hInstance,
				0);
		}

		if (!wnd)
		{
			return nullptr;
		}

		

		//ShowCursor(FALSE);

		return wnd;
	}

	Window* Window::Create(int32_t xpos, int32_t ypos, int32_t width, int32_t height, DisplayMode displayMode, const std::string& windowTitle)
	{
		Window* window = new Window;

		window->_width = width;
		window->_height = height;
		window->_title = windowTitle;
		window->_displayMode = displayMode;

		window->_handle = WindowCreate(xpos, ypos, width, height, displayMode, windowTitle);

		if (!window->_handle || window->_handle == INVALID_HANDLE_VALUE)
		{
			LOG_CRIT("Failed to create window: %d", GetLastError());
			delete window;
			return nullptr;
		}

		ShowWindow(window->_handle, SW_SHOW);

		window->RecalculateWindowSize();		

		return window;
	}

	Window* Window::FindFromHandle(HWND handle)
	{
		for (auto& win : g_pEnv->_windows)
		{
			if (win->GetHandle() == handle)
				return win;
		}
		return nullptr;
	}

	void Window::RecalculateWindowSize()
	{
		GetClientRect(_handle, &_clientRect);

		RECT windowRect;
		GetWindowRect(_handle, &windowRect);

		_width = windowRect.right - windowRect.left;
		_height = windowRect.bottom - windowRect.top;

		_clientWidth = _clientRect.right - _clientRect.left;
		_clientHeight = _clientRect.bottom - _clientRect.top;
	}

	void Window::SetIcon(HICON icon)
	{
		SendMessage(_handle, WM_SETICON, ICON_SMALL, (LPARAM)icon);
		SendMessage(_handle, WM_SETICON, ICON_BIG, (LPARAM)icon);
	}

	void Window::Maximise()
	{
		ShowWindow(_handle, SW_MAXIMIZE);
		//GetClientRect(_handle, &_clientRect);

		//
		//ClientToScreen(_handle, (LPPOINT)&_clientRect.left); // get the top left in screen coords

		//



		////ScreenToClient(_handle, (LPPOINT)&_clientRect.left);
		//ScreenToClient(_handle, (LPPOINT)&_clientRect.right);

		RecalculateWindowSize();
	}

	void Window::Minimise()
	{
		ShowWindow(_handle, SW_MINIMIZE);
		//GetClientRect(_handle, &_clientRect);

		RecalculateWindowSize();
	}

	void Window::Destroy(Window* window)
	{
		// Destroy the handle
		//
		DestroyWindow(window->_handle);

		// Free the memory
		//
		SAFE_DELETE(window);
	}

	HWND Window::GetHandle() const
	{
		return _handle;
	}

	int32_t Window::GetWidth() const
	{
		return _width;
	}

	int32_t Window::GetHeight() const
	{
		return _height;
	}

	int32_t Window::GetClientWidth() const
	{
		return _clientWidth;
	}

	int32_t Window::GetClientHeight() const
	{
		return _clientHeight;
	}

	float Window::GetAspectRatio()
	{
		return (float)GetClientWidth() / (float)GetClientHeight();
	}

	DisplayMode Window::GetDisplayMode()
	{
		return _displayMode;
	}

	// ------------------------------------------------------------------ runtime display changes

	namespace
	{
		struct MonitorRects
		{
			RECT monitor = {};		// the whole monitor, in its CURRENT mode
			RECT work = {};			// minus the taskbar
			int32_t desktopWidth = 0;	// the desktop (registry) mode, unaffected by an exclusive mode switch
			int32_t desktopHeight = 0;
		};

		MonitorRects GetMonitorRects(HWND handle)
		{
			MonitorRects out;
			MONITORINFOEXA mi = {};
			mi.cbSize = sizeof(mi);
			HMONITOR monitor = MonitorFromWindow(handle, MONITOR_DEFAULTTOPRIMARY);
			if (monitor != nullptr && GetMonitorInfoA(monitor, reinterpret_cast<MONITORINFO*>(&mi)))
			{
				out.monitor = mi.rcMonitor;
				out.work = mi.rcWork;
				DEVMODEA dm = {};
				dm.dmSize = sizeof(dm);
				if (EnumDisplaySettingsA(mi.szDevice, ENUM_REGISTRY_SETTINGS, &dm) && dm.dmPelsWidth > 0 && dm.dmPelsHeight > 0)
				{
					out.desktopWidth = (int32_t)dm.dmPelsWidth;
					out.desktopHeight = (int32_t)dm.dmPelsHeight;
				}
			}
			if (out.monitor.right <= out.monitor.left)
			{
				out.monitor = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
				out.work = out.monitor;
			}
			if (out.desktopWidth <= 0 || out.desktopHeight <= 0)
			{
				out.desktopWidth = out.monitor.right - out.monitor.left;
				out.desktopHeight = out.monitor.bottom - out.monitor.top;
			}
			return out;
		}

		const char* DisplayModeName(DisplayMode mode)
		{
			switch (mode)
			{
			case DisplayMode::Windowed: return "windowed";
			case DisplayMode::Fullscreen: return "fullscreen";
			default: return "borderless";
			}
		}

		constexpr int32_t kMinDisplayWidth = 800;
		constexpr int32_t kMinDisplayHeight = 600;
		constexpr DWORD kWindowedStyle = WS_OVERLAPPEDWINDOW;
		constexpr DWORD kPopupStyle = WS_CLIPSIBLINGS | WS_CLIPCHILDREN | WS_POPUP;
		constexpr DWORD kWindowExStyle = WS_EX_APPWINDOW;
	}

	bool Window::CanChangeDisplaySettings()
	{
		// Inside the editor the game draws into the editor's viewport; the window
		// belongs to the editor.
		return g_pEnv != nullptr && g_pEnv->_editorContext == nullptr;
	}

	Window* Window::GetMainWindow()
	{
		return (g_pEnv != nullptr && !g_pEnv->_windows.empty()) ? g_pEnv->_windows.front() : nullptr;
	}

	std::vector<DisplayResolution> Window::GetMonitorResolutions()
	{
		std::vector<DisplayResolution> out;
		if (g_pEnv == nullptr || g_pEnv->_graphicsDevice == nullptr)
			return out;

		std::vector<ScreenDisplayMode> modes;
		if (!g_pEnv->_graphicsDevice->GetSupportedDisplayModes(modes))
			return out;

		for (const auto& mode : modes)
		{
			if (mode.width < kMinDisplayWidth || mode.height < kMinDisplayHeight)
				continue;
			const float hz = mode.refresh.denominator > 0 ? (float)mode.refresh.numerator / (float)mode.refresh.denominator : 0.0f;
			auto it = std::find_if(out.begin(), out.end(),
				[&](const DisplayResolution& r) { return r.width == mode.width && r.height == mode.height; });
			if (it == out.end())
				out.push_back({ mode.width, mode.height, hz });
			else
				it->refreshHz = std::max(it->refreshHz, hz);
		}

		std::sort(out.begin(), out.end(), [](const DisplayResolution& a, const DisplayResolution& b)
		{
			const int64_t pa = (int64_t)a.width * a.height, pb = (int64_t)b.width * b.height;
			return pa != pb ? pa < pb : a.width < b.width;
		});
		return out;
	}

	DisplaySettings Window::GetDisplaySettings() const
	{
		DisplaySettings s;
		s.mode = _displayMode;
		RECT rc = {};
		if (_handle != nullptr && GetClientRect(_handle, &rc) && rc.right > rc.left && rc.bottom > rc.top)
		{
			s.width = rc.right - rc.left;
			s.height = rc.bottom - rc.top;
		}
		else
		{
			// Minimised: the client rect is 0x0. Report the last real size.
			s.width = _clientWidth;
			s.height = _clientHeight;
		}
		// Borderless below the desktop resolution: the window covers the monitor,
		// the resolution is the size the game renders at.
		if (_displayMode == DisplayMode::FullscreenBorderless && _renderWidth > 0 && _renderHeight > 0)
		{
			s.width = _renderWidth;
			s.height = _renderHeight;
		}
		return s;
	}

	bool Window::RequestDisplaySettings(const DisplaySettings& settings, float confirmSeconds)
	{
		if (!CanChangeDisplaySettings())
		{
			LOG_WARN("Display settings can't be changed while the editor hosts the game");
			return false;
		}

		DisplaySettings want = settings;
		const MonitorRects rects = GetMonitorRects(_handle);
		if (want.width <= 0 || want.height <= 0)
		{
			want.width = rects.desktopWidth;
			want.height = rects.desktopHeight;
		}
		if (want.mode == DisplayMode::FullscreenBorderless)
		{
			// The window is always the whole monitor; the size is what the game
			// renders at, scaled up to it - so never above the desktop's.
			want.width = std::min(want.width, rects.desktopWidth);
			want.height = std::min(want.height, rects.desktopHeight);
		}
		want.width = std::max(want.width, kMinDisplayWidth);
		want.height = std::max(want.height, kMinDisplayHeight);

		const DisplaySettings current = GetDisplaySettings();
		if (!_hasPendingDisplay && want == current)
		{
			if (confirmSeconds <= 0.0f)
				_confirmPending = false;
			return true;
		}

		if (_confirmPending && want == _confirmRevertTo)
		{
			// Back to the settings the confirm would revert to: nothing left to confirm.
			_confirmPending = false;
		}
		else if (confirmSeconds > 0.0f)
		{
			// The first provisional change remembers where to go back to; another
			// change while that is pending keeps it and restarts the countdown.
			if (!_confirmPending)
				_confirmRevertTo = current;
			_confirmPending = true;
			_confirmDeadlineMs = GetTickCount64() + (uint64_t)(confirmSeconds * 1000.0f);
		}
		else
		{
			_confirmPending = false;
		}

		_pendingDisplay = want;
		_hasPendingDisplay = true;
		LOG_INFO("Display change requested: %dx%d %s%s", want.width, want.height, DisplayModeName(want.mode),
			_confirmPending ? " (provisional)" : "");
		return true;
	}

	float Window::GetDisplayConfirmSecondsLeft() const
	{
		if (!_confirmPending)
			return 0.0f;
		const uint64_t now = GetTickCount64();
		return now >= _confirmDeadlineMs ? 0.0f : (float)(_confirmDeadlineMs - now) / 1000.0f;
	}

	void Window::ConfirmDisplaySettings()
	{
		if (_confirmPending)
			LOG_INFO("Display settings kept");
		_confirmPending = false;
	}

	void Window::RevertDisplaySettings()
	{
		if (!_confirmPending)
			return;
		_confirmPending = false;
		_pendingDisplay = _confirmRevertTo;
		_hasPendingDisplay = true;
		LOG_INFO("Reverting display settings to %dx%d %s", _confirmRevertTo.width, _confirmRevertTo.height, DisplayModeName(_confirmRevertTo.mode));
	}

	bool Window::ApplyDisplaySettingsNow(const DisplaySettings& settings)
	{
		IGraphicsDevice* device = g_pEnv != nullptr ? g_pEnv->_graphicsDevice : nullptr;
		bool ok = true;

		// Only borderless (below the desktop size) renders at a size of its own;
		// set before any SetWindowPos, whose WM_SIZE reads it (OnResizeWindow).
		_renderWidth = 0;
		_renderHeight = 0;

		// Every change starts from a desktop-mode window, except a new size while
		// already exclusive (the device switches the mode in place).
		const bool wasExclusive = device != nullptr && device->IsExclusiveFullscreen(this);
		if (settings.mode != DisplayMode::Fullscreen)
		{
			if (wasExclusive)
				device->SetExclusiveFullscreen(this, false, 0, 0);
			if (_displayMode == DisplayMode::Fullscreen)
				ChangeDisplaySettings(nullptr, 0);	// a window CREATED fullscreen switched the mode itself (WindowCreate)
		}

		if (IsZoomed(_handle) || IsIconic(_handle))
			ShowWindow(_handle, SW_RESTORE);

		const MonitorRects rects = GetMonitorRects(_handle);
		DisplayMode applied = settings.mode;

		switch (settings.mode)
		{
		case DisplayMode::Windowed:
		{
			SetWindowLongPtrA(_handle, GWL_STYLE, (LONG_PTR)(kWindowedStyle | WS_VISIBLE));
			RECT outer = { 0, 0, settings.width, settings.height };
			AdjustWindowRectEx(&outer, kWindowedStyle, FALSE, kWindowExStyle);
			const int32_t workW = rects.work.right - rects.work.left, workH = rects.work.bottom - rects.work.top;
			// A window bigger than the work area would hang off the screen (and
			// Windows shrinks it anyway): clamp, which shrinks the client area.
			const int32_t ow = std::min<int32_t>(outer.right - outer.left, workW);
			const int32_t oh = std::min<int32_t>(outer.bottom - outer.top, workH);
			const int32_t x = rects.work.left + (workW - ow) / 2;
			const int32_t y = rects.work.top + (workH - oh) / 2;
			SetWindowPos(_handle, HWND_NOTOPMOST, x, y, ow, oh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
			break;
		}
		case DisplayMode::FullscreenBorderless:
		{
			const int32_t monW = rects.monitor.right - rects.monitor.left;
			const int32_t monH = rects.monitor.bottom - rects.monitor.top;
			if (settings.width > 0 && settings.height > 0 && (settings.width < monW || settings.height < monH))
			{
				_renderWidth = settings.width;
				_renderHeight = settings.height;
			}
			SetWindowLongPtrA(_handle, GWL_STYLE, (LONG_PTR)(kPopupStyle | WS_VISIBLE));
			SetWindowPos(_handle, HWND_TOP, rects.monitor.left, rects.monitor.top,
				rects.monitor.right - rects.monitor.left, rects.monitor.bottom - rects.monitor.top,
				SWP_FRAMECHANGED | SWP_SHOWWINDOW);
			break;
		}
		case DisplayMode::Fullscreen:
		{
			if (!wasExclusive)
			{
				// A borderless window of the new size at the monitor's corner; the
				// device then switches the monitor to the matching mode.
				SetWindowLongPtrA(_handle, GWL_STYLE, (LONG_PTR)(kPopupStyle | WS_VISIBLE));
				SetWindowPos(_handle, HWND_TOP, rects.monitor.left, rects.monitor.top, settings.width, settings.height,
					SWP_FRAMECHANGED | SWP_SHOWWINDOW);
			}
			if (device == nullptr || !device->SetExclusiveFullscreen(this, true, (uint32_t)settings.width, (uint32_t)settings.height))
			{
				LOG_WARN("Exclusive fullscreen %dx%d unavailable; using borderless at the desktop resolution", settings.width, settings.height);
				const MonitorRects desk = GetMonitorRects(_handle);
				SetWindowPos(_handle, HWND_TOP, desk.monitor.left, desk.monitor.top,
					desk.monitor.right - desk.monitor.left, desk.monitor.bottom - desk.monitor.top,
					SWP_FRAMECHANGED | SWP_SHOWWINDOW);
				applied = DisplayMode::FullscreenBorderless;
				ok = false;
			}
			break;
		}
		}

		_displayMode = applied;
		RecalculateWindowSize();
		++_displaySerial;

		// Borderless <-> borderless at another render size (or fullscreen ->
		// borderless at the same monitor size) leaves the window rect alone, so no
		// WM_SIZE comes: run the resize chain here when the game's size is stale.
		int32_t renderW = _clientWidth, renderH = _clientHeight;
		GetRenderSizeOverride(renderW, renderH);
		if (g_pEnv != nullptr && renderW > 0 && renderH > 0 && _clientWidth > 0 && _clientHeight > 0)
		{
			uint32_t screenW = 0, screenH = 0;
			g_pEnv->GetScreenSize(screenW, screenH);
			if ((uint32_t)renderW != screenW || (uint32_t)renderH != screenH)
				g_pEnv->OnResizeWindow(this, (uint32_t)_clientWidth, (uint32_t)_clientHeight);
		}

		LOG_INFO("Display now %dx%d %s, window %dx%d (asked for %dx%d %s)", renderW, renderH, DisplayModeName(_displayMode),
			_clientWidth, _clientHeight, settings.width, settings.height, DisplayModeName(settings.mode));
		return ok;
	}

	void Window::UpdateDisplaySettings()
	{
		// Exclusive fullscreen needs the window in the foreground (DXGI refuses it
		// otherwise): a saved Fullscreen choice at startup waits out the splash.
		const bool waitForForeground = _hasPendingDisplay && _pendingDisplay.mode == DisplayMode::Fullscreen &&
			(GetForegroundWindow() != _handle || IsIconic(_handle));
		// Nor before frames are flowing: a saved choice is requested while the game
		// loads, before the first Present, when Streamline's swap-chain proxy still
		// holds its init-time back-buffer refs and any ResizeBuffers fails
		// (DXGI_ERROR_INVALID_CALL - the startup Critical Error).
		const bool waitForFrames = _hasPendingDisplay &&
			(g_pEnv == nullptr || g_pEnv->_timeManager == nullptr || g_pEnv->_timeManager->_frameCount < 10);
		if (_hasPendingDisplay && !waitForForeground && !waitForFrames)
		{
			_hasPendingDisplay = false;
			const DisplaySettings before = GetDisplaySettings();
			if (!ApplyDisplaySettingsNow(_pendingDisplay))
			{
				// Refused (usually exclusive fullscreen): straight back to what worked.
				const DisplaySettings back = _confirmPending ? _confirmRevertTo : before;
				_confirmPending = false;
				LOG_WARN("Display change failed; back to %dx%d %s", back.width, back.height, DisplayModeName(back.mode));
				if (back != GetDisplaySettings())
					ApplyDisplaySettingsNow(back);
			}
		}

		if (_confirmPending && GetTickCount64() >= _confirmDeadlineMs)
		{
			LOG_INFO("Display settings not confirmed in time");
			RevertDisplaySettings();
		}

		// DXGI drops exclusive fullscreen when the window loses focus (Alt-Tab);
		// take it back when the player returns.
		const bool foreground = GetForegroundWindow() == _handle;
		if (foreground && !IsIconic(_handle))
		{
			if (!_wasForeground && _displayMode == DisplayMode::Fullscreen && !_hasPendingDisplay &&
				g_pEnv != nullptr && g_pEnv->_graphicsDevice != nullptr && !g_pEnv->_graphicsDevice->IsExclusiveFullscreen(this))
			{
				const DisplaySettings s = GetDisplaySettings();
				LOG_INFO("Window refocused: re-entering exclusive fullscreen %dx%d", s.width, s.height);
				if (!g_pEnv->_graphicsDevice->SetExclusiveFullscreen(this, true, (uint32_t)s.width, (uint32_t)s.height))
					LOG_WARN("Could not re-enter exclusive fullscreen");
			}
			_wasForeground = true;
		}
		else if (!foreground)
		{
			_wasForeground = false;
		}
	}

	void Window::Update()
	{
		UpdateDisplaySettings();

		if (_displayFpsInTitle && g_pEnv->_timeManager->_hasFpsUpdated == true)
		{
			std::string windowText = _title;

			std::stringstream sstream;

			sstream << _title << " [" << g_pEnv->_timeManager->_fps << "fps, " << g_pEnv->_timeManager->_frameTimeMS << "ms ]";

			if (g_pEnv->_sceneManager->GetCurrentScene())
			{
				sstream << " Entities: " << g_pEnv->_sceneManager->GetCurrentScene()->GetNumberOfEntitiesDrawn();
			}

			SetWindowText(_handle, sstream.str().c_str());
		}
	}
}