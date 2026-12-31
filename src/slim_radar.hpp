// ============================================================================
// Copyright (c) 2026 MoonKnight (Venompool888 / venompool). All Rights Reserved.
// NON-COMMERCIAL ATTRIBUTION LICENSE - 100% FREE / NOT FOR SALE.
// Slim personal build (NRFW_SLIM_BUILD): compact circular terrain radar using the
// official embedded Isola Sacra / Black Trench maps and the same active-map
// projection as ui_radar_widget.hpp, with high-contrast cool-tone shortcut
// markers designed for the warm yellow/grey/black terrain palette.
// ============================================================================
#pragma once

#include "active_map.hpp"
#include "asset_loader.hpp"
#include "asset_manifest.hpp"
#include "finley_catalog.hpp"
#include "slim_config.hpp"
#include "slim_interior_maps.hpp"
#include "theme.hpp"
#include "trainer_api.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace nrfw::slim {

// Canonical encoding: shape = category, fill = state, color = subtype.
//   Shortcut  : diamond, cyan-green domain (solid=closed, hollow=open, hollow+core=reusable, silver+slash=locked)
//   Chest     : ALL chests are squares; each chest type has its own color and fill
//               shows opened state (solid=unopened, hollow=opened/looted).
//               Portal chest: azure blue.
//   Vendor    : circle, warm gold (NPC=circle, color distinguishes subtype)
//   Quest NPC : circle, soft violet (quest giver)
//   Quest     : circle, hot magenta (quest target)
//   Finley    : five-point star, bright yellow (solid=active, hollow+red dot=trapped)
//   Area      : hatched circle, magenta (task domain)
//   Player    : arrow, orange-red
constexpr COLORREF kSlimMarkerClosed = RGB(0x2E, 0xD8, 0xFF); // bright cyan - closed shortcut
constexpr COLORREF kSlimMarkerOpen   = RGB(0x52, 0xF2, 0x9B); // bright mint - open shortcut
constexpr COLORREF kSlimMarkerReuse  = RGB(0x78, 0xD4, 0xFF); // sky blue - reusable open shortcut
constexpr COLORREF kSlimMarkerLocked = RGB(0xB8, 0xC6, 0xD4); // cool silver - disabled/locked
constexpr COLORREF kSlimMarkerRim    = RGB(0x0A, 0x0C, 0x10); // dark rim for separation
constexpr COLORREF kSlimMarkerCore   = RGB(0xFF, 0xFF, 0xFF); // white core for closed diamond
constexpr COLORREF kSlimPlayerArrow  = RGB(0xFF, 0x5A, 0x1F); // accent orange-red player arrow
constexpr COLORREF kSlimVendorMarker = RGB(0xFF, 0xB4, 0x2E); // warm gold circle - vendor
constexpr COLORREF kSlimNpcMarker    = RGB(0xC7, 0xA6, 0xFF); // soft violet circle - quest giver NPC
constexpr COLORREF kSlimQuestMarker  = RGB(0xFF, 0x4F, 0xB8); // hot magenta circle - quest target
constexpr COLORREF kSlimAreaMarker   = RGB(0xFF, 0x7A, 0xD6); // magenta hatch/outline - quest area
constexpr COLORREF kSlimChestMarker  = RGB(0x3D, 0xB8, 0xFF); // azure blue square - portal chest
constexpr COLORREF kSlimFinleyStar   = RGB(0xFF, 0xE2, 0x3D); // bright yellow star - Finley NPC (not configurable)
constexpr COLORREF kSlimTrappedRed   = RGB(0xFF, 0x52, 0x52); // red dot - trapped Finley
constexpr COLORREF kSlimMapBackdrop  = RGB(0x12, 0x11, 0x10);
constexpr COLORREF kSlimRingColor    = RGB(0xE6, 0xEF, 0xF5);

// Every marker glyph drawn on the radar, also reused verbatim by the config panel legend.
enum class SlimMarkerGlyph : uint8_t {
    ShortcutClosed,
    ShortcutOpen,
    ShortcutReusable,
    ShortcutLocked,
    ChestUnlooted,
    ChestLooted,
    Vendor,
    FinleyActive,
    FinleyTrapped,
    QuestNpc,
    QuestTarget,
    QuestArea,
    Player,
};

struct RadarDisc {
    int cx = 0;
    int cy = 0;
    int radius = 0;
    bool valid = false;
};

