#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Splash.hpp"
#include "resource.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfmediaengine.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <Xinput.h>
#include <wrl/client.h>

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <thread>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "msimg32.lib")
#pragma comment(lib, "xinput.lib")

// The splash deliberately doesn't touch the engine: it starts before the
// environment exists and runs on its own thread while the engine loads, so it
// logs to the debugger only.

namespace
{
	using Microsoft::WRL::ComPtr;
	using Clock = std::chrono::steady_clock;

	constexpr UINT		kMediaEventMessage = WM_APP + 1;
	constexpr wchar_t	kWindowClass[] = L"HexEngineLauncherSplash";

	// The intro's backdrop colour; letterbox bars and the gap between the video
	// ending and the game's first frame use it so nothing flashes.
	constexpr COLORREF	kBackground = RGB(7, 12, 19);

	constexpr double	kStartWatchdogSeconds = 5.0;	// no PLAYING by then -> still-frame fallback
	constexpr double	kMaxVideoSeconds = 60.0;		// hard cap on a runaway video
	constexpr double	kSkipGraceSeconds = 0.25;		// ignore input right at launch
	// Still-frame fallback lasts as long as the intro clips (3.3 s).
	constexpr double	kImageFadeIn = 0.7;
	constexpr double	kImageHold = 1.8;
	constexpr double	kImageFadeOut = 0.8;

	constexpr int		kSkipKeys[] = { VK_ESCAPE, VK_SPACE, VK_RETURN, VK_LBUTTON };
	constexpr WORD		kSkipPadButtons = XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_START;
	constexpr double	kPadReprobeSeconds = 1.0;		// XInputGetState on an empty slot is slow
	constexpr double	kDialogCheckSeconds = 0.25;

	void Log(const wchar_t* fmt, ...)
	{
		wchar_t buf[512];
		va_list args;
		va_start(args, fmt);
		vswprintf_s(buf, std::size(buf), fmt, args);
		va_end(args);
		OutputDebugStringW(L"[Splash] ");
		OutputDebugStringW(buf);
		OutputDebugStringW(L"\n");
	}

	double Seconds(Clock::duration d)
	{
		return std::chrono::duration<double>(d).count();
	}

	enum class Mode
	{
		None,	// background colour only (skipped, finished or nothing playable)
		Video,
		Image,	// still-frame fallback, faded in and out
	};

	struct MediaSet
	{
		int				videoId;
		int				imageId;
		const wchar_t*	looseVideoName;		// override file name in the exe's Splash folder
	};

	MediaSet PickMedia(LONG width, LONG height)
	{
		const double aspect = height > 0 ? double(width) / double(height) : 16.0 / 9.0;

		if (aspect < 1.0)
			return { IDR_SPLASH_VIDEO_9X16, IDR_SPLASH_IMAGE_9X16, L"intro_9x16.mp4" };

		// Midway between 16:9 (1.78) and 21:9 (2.33).
		if (aspect >= 2.05)
			return { IDR_SPLASH_VIDEO_21X9, IDR_SPLASH_IMAGE_21X9, L"intro_21x9.mp4" };

		return { IDR_SPLASH_VIDEO_16X9, IDR_SPLASH_IMAGE_16X9, L"intro_16x9.mp4" };
	}

	// Largest rect with the content's aspect that fits inside `area`, centred.
	RECT FitRect(LONG contentW, LONG contentH, const RECT& area)
	{
		const LONG areaW = area.right - area.left;
		const LONG areaH = area.bottom - area.top;
		if (contentW <= 0 || contentH <= 0 || areaW <= 0 || areaH <= 0)
			return area;

		LONG w = areaW;
		LONG h = MulDiv(areaW, contentH, contentW);
		if (h > areaH)
		{
			h = areaH;
			w = MulDiv(areaH, contentW, contentH);
		}

		RECT r;
		r.left = area.left + (areaW - w) / 2;
		r.top = area.top + (areaH - h) / 2;
		r.right = r.left + w;
		r.bottom = r.top + h;
		return r;
	}

	bool LoadEmbedded(int id, const void*& data, DWORD& size)
	{
		HMODULE module = GetModuleHandleW(nullptr);
		HRSRC res = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
		if (res == nullptr)
			return false;

		HGLOBAL handle = LoadResource(module, res);
		if (handle == nullptr)
			return false;

		data = LockResource(handle);
		size = SizeofResource(module, res);
		return data != nullptr && size > 0;
	}

