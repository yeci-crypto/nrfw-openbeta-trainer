// ============================================================================
// Slim overlay-only types. Kept out of trainer_api.hpp's upstream-edited body so
// shared-file changes stay at one include + one field (see docs / slim_bridge).
// ============================================================================
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace nrfw {

// --- World map markers (read-only, from Moon.Forsaken.MapMarkersAggregator) ---
// Vendors, quest/activity NPCs, quest targets and circular quest/bounty areas that
// the game itself renders on its map. Purely informational; never writes memory.
enum class MapMarkerKind : uint8_t {
    Unknown = 0,
    Vendor,  // .vendors.*
    Npc,     // activities.npc.*
    Quest,   // questTitle / quest targets
    Area,    // ShowCircle / .bounties.* (radius in meters)
    Chest,   // unique portal-activation chest (Quantum entity, read-only)
};

struct MapMarkerSnapshot {
    MapMarkerKind kind = MapMarkerKind::Unknown;
    float x = 0.0f, z = 0.0f; // world horizontal coordinates (meters)
    float radius = 0.0f;      // meters, > 0 for Area markers
    bool showCircle = false;
    bool looted = false;      // Chest markers only: LootContainerComponent empty after looting
    std::wstring nameZh, nameEn;
    std::string id;           // localization key, used for classification
};
using SharedMapMarkerList = std::shared_ptr<const std::vector<MapMarkerSnapshot>>;

// Minimap marker visibility (persisted in slim_config.json).
// Shape, fill and color are fixed by the canonical encoding in slim_radar.hpp:
// shape = category, fill = state, color = semantic domain.
struct RadarMarkerStyle {
    float rangeMeters = 120.0f; // surface radar disc radius in meters (zoom presets)
    int zoomLevel = 2;          // zoom preset index; interior maps derive their range from it
    bool showShortcuts = true;
    bool showVendor = true;
    bool showNpc = true;
    bool showQuest = true;
    bool showArea = true;
    bool showChest = true;
};

// Read-only overlay state polled from the game by slim_bridge.cpp.
struct SlimOverlayState {
    // True while any PlayerMenu screen is open (inventory, map, options, NPC dialogue,
    // NPC trade, house/inn chests, vendor, enchant, repair, crafting, ...).
    bool playerMenuOpen = false;
    // True while a cinematic / nano-cinematic / vignette timeline is playing.
    bool cinematicPlaying = false;
    // True while the game is showing a loading screen (room / area transitions).
    bool loadingScreen = false;
    // Vendors / quest NPCs / quest targets / quest areas from MapMarkersAggregator.
    SharedMapMarkerList mapMarkers;
    uint64_t mapMarkersRevision = 0;
};

} // namespace nrfw