class SlimRadar {
public:
    // Single source of truth for marker glyphs: used both on the radar and in the
    // config panel legend so the legend always matches what the radar actually draws.
    // r is already DPI-scaled; yaw only applies to SlimMarkerGlyph::Player.
    static void PaintGlyph(HDC dc, int cx, int cy, int r, SlimMarkerGlyph glyph,
                           bool enabled = true, float yaw = 0.0f) {
        auto C = [enabled](COLORREF col) { return enabled ? col : DimColor(col); };
        const COLORREF core = enabled ? kSlimMarkerCore : RGB(0x9A, 0xA2, 0xAA);
        const int sw = std::max(1, r / 5);

        switch (glyph) {
        case SlimMarkerGlyph::ShortcutClosed:
            DrawShapeMarker(dc, cx, cy, r, BasicShape::Diamond, C(kSlimMarkerClosed), core);
            break;
        case SlimMarkerGlyph::ShortcutOpen:
            DrawHollowDiamond(dc, cx, cy, r + 1, kSlimMarkerRim, sw + 1);
            DrawHollowDiamond(dc, cx, cy, r, C(kSlimMarkerOpen), sw);
            break;
        case SlimMarkerGlyph::ShortcutReusable:
            DrawHollowDiamond(dc, cx, cy, r + 1, kSlimMarkerRim, sw + 1);
            DrawHollowDiamond(dc, cx, cy, r, C(kSlimMarkerReuse), sw);
            DrawShapeRaw(dc, cx, cy, std::max(1, r - 4), BasicShape::Diamond, C(kSlimMarkerReuse));
            break;
        case SlimMarkerGlyph::ShortcutLocked:
            DrawHollowDiamond(dc, cx, cy, r + 1, kSlimMarkerRim, sw + 1);
            DrawHollowDiamond(dc, cx, cy, r, C(kSlimMarkerLocked), sw);
            DrawSlash(dc, cx - r + 2, cy - r + 2, cx + r - 2, cy + r - 2,
                      C(kSlimMarkerLocked), sw);
            break;
        case SlimMarkerGlyph::ChestUnlooted:
            DrawShapeRaw(dc, cx, cy, r + 1, BasicShape::Square, kSlimMarkerRim);
            DrawShapeRaw(dc, cx, cy, r, BasicShape::Square, C(kSlimChestMarker));
            break;
        case SlimMarkerGlyph::ChestLooted:
            DrawHollowSquare(dc, cx, cy, r + 1, kSlimMarkerRim, sw + 1);
            DrawHollowSquare(dc, cx, cy, r, C(kSlimChestMarker), sw);
            break;
        case SlimMarkerGlyph::Vendor:
            DrawShapeMarker(dc, cx, cy, r, BasicShape::Circle, C(kSlimVendorMarker), core);
            break;
        case SlimMarkerGlyph::FinleyActive:
            DrawStar(dc, cx, cy, r, C(kSlimFinleyStar), false);
            break;
        case SlimMarkerGlyph::FinleyTrapped:
            DrawStar(dc, cx, cy, r, C(kSlimFinleyStar), true);
            trainer::theme::DrawCircle(dc, cx, cy, std::max(2, r / 4), C(kSlimTrappedRed));
            break;
        case SlimMarkerGlyph::QuestNpc:
            DrawShapeMarker(dc, cx, cy, r, BasicShape::Circle, C(kSlimNpcMarker), core);
            break;
        case SlimMarkerGlyph::QuestTarget:
            DrawShapeMarker(dc, cx, cy, r, BasicShape::Circle, C(kSlimQuestMarker), core);
            break;
        case SlimMarkerGlyph::QuestArea:
            DrawHatchCircle(dc, cx, cy, r, C(kSlimAreaMarker));
            break;
        case SlimMarkerGlyph::Player:
            DrawPlayerArrow(dc, cx, cy, r, C(kSlimPlayerArrow), yaw);
            break;
        }
    }

    ~SlimRadar() { Invalidate(); }

    void Invalidate() {
        if (bgDc_ && bgOld_) { SelectObject(bgDc_, bgOld_); bgOld_ = nullptr; }
        if (bgBmp_) { DeleteObject(bgBmp_); bgBmp_ = nullptr; }
        if (bgDc_) { DeleteDC(bgDc_); bgDc_ = nullptr; }
        if (mapSrcDc_) { DeleteDC(mapSrcDc_); mapSrcDc_ = nullptr; }
        bgW_ = bgH_ = 0;
        bgDpi_ = 0;
        bgValid_ = false;
        mapCached_ = false;
        poseValid_ = false;
    }

