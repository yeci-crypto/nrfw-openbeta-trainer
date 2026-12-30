// ============================================================================
// Slim-only bridge: builds the JSON payload sent to the embedded loadout
// simulator's floating "sync from game" button. Read-only: consumes one
// LiveSnapshot and resolves names/GUIDs from the static catalogs.
// See slim_sync_bridge.js for the page-side mapping into simulator state.
// ============================================================================
#pragma once

#include "trainer_api.hpp"

#include <string>

namespace nrfw::slim {

// Returns UTF-8 JSON. When the snapshot is not inside a live world, returns
// {"ok":false,"reason":"not_in_world"}.
std::string BuildSimulatorSyncPayload(const LiveSnapshot& snap);

} // namespace nrfw::slim
