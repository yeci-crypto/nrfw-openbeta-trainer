// ============================================================================
// Slim-only read bridge between TrainerEngine and the game's UI / marker state.
// This single seam keeps slim logic out of upstream's frequently edited
// memory_engine.cpp: the shared file only forwards a handful of pointers/state.
// ============================================================================
#pragma once

#include "slim_types.hpp"

#include <cstdint>

namespace nrfw {
class ProcessMemory;
class Il2CppResolver;
} // namespace nrfw

namespace nrfw::slim {

// Minimal POD snapshot of the active world passed from the engine.
struct OverlayWorldView {
    uintptr_t viewFrame = 0;
    uintptr_t playersApi = 0;
    int32_t playerRef = 0;
};

// Clears cached classes/offsets/marker list (call on session reset).
void ResetOverlayReader();

// Read-only: fills menu / cinematic / map-marker state for the current tick.
// Never writes game memory and never throws.
void ReadOverlayState(const ProcessMemory& proc, const Il2CppResolver& il2cpp,
                      const OverlayWorldView& world, SlimOverlayState& out);

} // namespace nrfw::slim