    // Paints the circular terrain radar. When showBackdrop is false (pointer not over
    // the panel), terrain, backdrop and bezel are skipped so only markers, rings and
    // the player arrow float transparently over the game.
    RadarDisc Paint(HDC dc, const RECT& rect, int stripH, const LiveSnapshot& snap,
                    UINT dpi, trainer::AssetLoader& assets, bool showBackdrop,
                    const RadarMarkerStyle& style = RadarMarkerStyle{}) {
        using namespace trainer::theme;
        auto S = [dpi](int px) { return Scale(px, dpi); };

        RadarDisc disc{};
        const int areaTop = rect.top + S(stripH);
        const int areaH = rect.bottom - areaTop;
        if (areaH < S(120) || rect.right - rect.left < S(120)) return disc;

        const int cx = (rect.left + rect.right) / 2;
        const int cy = areaTop + areaH / 2;
        const int radius = std::min<int>((rect.right - rect.left) / 2 - S(14), areaH / 2 - S(14));
        if (radius < S(48)) return disc;
        disc = {cx, cy, radius, true};

        UpdatePose(snap);
        // Map selection: interior/cave ortho maps win by player bounds (their
        // coordinates are disjoint from the surface and Black Trench); then
        // Black Trench; otherwise the Isola Sacra surface map.
        const InteriorMapInfo* interior = poseValid_ ? FindInteriorMap(poseX_, poseZ_) : nullptr;
        const bool trench = !interior && poseValid_ && nrfw::InBlackTrench(poseX_, poseZ_);
        // Surface maps use the absolute meter preset; interior/cave maps zoom
        // relative to their own extent so a 40 m room is usable at every step.
        const float rangeMeters = interior
            ? InteriorRangeMeters(interior->sizeX, style.zoomLevel)
            : style.rangeMeters;
        float u = 0, v = 0;
        const trainer::DecodedSprite* terrain = nullptr;
        HBITMAP mapBitmap = nullptr;
        int mapW = 0, mapH = 0;
        float mapScale = nrfw::kIsolaMapScale;
        int mapKey = 0; // 0 Isola, 1 Black Trench, 2+ interior index
        if (interior) {
            const InteriorMapImage* img = GetInteriorMapImage(interior->index);
            if (img && img->bitmap) {
                ProjectInteriorUv(*interior, poseX_, poseZ_, u, v);
                mapBitmap = img->bitmap;
                mapW = img->width;
                mapH = img->height;
                mapScale = 1.0f / interior->sizeX;
                mapKey = 2 + interior->index;
            }
        } else {
            nrfw::ProjectActiveMap(trench, poseX_, poseZ_, u, v);
            const bool onMap = poseValid_ && nrfw::IsMapUvOnSurface(u, v);
            terrain = (assets.IsLoaded() && onMap)
                ? assets.GetSprite(nrfw::GetUiSpriteAssetIndex(
                      trench ? nrfw::UiSprite::MapBlackTrench : nrfw::UiSprite::MapIsolaSacra), true)
                : nullptr;
            if (terrain) {
                mapBitmap = terrain->hBitmap;
                mapW = terrain->width;
                mapH = terrain->height;
                mapScale = trench ? nrfw::kTrenchScale : nrfw::kIsolaMapScale;
                mapKey = trench ? 1 : 0;
            }
        }

        const int w = rect.right - rect.left, h = rect.bottom - rect.top;
        if (!bgValid_ || bgW_ != w || bgH_ != h || bgDpi_ != dpi) {
            mapCached_ = false;
            EnsureBg(dc, w, h, dpi);
        }
        if (!bgDc_) return disc;

        bool mapped = false;
        if (showBackdrop && terrain) {
            const float pxPerMeter = static_cast<float>(radius) / rangeMeters;
            mapped = PaintTerrain(*terrain, cx - rect.left, cy - rect.top, radius,
                                  u, v, pxPerMeter, trench);
            if (!mapped) {
                mapCached_ = false;
                EnsureBg(dc, w, h, dpi);
            }
        } else if (showBackdrop && mapBitmap) {
            const float pxPerMeter = static_cast<float>(radius) / rangeMeters;
            // Interior/cave maps are smaller than the 120 m radar disc and carry a
            // pure-black surround; paint the disc black so the texture's square
            // edge blends into the background instead of showing a dark box.
            const float aspectY = interior && interior->sizeX > 0.0f
                ? interior->sizeZ / interior->sizeX : 1.0f;
            mapped = PaintTerrainBitmap(mapBitmap, mapW, mapH, mapScale, mapKey,
                                        cx - rect.left, cy - rect.top, radius,
                                        u, v, pxPerMeter, RGB(0, 0, 0), aspectY);
            if (!mapped) {
                mapCached_ = false;
                EnsureBg(dc, w, h, dpi);
            }
        }
        if (!showBackdrop) {
            // Transparent at rest: leave the terrain area untouched.
        } else if (mapped) {
            // Blit only inside the circle; pixels outside the disc stay alpha 0.
            HRGN clip = CreateEllipticRgn(cx - radius, cy - radius, cx + radius + 1, cy + radius + 1);
            if (clip) {
                const int saved = SaveDC(dc);
                if (saved && SelectClipRgn(dc, clip) != ERROR) {
                    BitBlt(dc, rect.left, rect.top, w, h, bgDc_, 0, 0, SRCCOPY);
                }
                DeleteObject(clip);
                if (saved) RestoreDC(dc, saved);
            }
        } else {
            HRGN clip = CreateEllipticRgn(cx - radius, cy - radius, cx + radius + 1, cy + radius + 1);
            if (clip) {
                const int saved = SaveDC(dc);
                if (saved && SelectClipRgn(dc, clip) != ERROR) {
                    FillSolidRect(dc, RECT{cx - radius, cy - radius, cx + radius + 1, cy + radius + 1}, kSlimMapBackdrop);
                }
                DeleteObject(clip);
                if (saved) RestoreDC(dc, saved);
            }
        }

        // Distance rings and crosshair, clipped to the disc.
        {
            HRGN clip = CreateEllipticRgn(cx - radius, cy - radius, cx + radius + 1, cy + radius + 1);
            if (clip) {
                const int saved = SaveDC(dc);
                if (saved && SelectClipRgn(dc, clip) != ERROR) {
                    const float fracs[3] = {1.0f / 3.0f, 2.0f / 3.0f, 1.0f};
                    for (int i = 0; i < 3; ++i) {
                        DrawAlphaRing(dc, cx, cy, static_cast<float>(radius) * fracs[i],
                                      (i == 2) ? 1.6f : 1.0f, kSlimRingColor, (i == 2) ? 165 : 70);
                    }
                    HPEN pen = CreatePen(PS_SOLID, 1, RGB(0x64, 0x70, 0x7A));
                    HGDIOBJ op = SelectObject(dc, pen);
                    MoveToEx(dc, cx - radius, cy, nullptr); LineTo(dc, cx + radius, cy);
                    MoveToEx(dc, cx, cy - radius, nullptr); LineTo(dc, cx, cy + radius);
                    SelectObject(dc, op);
                    DeleteObject(pen);
                }
                DeleteObject(clip);
                if (saved) RestoreDC(dc, saved);
            }
        }


        const float pxPerMeter = static_cast<float>(radius) / rangeMeters;

        // Quest / bounty areas: approximate translucent circle (1/2-tone hatch plus a thin
        // outline), clipped to the minimap disc. Radius comes from the game's marker data;
        // exact shape fidelity is not required.
        if (style.showArea && snap.inWorld && snap.slim.mapMarkers && poseValid_) {
            for (const auto& mk : *snap.slim.mapMarkers) {
                if (mk.kind != MapMarkerKind::Area) continue;
                const float dx = mk.x - poseX_, dz = mk.z - poseZ_;
                if (!std::isfinite(dx) || !std::isfinite(dz)) continue;
                const float areaR = std::isfinite(mk.radius) && mk.radius > 0.0f ? mk.radius : 15.0f;
                if (std::hypot(dx, dz) - areaR > rangeMeters) continue;
                const int px = cx + std::lround(dx * pxPerMeter);
                const int py = cy - std::lround(dz * pxPerMeter);
                const int pr = std::max(S(3), static_cast<int>(std::lround(areaR * pxPerMeter)));
                HRGN discClip = CreateEllipticRgn(cx - radius, cy - radius, cx + radius + 1, cy + radius + 1);
                if (!discClip) continue;
                const int saved = SaveDC(dc);
                if (saved && SelectClipRgn(dc, discClip) != ERROR) {
                    HBRUSH hatch = CreateHatchBrush(HS_BDIAGONAL, kSlimAreaMarker);
                    HPEN pen = CreatePen(PS_SOLID, std::max(1, S(1)), kSlimAreaMarker);
                    HGDIOBJ ob = SelectObject(dc, hatch), op = SelectObject(dc, pen);
                    Ellipse(dc, px - pr, py - pr, px + pr + 1, py + pr + 1);
                    SelectObject(dc, op);
                    SelectObject(dc, ob);
                    DeleteObject(hatch);
                    DeleteObject(pen);
                }
                DeleteObject(discClip);
                if (saved) RestoreDC(dc, saved);
            }
        }

        // All NPCs are circles; color distinguishes vendor (gold), quest giver (soft
        // violet) and quest target (hot magenta). Chests are always squares.
        if (snap.inWorld && snap.slim.mapMarkers && poseValid_) {
            for (const auto& mk : *snap.slim.mapMarkers) {
                if (mk.kind == MapMarkerKind::Area || mk.kind == MapMarkerKind::Unknown) continue;
                const float dx = mk.x - poseX_, dz = mk.z - poseZ_;
                if (!std::isfinite(dx) || !std::isfinite(dz)) continue;
                const float horiz = std::hypot(dx, dz);
                if (horiz > rangeMeters) continue;
                const int px = cx + std::lround(dx * pxPerMeter);
                const int py = cy - std::lround(dz * pxPerMeter);
                if ((px - cx) * (px - cx) + (py - cy) * (py - cy) >= radius * radius) continue;
                if (mk.kind == MapMarkerKind::Chest) {
                    if (!style.showChest) continue;
                    PaintGlyph(dc, px, py, S(6),
                               mk.looted ? SlimMarkerGlyph::ChestLooted : SlimMarkerGlyph::ChestUnlooted);
                } else if (mk.kind == MapMarkerKind::Vendor) {
                    if (!style.showVendor) continue;
                    PaintGlyph(dc, px, py, S(5), SlimMarkerGlyph::Vendor);
                } else if (mk.kind == MapMarkerKind::Npc) {
                    if (!style.showNpc) continue;
                    PaintGlyph(dc, px, py, S(5), SlimMarkerGlyph::QuestNpc);
                } else {
                    if (!style.showQuest) continue;
                    PaintGlyph(dc, px, py, S(6), SlimMarkerGlyph::QuestTarget);
                }
            }
        }

        // High-contrast shortcut markers.
        if (style.showShortcuts && snap.inWorld && snap.shortcuts && poseValid_) {
            for (const auto& sc : *snap.shortcuts) {
                if (!std::isfinite(sc.distance) || sc.distance > rangeMeters) continue;
                const bool absolute = (sc.x != 0.0f || sc.z != 0.0f);
                const float dx = absolute ? sc.x - poseX_ : sc.dx;
                const float dz = absolute ? sc.z - poseZ_ : sc.dz;
                const float horiz = std::hypot(dx, dz);
                if (!std::isfinite(horiz)) continue;
                const float scale = horiz > 0.0f ? std::min(pxPerMeter, (radius - S(7)) / horiz) : pxPerMeter;
                const int px = cx + std::lround(dx * scale);
                const int py = cy - std::lround(dz * scale);
                if ((px - cx) * (px - cx) + (py - cy) * (py - cy) >= radius * radius) continue;

                // Shape stays a diamond for every shortcut state; fill and color carry the state.
                const SlimMarkerGlyph glyph = sc.isDisabled ? SlimMarkerGlyph::ShortcutLocked
                    : (sc.isOpen && sc.isReusable) ? SlimMarkerGlyph::ShortcutReusable
                    : sc.isOpen ? SlimMarkerGlyph::ShortcutOpen
                    : SlimMarkerGlyph::ShortcutClosed;
                PaintGlyph(dc, px, py, S(7), glyph);
            }
        }


        // Finley (roaming merchant NPC): always-on bright yellow star within the radar range.
        // Not exposed in the marker config panel.
        if (snap.inWorld && snap.finley.liveStateResolved && poseValid_) {
            const auto& fn = snap.finley;
            const bool hasSpot = (fn.state == FinleyState::Trapped) ||
                                 (fn.state == FinleyState::ActiveAtSpot && fn.activeSpotIndex >= 0);
            if (hasSpot && !(fn.x == 0.0f && fn.z == 0.0f)) {
                const float dx = fn.x - poseX_, dz = fn.z - poseZ_;
                if (std::isfinite(dx) && std::isfinite(dz)) {
                    const float horiz = std::hypot(dx, dz);
                    if (horiz <= rangeMeters) {
                        const int px = cx + std::lround(dx * pxPerMeter);
                        const int py = cy - std::lround(dz * pxPerMeter);
                        if ((px - cx) * (px - cx) + (py - cy) * (py - cy) < radius * radius) {
                            PaintGlyph(dc, px, py, S(10),
                                       fn.state == FinleyState::Trapped
                                           ? SlimMarkerGlyph::FinleyTrapped
                                           : SlimMarkerGlyph::FinleyActive);
                        }
                    }
                }
            }
        }

        // Player arrow in the center.
        if (poseValid_) PaintGlyph(dc, cx, cy, S(11), SlimMarkerGlyph::Player, true, yaw_);

        // Crisp outer bezel (no fill), only while the panel background is shown.
        if (showBackdrop) {
            HPEN bezel = CreatePen(PS_SOLID, std::max(1, S(1)), RGB(0xBE, 0xC8, 0xD0));
            HGDIOBJ ob = SelectObject(dc, bezel);
            HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
            Ellipse(dc, cx - radius, cy - radius, cx + radius + 1, cy + radius + 1);
            SelectObject(dc, oldBrush);
            SelectObject(dc, ob);
            DeleteObject(bezel);
        }
        return disc;
    }

private:

