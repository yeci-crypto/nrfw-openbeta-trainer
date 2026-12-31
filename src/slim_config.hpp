// NRFW Slim Trainer — fixed five-step presets and shared constants.
// Slim build only; compiled with -DNRFW_SLIM_BUILD.
#pragma once

#include <cstddef>
#include <cstdint>

namespace nrfw::slim {

inline constexpr float kParryLevels[] = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f};
inline constexpr float kProgressionLevels[] = {1.0f, 2.5f, 5.0f, 7.5f, 10.0f};
inline constexpr int32_t kGatherLevels[] = {1, 3, 5, 8, 10};
inline constexpr size_t kLevelCount = 5;
// Minimap zoom presets: radius in meters covered by the radar disc. Preset 1 is
// the widest view and preset 5 is the closest (higher preset = smaller area shown).
inline constexpr float kMapRangeLevels[] = {240.0f, 180.0f, 120.0f, 60.0f, 30.0f};
inline constexpr int kMapRangeCount = static_cast<int>(sizeof(kMapRangeLevels) / sizeof(kMapRangeLevels[0]));
inline constexpr int kDefaultMapRangeIndex = 2; // surface default: preset 3 = 120 m
inline constexpr int kDefaultInteriorZoomIndex = 4; // interior default: preset 5 = 0.22 * map size (closest view)
// Interior / cave maps are self-contained rooms (24-209 m across), so absolute
// surface ranges would shrink a 40 m house to a dot. Inside an interior map the
// same five zoom presets are applied relative to the map size instead, ordered
// widest to closest like the surface presets:
//   disc radius (m) = mapSize * kInteriorZoomFactors[preset]
// Preset 1 (0.85) shows the whole map with a margin; preset 5 (0.22) is the
// closest view (~2.3x magnification).
inline constexpr float kInteriorZoomFactors[] = {0.85f, 0.60f, 0.42f, 0.30f, 0.22f};
inline constexpr int kInteriorZoomCount = static_cast<int>(sizeof(kInteriorZoomFactors) / sizeof(kInteriorZoomFactors[0]));
inline constexpr float InteriorRangeMeters(float mapSize, int zoomIndex) noexcept {
    const int i = zoomIndex < 0 ? 0 : (zoomIndex >= kInteriorZoomCount ? kInteriorZoomCount - 1 : zoomIndex);
    const float size = mapSize > 1.0f ? mapSize : 1.0f;
    const float r = size * kInteriorZoomFactors[i];
    return r < 4.0f ? 4.0f : r;
}
inline constexpr float kMaxParryMultiplier = 5.0f;
inline constexpr float kMinParryMultiplier = 1.0f;

inline constexpr int ParryIndex(float v) noexcept {
    int best = 0;
    for (int i = 0; i < static_cast<int>(kLevelCount); ++i) {
        if (v >= kParryLevels[i] - 0.25f) best = i;
    }
    return best;
}
inline constexpr int ProgressionIndex(float v) noexcept {
    int best = 0;
    for (int i = 0; i < static_cast<int>(kLevelCount); ++i) {
        if (v >= kProgressionLevels[i] - 0.25f) best = i;
    }
    return best;
}
inline constexpr int GatherIndex(int32_t v) noexcept {
    int best = 0;
    for (int i = 0; i < static_cast<int>(kLevelCount); ++i) {
        if (v >= (kGatherLevels[i] + kGatherLevels[i > 0 ? i - 1 : 0]) / 2) best = i;
    }
    return best;
}
inline constexpr float SnapParry(float v) noexcept {
    return kParryLevels[ParryIndex(v)];
}
inline constexpr float SnapProgression(float v) noexcept {
    return kProgressionLevels[ProgressionIndex(v)];
}
inline constexpr int32_t SnapGather(int32_t v) noexcept {
    return kGatherLevels[GatherIndex(v)];
}

} // namespace nrfw::slim
