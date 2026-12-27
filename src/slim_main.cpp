// ============================================================================
// Copyright (c) 2026 MoonKnight (Venompool888 / venompool). All Rights Reserved.
// NON-COMMERCIAL ATTRIBUTION LICENSE - 100% FREE / NOT FOR SALE.
// Slim personal build (NRFW_SLIM_BUILD): lock HP, five-step parry window,
// five-step exp/insight/gather multipliers, weather + time + vendor restock,
// and a compact nearby-shortcut radar. Every other capability is compiled out.
//
// Minimal square-cornered frameless overlay: the radar is the only thing shown
// at rest; every other control sits in one drawer toggled from the title bar.
// Switches use a rose track with a square knob; option groups use flat neutral
// segmented cells with a rose selected cell.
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

// ------------------------------------------------------------------ metrics
constexpr int WIN_W = 300;
constexpr int PAD = 12;
constexpr int RADAR_ROWS = 6;
constexpr int RADAR_ROW_H = 21;
constexpr int RADAR_STRIP_H = 32; // icon button strip inside the map's top-right
constexpr int RADAR_H = RADAR_STRIP_H + RADAR_ROWS * RADAR_ROW_H + 4;
constexpr int COMBAT_H = 152;
constexpr int WORLD_H = 142;
constexpr int CONTENT_H = COMBAT_H + WORLD_H;
constexpr int kNoPos = -100000;

// ------------------------------------------------------- flat square palette
constexpr COLORREF kRose       = RGB(0xF9, 0x18, 0x80); // highlight / active
constexpr COLORREF kRoseSoft   = RGB(0xFF, 0x55, 0xA4); // rose on dark text
constexpr COLORREF kRoseDim    = RGB(0x5C, 0x0E, 0x34); // rose fill (pressed pin)
constexpr COLORREF kCtlWell    = RGB(0x1F, 0x1E, 0x20); // segmented container
constexpr COLORREF kCtlHover   = RGB(0x2C, 0x2B, 0x2E); // hover wash
constexpr COLORREF kCtlLabel   = RGB(0xA8, 0xA5, 0xA6); // idle option label
constexpr COLORREF kCtlTextOn  = RGB(0xF5, 0xF3, 0xF3); // active label
constexpr COLORREF kCtlTextOff = RGB(0x5A, 0x57, 0x58); // disabled label
constexpr COLORREF kCtlTextDim = RGB(0x7A, 0x5C, 0x6B); // disabled selected label
constexpr COLORREF kCtlSelDim  = RGB(0x3D, 0x1C, 0x2C); // disabled selected fill
constexpr COLORREF kSwitchOff  = RGB(0x34, 0x33, 0x35); // switch track (off)
constexpr COLORREF kSwitchKnob = RGB(0xF5, 0xF3, 0xF3); // square switch knob
constexpr COLORREF kRadarWell  = RGB(0x19, 0x18, 0x1A); // radar surface

enum HitId : int {
    H_NONE = 0,
    H_EXPAND,
    H_PIN,
    H_CLOSE,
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
    int posX = kNoPos;
    int posY = kNoPos;
};

struct App {
    HINSTANCE inst = nullptr;
    HWND hwnd = nullptr;
    UINT dpi = 96;
    HFONT fBody = nullptr;
    HFONT fSmall = nullptr;
    HFONT fMono = nullptr;

    std::unique_ptr<TrainerEngine> engine;
    SlimConfig cfg;
    LiveSnapshot snap;
    bool topmost = false;
    bool expandSettings = false;

    std::vector<Hit> hits;
    RECT timeTrack{};
    int hoverId = H_NONE;
    int hoverArg = 0;
    bool draggingTime = false;
    ULONGLONG lastTimeSendMs = 0;
    ULONGLONG lastRadarRefreshMs = 0;

    std::vector<RadarRow> rows;
    uint64_t lastShortcutsRev = ~0ULL;
    int radarScroll = 0;

    uint64_t weatherAppliedRev = 0;
    uint64_t timeAppliedRev = 0;
};

App g;

int S(int v) { return MulDiv(v, static_cast<int>(g.dpi), 96); }
RECT Sc(int l, int t, int r, int b) { return RECT{S(l), S(t), S(r), S(b)}; }