    void UpdatePose(const LiveSnapshot& snap) {
        const float x = snap.heroPosX, z = snap.heroPosZ;
        if (!snap.inWorld || !snap.heroPosValid ||
            !std::isfinite(x) || !std::isfinite(z)) {
            poseValid_ = false;
            return;
        }
        const bool reset = !poseValid_ || poseWorld_ != snap.worldRevision;
        if (reset) {
            poseX_ = x;
            poseZ_ = z;
            yaw_ = snap.heroYawValid && std::isfinite(snap.heroYaw) ? snap.heroYaw : 0.0f;
        } else {
            poseX_ += (x - poseX_) * 0.35f;
            poseZ_ += (z - poseZ_) * 0.35f;
            if (snap.heroYawValid && std::isfinite(snap.heroYaw)) {
                constexpr float turn = 6.28318530718f;
                yaw_ = std::remainder(yaw_ + std::remainder(snap.heroYaw - yaw_, turn) * 0.35f, turn);
            }
        }
        poseWorld_ = snap.worldRevision;
        poseValid_ = true;
    }

    bool EnsureBg(HDC refHdc, int w, int h, UINT dpi) {
        if (w <= 0 || h <= 0) return false;
        mapCached_ = false;
        if (!bgDc_ || !bgBmp_ || bgW_ != w || bgH_ != h) {
            if (bgDc_ && bgOld_) { SelectObject(bgDc_, bgOld_); bgOld_ = nullptr; }
            if (bgBmp_) { DeleteObject(bgBmp_); bgBmp_ = nullptr; }
            if (bgDc_) { DeleteDC(bgDc_); bgDc_ = nullptr; }
            bgDc_ = CreateCompatibleDC(refHdc);
            bgBmp_ = bgDc_ ? CreateCompatibleBitmap(refHdc, w, h) : nullptr;
            if (!bgDc_ || !bgBmp_) {
                Invalidate();
                return false;
            }
            bgOld_ = SelectObject(bgDc_, bgBmp_);
            bgW_ = w; bgH_ = h;
        }
        bgDpi_ = dpi;
        bgValid_ = true;
        trainer::theme::FillSolidRect(bgDc_, RECT{0, 0, w, h}, kSlimMapBackdrop);
        return true;
    }

