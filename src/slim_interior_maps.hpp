// ============================================================================
// Slim-only interior / cave orthographic maps (hillsCaveA/B, potionSellerCave,
// wolf den, cellars, houses, tavern, temple, ...). Extracted from the game's
// static assets into src/slim_interior_maps.pak and embedded as RCDATA 205.
// World coordinates of interiors are disjoint from the Isola Sacra surface and
// Black Trench bounds, so the active map is selected purely by player bounds.
// ============================================================================
#pragma once

#include <windows.h>

namespace nrfw::slim {

struct InteriorMapInfo {
    const char* name = nullptr;
    float cx = 0.0f;     // BoundsCenter.x
    float cz = 0.0f;     // BoundsCenter.z
    float sizeX = 0.0f;  // BoundsSize.x (meters)
    float sizeZ = 0.0f;  // BoundsSize.y (meters)
    int index = -1;
};

struct InteriorMapImage {
    HBITMAP bitmap = nullptr;
    int width = 0;
    int height = 0;
};

// Returns the interior map whose bounds contain (x, z), or nullptr on the
// surface / Black Trench / outside every known interior.
const InteriorMapInfo* FindInteriorMap(float x, float z);

// Projects world (x, z) to [0,1] UV on the given interior map (v=0 at top).
void ProjectInteriorUv(const InteriorMapInfo& map, float x, float z, float& u, float& v);

// Lazily decodes the JPEG for `index` (cache owned by this module). Returns
// nullptr if the embedded pack is missing or decoding fails.
const InteriorMapImage* GetInteriorMapImage(int index);

// Releases all decoded bitmaps. Call on app exit after the radar stops painting.
void ShutdownInteriorMaps();

} // namespace nrfw::slim
