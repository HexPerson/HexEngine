#pragma once

// Launcher splash screen.
//
// Plays the engine intro video (embedded in the launcher exe as RCDATA, see
// Splash.rc) in a borderless topmost window on its own thread, so the game can
// load underneath it. Only the shipped launcher uses this - the editor never
// links it.
//
// Flow in WinMain:
//   Splash::Start()                 before the game window / environment exist
//   ... create environment, load Game.dll + world ...
//   Splash::WaitUntilDone(hwnd)     blocks (pumping the game window's messages)
//                                   until the video ended or was skipped
//   ... OnCreateGame, first couple of frames ...
//   Splash::Close(hwnd)             hides the splash, hands focus to the game
//
// The video is picked by the primary monitor's aspect (16:9, 21:9 or 9:16).
// A video named like the embedded one in a "Splash" folder next to the exe
// (Splash\intro_16x9.mp4, intro_21x9.mp4, intro_9x16.mp4) overrides the
// embedded copy, so a new cut can be dropped in without rebuilding. If Media
// Foundation can't play the video, the matching still frame is faded in and
// out instead. Esc / Space / Enter / left click / pad A, B or Start skips.
// Pass -nosplash on the command line to disable it.

#include <Windows.h>

namespace Splash
{
	// True if the command line asks for no splash (-nosplash / /nosplash).
	bool IsDisabledByCommandLine();

	// Creates the splash window and starts playback on a background thread.
	// Returns false if the splash could not be started (the game then simply
	// launches without one). Safe to call once.
	bool Start();

	// Blocks until the video has finished, been skipped or failed. While
	// waiting it pumps messages for windows owned by the calling thread
	// (input messages are discarded so a skip press doesn't reach the game).
	// No-op if the splash was never started.
	void WaitUntilDone(HWND gameWindow);

	// Tears the splash down and brings the game window to the foreground.
	// Idempotent; also the cancel path if start-up fails.
	void Close(HWND gameWindow);
}
