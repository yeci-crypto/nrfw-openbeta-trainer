// ============================================================================
// Slim-only built-in loadout simulator window (WebView2 host).
// Shows the offline simulator HTML embedded in the slim EXE as a separate
// top-level window: up to 1600 px wide (clamped to work area), full work
// area height, docked beside the minimap without covering it.
// All code lives in slim-only translation units; the main overlay
// window (WS_EX_LAYERED + UpdateLayeredWindow) is left untouched.
// ============================================================================
#pragma once

#include <windows.h>
#include <functional>
#include <string>

namespace nrfw::slim {

// Supplies the JSON payload for the page's floating "sync from game" button
// (see slim_game_sync.hpp). Invoked on the UI thread when the page asks.
void SetSimulatorSyncProvider(std::function<std::string()> provider);

// Pushes the current provider payload into the open simulator page (same path
// as the floating "从游戏同步" button). No-op when the window is closed.
void RequestSimulatorGameSync();

// Opens (or focuses) the simulator window. Returns false if the embedded
// assets / WebView2 runtime are unavailable (a message box explains why).
bool OpenSimulatorWindow(HINSTANCE instance, HWND owner, HWND fallbackForeground = nullptr);

// Optional idle prewarm: extracts the embedded page/loader and starts the
// WebView2 environment in advance so the first open is fast. Call on the UI
// thread; failures are silent and retried by OpenSimulatorWindow.
void PrewarmSimulator(HINSTANCE instance);

// Closes the simulator window if open and releases its WebView2 objects.
void ShutdownSimulator();

bool IsSimulatorWindowOpen();

} // namespace nrfw::slim
