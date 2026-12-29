// ============================================================================
// Slim minimap marker icons: embedded 32x32 PNG atlas decoded once via WIC and
// composited with AlphaBlend. Read-only visual asset; no game memory writes.
// ============================================================================
#pragma once

#include <windows.h>
#include <cstdint>

namespace nrfw::slim {

enum class SlimIconId : uint8_t {
    // Four shortcut silhouettes x four states (states ordered 0..3 = closed,
    // open one-shot, open reusable, locked).
    DoorClosed = 0, DoorOpen, DoorReusable, DoorLocked,
    LadderClosed, LadderOpen, LadderReusable, LadderLocked,
    BridgeClosed, BridgeOpen, BridgeReusable, BridgeLocked,
    LeverClosed, LeverOpen, LeverReusable, LeverLocked,
    // World markers (row 2).
    ChestUnlooted = 16, ChestLooted,
    Vendor, Npc, QuestTarget, Finley, FinleyTrapped,
    Count = 23,
};

bool EnsureSlimIconsLoaded();
void DrawSlimIcon(HDC dc, int cx, int cy, int size, SlimIconId id);

} // namespace nrfw::slim
