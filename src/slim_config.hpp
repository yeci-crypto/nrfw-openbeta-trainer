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
// Minimap zoom presets: radius in meters covered by the radar disc (120 m default).
inline constexpr float kMapRangeLevels[] = {30.0f, 60.0f, 120.0f, 180.0f, 240.0f};
inline constexpr int kMapRangeCount = static_cast<int>(sizeof(kMapRangeLevels) / sizeof(kMapRangeLevels[0]));
inline constexpr int kDefaultMapRangeIndex = 2; // 120 m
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
