// ============================================================================
// Copyright (c) 2026 MoonKnight (Venompool888 / venompool). All Rights Reserved.
// NON-COMMERCIAL ATTRIBUTION LICENSE - 100% FREE / NOT FOR SALE.
// Slim personal build (NRFW_SLIM_BUILD): lock HP, five-step parry window,
// five-step exp/insight/gather multipliers, weather + time + vendor restock,
// and a compact nearby-shortcut radar. Every other capability is compiled out.
// All controls are custom-drawn in the painterly dark/gold style.
// ============================================================================
#ifndef NRFW_SLIM_BUILD
#error "slim_main.cpp is only built with -DNRFW_SLIM_BUILD"
#endif

#include "slim_config.hpp"
#include "theme.hpp"
#include "trainer_api.hpp"

#include <windows.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

using namespace nrfw;
using namespace trainer::theme;

namespace {

enum HitId : int {
    H_NONE = 0,
    H_TOPMOST,
    H_LOCK,
    H_PARRY,
    H_EXP,
    H_INSIGHT,
    H_GATHER,
    H_WEATHER,
    H_TIME,
    H_RESTOCK,
};

struct Hit {
    RECT rc{};
    int id = H_NONE;
    int arg = 0;
    bool enabled = false;
};

struct RadarRow {
    float dist = 0.0f;
    std::wstring dir;
    std::wstring desc;
    int state = 0; // 0 closed, 1 open, 2 disabled
};

struct SlimConfig {
    bool lockHp = false;
    int parry = 0;
    int exp = 0;
    int insight = 0;
    int gather = 0;
    int weatherPreset = 0;
    float hour = 12.0f;
};

struct App {
    HINSTANCE inst = nullptr;
    HWND hwnd = nullptr;
    UINT dpi = 96;
    HFONT fTitle = nullptr;
    HFONT fSection = nullptr;
    HFONT fBody = nullptr;
    HFONT fSmall = nullptr;
    HFONT fMono = nullptr;

    std::unique_ptr<TrainerEngine> engine;
    SlimConfig cfg;
    LiveSnapshot snap;
    bool topmost = false;

    std::vector<Hit> hits;
    RECT timeTrack{};
    RECT radarList{};
    int hoverId = H_NONE;
    int hoverArg = 0;
    bool draggingTime = false;
    ULONGLONG lastTimeSendMs = 0;
    ULONGLONG lastRadarRefreshMs = 0;

    std::vector<RadarRow> rows;
    uint64_t lastShortcutsRev = ~0ULL;
    int radarScroll = 0;
    int radarVisibleRows = 0;

    uint64_t weatherAppliedRev = 0;
    uint64_t timeAppliedRev = 0;
    uint64_t lastActionSeq = 0;
};

App g;

int S(int v) { return MulDiv(v, static_cast<int>(g.dpi), 96); }

std::wstring ConfigPath() {
    wchar_t local[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH) > 0) {
        std::wstring dir = std::wstring(local) + L"\\NRFWOpenBetaTrainer";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir + L"\\slim_config.json";
    }
    return L"slim_config.json";
}

int ReadInt(const std::wstring& text, const wchar_t* key, int fallback, int lo, int hi) {
    const std::wstring needle = std::wstring(L"\"") + key + L"\"";
    const size_t pos = text.find(needle);
    if (pos == std::wstring::npos) return fallback;
    const size_t colon = text.find(L':', pos + needle.size());
    if (colon == std::wstring::npos) return fallback;
    wchar_t* end = nullptr;
    const long v = wcstol(text.c_str() + colon + 1, &end, 10);
    if (end == text.c_str() + colon + 1 || v < lo || v > hi) return fallback;
    return static_cast<int>(v);
}

double ReadDouble(const std::wstring& text, const wchar_t* key, double fallback, double lo, double hi) {
    const std::wstring needle = std::wstring(L"\"") + key + L"\"";
    const size_t pos = text.find(needle);
    if (pos == std::wstring::npos) return fallback;
    const size_t colon = text.find(L':', pos + needle.size());
    if (colon == std::wstring::npos) return fallback;
    wchar_t* end = nullptr;
    const double v = wcstod(text.c_str() + colon + 1, &end);
    if (end == text.c_str() + colon + 1 || !std::isfinite(v) || v < lo || v > hi) return fallback;
    return v;
}

void LoadConfig() {
    FILE* f = nullptr;
    if (_wfopen_s(&f, ConfigPath().c_str(), L"rb") != 0 || !f) return;
    std::wstring text;
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
        for (size_t i = 0; i < n; ++i) text.push_back(static_cast<wchar_t>(static_cast<unsigned char>(buf[i])));
    }
    std::fclose(f);
    g.cfg.lockHp = ReadInt(text, L"lockHp", 0, 0, 1) != 0;
    g.cfg.parry = ReadInt(text, L"parry", 0, 0, static_cast<int>(slim::kLevelCount) - 1);
    g.cfg.exp = ReadInt(text, L"exp", 0, 0, static_cast<int>(slim::kLevelCount) - 1);
    g.cfg.insight = ReadInt(text, L"insight", 0, 0, static_cast<int>(slim::kLevelCount) - 1);
    g.cfg.gather = ReadInt(text, L"gather", 0, 0, static_cast<int>(slim::kLevelCount) - 1);
    g.cfg.weatherPreset = ReadInt(text, L"weatherPreset", 0, 0, static_cast<int>(std::size(kWeatherPresets)) - 1);
    g.cfg.hour = static_cast<float>(ReadDouble(text, L"hour", 12.0, 0.0, 24.0));
}

