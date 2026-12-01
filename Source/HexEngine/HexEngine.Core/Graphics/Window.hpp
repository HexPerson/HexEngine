

#pragma once

#include "../Required.hpp"

namespace HexEngine
{
	enum class DisplayMode
	{
		Windowed,
		Fullscreen,
		FullscreenBorderless
	};

	/** @brief What a window shows: its mode and the size of its client area
	 * (the back buffer). Borderless always covers the monitor at the desktop
	 * resolution, so width / height only matter for Windowed and Fullscreen. */
	struct DisplaySettings
	{
		int32_t width = 0;
		int32_t height = 0;
		DisplayMode mode = DisplayMode::FullscreenBorderless;

		bool operator==(const DisplaySettings& o) const { return width == o.width && height == o.height && mode == o.mode; }
		bool operator!=(const DisplaySettings& o) const { return !(*this == o); }
	};

	/** @brief One monitor resolution (Window::GetMonitorResolutions). */
	struct DisplayResolution
	{
		int32_t width = 0;
		int32_t height = 0;
		float refreshHz = 0.0f;	// the highest the monitor offers at this size
	};

	HWND HEX_API WindowCreate(int32_t xpos, int32_t ypos, int32_t width, int32_t height, DisplayMode displayMode, const std::string& windowTitle);

	class HEX_API Window
	{
	public:				
		Window();
		~Window();

		static Window* Create(int32_t xpos, int32_t ypos, int32_t width, int32_t height, DisplayMode displayMode, const std::string& windowTitle);
		static void Destroy(Window* window);
		static Window* FindFromHandle(HWND handle);

		static void GetDesktopResolution(int& width, int& height);

		HWND	GetHandle() const;
		int32_t GetWidth() const;
		int32_t GetHeight() const;
		int32_t GetClientWidth() const;
		int32_t GetClientHeight() const;

		DisplayMode GetDisplayMode();

		float GetAspectRatio();

		void Update();

		void SetIcon(HICON icon);

		void Maximise();
		void Minimise();
		void RecalculateWindowSize();

		// ---- Runtime display changes (resolution + windowed / borderless / fullscreen)
		//
		// RequestDisplaySettings queues the change; the window applies it at the
		// start of the next frame (Window::Update, straight after the message pump),
		// never mid-render. The WM_SIZE that follows runs the normal resize chain:
		// swap chain, SceneRenderer, main camera viewport (which re-derives the
		// DLSS / FSR internal size), UI.
		//
		// With confirmSeconds > 0 the change is provisional: unless
		// ConfirmDisplaySettings is called within that time, the window goes back
		// to what it had before ("Keep these settings?"). A change the device
		// refuses reverts at once. Fullscreen is exclusive (DXGI SetFullscreenState
		// at the matching monitor mode); when the backend can't, it falls back to
		// borderless at the desktop resolution.
		//
		// Refused (returns false) while the editor hosts the game: its game view
		// is the editor viewport, not a window of its own.

		/** @brief Whether this process may change the window's display (false inside the editor). */
		static bool CanChangeDisplaySettings();
		/** @brief The main game window (the first one the environment registered), or null. */
		static Window* GetMainWindow();
		/** @brief The monitor's resolutions, one per size (highest refresh), smallest first. */
		static std::vector<DisplayResolution> GetMonitorResolutions();

		/** @brief What the window shows now: mode + client size. */
		DisplaySettings GetDisplaySettings() const;
		bool RequestDisplaySettings(const DisplaySettings& settings, float confirmSeconds = 0.0f);
		bool IsDisplayConfirmPending() const { return _confirmPending; }
		float GetDisplayConfirmSecondsLeft() const;
		/** @brief Keep the provisional settings. */
		void ConfirmDisplaySettings();
		/** @brief Go back to the settings from before the provisional change (next frame). */
		void RevertDisplaySettings();
		/** @brief Bumped every time display settings are applied or reverted, so callers can notice a timeout revert. */
		uint32_t GetDisplayChangeSerial() const { return _displaySerial; }

		/**
		 * @brief Borderless below the desktop resolution: the window still covers the
		 * monitor, but the game renders (swap chain, renderer, camera, UI, mouse
		 * space) at this size and DXGI stretches it on present. False otherwise
		 * (the game renders at the client size).
		 */
		bool GetRenderSizeOverride(int32_t& width, int32_t& height) const
		{
			if (_renderWidth <= 0 || _renderHeight <= 0)
				return false;
			width = _renderWidth;
			height = _renderHeight;
			return true;
		}

	protected:
		bool ApplyDisplaySettingsNow(const DisplaySettings& settings);
		void UpdateDisplaySettings();

	protected:
		HWND _handle;
		int32_t _width;
		int32_t _height;
		int32_t _clientWidth;
		int32_t _clientHeight;
		std::string _title;
		DisplayMode _displayMode;
		RECT _clientRect;

	public:
		bool _displayFpsInTitle = false;

	protected:
		// Runtime display change state (declared last: the members above keep their offsets).
		DisplaySettings _pendingDisplay;
		bool _hasPendingDisplay = false;
		bool _confirmPending = false;
		DisplaySettings _confirmRevertTo;
		uint64_t _confirmDeadlineMs = 0;
		uint32_t _displaySerial = 0;
		bool _wasForeground = true;
		int32_t _renderWidth = 0;     // borderless render size below the desktop's (0 = the client size)
		int32_t _renderHeight = 0;
	};
}
