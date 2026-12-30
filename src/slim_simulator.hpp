// ============================================================================
// Slim-only built-in loadout simulator window (WebView2 host).
// Shows the offline simulator HTML embedded in the slim EXE as a separate
// top-level window: fixed 800 px width, full screen height, docked to the
// right edge. All code lives in slim-only translation units; the main overlay
// window (WS_EX_LAYERED + UpdateLayeredWindow) is left untouched.
// ============================================================================
#pragma once

#include <windows.h>

namespace nrfw::slim {

// Opens (or focuses) the simulator window. Returns false if the embedded
// assets / WebView2 runtime are unavailable (a message box explains why).
bool OpenSimulatorWindow(HINSTANCE instance, HWND owner);

// Closes the simulator window if open and releases its WebView2 objects.
void ShutdownSimulator();

bool IsSimulatorWindowOpen();

} // namespace nrfw::slim