void SaveConfig() {
    char buf[512];
    const int n = std::snprintf(buf, sizeof(buf),
        "{\n  \"lockHp\": %d,\n  \"parry\": %d,\n  \"exp\": %d,\n  \"insight\": %d,\n  \"gather\": %d,\n"
        "  \"weatherPreset\": %d,\n  \"hour\": %.2f\n}\n",
        g.cfg.lockHp ? 1 : 0, g.cfg.parry, g.cfg.exp, g.cfg.insight, g.cfg.gather,
        g.cfg.weatherPreset, static_cast<double>(g.cfg.hour));
    if (n <= 0) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, ConfigPath().c_str(), L"wb") != 0 || !f) return;
    std::fwrite(buf, 1, static_cast<size_t>(n), f);
    std::fclose(f);
}

void DestroyFonts() {
    for (HFONT* f : {&g.fTitle, &g.fSection, &g.fBody, &g.fSmall, &g.fMono}) {
        if (*f) { DeleteObject(*f); *f = nullptr; }
    }
}

void CreateFonts() {
    DestroyFonts();
    const int h1 = -MulDiv(17, static_cast<int>(g.dpi), 96);
    const int h2 = -MulDiv(13, static_cast<int>(g.dpi), 96);
    const int h3 = -MulDiv(13, static_cast<int>(g.dpi), 96);
    const int h4 = -MulDiv(12, static_cast<int>(g.dpi), 96);
    g.fTitle = CreateFontW(h1, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    g.fSection = CreateFontW(h2, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    g.fBody = CreateFontW(h3, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                          DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    g.fSmall = CreateFontW(h4, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    g.fMono = CreateFontW(h4, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                          DEFAULT_PITCH | FF_SWISS, L"Consolas");
}

// ---------------------------------------------------------------- GDI helpers

void FillBox(HDC dc, const RECT& rc, COLORREF fill, COLORREF border, int bw) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, bw, border);
    HGDIOBJ ob = SelectObject(dc, br);
    HGDIOBJ op = SelectObject(dc, pen);
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, S(12), S(12));
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(br);
    DeleteObject(pen);
}

void FillRectBox(HDC dc, const RECT& rc, COLORREF fill, COLORREF border, int bw) {
    HBRUSH br = CreateSolidBrush(fill);
    FillRect(dc, &rc, br);
    DeleteObject(br);
    if (bw > 0) {
        HBRUSH fb = CreateSolidBrush(border);
        FrameRect(dc, &rc, fb);
        DeleteObject(fb);
    }
}

void FillCircle(HDC dc, int cx, int cy, int r, COLORREF fill, COLORREF border) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ ob = SelectObject(dc, br);
    HGDIOBJ op = SelectObject(dc, pen);
    Ellipse(dc, cx - r, cy - r, cx + r + 1, cy + r + 1);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(br);
    DeleteObject(pen);
}

void DrawText1(HDC dc, const std::wstring& text, RECT rc, HFONT font, COLORREF color, UINT flags) {
    if (!font) return;
    HGDIOBJ of = SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rc, flags | DT_SINGLELINE | DT_VCENTER);
    SelectObject(dc, of);
}

void AddHit(int id, const RECT& rc, int arg, bool enabled) {
    Hit h{};
    h.rc = rc;
    h.id = id;
    h.arg = arg;
    h.enabled = enabled;
    g.hits.push_back(h);
}

bool IsHover(int id, int arg) { return g.hoverId == id && g.hoverArg == arg; }

// ------------------------------------------------------------------ snapshot

std::wstring FormatLevel(float v, bool whole) {
    wchar_t b[32]{};
    if (whole) swprintf(b, 32, L"%.0f×", static_cast<double>(v));
    else if (std::fabs(v - std::round(v)) < 0.01f) swprintf(b, 32, L"%.0f×", static_cast<double>(v));
    else swprintf(b, 32, L"%.1f×", static_cast<double>(v));
    return b;
}

std::wstring CompassText(float dx, float dz) {
    const wchar_t* ns = dz >= 0 ? L"北" : L"南";
    const wchar_t* ew = dx >= 0 ? L"东" : L"西";
    const float ax = std::fabs(dx), az = std::fabs(dz);
    if (ax > az * 2.2f) return ew;
    if (az > ax * 2.2f) return ns;
    return std::wstring(ew) + ns;
}

