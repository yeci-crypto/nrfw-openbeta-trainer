// ============================================================================
// Slim-only static NPC marker catalog.
// Mirrors Finley's static world catalog approach: vendors, quest NPCs and
// quest targets seen on the in-game map are stored here by the 64-bit marker
// target GUID (MapMarkerData.TargetInstanceId, which also lives in the
// always-resident Quantum NpcAttachmentComponent at +0x50). When the large-map
// marker dictionary has never been populated (fresh start, map not opened),
// slim_bridge scans the ECS for these GUIDs and places the markers on the
// minimap from live entity positions — no dependency on the UI map layer.
// Isolated from upstream: slim-only header/translation unit.
// ============================================================================
#pragma once

#include <cstddef>
#include <cstdint>

#include "slim_types.hpp"

namespace nrfw {

struct SlimNpcCatalogEntry {
    uint64_t targetGuid = 0;          // MapMarkerData.TargetInstanceId / NpcAttachmentComponent.+0x50
    MapMarkerKind kind = MapMarkerKind::Unknown;
    const char* id = nullptr;         // localization key (same id as the map marker)
    const wchar_t* nameEn = nullptr;  // display name (English)
};

const SlimNpcCatalogEntry* GetSlimNpcCatalog(size_t* outCount) noexcept;
const SlimNpcCatalogEntry* FindSlimNpcCatalogByGuid(uint64_t targetGuid) noexcept;

} // namespace nrfw