    bool PaintTerrain(const trainer::DecodedSprite& map, int cx, int cy, int radius,
                      float u, float v, float pxPerMeter, bool trench) {
        return PaintTerrainBitmap(map.hBitmap, map.width, map.height,
                                  trench ? nrfw::kTrenchScale : nrfw::kIsolaMapScale,
                                  trench ? 1 : 0, cx, cy, radius, u, v, pxPerMeter);
    }

    bool PaintTerrainBitmap(HBITMAP mapBitmap, int mapWidth, int mapHeight, float mapScale,
                            int mapKey, int cx, int cy, int radius,
                            float u, float v, float pxPerMeter,
                            COLORREF bgColor = kSlimMapBackdrop, float aspectY = 1.0f) {
        using namespace trainer::theme;
        if (!mapBitmap || mapWidth <= 0 || mapHeight <= 0) return false;
        // sideX = rendered map width in px; sideY scales by the map's Z/X extent
        // so non-square interior maps are not stretched vertically.
        const float sideX = pxPerMeter / mapScale;
        const float sideY = sideX * (aspectY > 0.0f ? aspectY : 1.0f);
        const int left = cx - std::lround(u * sideX), top = cy - std::lround(v * sideY);
        if (mapCached_ && mapKey_ == mapKey && mapLeft_ == left &&
            mapTop_ == top && std::fabs(mapSide_ - sideX) < 0.01f &&
            std::fabs(mapSideY_ - sideY) < 0.01f) return true;
        if (!mapSrcDc_) mapSrcDc_ = CreateCompatibleDC(bgDc_);
        if (!mapSrcDc_) return false;

        const int r = radius - 1;
        const RECT disc{cx - r, cy - r, cx + r + 1, cy + r + 1};
        const float sx = sideX / mapWidth, sy = sideY / mapHeight;
        const int x0 = std::max(0, static_cast<int>(std::floor((disc.left - left) / sx)));
        const int y0 = std::max(0, static_cast<int>(std::floor((disc.top - top) / sy)));
        const int x1 = std::min(mapWidth, static_cast<int>(std::ceil((disc.right - left) / sx)));
        const int y1 = std::min(mapHeight, static_cast<int>(std::ceil((disc.bottom - top) / sy)));
        if (x1 <= x0 || y1 <= y0) return false;
        const int dx = left + std::lround(x0 * sx), dy = top + std::lround(y0 * sy);
        const int dw = left + std::lround(x1 * sx) - dx, dh = top + std::lround(y1 * sy) - dy;

        HRGN clip = CreateEllipticRgn(disc.left, disc.top, disc.right, disc.bottom);
        if (!clip) return false;
        const int saved = SaveDC(bgDc_);
        bool ok = saved && SelectClipRgn(bgDc_, clip) != ERROR;
        DeleteObject(clip);
        if (ok) {
            FillSolidRect(bgDc_, disc, bgColor);
            SetStretchBltMode(bgDc_, HALFTONE);
            SetBrushOrgEx(bgDc_, 0, 0, nullptr);
            const auto old = SelectObject(mapSrcDc_, mapBitmap);
            ok = old && StretchBlt(bgDc_, dx, dy, dw, dh, mapSrcDc_, x0, y0, x1 - x0, y1 - y0, SRCCOPY);
            if (old) SelectObject(mapSrcDc_, old);
        }
        if (saved) RestoreDC(bgDc_, saved);
        mapLeft_ = left;
        mapTop_ = top;
        mapSide_ = sideX;
        mapSideY_ = sideY;
        mapKey_ = mapKey;
        mapCached_ = ok;
        return ok;
    }