void RebuildRadarRows() {
    g.rows.clear();
    g.radarScroll = 0;
    if (!g.snap.shortcuts) return;
    std::vector<const ShortcutSnapshot*> picked;
    for (const auto& sc : *g.snap.shortcuts) {
        if (sc.distance <= 120.0f) picked.push_back(&sc);
    }
    std::sort(picked.begin(), picked.end(), [](const ShortcutSnapshot* a, const ShortcutSnapshot* b) {
        return a->distance < b->distance;
    });
    for (const ShortcutSnapshot* sc : picked) {
        RadarRow r{};
        r.dist = sc->distance;
        r.dir = CompassText(sc->dx, sc->dz);
        r.desc = sc->descZh.empty() ? (sc->zoneZh.empty() ? L"捷径" : sc->zoneZh) : sc->descZh;
        r.state = sc->isOpen ? 1 : (sc->isDisabled ? 2 : 0);
        g.rows.push_back(std::move(r));
    }
}

void SendSlimMerits(const LiveSnapshot& s) {
    if (!s.inWorld || !s.writeAllowed || s.worldRevision == 0) return;
    const uint64_t rev = s.worldRevision;

    if (g.cfg.lockHp != s.lockHp) g.engine->SetLockHp(rev, g.cfg.lockHp);

    const float wantParry = slim::kParryLevels[g.cfg.parry];
    if (s.qol.parryWindowAvailable && std::fabs(s.qol.parryWindowMultiplier - wantParry) > 0.01f) {
        TogglePatch p{};
        p.qol.emplace().parryWindowMultiplier = wantParry;
        g.engine->SetToggles(rev, p);
    }
    const float wantExp = slim::kProgressionLevels[g.cfg.exp];
    if (s.qol.expMultiplierAvailable && std::fabs(s.qol.expMultiplier - wantExp) > 0.01f) {
        TogglePatch p{};
        p.qol.emplace().expMultiplier = wantExp;
        g.engine->SetToggles(rev, p);
    }
    const float wantInsight = slim::kProgressionLevels[g.cfg.insight];
    if (s.qol.insightMultiplierAvailable && std::fabs(s.qol.insightMultiplier - wantInsight) > 0.01f) {
        TogglePatch p{};
        p.qol.emplace().insightMultiplier = wantInsight;
        g.engine->SetToggles(rev, p);
    }
    const int32_t wantGather = slim::kGatherLevels[g.cfg.gather];
    if (s.qol.gatherDropAvailable && s.qol.gatherDropMultiplier != wantGather) {
        TogglePatch p{};
        p.qol.emplace().gatherDropMultiplier = wantGather;
        g.engine->SetToggles(rev, p);
    }

    if (s.realmWriteAllowed && s.weather.available && s.weather.writable && g.weatherAppliedRev != rev) {
        if (g.engine->RequestSetWeatherPreset(rev, g.cfg.weatherPreset)) g.weatherAppliedRev = rev;
    }
    if (s.realmWriteAllowed && s.realmTime.available && s.realmTime.writable && g.timeAppliedRev != rev) {
        if (g.engine->RequestSetTimeOfDayHour(rev, g.cfg.hour)) g.timeAppliedRev = rev;
    }
}

// ------------------------------------------------------------------ drawing

struct Layout {
    RECT survival{};
    RECT rates{};
    RECT world{};
    RECT radar{};
    RECT toast{};
    RECT footer{};
};

Layout ComputeLayout(const RECT& client) {
    Layout L{};
    const int W = client.right - client.left;
    int y = S(78);
    const int x = S(14), w = W - S(28);

    L.survival = {x, y, x + w, y + S(58)}; y += S(58) + S(8);
    L.rates = {x, y, x + w, y + S(148)}; y += S(148) + S(8);
    L.world = {x, y, x + w, y + S(166)}; y += S(166) + S(8);
    const int bottomReserve = S(8) + S(18) + S(20) + S(2);
    const int radarH = std::max(S(112), static_cast<int>(client.bottom - client.top) - y - bottomReserve);
    L.radar = {x, y, x + w, y + radarH}; y += radarH + S(8);
    L.toast = {x, y, x + w, y + S(18)}; y += S(18) + S(2);
    L.footer = {x, y, x + w, y + S(20)};
    return L;
}

void DrawSectionTitle(HDC dc, int x, int y, const wchar_t* title) {
    RECT bar{x, y + S(4), x + S(3), y + S(15)};
    FillRectBox(dc, bar, kAccentGold, kAccentGold, 0);
    RECT trc{x + S(9), y, x + S(260), y + S(20)};
    DrawText1(dc, title, trc, g.fSection, kTextPrimary, DT_LEFT);
}

void DrawSwitch(HDC dc, const RECT& rc, bool on, bool enabled) {
    const COLORREF track = on ? (enabled ? kAccentGold : RGB(0x6B, 0x5A, 0x38)) : kBgInput;
    const COLORREF border = on ? kAccentGold : kBorderHover;
    FillBox(dc, rc, track, border, 1);
    const int r = (rc.bottom - rc.top) / 2 - S(3);
    const int cy = (rc.top + rc.bottom) / 2;
    const int cx = on ? rc.right - (rc.bottom - rc.top) / 2 : rc.left + (rc.bottom - rc.top) / 2;
    FillCircle(dc, cx, cy, r, on ? kTextDark : (enabled ? kTextSecondary : kTextMuted), on ? kTextDark : kBorderHover);
}