// ------------------------------------------------------------------ config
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
    g.cfg.posX = ReadInt(text, L"posX", kNoPos, -32000, 32000);
    g.cfg.posY = ReadInt(text, L"posY", kNoPos, -32000, 32000);
}

void SaveConfig() {
    char buf[640];
    const int n = std::snprintf(buf, sizeof(buf),
        "{\n  \"lockHp\": %d,\n  \"parry\": %d,\n  \"exp\": %d,\n  \"insight\": %d,\n  \"gather\": %d,\n"
        "  \"weatherPreset\": %d,\n  \"hour\": %.2f,\n  \"posX\": %d,\n  \"posY\": %d\n}\n",
        g.cfg.lockHp ? 1 : 0, g.cfg.parry, g.cfg.exp, g.cfg.insight, g.cfg.gather,
        g.cfg.weatherPreset, static_cast<double>(g.cfg.hour), g.cfg.posX, g.cfg.posY);
    if (n <= 0) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, ConfigPath().c_str(), L"wb") != 0 || !f) return;
    std::fwrite(buf, 1, static_cast<size_t>(n), f);
    std::fclose(f);
}

// ------------------------------------------------------------------ fonts
void DestroyFonts() {
    for (HFONT* f : {&g.fBody, &g.fSmall, &g.fMono}) {
        if (*f) { DeleteObject(*f); *f = nullptr; }
    }
}

void CreateFonts() {
    DestroyFonts();
    auto mk = [](int px, int weight, const wchar_t* face) {
        return CreateFontW(-MulDiv(px, static_cast<int>(g.dpi), 96), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, face);
    };
    g.fBody = mk(12, FW_NORMAL, L"Microsoft YaHei UI");
    g.fSmall = mk(11, FW_NORMAL, L"Microsoft YaHei UI");
    g.fMono = mk(11, FW_NORMAL, L"Consolas");
}

// ---------------------------------------------------------------- GDI helpers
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

// ---------------------------------------------------------------- snapshot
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
    const int keepScroll = g.radarScroll;
    g.rows.clear();
    g.radarScroll = keepScroll;
    if (!g.snap.shortcuts) { g.radarScroll = 0; return; }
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

// ------------------------------------------------------------------ layout
struct Layout {
    RECT radar{};
    RECT expand{};
    RECT pin{};
    RECT close{};
    RECT content{};
    int totalH = 0;
};

Layout ComputeLayout() {
    Layout L{};
    L.radar = Sc(0, 0, WIN_W, RADAR_H);

    // Three icon buttons live inside the map's top-right corner.
    const int btn = 22, btnGap = 2, btnTop = 5;
    const int closeR = WIN_W - 6, closeL = closeR - btn;
    L.close = Sc(closeL, btnTop, closeR, btnTop + btn);
    const int pinR = closeL - btnGap, pinL = pinR - btn;
    L.pin = Sc(pinL, btnTop, pinR, btnTop + btn);
    const int expR = pinL - btnGap, expL = expR - btn;
    L.expand = Sc(expL, btnTop, expR, btnTop + btn);

    int y = RADAR_H;
    if (g.expandSettings) {
        L.content = Sc(PAD, y + 8, WIN_W - PAD, y + 8 + CONTENT_H);
        y += 8 + CONTENT_H + 8;
    }
    L.totalH = y;
    return L;
}

INT_PTR DesiredHeight() { return static_cast<INT_PTR>(S(ComputeLayout().totalH)); }