	std::filesystem::path ExeDirectory()
	{
		wchar_t path[MAX_PATH * 4] = {};
		const DWORD len = GetModuleFileNameW(nullptr, path, (DWORD)std::size(path));
		if (len == 0 || len >= (DWORD)std::size(path))
			return {};
		return std::filesystem::path(path).parent_path();
	}

	bool OurProcessIsForeground()
	{
		HWND fg = GetForegroundWindow();
		if (fg == nullptr)
			return false;
		DWORD pid = 0;
		GetWindowThreadProcessId(fg, &pid);
		return pid == GetCurrentProcessId();
	}

	// True if another visible window of this process is a standard dialog
	// (MessageBox, CRT assert, ...). The splash is topmost, so it would hide
	// such a dialog and the launch would just look hung.
	bool ProcessHasDialog(HWND splash)
	{
		struct Search { HWND splash; bool found; } search = { splash, false };

		EnumWindows([](HWND hwnd, LPARAM param) -> BOOL
		{
			auto* s = reinterpret_cast<Search*>(param);
			if (hwnd == s->splash || !IsWindowVisible(hwnd))
				return TRUE;

			DWORD pid = 0;
			GetWindowThreadProcessId(hwnd, &pid);
			if (pid != GetCurrentProcessId())
				return TRUE;

			wchar_t cls[16] = {};
			if (GetClassNameW(hwnd, cls, (int)std::size(cls)) > 0 && wcscmp(cls, L"#32770") == 0)
			{
				s->found = true;
				return FALSE;
			}
			return TRUE;
		}, reinterpret_cast<LPARAM>(&search));

		return search.found;
	}

	bool IsInputMessage(UINT msg)
	{
		return (msg >= WM_KEYFIRST && msg <= WM_KEYLAST)
			|| (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST)
			|| msg == WM_INPUT;
	}

	// Forwards Media Engine events (raised on MF work-queue threads) to the
	// splash window, so all state is touched on the splash thread only.
	class MediaEngineNotify final : public IMFMediaEngineNotify
	{
	public:
		explicit MediaEngineNotify(HWND hwnd) : _hwnd(hwnd) {}

		void Detach() { _hwnd.store(nullptr); }

		STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
		{
			if (ppv == nullptr)
				return E_POINTER;
			if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaEngineNotify))
			{
				*ppv = static_cast<IMFMediaEngineNotify*>(this);
				AddRef();
				return S_OK;
			}
			*ppv = nullptr;
			return E_NOINTERFACE;
		}

		STDMETHODIMP_(ULONG) AddRef() override { return ++_refs; }

		STDMETHODIMP_(ULONG) Release() override
		{
			const ULONG refs = --_refs;
			if (refs == 0)
				delete this;
			return refs;
		}

		STDMETHODIMP EventNotify(DWORD event, DWORD_PTR param1, DWORD param2) override
		{
			// The engine waits on this handle; it must be signalled, not posted.
			if (event == MF_MEDIA_ENGINE_EVENT_NOTIFYSTABLESTATE)
			{
				SetEvent(reinterpret_cast<HANDLE>(param1));
				return S_OK;
			}

			if (HWND hwnd = _hwnd.load(); hwnd != nullptr)
				PostMessageW(hwnd, kMediaEventMessage, (WPARAM)event, (LPARAM)param2);
			return S_OK;
		}

	private:
		std::atomic<ULONG>	_refs{ 1 };
		std::atomic<HWND>	_hwnd;
	};

	struct SplashState
	{
		// Shared with the main thread.
		std::thread	thread;
		HANDLE		doneEvent = nullptr;	// manual reset: playback finished / skipped / failed
		HANDLE		closeEvent = nullptr;	// manual reset: main thread wants the splash gone
		bool		started = false;		// main thread only

		// Splash thread only.
		HWND		hwnd = nullptr;
		HBRUSH		background = nullptr;
		RECT		client = {};
		Mode		mode = Mode::None;
		MediaSet	media = {};
		bool		playbackDone = false;

		ComPtr<IMFMediaEngine>		engine;
		ComPtr<IMFMediaEngineEx>	engineEx;
		MediaEngineNotify*			notify = nullptr;
		bool						videoPlaying = false;

		HBITMAP		image = nullptr;		// still frame, pre-scaled to imageRect
		RECT		imageRect = {};

		Clock::time_point	startTime;
		Clock::time_point	playStart;
		Clock::time_point	imageStart;
		Clock::time_point	lastPadProbe;
		Clock::time_point	lastDialogCheck;

		bool		keyDown[std::size(kSkipKeys)] = {};
		WORD		padDown[XUSER_MAX_COUNT] = {};
		bool		padConnected[XUSER_MAX_COUNT] = {};
	};

	SplashState g;

	void MarkDone()
	{
		if (!g.playbackDone)
		{
			g.playbackDone = true;
			SetEvent(g.doneEvent);
		}
	}

	// ------------------------------------------------------------------
	// Video (Media Foundation Media Engine, rendering straight into the HWND)
	// ------------------------------------------------------------------

	void ShutdownVideo()
	{
		if (g.notify != nullptr)
			g.notify->Detach();

		if (g.engine)
			g.engine->Shutdown();

		g.engineEx.Reset();
		g.engine.Reset();

		if (g.notify != nullptr)
		{
			g.notify->Release();
			g.notify = nullptr;
		}

		g.videoPlaying = false;
	}

	void UpdateVideoRect()
	{
		if (!g.engine || !g.engineEx)
			return;

		DWORD w = 0, h = 0;
		if (FAILED(g.engine->GetNativeVideoSize(&w, &h)) || w == 0 || h == 0)
			return;

		const RECT dst = FitRect((LONG)w, (LONG)h, g.client);
		MFARGB border = { GetBValue(kBackground), GetGValue(kBackground), GetRValue(kBackground), 255 };
		g.engineEx->UpdateVideoStream(nullptr, &dst, &border);
	}

	HRESULT SetVideoSource()
	{
		HRESULT hr = S_OK;

		// A loose file next to the exe wins, so a new cut can be tried without
		// rebuilding the launcher.
		const std::filesystem::path loose = ExeDirectory() / L"Splash" / g.media.looseVideoName;
		std::error_code ec;
		if (!loose.empty() && std::filesystem::is_regular_file(loose, ec))
		{
			BSTR url = SysAllocString(loose.wstring().c_str());
			if (url == nullptr)
				return E_OUTOFMEMORY;
			hr = g.engine->SetSource(url);
			SysFreeString(url);
			Log(L"playing loose '%ls' (hr=0x%08X)", loose.wstring().c_str(), (unsigned)hr);
			return hr;
		}

		const void* data = nullptr;
		DWORD size = 0;
		if (!LoadEmbedded(g.media.videoId, data, size))
			return HRESULT_FROM_WIN32(ERROR_RESOURCE_DATA_NOT_FOUND);

		ComPtr<IStream> memStream;
		memStream.Attach(SHCreateMemStream(static_cast<const BYTE*>(data), size));
		if (!memStream)
			return E_OUTOFMEMORY;

		ComPtr<IMFByteStream> byteStream;
		hr = MFCreateMFByteStreamOnStream(memStream.Get(), &byteStream);
		if (FAILED(hr))
			return hr;

		// Tell the source resolver what it's getting; the URL below is only a hint.
		ComPtr<IMFAttributes> byteStreamAttrs;
		if (SUCCEEDED(byteStream.As(&byteStreamAttrs)))
			byteStreamAttrs->SetString(MF_BYTESTREAM_CONTENT_TYPE, L"video/mp4");

		BSTR url = SysAllocString(L"splash.mp4");
		if (url == nullptr)
			return E_OUTOFMEMORY;
		hr = g.engineEx->SetSourceFromByteStream(byteStream.Get(), url);
		SysFreeString(url);
		return hr;
	}

	bool StartVideo()
	{
		ComPtr<IMFMediaEngineClassFactory> factory;
		HRESULT hr = CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
		if (FAILED(hr))
		{
			Log(L"Media Engine unavailable (hr=0x%08X)", (unsigned)hr);
			return false;
		}

		ComPtr<IMFAttributes> attrs;
		hr = MFCreateAttributes(&attrs, 3);
		if (FAILED(hr))
			return false;

		g.notify = new MediaEngineNotify(g.hwnd);
		attrs->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, g.notify);
		attrs->SetUINT64(MF_MEDIA_ENGINE_PLAYBACK_HWND, (UINT64)(UINT_PTR)g.hwnd);

		hr = factory->CreateInstance(0, attrs.Get(), &g.engine);
		if (SUCCEEDED(hr))
			hr = g.engine.As(&g.engineEx);

		if (SUCCEEDED(hr))
		{
			g.engine->SetAutoPlay(FALSE);
			g.engine->SetLoop(FALSE);
			hr = SetVideoSource();
		}

		if (SUCCEEDED(hr))
			hr = g.engine->Play();

		if (FAILED(hr))
		{
			Log(L"could not start the intro video (hr=0x%08X)", (unsigned)hr);
			ShutdownVideo();
			return false;
		}

		g.mode = Mode::Video;
		return true;
	}

	// ------------------------------------------------------------------
	// Still-frame fallback (WIC decode + GDI fade)
	// ------------------------------------------------------------------

	HBITMAP LoadScaledImage(int id, const RECT& area, RECT& outRect)
	{
		const void* data = nullptr;
		DWORD size = 0;
		if (!LoadEmbedded(id, data, size))
			return nullptr;

		ComPtr<IWICImagingFactory> wic;
		if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))))
			return nullptr;

		ComPtr<IWICStream> stream;
		if (FAILED(wic->CreateStream(&stream))
			|| FAILED(stream->InitializeFromMemory(static_cast<BYTE*>(const_cast<void*>(data)), size)))
			return nullptr;

		ComPtr<IWICBitmapDecoder> decoder;
		ComPtr<IWICBitmapFrameDecode> frame;
		if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder))
			|| FAILED(decoder->GetFrame(0, &frame)))
			return nullptr;

		UINT srcW = 0, srcH = 0;
		if (FAILED(frame->GetSize(&srcW, &srcH)) || srcW == 0 || srcH == 0)
			return nullptr;

		outRect = FitRect((LONG)srcW, (LONG)srcH, area);
		const UINT dstW = (UINT)(outRect.right - outRect.left);
		const UINT dstH = (UINT)(outRect.bottom - outRect.top);
		if (dstW == 0 || dstH == 0)
			return nullptr;

		ComPtr<IWICBitmapScaler> scaler;
		ComPtr<IWICFormatConverter> converter;
		if (FAILED(wic->CreateBitmapScaler(&scaler))
			|| FAILED(scaler->Initialize(frame.Get(), dstW, dstH, WICBitmapInterpolationModeHighQualityCubic))
			|| FAILED(wic->CreateFormatConverter(&converter))
			|| FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
			return nullptr;

		BITMAPINFO bi = {};
		bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
		bi.bmiHeader.biWidth = (LONG)dstW;
		bi.bmiHeader.biHeight = -(LONG)dstH;	// top-down
		bi.bmiHeader.biPlanes = 1;
		bi.bmiHeader.biBitCount = 32;
		bi.bmiHeader.biCompression = BI_RGB;

		void* bits = nullptr;
		HBITMAP bitmap = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
		if (bitmap == nullptr || bits == nullptr)
			return nullptr;

		const UINT stride = dstW * 4;
		if (FAILED(converter->CopyPixels(nullptr, stride, stride * dstH, static_cast<BYTE*>(bits))))
		{
			DeleteObject(bitmap);
			return nullptr;
		}

		return bitmap;
	}

	void StartImageFallback()
	{
		ShutdownVideo();

		if (g.image == nullptr)
			g.image = LoadScaledImage(g.media.imageId, g.client, g.imageRect);

		if (g.image == nullptr)
		{
			Log(L"no playable splash media; continuing without one");
			g.mode = Mode::None;
			MarkDone();
		}
		else
		{
			Log(L"falling back to the still frame");
			g.mode = Mode::Image;
			g.imageStart = Clock::now();
		}

		InvalidateRect(g.hwnd, nullptr, TRUE);
	}

	double ImageAlpha()
	{
		const double t = Seconds(Clock::now() - g.imageStart);
		double a;
		if (t < kImageFadeIn)
			a = t / kImageFadeIn;
		else if (t < kImageFadeIn + kImageHold)
			a = 1.0;
		else
			a = 1.0 - (t - kImageFadeIn - kImageHold) / kImageFadeOut;
		return a < 0.0 ? 0.0 : (a > 1.0 ? 1.0 : a);
	}

	void PaintImage(HDC dc)
	{
		const LONG w = g.client.right - g.client.left;
		const LONG h = g.client.bottom - g.client.top;

		// Double-buffered so the fade doesn't flicker.
		HDC back = CreateCompatibleDC(dc);
		HBITMAP backBitmap = CreateCompatibleBitmap(dc, w, h);
		if (back == nullptr || backBitmap == nullptr)
		{
			if (backBitmap) DeleteObject(backBitmap);
			if (back) DeleteDC(back);
			FillRect(dc, &g.client, g.background);
			return;
		}

		HGDIOBJ oldBack = SelectObject(back, backBitmap);
		FillRect(back, &g.client, g.background);

		const BYTE alpha = (BYTE)(ImageAlpha() * 255.0 + 0.5);
		if (alpha > 0)
		{
			HDC src = CreateCompatibleDC(dc);
			HGDIOBJ oldSrc = SelectObject(src, g.image);
			const LONG iw = g.imageRect.right - g.imageRect.left;
			const LONG ih = g.imageRect.bottom - g.imageRect.top;
			BLENDFUNCTION blend = { AC_SRC_OVER, 0, alpha, 0 };
			AlphaBlend(back, g.imageRect.left, g.imageRect.top, iw, ih, src, 0, 0, iw, ih, blend);
			SelectObject(src, oldSrc);
			DeleteDC(src);
		}

		BitBlt(dc, 0, 0, w, h, back, 0, 0, SRCCOPY);
		SelectObject(back, oldBack);
		DeleteObject(backBitmap);
		DeleteDC(back);
	}

	// ------------------------------------------------------------------
	// Window + per-tick logic (splash thread)
	// ------------------------------------------------------------------

	void OnMediaEvent(DWORD event, HRESULT detail)
	{
		if (g.mode != Mode::Video || !g.engine)
			return;	// stale event from a video we already shut down

		switch (event)
		{
		case MF_MEDIA_ENGINE_EVENT_LOADEDMETADATA:
		case MF_MEDIA_ENGINE_EVENT_FORMATCHANGE:
			UpdateVideoRect();
			break;

		case MF_MEDIA_ENGINE_EVENT_PLAYING:
			if (!g.videoPlaying)
			{
				g.videoPlaying = true;
				g.playStart = Clock::now();
			}
			UpdateVideoRect();
			break;

		case MF_MEDIA_ENGINE_EVENT_ENDED:
			// Leave the engine up so its last frame (the backdrop) stays on screen
			// until the game is ready.
			MarkDone();
			break;

		case MF_MEDIA_ENGINE_EVENT_ERROR:
			Log(L"intro video error (hr=0x%08X)", (unsigned)detail);
			if (!g.playbackDone)
				StartImageFallback();
			break;

		default:
			break;
		}
	}

	LRESULT CALLBACK SplashWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		switch (msg)
		{
		case kMediaEventMessage:
			OnMediaEvent((DWORD)wParam, (HRESULT)lParam);
			return 0;

		case WM_SETCURSOR:
			SetCursor(nullptr);
			return TRUE;

		case WM_MOUSEACTIVATE:
			// Clicks (to skip) must not steal focus from the game window.
			return MA_NOACTIVATE;

		case WM_ERASEBKGND:
			if (g.mode == Mode::Image)
				return 1;	// PaintImage covers everything
			break;

		case WM_PAINT:
		{
			PAINTSTRUCT ps;
			HDC dc = BeginPaint(hwnd, &ps);
			if (g.mode == Mode::Image && g.image != nullptr)
				PaintImage(dc);
			else if (g.mode == Mode::Video && g.engineEx)
				g.engineEx->UpdateVideoStream(nullptr, nullptr, nullptr);	// re-present the current frame
			EndPaint(hwnd, &ps);
			return 0;
		}

		case WM_CLOSE:
			return 0;	// only Splash::Close takes the window down

		default:
			break;
		}

		return DefWindowProcW(hwnd, msg, wParam, lParam);
	}

	bool CreateSplashWindow()
	{
		// The game window is created at (0,0) at desktop resolution, i.e. on the
		// primary monitor, so cover exactly that.
		HMONITOR monitor = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
		MONITORINFO mi = { sizeof(mi) };
		if (!GetMonitorInfoW(monitor, &mi))
			return false;

		g.background = CreateSolidBrush(kBackground);

		WNDCLASSEXW wc = { sizeof(wc) };
		wc.lpfnWndProc = SplashWndProc;
		wc.hInstance = GetModuleHandleW(nullptr);
		wc.hCursor = nullptr;
		wc.hbrBackground = g.background;
		wc.lpszClassName = kWindowClass;
		if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
			return false;

		const RECT& r = mi.rcMonitor;
		g.hwnd = CreateWindowExW(
			WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
			kWindowClass, L"", WS_POPUP,
			r.left, r.top, r.right - r.left, r.bottom - r.top,
			nullptr, nullptr, wc.hInstance, nullptr);
		if (g.hwnd == nullptr)
			return false;

		GetClientRect(g.hwnd, &g.client);
		ShowWindow(g.hwnd, SW_SHOWNOACTIVATE);
		UpdateWindow(g.hwnd);
		return true;
	}

	// True on a fresh press of a skip key / button. The first call only seeds
	// the previous state, so a key still held from launching the game (Enter,
	// a double-click) doesn't count.
	bool PollSkip(double sinceStart)
	{
		bool pressed = false;

		for (size_t i = 0; i < std::size(kSkipKeys); ++i)
		{
			const bool down = (GetAsyncKeyState(kSkipKeys[i]) & 0x8000) != 0;
			if (down && !g.keyDown[i])
				pressed = true;
			g.keyDown[i] = down;
		}

		const Clock::time_point now = Clock::now();
		const bool reprobe = Seconds(now - g.lastPadProbe) >= kPadReprobeSeconds;
		if (reprobe)
			g.lastPadProbe = now;

		for (DWORD pad = 0; pad < XUSER_MAX_COUNT; ++pad)
		{
			if (!g.padConnected[pad] && !reprobe)
				continue;

			XINPUT_STATE state = {};
			g.padConnected[pad] = XInputGetState(pad, &state) == ERROR_SUCCESS;
			const WORD buttons = g.padConnected[pad] ? (WORD)(state.Gamepad.wButtons & kSkipPadButtons) : (WORD)0;
			if ((buttons & ~g.padDown[pad]) != 0)
				pressed = true;
			g.padDown[pad] = buttons;
		}

		return pressed && sinceStart >= kSkipGraceSeconds && OurProcessIsForeground();
	}

	void Tick()
	{
		const Clock::time_point now = Clock::now();
		const double sinceStart = Seconds(now - g.startTime);

		// Get out of the way of any error / assert dialog, even after the video
		// has finished (the splash stays up until the game is ready).
		if (Seconds(now - g.lastDialogCheck) >= kDialogCheckSeconds && IsWindowVisible(g.hwnd))
		{
			g.lastDialogCheck = now;
			if (ProcessHasDialog(g.hwnd))
			{
				Log(L"a dialog opened during launch; hiding the splash");
				ShutdownVideo();
				g.mode = Mode::None;
				MarkDone();
				ShowWindow(g.hwnd, SW_HIDE);
				return;
			}
		}

		if (g.playbackDone)
			return;

		if (PollSkip(sinceStart))
		{
			Log(L"skipped");
			ShutdownVideo();
			g.mode = Mode::None;
			MarkDone();
			InvalidateRect(g.hwnd, nullptr, TRUE);
			return;
		}

		if (g.mode == Mode::Video)
		{
			if (!g.videoPlaying && sinceStart > kStartWatchdogSeconds)
			{
				Log(L"intro video never started playing");
				StartImageFallback();
			}
			else if (g.videoPlaying && Seconds(now - g.playStart) > kMaxVideoSeconds)
			{
				MarkDone();
			}
		}
		else if (g.mode == Mode::Image)
		{
			InvalidateRect(g.hwnd, nullptr, FALSE);
			if (Seconds(now - g.imageStart) >= kImageFadeIn + kImageHold + kImageFadeOut)
				MarkDone();
		}
	}

	void ThreadMain()
	{
		const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		const bool mfStarted = SUCCEEDED(MFStartup(MF_VERSION));

		g.startTime = Clock::now();
		g.lastPadProbe = g.startTime;

		if (CreateSplashWindow())
		{
			g.media = PickMedia(g.client.right - g.client.left, g.client.bottom - g.client.top);
			PollSkip(0.0);	// seed held keys / buttons

			if (!mfStarted || !StartVideo())
				StartImageFallback();

			for (;;)
			{
				MSG msg;
				while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
				{
					TranslateMessage(&msg);
					DispatchMessageW(&msg);
				}

				if (WaitForSingleObject(g.closeEvent, 0) == WAIT_OBJECT_0)
					break;

				Tick();

				MsgWaitForMultipleObjects(1, &g.closeEvent, FALSE, 15, QS_ALLINPUT);
			}
		}
		else
		{
			Log(L"could not create the splash window");
		}

		ShutdownVideo();
		MarkDone();

		if (g.hwnd != nullptr)
		{
			DestroyWindow(g.hwnd);
			g.hwnd = nullptr;
		}
		UnregisterClassW(kWindowClass, GetModuleHandleW(nullptr));

		if (g.image != nullptr)
		{
			DeleteObject(g.image);
			g.image = nullptr;
		}
		if (g.background != nullptr)
		{
			DeleteObject(g.background);
			g.background = nullptr;
		}

		if (mfStarted)
			MFShutdown();
		if (SUCCEEDED(hrCom))
			CoUninitialize();
	}

	// Waits for `handle` while keeping the calling thread's windows (the game
	// window) responsive. Input is dropped: it was aimed at the splash.
	void PumpUntilSignalled(HANDLE handle)
	{
		bool quit = false;
		WPARAM quitCode = 0;

		for (;;)
		{
			const DWORD result = MsgWaitForMultipleObjects(1, &handle, FALSE, 100, QS_ALLINPUT);
			if (result == WAIT_OBJECT_0 || result == WAIT_FAILED)
				break;

			MSG msg;
			while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
			{
				if (msg.message == WM_QUIT)
				{
					quit = true;
					quitCode = msg.wParam;
					continue;
				}
				if (IsInputMessage(msg.message))
					continue;
				TranslateMessage(&msg);
				DispatchMessageW(&msg);
			}
		}

		if (quit)
			PostQuitMessage((int)quitCode);
	}

	void DiscardQueuedInput()
	{
		MSG msg;
		while (PeekMessageW(&msg, nullptr, WM_KEYFIRST, WM_KEYLAST, PM_REMOVE)) {}
		while (PeekMessageW(&msg, nullptr, WM_MOUSEFIRST, WM_MOUSELAST, PM_REMOVE)) {}
	}
}