void DrawChip(HDC dc, const RECT& rc, const std::wstring& label, bool selected, bool hover, bool enabled) {
    COLORREF fill = kBgInput, border = kBorderSubtle, text = kTextSecondary;
    if (selected) {
        fill = enabled ? kAccentGold : RGB(0x5B, 0x4C, 0x30);
        border = kAccentGold;
        text = kTextDark;
    } else if (!enabled) {
        text = kTextMuted;
    } else if (hover) {
        fill = kBgCardElevated;
        border = kBorderHover;
        text = kTextPrimary;
    }
    FillBox(dc, rc, fill, border, 1);
    DrawText1(dc, label, rc, g.fSmall, text, DT_CENTER);
}

void PaintAll(HDC dc, const RECT& cr) {
    const int W = cr.right - cr.left;

    // Background
    HBRUSH bg = CreateSolidBrush(kBgWindow);
    FillRect(dc, &cr, bg);
    DeleteObject(bg);

    // -------- Header
    RECT hair{0, S(44) - 1, W, S(44)};
    FillRectBox(dc, hair, kBorderSubtle, kBorderSubtle, 0);
    {
        RECT trc{S(14), S(2), S(260), S(28)};
        DrawText1(dc, L"NRFW 精简版", trc, g.fTitle, kTextPrimary, DT_LEFT);
        RECT vrc{S(14) + S(122), S(4), S(300), S(26)};
        DrawText1(dc, L"v0.4.6", vrc, g.fSmall, kTextMutedLift, DT_LEFT);

        const int tw = S(70), th = S(26);
        RECT top{W - S(12) - tw, S(9), W - S(12), S(9) + th};
        const bool hov = IsHover(H_TOPMOST, 0);
        FillBox(dc, top, g.topmost ? kAccentGoldDim : (hov ? kBgCardElevated : kBgCard),
                g.topmost ? kBorderGold : (hov ? kBorderHover : kBorderSubtle), 1);
        DrawText1(dc, g.topmost ? L"已置顶" : L"置顶", top, g.fSmall,
                  g.topmost ? kAccentGold : (hov ? kTextPrimary : kTextSecondary), DT_CENTER);
        AddHit(H_TOPMOST, top, 0, true);
    }

    // -------- Status strip
    {
        const bool connected = g.snap.connected;
        const bool inWorld = g.snap.inWorld;
        COLORREF dot = kTextMuted;
        if (connected && inWorld) dot = g.snap.realmWriteAllowed ? kAccentSage : kAccentAmber;
        else if (connected) dot = kAccentAmber;
        FillCircle(dc, S(20), S(59), S(4), dot, dot);

        std::wstring st = g.snap.statusMessage.empty() ? L"等待游戏…" : g.snap.statusMessage;
        if (inWorld) st += g.snap.realmWriteAllowed ? L" · 离线单人" : L" · 只读 / 非单人";
        RECT src{S(32), S(45), W - S(12), S(75)};
        DrawText1(dc, st, src, g.fBody, inWorld ? kTextPrimary : kTextSecondary, DT_LEFT);
    }

    const Layout L = ComputeLayout(cr);

    // -------- Survival card
    {
        FillBox(dc, L.survival, kBgCard, kBorderSubtle, 1);
        const bool personal = g.snap.inWorld && g.snap.writeAllowed;
        const int x = L.survival.left + S(12), cy = L.survival.top, h = S(58);
        RECT lrc{x, cy + S(6), x + S(220), cy + S(28)};
        DrawText1(dc, L"锁血", lrc, g.fSection, personal ? kTextPrimary : kTextMutedLift, DT_LEFT);
        RECT src{x, cy + S(29), x + S(260), cy + S(49)};
        DrawText1(dc, personal ? L"锁定当前生命值（无热键）" : L"进入可写单人世界后可用", src, g.fSmall,
                  kTextMuted, DT_LEFT);

        const int sw = S(46), sh = S(24);
        RECT swrc{L.survival.right - S(12) - sw, cy + (h - sh) / 2, L.survival.right - S(12), cy + (h - sh) / 2 + sh};
        DrawSwitch(dc, swrc, g.cfg.lockHp, personal);
        AddHit(H_LOCK, swrc, 0, personal);
    }

    // -------- Rates card
    {
        FillBox(dc, L.rates, kBgCard, kBorderSubtle, 1);
        DrawSectionTitle(dc, L.rates.left + S(12), L.rates.top + S(8), L"倍率");

        struct RowDef {
            int hitId;
            const wchar_t* label;
            int selected;
            bool enabled;
        };
        const int rowStep = S(28), chipW = S(44), chipH = S(24), gap = S(4);
        const int firstRowY = L.rates.top + S(36);
        RowDef defs[4] = {
            {H_PARRY,   L"弹反窗口", g.cfg.parry,
             g.snap.inWorld && g.snap.realmWriteAllowed && g.snap.qol.parryWindowAvailable},
            {H_EXP,     L"经验倍率", g.cfg.exp,
             g.snap.inWorld && g.snap.writeAllowed && g.snap.qol.expMultiplierAvailable},
            {H_INSIGHT, L"洞察倍率", g.cfg.insight,
             g.snap.inWorld && g.snap.writeAllowed && g.snap.qol.insightMultiplierAvailable},
            {H_GATHER,  L"采集掉落", g.cfg.gather,
             g.snap.inWorld && g.snap.realmWriteAllowed && g.snap.qol.gatherDropAvailable},
        };
        const int totalW = chipW * 5 + gap * 4;
        const int startX = L.rates.right - S(12) - totalW;
        for (int i = 0; i < 4; ++i) {
            const auto& d = defs[i];
            const int rowY = firstRowY + i * rowStep;
            RECT lrc{L.rates.left + S(12), rowY, startX - S(6), rowY + chipH};
            DrawText1(dc, d.label, lrc, g.fBody, d.enabled ? kTextSecondary : kTextMuted, DT_LEFT);
            for (int k = 0; k < 5; ++k) {
                RECT crc{startX + k * (chipW + gap), rowY, startX + k * (chipW + gap) + chipW, rowY + chipH};
                std::wstring label;
                if (d.hitId == H_PARRY) label = FormatLevel(slim::kParryLevels[k], true);
                else if (d.hitId == H_GATHER) label = FormatLevel(static_cast<float>(slim::kGatherLevels[k]), true);
                else label = FormatLevel(slim::kProgressionLevels[k], false);
                DrawChip(dc, crc, label, k == d.selected, IsHover(d.hitId, k), d.enabled);
                AddHit(d.hitId, crc, k, d.enabled);
            }
        }
    }

    // -------- World card
    {
        FillBox(dc, L.world, kBgCard, kBorderSubtle, 1);
        DrawSectionTitle(dc, L.world.left + S(12), L.world.top + S(8), L"世界");

        const bool weatherOk = g.snap.inWorld && g.snap.realmWriteAllowed &&
                               g.snap.weather.available && g.snap.weather.writable;
        const int innerX = L.world.left + S(12), innerW = (L.world.right - L.world.left) - S(24);
        const int chipGap = S(6), rowStep = S(28);
        const int chipW = (innerW - chipGap * 3) / 4;
        const int chipH = S(24);
        const int wy0 = L.world.top + S(34);
        for (int i = 0; i < static_cast<int>(std::size(kWeatherPresets)); ++i) {
            const int col = i % 4, row = i / 4;
            RECT crc{innerX + col * (chipW + chipGap), wy0 + row * rowStep,
                     innerX + col * (chipW + chipGap) + chipW, wy0 + row * rowStep + chipH};
            DrawChip(dc, crc, kWeatherPresets[i].zh, i == g.cfg.weatherPreset, IsHover(H_WEATHER, i), weatherOk);
            AddHit(H_WEATHER, crc, i, weatherOk);
        }

        const bool timeOk = g.snap.inWorld && g.snap.realmWriteAllowed &&
                            g.snap.realmTime.available && g.snap.realmTime.writable;
        const int timeY = wy0 + 2 * rowStep + S(2);
        RECT tlrc{innerX, timeY, innerX + S(40), timeY + S(24)};
        DrawText1(dc, L"时间", tlrc, g.fBody, timeOk ? kTextSecondary : kTextMuted, DT_LEFT);

        const int valW = S(58);
        const int tx0 = innerX + S(42), tx1 = innerX + innerW - valW - S(8);
        RECT trk{tx0, timeY + S(9), tx1, timeY + S(15)};
        g.timeTrack = trk;
        const float frac = std::clamp(g.cfg.hour / 24.0f, 0.0f, 0.999f);
        FillBox(dc, trk, kBarTrack, kBarBorder, 1);
        if (frac > 0.005f) {
            RECT fill{trk.left, trk.top, trk.left + static_cast<int>((trk.right - trk.left) * frac), trk.bottom};
            if (fill.right > fill.left + S(4)) FillBox(dc, fill, timeOk ? kAccentGold : kTextMuted, timeOk ? kAccentGold : kTextMuted, 1);
        }
        const int thumbX = tx0 + static_cast<int>((tx1 - tx0 - 1) * frac);
        const int thumbY = timeY + S(12);
        FillCircle(dc, thumbX, thumbY, S(6), timeOk ? kAccentGold : kTextMuted, timeOk ? kAccentGold : kBorderHover);

        wchar_t hb[32]{};
        int hh = static_cast<int>(g.cfg.hour);
        int mm = static_cast<int>((g.cfg.hour - hh) * 60.0f + 0.5f);
        if (mm >= 60) { mm = 0; hh = (hh + 1) % 24; }
        if (hh >= 24) hh = 23;
        swprintf(hb, 32, L"%02d:%02d", hh, mm);
        RECT valRc{tx1 + S(4), timeY, innerX + innerW, timeY + S(24)};
        DrawText1(dc, hb, valRc, g.fMono, timeOk ? kAccentGold : kTextMuted, DT_RIGHT);
        RECT timeHit{tx0 - S(4), timeY - S(4), tx1 + S(4), timeY + S(26)};
        AddHit(H_TIME, timeHit, 0, timeOk);

        const bool restockOk = g.snap.inWorld && g.snap.realmWriteAllowed &&
                               (g.snap.vendorsCanRestock || g.snap.finley.canRestock);
        RECT btn{innerX, L.world.bottom - S(8) - S(28), innerX + innerW, L.world.bottom - S(8)};
        const bool hov = IsHover(H_RESTOCK, 0);
        FillBox(dc, btn, restockOk ? (hov ? RGB(0x3B, 0x30, 0x1F) : kAccentGoldDim) : kBgInput,
                restockOk ? kBorderGold : kBorderSubtle, 1);
        DrawText1(dc, L"立即补货 · 芬利与全部商人", btn, g.fSmall,
                  restockOk ? (hov ? kAccentGoldHover : kAccentGold) : kTextMuted, DT_CENTER);
        AddHit(H_RESTOCK, btn, 0, restockOk);
    }

    // -------- Radar card
    {
        FillBox(dc, L.radar, kBgCard, kBorderSubtle, 1);
        DrawSectionTitle(dc, L.radar.left + S(12), L.radar.top + S(8), L"附近捷径");
        {
            wchar_t info[128]{};
            if (!g.snap.inWorld) swprintf(info, 128, L"等待进入世界");
            else if (!g.snap.shortcuts) swprintf(info, 128, L"雷达初始化中…");
            else if (g.snap.heroPosValid) swprintf(info, 128, L"%zu 项 · (%.0f, %.0f)",
                                                   g.rows.size(), static_cast<double>(g.snap.heroPosX),
                                                   static_cast<double>(g.snap.heroPosZ));
            else swprintf(info, 128, L"%zu 项", g.rows.size());
            RECT irc{L.radar.left + S(110), L.radar.top + S(8), L.radar.right - S(12), L.radar.top + S(28)};
            DrawText1(dc, info, irc, g.fSmall, kTextMutedLift, DT_RIGHT);
        }

        RECT list{L.radar.left + S(9), L.radar.top + S(32), L.radar.right - S(9), L.radar.bottom - S(8)};
        g.radarList = list;
        FillBox(dc, list, kBgInput, kBorderSubtle, 1);
        RECT inner{list.left + S(8), list.top + S(4), list.right - S(10), list.bottom - S(4)};
        const int rowH = S(26);
        const int vis = std::max(1, static_cast<int>(inner.bottom - inner.top) / rowH);
        g.radarVisibleRows = vis;
        g.radarScroll = std::clamp(g.radarScroll, 0, std::max(0, static_cast<int>(g.rows.size()) - vis));

        if (g.rows.empty()) {
            const wchar_t* msg = !g.snap.inWorld ? L"进入世界后显示附近捷径" :
                (!g.snap.shortcuts ? L"雷达初始化中…" : L"120 米内没有捷径");
            DrawText1(dc, msg, list, g.fSmall, kTextMuted, DT_CENTER);
        } else {
            for (int i = 0; i < vis; ++i) {
                const int idx = g.radarScroll + i;
                if (idx >= static_cast<int>(g.rows.size())) break;
                const auto& r = g.rows[static_cast<size_t>(idx)];
                const int ry = inner.top + i * rowH;
                RECT rr{inner.left, ry, inner.right, ry + rowH};
                if (i % 2 == 1) {
                    HBRUSH alt = CreateSolidBrush(kBgRowAlt);
                    FillRect(dc, &rr, alt);
                    DeleteObject(alt);
                }
                wchar_t db[32]{};
                swprintf(db, 32, L"%5.1fm", static_cast<double>(r.dist));
                RECT drc{rr.left + S(2), ry, rr.left + S(54), ry + rowH};
                DrawText1(dc, db, drc, g.fMono, kAccentGold, DT_LEFT);
                RECT drrc{rr.left + S(56), ry, rr.left + S(82), ry + rowH};
                DrawText1(dc, r.dir, drrc, g.fSmall, kTextSecondary, DT_LEFT);
                RECT nrc{rr.left + S(84), ry, rr.right - S(46), ry + rowH};
                DrawText1(dc, r.desc, nrc, g.fBody, kTextPrimary, DT_LEFT | DT_END_ELLIPSIS);
                const wchar_t* state = r.state == 1 ? L"已开" : (r.state == 2 ? L"锁定" : L"未开");
                const COLORREF scol = r.state == 1 ? kAccentSage : (r.state == 2 ? kTextAlert : kTextMutedLift);
                RECT src{rr.right - S(44), ry, rr.right - S(2), ry + rowH};
                DrawText1(dc, state, src, g.fSmall, scol, DT_RIGHT);
            }
            if (static_cast<int>(g.rows.size()) > vis) {
                const int trackX = list.right - S(5);
                const int trackTop = list.top + S(6), trackBot = list.bottom - S(6);
                FillBox(dc, {trackX, trackTop, trackX + S(2), trackBot}, kBorderSubtle, kBorderSubtle, 0);
                const int thumbH = std::max(S(16), (trackBot - trackTop) * vis / static_cast<int>(g.rows.size()));
                const int maxScroll = static_cast<int>(g.rows.size()) - vis;
                const int thumbY = trackTop + (trackBot - trackTop - thumbH) * g.radarScroll / std::max(1, maxScroll);
                FillBox(dc, {trackX, thumbY, trackX + S(2), thumbY + thumbH}, kAccentGold, kAccentGold, 0);
            }
        }
    }

    // -------- Toast
    if (!g.snap.lastActionMessage.empty()) {
        DrawText1(dc, g.snap.lastActionMessage, L.toast, g.fSmall,
                  g.snap.lastActionSuccess ? kAccentSage : kTextAlert, DT_LEFT | DT_END_ELLIPSIS);
    }

    // -------- Footer
    {
        RECT fr{L.footer.left, L.footer.top, L.footer.right - S(44), L.footer.bottom};
        DrawText1(dc, L"MoonKnight (Venompool888 / venompool) · 免费 · 严禁倒卖", fr, g.fSmall, kTextMuted, DT_LEFT);
        RECT vr{L.footer.right - S(46), L.footer.top, L.footer.right, L.footer.bottom};
        DrawText1(dc, L"v0.4.6", vr, g.fMono, kTextMuted, DT_RIGHT);
    }
}