void ResizeToContent() {
    if (!g.hwnd) return;
    RECT wr{};
    GetWindowRect(g.hwnd, &wr);
    const int w = S(WIN_W);
    const int h = S(ComputeLayout().totalH);
    int top = wr.top;
    const HMONITOR mon = MonitorFromRect(&wr, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        if (top + h > mi.rcWork.bottom) top = std::max<LONG>(mi.rcWork.top, mi.rcWork.bottom - h);
        if (top < mi.rcWork.top) top = mi.rcWork.top;
    }
    SetWindowPos(g.hwnd, nullptr, wr.left, top, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

void PlaceWindowInitially() {
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int w = S(WIN_W);
    const int h = S(ComputeLayout().totalH);
    const bool saved = g.cfg.posX != kNoPos && g.cfg.posY != kNoPos;
    int x = saved ? g.cfg.posX : static_cast<int>(work.right) - w - S(24);
    int y = saved ? g.cfg.posY : static_cast<int>(work.top) + S(24);
    x = std::clamp(x, static_cast<int>(work.left) - w + S(80), static_cast<int>(work.right) - S(80));
    y = std::clamp(y, static_cast<int>(work.top), static_cast<int>(work.bottom) - S(40));
    SetWindowPos(g.hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

// ------------------------------------------------------------- control art
void DrawSwitch(HDC dc, const RECT& rc, bool on, bool enabled) {
    const COLORREF track = on ? (enabled ? kRose : kCtlSelDim)
                              : (enabled ? kSwitchOff : RGB(0x27, 0x26, 0x28));
    FillSolidRect(dc, rc, track);
    const int inset = S(3);
    const int side = (rc.bottom - rc.top) - inset * 2;
    const int top = rc.top + inset;
    const int left = on ? rc.right - inset - side : rc.left + inset;
    FillSolidRect(dc, RECT{left, top, left + side, top + side}, enabled ? kSwitchKnob : RGB(0x80, 0x7C, 0x7D));
}

RECT SegCellRect(const RECT& box, int index, int cols, int count) {
    const int rows = (count + cols - 1) / cols;
    const int pad = S(2), gap = S(2);
    const int innerW = (box.right - box.left) - pad * 2;
    const int innerH = (box.bottom - box.top) - pad * 2;
    const int cw = (innerW - gap * (cols - 1)) / cols;
    const int ch = (innerH - gap * (rows - 1)) / rows;
    const int c = index % cols, r = index / cols;
    RECT rc{box.left + pad + c * (cw + gap), box.top + pad + r * (ch + gap), 0, 0};
    rc.right = rc.left + cw;
    rc.bottom = rc.top + ch;
    return rc;
}

void DrawSegmented(HDC dc, const RECT& box, const std::vector<std::wstring>& labels,
                   int selected, int hoverIdx, bool enabled, int cols) {
    FillSolidRect(dc, box, kCtlWell);
    const int n = static_cast<int>(labels.size());
    for (int i = 0; i < n; ++i) {
        const RECT cell = SegCellRect(box, i, cols, n);
        const bool sel = (i == selected);
        const bool hov = enabled && !sel && hoverIdx == i;
        if (sel) FillSolidRect(dc, cell, enabled ? kRose : kCtlSelDim);
        else if (hov) FillSolidRect(dc, cell, kCtlHover);
        COLORREF tc = kCtlLabel;
        if (!enabled) tc = sel ? kCtlTextDim : kCtlTextOff;
        else if (sel || hov) tc = kCtlTextOn;
        DrawText1(dc, labels[i], cell, g.fSmall, tc, DT_CENTER);
    }
}

void DrawChevron(HDC dc, int cx, int cy, bool up, COLORREF col) {
    POINT p[3];
    if (up) {
        p[0] = {cx - S(4), cy + S(2)};
        p[1] = {cx + S(4), cy + S(2)};
        p[2] = {cx, cy - S(3)};
    } else {
        p[0] = {cx - S(4), cy - S(2)};
        p[1] = {cx + S(4), cy - S(2)};
        p[2] = {cx, cy + S(3)};
    }
    HBRUSH br = CreateSolidBrush(col);
    HPEN pen = CreatePen(PS_SOLID, 1, col);
    HGDIOBJ ob = SelectObject(dc, br);
    HGDIOBJ op = SelectObject(dc, pen);
    Polygon(dc, p, 3);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(br);
    DeleteObject(pen);
}

void DrawPinIcon(HDC dc, int cx, int cy, COLORREF col) {
    // Simple tack: flat cap, tapering body, short needle.
    FillSolidRect(dc, RECT{cx - S(5), cy - S(6), cx + S(5), cy - S(4)}, col);
    POINT body[4] = {
        {cx - S(3), cy - S(4)}, {cx + S(3), cy - S(4)},
        {cx + S(2), cy + S(1)}, {cx - S(2), cy + S(1)},
    };
    HBRUSH br = CreateSolidBrush(col);
    HPEN pen = CreatePen(PS_SOLID, 1, col);
    HGDIOBJ ob = SelectObject(dc, br);
    HGDIOBJ op = SelectObject(dc, pen);
    Polygon(dc, body, 4);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(br);
    DeleteObject(pen);
    FillSolidRect(dc, RECT{cx - S(1), cy + S(1), cx + S(1), cy + S(6)}, col);
}

void DrawCloseIcon(HDC dc, int cx, int cy, COLORREF col) {
    const int r = S(4);
    HPEN pen = CreatePen(PS_SOLID, std::max(1, S(1)), col);
    HGDIOBJ op = SelectObject(dc, pen);
    MoveToEx(dc, cx - r, cy - r, nullptr);
    LineTo(dc, cx + r + 1, cy + r + 1);
    MoveToEx(dc, cx + r, cy - r, nullptr);
    LineTo(dc, cx - r - 1, cy + r + 1);
    SelectObject(dc, op);
    DeleteObject(pen);
}

void DrawCombatBlock(HDC dc, const RECT& c) {
    const int left = c.left, right = c.right;
    int y = c.top + S(4);
    const bool personal = g.snap.inWorld && g.snap.writeAllowed;

    // Lock HP row (switch)
    {
        RECT row{left, y, right, y + S(28)};
        RECT lrc{left + S(4), row.top, right - S(48), row.bottom};
        DrawText1(dc, L"锁血", lrc, g.fBody, personal ? kTextPrimary : kCtlTextOff, DT_LEFT);
        RECT swrc{right - S(36), row.top + S(4), right, row.top + S(24)};
        DrawSwitch(dc, swrc, g.cfg.lockHp, personal);
        AddHit(H_LOCK, row, 0, personal);
    }
    y += S(28) + S(4);

    struct RowDef {
        int hitId;
        const wchar_t* label;
        int selected;
        bool enabled;
    };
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
    for (int i = 0; i < 4; ++i) {
        const auto& d = defs[i];
        const int rowY = y + i * S(28);
        RECT lrc{left + S(4), rowY, left + S(62), rowY + S(26)};
        DrawText1(dc, d.label, lrc, g.fBody, d.enabled ? kCtlLabel : kCtlTextOff, DT_LEFT);

        const RECT box{left + S(64), rowY + S(2), right, rowY + S(24)};
        std::vector<std::wstring> labels;
        labels.reserve(5);
        for (int k = 0; k < static_cast<int>(slim::kLevelCount); ++k) {
            if (d.hitId == H_PARRY) labels.push_back(FormatLevel(slim::kParryLevels[k], true));
            else if (d.hitId == H_GATHER) labels.push_back(FormatLevel(static_cast<float>(slim::kGatherLevels[k]), true));
            else labels.push_back(FormatLevel(slim::kProgressionLevels[k], false));
        }
        DrawSegmented(dc, box, labels, d.selected,
                      g.hoverId == d.hitId ? g.hoverArg : -1,
                      d.enabled, 5);
        for (int k = 0; k < static_cast<int>(labels.size()); ++k) {
            AddHit(d.hitId, SegCellRect(box, k, 5, static_cast<int>(labels.size())), k, d.enabled);
        }
    }
}

void DrawWorldBlock(HDC dc, const RECT& c) {
    const int left = c.left, right = c.right;
    int y = c.top + S(4);

    // Weather grid (4 columns x 2 rows)
    {
        RECT lrc{left + S(4), y, right, y + S(16)};
        DrawText1(dc, L"天气", lrc, g.fSmall, kCtlLabel, DT_LEFT);
        y += S(16) + S(2);
    }
    const bool weatherOk = g.snap.inWorld && g.snap.realmWriteAllowed &&
                           g.snap.weather.available && g.snap.weather.writable;
    {
        const int count = static_cast<int>(std::size(kWeatherPresets));
        const RECT box{left, y, right, y + S(52)};
        std::vector<std::wstring> labels;
        labels.reserve(static_cast<size_t>(count));
        for (int i = 0; i < count; ++i) labels.push_back(kWeatherPresets[i].zh);
        DrawSegmented(dc, box, labels, g.cfg.weatherPreset,
                      g.hoverId == H_WEATHER ? g.hoverArg : -1, weatherOk, 4);
        for (int i = 0; i < count; ++i) {
            AddHit(H_WEATHER, SegCellRect(box, i, 4, count), i, weatherOk);
        }
        y += S(52) + S(6);
    }

    // Time slider
    const bool timeOk = g.snap.inWorld && g.snap.realmWriteAllowed &&
                        g.snap.realmTime.available && g.snap.realmTime.writable;
    {
        const int rowH = S(28);
        RECT lrc{left + S(4), y, left + S(38), y + rowH};
        DrawText1(dc, L"时间", lrc, g.fBody, timeOk ? kCtlLabel : kCtlTextOff, DT_LEFT);

        const int tx0 = left + S(42), tx1 = right - S(48);
        const int ty = y + rowH / 2;
        RECT trk{tx0, ty - S(2), tx1, ty + S(2)};
        g.timeTrack = trk;
        const float frac = std::clamp(g.cfg.hour / 24.0f, 0.0f, 0.999f);
        FillSolidRect(dc, trk, timeOk ? kSwitchOff : RGB(0x27, 0x26, 0x28));
        const int thumbX = tx0 + static_cast<int>((tx1 - tx0 - 1) * frac);
        if (thumbX > tx0 + S(1)) {
            RECT fill{tx0, trk.top, thumbX, trk.bottom};
            FillSolidRect(dc, fill, timeOk ? kRose : kCtlSelDim);
        }
        const int hs = S(5);
        FillSolidRect(dc, RECT{thumbX - hs, ty - hs, thumbX + hs, ty + hs},
                      timeOk ? kSwitchKnob : RGB(0x7E, 0x79, 0x7A));

        wchar_t hb[32]{};
        int hh = static_cast<int>(g.cfg.hour);
        int mm = static_cast<int>((g.cfg.hour - hh) * 60.0f + 0.5f);
        if (mm >= 60) { mm = 0; hh = (hh + 1) % 24; }
        if (hh >= 24) hh = 23;
        swprintf(hb, 32, L"%02d:%02d", hh, mm);
        RECT valRc{right - S(42), y, right, y + rowH};
        DrawText1(dc, hb, valRc, g.fMono, timeOk ? kCtlTextOn : kCtlTextDim, DT_RIGHT);

        AddHit(H_TIME, RECT{left + S(36), y, right - S(40), y + rowH}, 0, timeOk);
        y += rowH + S(6);
    }

    // Restock button
    const bool restockOk = g.snap.inWorld && g.snap.realmWriteAllowed &&
                           (g.snap.vendorsCanRestock || g.snap.finley.canRestock);
    {
        RECT btn{left, y, right, y + S(26)};
        const bool hov = IsHover(H_RESTOCK, 0);
        COLORREF fill = kCtlWell, tc = kCtlTextOff;
        if (restockOk) {
            fill = hov ? kCtlHover : kCtlSelDim;
            tc = hov ? kCtlTextOn : kCtlLabel;
        }
        FillSolidRect(dc, btn, fill);
        DrawText1(dc, L"立即补货 · 芬利与全部商人", btn, g.fSmall, tc, DT_CENTER);
        AddHit(H_RESTOCK, btn, 0, restockOk);
    }
}

void DrawSettings(HDC dc, const RECT& c) {
    const RECT combat{c.left, c.top, c.right, c.top + S(COMBAT_H)};
    const RECT world{c.left, c.top + S(COMBAT_H), c.right, c.bottom};
    DrawCombatBlock(dc, combat);
    DrawWorldBlock(dc, world);
}

void DrawRadar(HDC dc, const Layout& L) {
    RECT list = L.radar;
    FillSolidRect(dc, list, kRadarWell);
    {
        HBRUSH brd = CreateSolidBrush(RGB(0x28, 0x26, 0x28));
        FrameRect(dc, &list, brd);
        DeleteObject(brd);
    }

    // Icon buttons overlaid on the map's top-right corner.
    {
        const bool expHov = IsHover(H_EXPAND, 0);
        if (expHov || g.expandSettings) FillSolidRect(dc, L.expand, expHov ? kCtlHover : kRoseDim);
        DrawChevron(dc, (L.expand.left + L.expand.right) / 2, (L.expand.top + L.expand.bottom) / 2,
                    g.expandSettings, g.expandSettings ? kRoseSoft : (expHov ? kCtlTextOn : kCtlLabel));
        AddHit(H_EXPAND, L.expand, 0, true);

        const bool pinHov = IsHover(H_PIN, 0);
        if (g.topmost) FillSolidRect(dc, L.pin, kRoseDim);
        else if (pinHov) FillSolidRect(dc, L.pin, kCtlHover);
        DrawPinIcon(dc, (L.pin.left + L.pin.right) / 2, (L.pin.top + L.pin.bottom) / 2,
                    g.topmost ? kRoseSoft : (pinHov ? kCtlTextOn : kCtlLabel));
        AddHit(H_PIN, L.pin, 0, true);

        const bool closeHov = IsHover(H_CLOSE, 0);
        if (closeHov) FillSolidRect(dc, L.close, RGB(0x4A, 0x1A, 0x2C));
        DrawCloseIcon(dc, (L.close.left + L.close.right) / 2, (L.close.top + L.close.bottom) / 2,
                      closeHov ? kTextPrimary : kCtlLabel);
        AddHit(H_CLOSE, L.close, 0, true);
    }

    RECT inner{list.left + S(8), list.top + S(RADAR_STRIP_H), list.right - S(10), list.bottom - S(4)};
    RECT msgR{list.left, list.top + S(RADAR_STRIP_H), list.right, list.bottom};
    const int rowH = S(RADAR_ROW_H);
    const int vis = RADAR_ROWS;
    const int total = static_cast<int>(g.rows.size());
    g.radarScroll = std::clamp(g.radarScroll, 0, std::max(0, total - vis));

    if (total == 0) {
        std::wstring msg;
        if (!g.snap.connected) msg = L"未连接游戏";
        else if (!g.snap.inWorld) msg = L"等待进入世界";
        else if (!g.snap.realmWriteAllowed) msg = L"共享 / 联机模式 · 雷达不可用";
        else if (!g.snap.shortcuts) msg = L"雷达初始化中…";
        else msg = L"120 米内没有捷径";
        DrawText1(dc, msg, msgR, g.fSmall, kCtlLabel, DT_CENTER);
    } else {
        const int saved = SaveDC(dc);
        IntersectClipRect(dc, inner.left, inner.top, inner.right, inner.bottom);
        const int rowW = inner.right - inner.left;
        for (int i = 0; i < vis; ++i) {
            const int idx = g.radarScroll + i;
            if (idx >= total) break;
            const auto& r = g.rows[static_cast<size_t>(idx)];
            const int ry = inner.top + i * rowH;
            const RECT row{inner.left, ry, inner.right, ry + rowH};
            wchar_t db[32]{};
            swprintf(db, 32, L"%.1fm", static_cast<double>(r.dist));
            DrawText1(dc, db, RECT{row.left, ry, row.left + S(44), ry + rowH}, g.fMono, kRoseSoft, DT_LEFT);
            DrawText1(dc, r.dir, RECT{row.left + S(46), ry, row.left + S(66), ry + rowH}, g.fSmall, kCtlLabel, DT_LEFT);
            DrawText1(dc, r.desc, RECT{row.left + S(68), ry, row.left + rowW - S(42), ry + rowH},
                      g.fBody, kTextPrimary, DT_LEFT | DT_END_ELLIPSIS);
            const wchar_t* state = r.state == 1 ? L"已开" : (r.state == 2 ? L"锁定" : L"未开");
            const COLORREF scol = r.state == 1 ? kAccentSage : (r.state == 2 ? kTextAlert : kCtlLabel);
            DrawText1(dc, state, RECT{row.right - S(38), ry, row.right, ry + rowH}, g.fSmall, scol, DT_RIGHT);
        }
        RestoreDC(dc, saved);

        if (total > vis) {
            const int trackX = list.right - S(6);
            const int trackTop = list.top + S(RADAR_STRIP_H), trackBot = list.bottom - S(4);
            FillSolidRect(dc, RECT{trackX, trackTop, trackX + S(2), trackBot}, kCtlSelDim);
            const int thumbH = std::max(S(14), (trackBot - trackTop) * vis / total);
            const int maxScroll = total - vis;
            const int thumbY = trackTop + (trackBot - trackTop - thumbH) * g.radarScroll / std::max(1, maxScroll);
            FillSolidRect(dc, RECT{trackX, thumbY, trackX + S(2), thumbY + thumbH}, kRose);
        }
    }

    // Transient action feedback floats over the bottom of the radar surface.
    if (!g.snap.lastActionMessage.empty()) {
        RECT pill{list.left + S(8), list.bottom - S(26), list.right - S(8), list.bottom - S(6)};
        FillSolidRect(dc, pill, RGB(0x27, 0x25, 0x27));
        RECT trc{pill.left + S(8), pill.top, pill.right - S(8), pill.bottom};
        DrawText1(dc, g.snap.lastActionMessage, trc, g.fSmall,
                  g.snap.lastActionSuccess ? kAccentSage : kTextAlert, DT_CENTER | DT_END_ELLIPSIS);
    }
}

// ------------------------------------------------------------------ paint
void PaintAll(HDC dc, const RECT& cr) {
    g.hits.clear();

    FillSolidRect(dc, cr, kBgWindow);
    const Layout L = ComputeLayout();

    // Radar fills the window; its top-right corner carries the icon buttons.
    DrawRadar(dc, L);

    // Single settings drawer, opened by the chevron in the map corner.
    if (g.expandSettings) DrawSettings(dc, L.content);

    // Square 1px outline keeps the frameless popup readable over game scenes.
    HBRUSH frame = CreateSolidBrush(RGB(0x2A, 0x28, 0x2A));
    FrameRect(dc, &cr, frame);
    DeleteObject(frame);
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

void ToggleSettings() {
    g.expandSettings = !g.expandSettings;
    g.hoverId = H_NONE;
    g.hoverArg = 0;
    g.hits.clear();
    ResizeToContent();
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void Activate(int id, int arg) {
    if (!g.engine) return;
    const auto snap = g.engine->GetSnapshot();
    if (id == H_EXPAND) {
        ToggleSettings();
        return;
    } else if (id == H_PIN) {
        g.topmost = !g.topmost;
        SetWindowPos(g.hwnd, g.topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    } else if (id == H_CLOSE) {
        PostMessageW(g.hwnd, WM_CLOSE, 0, 0);
        return;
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

int HitTest(int x, int y) {
    for (auto it = g.hits.rbegin(); it != g.hits.rend(); ++it) {
        if (x >= it->rc.left && x < it->rc.right && y >= it->rc.top && y < it->rc.bottom) {
            return it->enabled ? it->id : H_NONE;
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
        PlaceWindowInitially();
        SetTimer(hwnd, 1, 100, nullptr);
        return 0;
    }
    case WM_DPICHANGED: {
        g.dpi = HIWORD(wp);
        CreateFonts();
        const RECT* suggested = reinterpret_cast<const RECT*>(lp);
        const int w = S(WIN_W), h = static_cast<int>(DesiredHeight());
        if (suggested) {
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        } else {
            ResizeToContent();
        }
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
            if (g.draggingTime || HitTest(pt.x, pt.y) != H_NONE) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            return TRUE;
        }
        break;
    }
    case WM_LBUTTONDOWN: {
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        for (auto it = g.hits.rbegin(); it != g.hits.rend(); ++it) {
            if (x >= it->rc.left && x < it->rc.right && y >= it->rc.top && y < it->rc.bottom) {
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
        // Any blank area drags the frameless window.
        ReleaseCapture();
        SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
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
    case WM_EXITSIZEMOVE: {
        RECT wr{};
        if (GetWindowRect(hwnd, &wr)) {
            g.cfg.posX = wr.left;
            g.cfg.posY = wr.top;
            SaveConfig();
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        const int notches = delta / WHEEL_DELTA;
        if (notches != 0 && !g.rows.empty()) {
            g.radarScroll = std::clamp(g.radarScroll - notches * 2, 0,
                                       std::max(0, static_cast<int>(g.rows.size()) - RADAR_ROWS));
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

    const UINT sysDpi = GetDpiForSystem() ? GetDpiForSystem() : 96;
    const int initW = MulDiv(WIN_W, static_cast<int>(sysDpi), 96);
    const int initH = MulDiv(ComputeLayout().totalH, static_cast<int>(sysDpi), 96);
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName,
                                L"NRFW 精简版 v0.4.6 · MoonKnight (Venompool888) · 免费 · 严禁倒卖",
                                WS_POPUP, CW_USEDEFAULT, CW_USEDEFAULT, initW, initH,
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