namespace Splash
{
	bool IsDisabledByCommandLine()
	{
		const wchar_t* cmd = GetCommandLineW();
		return cmd != nullptr && (StrStrIW(cmd, L"-nosplash") != nullptr || StrStrIW(cmd, L"/nosplash") != nullptr);
	}

	bool Start()
	{
		if (g.started)
			return true;

		g.doneEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		g.closeEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		if (g.doneEvent == nullptr || g.closeEvent == nullptr)
		{
			if (g.doneEvent) CloseHandle(g.doneEvent);
			if (g.closeEvent) CloseHandle(g.closeEvent);
			g.doneEvent = g.closeEvent = nullptr;
			return false;
		}

		try
		{
			g.thread = std::thread(ThreadMain);
		}
		catch (...)
		{
			CloseHandle(g.doneEvent);
			CloseHandle(g.closeEvent);
			g.doneEvent = g.closeEvent = nullptr;
			return false;
		}

		g.started = true;
		return true;
	}

	void WaitUntilDone(HWND /*gameWindow*/)
	{
		if (!g.started)
			return;

		PumpUntilSignalled(g.doneEvent);

		// Presses made during the splash (including the skip) were queued for
		// the focused game window; don't let them reach the game.
		DiscardQueuedInput();
	}

	void Close(HWND gameWindow)
	{
		if (!g.started)
			return;

		SetEvent(g.closeEvent);
		if (g.thread.joinable())
		{
			PumpUntilSignalled(g.thread.native_handle());
			g.thread.join();
		}

		CloseHandle(g.doneEvent);
		CloseHandle(g.closeEvent);
		g.doneEvent = g.closeEvent = nullptr;
		g.started = false;

		if (gameWindow != nullptr && IsWindow(gameWindow))
			SetForegroundWindow(gameWindow);
	}
}