// ------------------------------------------------------------------ actions

void ApplySliderFromCursor(int cx) {
    if (g.timeTrack.right <= g.timeTrack.left) return;
    const float frac = std::clamp(static_cast<float>(cx - g.timeTrack.left) /
                                  static_cast<float>(g.timeTrack.right - g.timeTrack.left), 0.0f, 0.999f);
    g.cfg.hour = frac * 24.0f;
    const auto snap = g.engine ? g.engine->GetSnapshot() : LiveSnapshot{};
    if (snap.inWorld && snap.realmWriteAllowed && snap.realmTime.available && snap.realmTime.writable) {
        const ULONGLONG now = GetTickCount64();
        if (now - g.lastTimeSendMs >= 140) {
            g.lastTimeSendMs = now;
            if (g.engine->RequestSetTimeOfDayHour(snap.worldRevision, g.cfg.hour)) g.timeAppliedRev = snap.worldRevision;
        }
    }
}

void Activate(int id, int arg) {
    if (!g.engine) return;
    const auto snap = g.engine->GetSnapshot();
    if (id == H_TOPMOST) {
        g.topmost = !g.topmost;
        SetWindowPos(g.hwnd, g.topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    } else if (id == H_LOCK) {
        g.cfg.lockHp = !g.cfg.lockHp;
        SaveConfig();
        if (snap.inWorld && snap.writeAllowed) g.engine->SetLockHp(snap.worldRevision, g.cfg.lockHp);
    } else if (id == H_PARRY) {
        g.cfg.parry = std::clamp(arg, 0, static_cast<int>(slim::kLevelCount) - 1);
        SaveConfig();
        SendSlimMerits(snap);
    } else if (id == H_EXP) {
        g.cfg.exp = std::clamp(arg, 0, static_cast<int>(slim::kLevelCount) - 1);
        SaveConfig();
        SendSlimMerits(snap);
    } else if (id == H_INSIGHT) {
        g.cfg.insight = std::clamp(arg, 0, static_cast<int>(slim::kLevelCount) - 1);
        SaveConfig();
        SendSlimMerits(snap);
    } else if (id == H_GATHER) {
        g.cfg.gather = std::clamp(arg, 0, static_cast<int>(slim::kLevelCount) - 1);
        SaveConfig();
        SendSlimMerits(snap);
    } else if (id == H_WEATHER) {
        g.cfg.weatherPreset = std::clamp(arg, 0, static_cast<int>(std::size(kWeatherPresets)) - 1);
        SaveConfig();
        if (snap.inWorld && snap.realmWriteAllowed && snap.weather.available && snap.weather.writable) {
            if (g.engine->RequestSetWeatherPreset(snap.worldRevision, g.cfg.weatherPreset))
                g.weatherAppliedRev = snap.worldRevision;
        }
    } else if (id == H_RESTOCK) {
        if (snap.inWorld && snap.realmWriteAllowed)
            g.engine->RequestRestockAllVendors(snap.worldRevision);
    }
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

int HitTest(int x, int y, bool* enabledOut = nullptr) {
    for (auto it = g.hits.rbegin(); it != g.hits.rend(); ++it) {
        if (x >= it->rc.left && x < it->rc.right && y >= it->rc.top && y < it->rc.bottom) {
            if (enabledOut) *enabledOut = it->enabled;
            return it->id;
        }
    }
    return H_NONE;
}

void RefreshHover(int x, int y) {
    int newId = H_NONE, newArg = 0;
    for (auto it = g.hits.rbegin(); it != g.hits.rend(); ++it) {
        if (x >= it->rc.left && x < it->rc.right && y >= it->rc.top && y < it->rc.bottom) {
            if (it->enabled) { newId = it->id; newArg = it->arg; }
            break;
        }
    }
    if (newId != g.hoverId || newArg != g.hoverArg) {
        g.hoverId = newId;
        g.hoverArg = newArg;
        InvalidateRect(g.hwnd, nullptr, FALSE);
    }
}

// ------------------------------------------------------------------ wndproc

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g.hwnd = hwnd;
        g.dpi = GetDpiForWindow(hwnd);
        if (g.dpi == 0) g.dpi = 96;
        CreateFonts();
        // Size the window from the window's own DPI so per-monitor scaling never clips the layout.
        RECT want{0, 0, S(422), S(648)};
        AdjustWindowRect(&want, GetWindowLongW(hwnd, GWL_STYLE), FALSE);
        SetWindowPos(hwnd, nullptr, 0, 0, want.right - want.left, want.bottom - want.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        SetTimer(hwnd, 1, 100, nullptr);
        return 0;
    }
    case WM_DPICHANGED: {
        g.dpi = HIWORD(wp);
        CreateFonts();
        const RECT* suggested = reinterpret_cast<const RECT*>(lp);
        if (suggested) SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                                    suggested->right - suggested->left, suggested->bottom - suggested->top,
                                    SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_TIMER: {
        if (wp == 1 && g.engine) {
            g.snap = g.engine->GetSnapshot();
            SendSlimMerits(g.snap);
            if (g.snap.shortcutsRevision != g.lastShortcutsRev) {
                g.lastShortcutsRev = g.snap.shortcutsRevision;
                RebuildRadarRows();
            }
            const ULONGLONG now = GetTickCount64();
            if (g.snap.inWorld && now - g.lastRadarRefreshMs >= 900) {
                g.lastRadarRefreshMs = now;
                g.engine->RequestRefreshShortcuts();
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT cr{};
        GetClientRect(hwnd, &cr);
        const int w = cr.right - cr.left, h = cr.bottom - cr.top;
        if (w > 0 && h > 0) {
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, w, h);
            HGDIOBJ old = SelectObject(mem, bmp);
            PaintAll(mem, cr);
            BitBlt(dc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE: {
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        if (g.draggingTime) {
            ApplySliderFromCursor(x);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else {
            RefreshHover(x, y);
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (!g.draggingTime && g.hoverId != H_NONE) {
            g.hoverId = H_NONE;
            g.hoverArg = 0;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_SETCURSOR: {
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            if (g.draggingTime || (HitTest(pt.x, pt.y) != H_NONE && g.hoverId != H_NONE)) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;
    }
    case WM_LBUTTONDOWN: {
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        bool enabled = false;
        for (auto it = g.hits.rbegin(); it != g.hits.rend(); ++it) {
            if (x >= it->rc.left && x < it->rc.right && y >= it->rc.top && y < it->rc.bottom) {
                enabled = it->enabled;
                if (!it->enabled) return 0;
                if (it->id == H_TIME) {
                    g.draggingTime = true;
                    SetCapture(hwnd);
                    ApplySliderFromCursor(x);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                Activate(it->id, it->arg);
                return 0;
            }
        }
        (void)enabled;
        SetFocus(hwnd);
        return 0;
    }
    case WM_LBUTTONUP:
        if (g.draggingTime) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            g.lastTimeSendMs = 0;
            ApplySliderFromCursor(pt.x);
            g.draggingTime = false;
            ReleaseCapture();
            SaveConfig();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (g.draggingTime) {
            g.draggingTime = false;
            SaveConfig();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        const int notches = delta / WHEEL_DELTA;
        if (notches != 0 && !g.rows.empty()) {
            g.radarScroll -= notches * 2;
            const int maxScroll = std::max(0, static_cast<int>(g.rows.size()) - std::max(1, g.radarVisibleRows));
            g.radarScroll = std::clamp(g.radarScroll, 0, maxScroll);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_SIZE:
        if (g.engine) g.engine->SetShortcutsScanEnabled(wp != SIZE_MINIMIZED);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, 1);
        if (g.engine) {
            g.engine->SetShortcutsScanEnabled(false);
            g.engine->RequestStop();
            g.engine->Stop();
        }
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    g.inst = hInst;
    LoadConfig();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(101));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"NrfwSlimTrainer";
    if (!RegisterClassExW(&wc)) return 1;

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    const UINT sysDpi = GetDpiForSystem() ? GetDpiForSystem() : 96;
    RECT rc{0, 0, MulDiv(422, static_cast<int>(sysDpi), 96), MulDiv(648, static_cast<int>(sysDpi), 96)};
    AdjustWindowRect(&rc, style, FALSE);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName,
                                L"NRFW 精简版 v0.4.6 · 弹反/天气/锁血/捷径",
                                style, CW_USEDEFAULT, CW_USEDEFAULT,
                                rc.right - rc.left, rc.bottom - rc.top,
                                nullptr, nullptr, hInst, nullptr);
    if (!hwnd) return 1;

    g.engine = std::make_unique<TrainerEngine>();
    g.engine->SetEnglishUi(false);
    if (!g.engine->Start(reinterpret_cast<uintptr_t>(hwnd))) {
        MessageBoxW(hwnd, L"引擎启动失败", L"NRFW 精简版", MB_ICONERROR);
        DestroyWindow(hwnd);
        return 1;
    }
    g.engine->SetShortcutsScanEnabled(true);
    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g.engine.reset();
    DestroyFonts();
    return 0;
}