    enum class BasicShape : uint8_t { Diamond, Circle, Square, Triangle };

    static COLORREF DimColor(COLORREF col) {
        const int r = (GetRValue(col) * 35 + 0x5A * 65) / 100;
        const int g = (GetGValue(col) * 35 + 0x62 * 65) / 100;
        const int b = (GetBValue(col) * 35 + 0x6C * 65) / 100;
        return RGB(r, g, b);
    }

    static void DrawShapeRaw(HDC dc, int cx, int cy, int r, BasicShape shape, COLORREF col) {
        using namespace trainer::theme;
        switch (shape) {
        case BasicShape::Circle:
            DrawCircle(dc, cx, cy, r, col);
            break;
        case BasicShape::Square:
            FillSolidRect(dc, RECT{cx - r, cy - r, cx + r + 1, cy + r + 1}, col);
            break;
        case BasicShape::Triangle: {
            const POINT tri[3] = {{cx, cy - r}, {cx + r, cy + r}, {cx - r, cy + r}};
            HBRUSH br = CreateSolidBrush(col);
            HPEN pen = CreatePen(PS_SOLID, 1, col);
            HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pen);
            Polygon(dc, tri, 3);
            SelectObject(dc, op);
            SelectObject(dc, ob);
            DeleteObject(pen);
            DeleteObject(br);
            break;
        }
        case BasicShape::Diamond:
        default:
            DrawDiamond(dc, cx, cy, r + 1, col);
            break;
        }
    }

    static void DrawShapeMarker(HDC dc, int cx, int cy, int r, BasicShape shape,
                                COLORREF col, COLORREF core) {
        DrawShapeRaw(dc, cx, cy, r + 2, shape, kSlimMarkerRim);
        DrawShapeRaw(dc, cx, cy, r, shape, col);
        if (r >= 4) DrawShapeRaw(dc, cx, cy, std::max(1, r - 3), shape, core);
    }

    static void DrawHollowPoly(HDC dc, const POINT* pts, int count, COLORREF col, int width) {
        HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
        HPEN pen = CreatePen(PS_SOLID, std::max(1, width), col);
        HGDIOBJ op = SelectObject(dc, pen);
        Polygon(dc, pts, count);
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(pen);
    }

    static void DrawHollowDiamond(HDC dc, int cx, int cy, int r, COLORREF col, int width) {
        const POINT pts[4] = {{cx, cy - r}, {cx + r, cy}, {cx, cy + r}, {cx - r, cy}};
        DrawHollowPoly(dc, pts, 4, col, width);
    }

    static void DrawHollowSquare(HDC dc, int cx, int cy, int r, COLORREF col, int width) {
        const POINT pts[4] = {{cx - r, cy - r}, {cx + r, cy - r}, {cx + r, cy + r}, {cx - r, cy + r}};
        DrawHollowPoly(dc, pts, 4, col, width);
    }

    static void DrawSlash(HDC dc, int x0, int y0, int x1, int y1, COLORREF col, int width) {
        HPEN pen = CreatePen(PS_SOLID, std::max(1, width), col);
        HGDIOBJ op = SelectObject(dc, pen);
        MoveToEx(dc, x0, y0, nullptr);
        LineTo(dc, x1, y1);
        SelectObject(dc, op);
        DeleteObject(pen);
    }

    static void DrawStar(HDC dc, int cx, int cy, int r, COLORREF col, bool hollow) {
        constexpr double kPi = 3.14159265358979323846;
        auto starPts = [&](int radius, POINT (&pts)[10]) {
            for (int i = 0; i < 10; ++i) {
                const double a = -kPi / 2.0 + i * kPi / 5.0;
                const double rr = (i % 2 == 0) ? static_cast<double>(radius) : static_cast<double>(radius) * 0.45;
                pts[i].x = cx + static_cast<LONG>(std::lround(std::cos(a) * rr));
                pts[i].y = cy + static_cast<LONG>(std::lround(std::sin(a) * rr));
            }
        };
        if (hollow) {
            POINT rim[10], main[10];
            starPts(r + 3, rim);
            starPts(r, main);
            DrawHollowPoly(dc, rim, 10, kSlimMarkerRim, 2);
            DrawHollowPoly(dc, main, 10, col, std::max(1, r / 5));
        } else {
            POINT rim[10], main[10];
            starPts(r + 3, rim);
            starPts(r, main);
            HBRUSH br = CreateSolidBrush(col);
            HBRUSH rimBrush = CreateSolidBrush(kSlimMarkerRim);
            HPEN pen = CreatePen(PS_SOLID, 1, kSlimMarkerRim);
            HGDIOBJ ob = SelectObject(dc, rimBrush), op = SelectObject(dc, pen);
            Polygon(dc, rim, 10);
            SelectObject(dc, br);
            Polygon(dc, main, 10);
            SelectObject(dc, op);
            SelectObject(dc, ob);
            DeleteObject(pen);
            DeleteObject(br);
            DeleteObject(rimBrush);
        }
    }

    static void DrawHatchCircle(HDC dc, int cx, int cy, int r, COLORREF col) {
        HBRUSH br = CreateHatchBrush(HS_BDIAGONAL, col);
        HPEN pen = CreatePen(PS_SOLID, 1, col);
        HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pen);
        Ellipse(dc, cx - r, cy - r, cx + r + 1, cy + r + 1);
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(pen);
        DeleteObject(br);
    }

    static void DrawPlayerArrow(HDC dc, int cx, int cy, int half, COLORREF col, float yaw) {
        const float c = std::cos(yaw), s = std::sin(yaw);
        auto pt = [&](float x, float y) -> POINT {
            return {cx + std::lround(half * (x * c - y * s)),
                    cy + std::lround(half * (x * s + y * c))};
        };
        const POINT arrow[4] = {pt(0, -1.15f), pt(0.78f, 0.72f), pt(0, 0.28f), pt(-0.78f, 0.72f)};
        const POINT rim[4]   = {pt(0, -1.35f), pt(0.96f, 0.88f), pt(0, 0.28f), pt(-0.96f, 0.88f)};
        HBRUSH brush = CreateSolidBrush(col);
        HBRUSH rimBrush = CreateSolidBrush(kSlimMarkerRim);
        HPEN pen = CreatePen(PS_SOLID, 1, kSlimMarkerRim);
        HGDIOBJ ob = SelectObject(dc, rimBrush), op = SelectObject(dc, pen);
        Polygon(dc, rim, 4);
        SelectObject(dc, brush);
        Polygon(dc, arrow, 4);
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(pen);
        DeleteObject(brush);
        DeleteObject(rimBrush);
    }

    HDC bgDc_ = nullptr;
    HBITMAP bgBmp_ = nullptr;
    HGDIOBJ bgOld_ = nullptr;
    int bgW_ = 0, bgH_ = 0;
    UINT bgDpi_ = 0;
    bool bgValid_ = false;

    HDC mapSrcDc_ = nullptr;
    bool mapCached_ = false;
    int mapKey_ = -1;
    int mapLeft_ = 0, mapTop_ = 0;
    float mapSide_ = 0;
    float mapSideY_ = 0;

    bool poseValid_ = false;
    uint64_t poseWorld_ = 0;
    float poseX_ = 0, poseZ_ = 0, yaw_ = 0;
};

} // namespace nrfw::slim
