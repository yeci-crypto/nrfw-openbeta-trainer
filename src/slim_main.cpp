// ============================================================================
// Copyright (c) 2026 MoonKnight (Venompool888 / venompool). All Rights Reserved.
// NON-COMMERCIAL ATTRIBUTION LICENSE - 100% FREE / NOT FOR SALE.
// Slim personal build (NRFW_SLIM_BUILD): five-step parry window,
// five-step exp/insight/gather multipliers, weather + time + vendor restock,
// and a compact nearby-shortcut radar. Every other capability is compiled out.
//
// Minimal frameless overlay centred on a circular terrain minimap with no
// rectangular backdrop. Seven round rim buttons ride the circle: close (4),
// minimap-marker config (5), shortcut list (6), settings (7, all downward),
// built-in simulator (8), zoom in (11) and zoom out (1).
// Switches use an orange-red accent track with a square knob; option groups use
// flat neutral segmented cells with an accent selected cell. The window starts
// NOT topmost; it raises itself to topmost only after the game world is entered
// and drops back to normal when leaving the world.
// ============================================================================
#ifndef NRFW_SLIM_BUILD
#error "slim_main.cpp is only built with -DNRFW_SLIM_BUILD"
#endif

#include "asset_manifest.hpp"
#include "slim_autoupdate.hpp"
#include "slim_bridge.hpp"
#include "slim_config.hpp"
#include "moonknight_venompool_provenance.hpp"
#include "slim_diag.hpp"
#include "slim_radar.hpp"
#include "slim_interior_maps.hpp"
#include "slim_game_sync.hpp"
#include "slim_simulator.hpp"
#include "theme.hpp"
#include "trainer_api.hpp"

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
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
// Circular minimap is the core; shortcut list and settings panels hang below it.
constexpr int MAP_AREA_H = 300;
constexpr int MSG_STRIP_H = 26;     // status message strip between minimap and panels
constexpr int TOP_H = MAP_AREA_H + MSG_STRIP_H;
constexpr int MAP_CX = 150;
constexpr int MAP_CY = 150;
constexpr int MAP_RADIUS = 136;
constexpr int RIM_BTN_R = 14;       // circular rim buttons at 4/5/6/7/8/11/1 o'clock
constexpr int RADAR_ROW_H = 21;
constexpr int COMBAT_H = 120;
constexpr int WORLD_H = 168;        // weather + time + restock + cleanse rows
constexpr int CONTENT_H = COMBAT_H + WORLD_H;
constexpr int MAPCFG_ROW_H = 30;
constexpr int PANEL_PAD = 12;       // inner padding between panel border and controls
constexpr int PANEL_RADIUS = 18;    // large corner radius of framed panels
constexpr int MAPCFG_H = PANEL_PAD * 2 + 8 * MAPCFG_ROW_H; // minimap marker legend / config panel
constexpr int kNoPos = -100000;
constexpr int kTimePresetCount = 5;
constexpr int kWeatherChoiceCount = 5;

// Fixed five-step time and weather choices.
inline constexpr const wchar_t* kTimePresetZh[kTimePresetCount] = {L"系统", L"清晨", L"中午", L"黄昏", L"午夜"};
inline constexpr float kTimePresetHours[kTimePresetCount] = {0.0f, 9.0f, 12.0f, 17.0f, 0.0f}; // 系统 / 清晨 09:00 / 中午 12:00 / 黄昏 17:00 / 午夜 00:00
inline constexpr const wchar_t* kWeatherChoiceZh[kWeatherChoiceCount] = {L"系统", L"晴朗", L"小雨", L"雷暴", L"暴雨"};
inline constexpr int kWeatherChoicePreset[kWeatherChoiceCount] = {0, 1, 2, 3, 7}; // index in kWeatherPresets

int WeatherChoiceIndex(int preset) noexcept {
    for (int i = 0; i < kWeatherChoiceCount; ++i) {
        if (kWeatherChoicePreset[i] == preset) return i;
    }
    return 0;
}
bool IsWeatherChoicePreset(int preset) noexcept {
    for (int i = 0; i < kWeatherChoiceCount; ++i) {
        if (kWeatherChoicePreset[i] == preset) return true;
    }
    return false;
}

// ------------------------------------------------------- flat square palette
constexpr COLORREF kAccent     = RGB(0xFF, 0x5A, 0x1F); // bright orange-red highlight
constexpr COLORREF kAccentDim  = RGB(0x4A, 0x22, 0x14); // disabled accent fill
constexpr COLORREF kCtlWell    = RGB(0x24, 0x22, 0x24); // segmented container
constexpr COLORREF kCtlHover   = RGB(0x3C, 0x3A, 0x3E); // hover wash
constexpr COLORREF kCtlLabel   = RGB(0xBC, 0xB9, 0xBA); // idle option label
constexpr COLORREF kCtlTextOn  = RGB(0xFF, 0xFF, 0xFF); // active label
constexpr COLORREF kCtlTextOff = RGB(0x8A, 0x87, 0x88); // disabled label
constexpr COLORREF kCtlTextDim = RGB(0xB8, 0x96, 0x84); // disabled selected label
constexpr COLORREF kSwitchOff  = RGB(0x3A, 0x39, 0x3B); // switch track (off)
constexpr COLORREF kSwitchKnob = RGB(0xFF, 0xFF, 0xFF); // square switch knob
constexpr COLORREF kPanelBg    = RGB(0x17, 0x16, 0x18); // opaque framed panel fill
constexpr COLORREF kPanelRim   = RGB(0xC8, 0xC4, 0xC4); // panel border (matches rim button rim)
constexpr COLORREF kFinleyGold = RGB(0xFF, 0xE2, 0x3D); // Finley message / minimap star
constexpr COLORREF kSimLinkCol = RGB(0x76, 0xE7, 0xCE); // clickable simulator link message
constexpr COLORREF kPendingCol = RGB(0xFF, 0x8C, 0x42); // clickable abnormal-log reminder
constexpr COLORREF kUpdateCol = RGB(0x9E, 0xD8, 0xFF); // version / auto-update status message
constexpr COLORREF kUpdateWarnCol = RGB(0xFF, 0xB8, 0x6A); // auto-update unavailable / failed message
constexpr ULONGLONG kMsgRotateMs = 30000; // message strip slot length (30 s)
constexpr const wchar_t* kReleasesUrl = L"https://github.com/yeci-crypto/nrfw-openbeta-trainer/releases/latest";

enum HitId : int {
    H_NONE = 0,
    H_MSG_SIM,       // message strip: open simulator URL
    H_MSG_ABNORMAL,  // message strip: open pending crash package and reset it
    H_MSG_UPDATE,    // message strip: open releases page for manual update
    H_MAPCFG,    // 5 o'clock: minimap marker config panel
    H_LIST,      // 6 o'clock: shortcut message list panel
    H_SETTINGS,  // 7 o'clock: settings panel
    H_CLOSE,     // 4 o'clock: close
    H_ZOOM_IN,   // 11 o'clock: zoom in (smaller range)
    H_ZOOM_OUT,  // 1 o'clock: zoom out (larger range)
    H_SIMULATOR, // 8 o'clock: built-in loadout simulator window
    H_MM_SHORTCUTS,
    H_MM_VENDOR,
    H_MM_NPC,
    H_MM_QUEST,
    H_MM_AREA,
    H_MM_CHEST,
    H_PARRY,
    H_EXP,
    H_INSIGHT,
    H_GATHER,
    H_WEATHER,
    H_TIME,
    H_RESTOCK,
    H_CALAMITY_WEATHER, // settings: suppress calamity weather (weather lock only, no cleanse)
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
    int parry = 0;
    int exp = 0;
    int insight = 0;
    int gather = 0;
    int weatherPreset = 0;
    bool suppressCalamityWeather = false; // keep weather forced clear even inside outbreaks (no cleanse)
    int timePreset = 0;
    bool radar = false;
    int zoom = slim::kDefaultMapRangeIndex; // session-only zoom index into kMapRangeLevels (never persisted)
    int posX = kNoPos;
    int posY = kNoPos;
    // Minimap marker class visibility (shapes/colors are fixed by SlimMarkerGlyph).
    bool mmShortcuts = true;
    bool mmVendor = true;
    bool mmNpc = true;
    bool mmQuest = true;
    bool mmArea = true;
    bool mmChest = true;
    // Optional HTTPS update-manifest URL (jsDelivr / Gitee raw / etc.). Empty
    // falls back to the GitHub Releases Atom feed.
    std::wstring updateManifestUrl;
};

struct App {
    HINSTANCE inst = nullptr;
    HWND hwnd = nullptr;
    UINT dpi = 96;
    HFONT fBody = nullptr;
    HFONT fSmall = nullptr;
    HFONT fMono = nullptr;

    std::unique_ptr<TrainerEngine> engine;
    trainer::AssetLoader assets;
    nrfw::slim::SlimRadar visualRadar;
    nrfw::slim::RadarDisc radarDisc;
    SlimConfig cfg;
    LiveSnapshot snap;
    bool topmost = false; // non-topmost until the game world is entered (auto-managed)
    bool showList = false;
    bool showSettings = false;
    bool showMapCfg = false;
    bool mouseInside = false;
    bool menuHidden = false;
    bool everInWorld = false; // hide during later scene transitions / loading too
    int cursorX = -1;
    int cursorY = -1;
    HWND prevForeground = nullptr; // last non-overlay foreground window
    bool dragging = false;
    POINT dragCursorStart{};
    RECT dragWinStart{};

    std::vector<Hit> hits;
    int hoverId = H_NONE;
    int hoverArg = 0;
    ULONGLONG lastRadarRefreshMs = 0;

    std::vector<RadarRow> rows;

    uint64_t lastShortcutsRev = ~0ULL;
    uint64_t weatherAppliedRev = 0;
    uint64_t timeAppliedRev = 0;
    ULONGLONG startTickMs = 0; // reference tick for the 30 s message-strip rotation
    bool launchHadPending = false; // schedule includes 3 abnormal-log slots this launch

    struct OpaquePanel { RECT rc; int radius; };
    std::vector<OpaquePanel> opaquePanels; // panels forced fully opaque in Present()
    std::wstring feedbackText;       // one-shot action feedback shown in the message strip
    ULONGLONG feedbackUntilMs = 0;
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

std::wstring ReadString(const std::wstring& text, const wchar_t* key) {
    const std::wstring needle = std::wstring(L"\"") + key + L"\"";
    const size_t pos = text.find(needle);
    if (pos == std::wstring::npos) return {};
    const size_t colon = text.find(L':', pos + needle.size());
    if (colon == std::wstring::npos) return {};
    size_t i = colon + 1;
    while (i < text.size() && (text[i] == L' ' || text[i] == L'\t' || text[i] == L'\r' || text[i] == L'\n')) ++i;
    if (i >= text.size() || text[i] != L'"') return {};
    ++i;
    std::wstring out;
    while (i < text.size()) {
        const wchar_t c = text[i++];
        if (c == L'"') break;
        if (c == L'\\' && i < text.size()) {
            const wchar_t e = text[i++];
            switch (e) {
                case L'"': out.push_back(L'"'); break;
                case L'\\': out.push_back(L'\\'); break;
                case L'/': out.push_back(L'/'); break;
                case L'n': out.push_back(L'\n'); break;
                case L'r': out.push_back(L'\r'); break;
                case L't': out.push_back(L'\t'); break;
                default: out.push_back(e); break;
            }
        } else {
            out.push_back(c);
        }
    }
    while (!out.empty() && (out.back() == L' ' || out.back() == L'\t' || out.back() == L'\r' || out.back() == L'\n'))
        out.pop_back();
    if (out.size() > 1024) out.resize(1024);
    return out;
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
    g.cfg.parry = ReadInt(text, L"parry", 0, 0, static_cast<int>(slim::kLevelCount) - 1);
    g.cfg.exp = ReadInt(text, L"exp", 0, 0, static_cast<int>(slim::kLevelCount) - 1);
    g.cfg.insight = ReadInt(text, L"insight", 0, 0, static_cast<int>(slim::kLevelCount) - 1);
    g.cfg.gather = ReadInt(text, L"gather", 0, 0, static_cast<int>(slim::kLevelCount) - 1);
    g.cfg.weatherPreset = ReadInt(text, L"weatherPreset", 0, 0, static_cast<int>(std::size(kWeatherPresets)) - 1);
    if (!IsWeatherChoicePreset(g.cfg.weatherPreset)) g.cfg.weatherPreset = 0;
    g.cfg.timePreset = ReadInt(text, L"timePreset", 0, 0, kTimePresetCount - 1);
    g.cfg.suppressCalamityWeather = ReadInt(text, L"suppressCalamityWeather", 0, 0, 1) != 0;
    g.cfg.radar = ReadInt(text, L"radar", 0, 0, 1) != 0;
    // Zoom is session-only (not persisted): always start at the surface default.
    g.cfg.zoom = slim::kDefaultMapRangeIndex;
    g.cfg.posX = ReadInt(text, L"posX", kNoPos, -32000, 32000);
    g.cfg.posY = ReadInt(text, L"posY", kNoPos, -32000, 32000);
    g.cfg.mmShortcuts = ReadInt(text, L"mmShortcuts", 1, 0, 1) != 0;
    g.cfg.mmVendor = ReadInt(text, L"mmVendor", 1, 0, 1) != 0;
    g.cfg.mmNpc = ReadInt(text, L"mmNpc", 1, 0, 1) != 0;
    g.cfg.mmQuest = ReadInt(text, L"mmQuest", 1, 0, 1) != 0;
    g.cfg.mmArea = ReadInt(text, L"mmArea", 1, 0, 1) != 0;
    g.cfg.mmChest = ReadInt(text, L"mmChest", 1, 0, 1) != 0;
    g.cfg.updateManifestUrl = ReadString(text, L"updateManifestUrl");
}

std::string JsonEscapeUtf8(const std::wstring& s) {
    std::string out;
    if (s.empty()) return out;
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (n <= 0) return out;
    std::string utf8(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()),
                        &utf8[0], n, nullptr, nullptr);
    for (const unsigned char c : utf8) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char esc[8]{};
                    std::snprintf(esc, sizeof(esc), "\\u%04x", static_cast<unsigned>(c));
                    out += esc;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

void SaveConfig() {
    char head[1024];
    const int n = std::snprintf(head, sizeof(head),
        "{\n  \"parry\": %d,\n  \"exp\": %d,\n  \"insight\": %d,\n  \"gather\": %d,\n"
        "  \"weatherPreset\": %d,\n  \"timePreset\": %d,\n  \"radar\": %d,\n"
        "  \"suppressCalamityWeather\": %d,\n"
        "  \"posX\": %d,\n  \"posY\": %d,\n"
        "  \"mmShortcuts\": %d,\n  \"mmVendor\": %d,\n  \"mmNpc\": %d,\n  \"mmQuest\": %d,\n  \"mmArea\": %d,\n  \"mmChest\": %d,\n"
        "  \"updateManifestUrl\": \"",
        g.cfg.parry, g.cfg.exp, g.cfg.insight, g.cfg.gather,
        g.cfg.weatherPreset, g.cfg.timePreset, g.cfg.radar ? 1 : 0,
        g.cfg.suppressCalamityWeather ? 1 : 0, g.cfg.posX, g.cfg.posY,
        g.cfg.mmShortcuts ? 1 : 0, g.cfg.mmVendor ? 1 : 0, g.cfg.mmNpc ? 1 : 0,
        g.cfg.mmQuest ? 1 : 0, g.cfg.mmArea ? 1 : 0, g.cfg.mmChest ? 1 : 0);
    if (n <= 0) return;
    std::string body(head, static_cast<size_t>(n));
    body += JsonEscapeUtf8(g.cfg.updateManifestUrl);
    body += "\"\n}\n";
    FILE* f = nullptr;
    if (_wfopen_s(&f, ConfigPath().c_str(), L"wb") != 0 || !f) return;
    std::fwrite(body.data(), 1, body.size(), f);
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
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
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

// Active radar range in meters: surface presets are absolute, while interior
// and cave maps use the same zoom step relative to the map extent.
float CurrentRangeMeters() {
    const int idx = std::clamp(g.cfg.zoom, 0, slim::kMapRangeCount - 1);
    if (g.snap.inWorld && g.snap.heroPosValid &&
        std::isfinite(g.snap.heroPosX) && std::isfinite(g.snap.heroPosZ)) {
        if (const slim::InteriorMapInfo* interior = slim::FindInteriorMap(g.snap.heroPosX, g.snap.heroPosZ)) {
            return slim::InteriorRangeMeters(interior->sizeX, idx);
        }
    }
    return slim::kMapRangeLevels[idx];
}

// Rebuilds the nearby-shortcut rows; returns true when the row count changed
// (which changes the adaptive map height and therefore the window height).
bool RebuildRadarRows() {
    const size_t oldCount = g.rows.size();
    g.rows.clear();
    if (g.snap.shortcuts) {
        const float range = CurrentRangeMeters();
        std::vector<const ShortcutSnapshot*> picked;
        for (const auto& sc : *g.snap.shortcuts) {
            if (sc.distance <= range) picked.push_back(&sc);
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
    return g.rows.size() != oldCount;
}

void SendSlimMerits(const LiveSnapshot& s) {
    if (!s.inWorld || !s.writeAllowed || s.worldRevision == 0) return;
    const uint64_t rev = s.worldRevision;
    // Defer all desired-state writes until the scene has loaded and settled.
    static uint64_t lastQueuedRev = 0;
    static ULONGLONG quietUntilMs = 0;
    if (rev != lastQueuedRev) {
        lastQueuedRev = rev;
        quietUntilMs = GetTickCount64() + 2500;
    }
    if (slim::IsSlimWriteDeferred() || GetTickCount64() < quietUntilMs) return;

    // Lock HP is removed from slim; clear any stale state left by an older config.
    if (s.lockHp) g.engine->SetLockHp(rev, false);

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

    if (g.cfg.suppressCalamityWeather) {
        // Diagnostics: log what the engine actually reads back while suppression
        // is on (throttled to ~3 s), so we can tell whether the game overrides
        // the weather channels or whether the visual is a separate system.
        static ULONGLONG lastWeatherLogMs = 0;
        const ULONGLONG nowLogMs = GetTickCount64();
        if (nowLogMs - lastWeatherLogMs >= 3000) {
            lastWeatherLogMs = nowLogMs;
            slim::diag::Log(L"WEATHER", L"suppress=1 rw=%d avail=%d wr=%d dyn=%d preset=%d plagued=%.2f fog=%.2f rain=%.2f thunder=%.2f",
                            s.realmWriteAllowed ? 1 : 0, s.weather.available ? 1 : 0,
                            s.weather.writable ? 1 : 0, s.weather.dynamicEnabled ? 1 : 0,
                            s.weather.presetId, static_cast<double>(s.weather.plagued),
                            static_cast<double>(s.weather.fogginess),
                            static_cast<double>(s.weather.precipitation),
                            static_cast<double>(s.weather.thunderness));
        }
    }
    if (s.realmWriteAllowed && s.weather.available && s.weather.writable) {
        static ULONGLONG lastWeatherReapplyMs = 0;
        const ULONGLONG nowMs = GetTickCount64();
        // Calamity-weather suppression is an explicit opt-in switch: only while
        // it is ON do we keep weather forced to Clear (1) and re-assert it when
        // the game pushes plague-weather channels back inside an outbreak. With
        // the switch OFF the selected weather preset behaves as before (applied
        // once per world revision), so outbreak areas may show abnormal weather.
        const int wantPreset = g.cfg.suppressCalamityWeather ? 1 : g.cfg.weatherPreset;
        bool needReapply = false;
        if (g.cfg.suppressCalamityWeather) {
            const bool drifted = s.weather.dynamicEnabled || s.weather.presetId != 1 ||
                                 s.weather.plagued > 0.02f || s.weather.fogginess > 0.55f ||
                                 s.weather.precipitation > 0.02f || s.weather.thunderness > 0.02f;
            // SendSlimMerits is called from the 100 ms UI timer; re-request on
            // every tick while drifted (one request per tick at most).
            needReapply = (g.weatherAppliedRev != rev) ||
                          (drifted && nowMs - lastWeatherReapplyMs >= 90);
        } else {
            needReapply = (g.weatherAppliedRev != rev);
        }
        if (needReapply && g.engine->RequestSetWeatherPreset(rev, wantPreset)) {
            g.weatherAppliedRev = rev;
            lastWeatherReapplyMs = nowMs;
        }
    }
    if (g.cfg.timePreset >= 1 && s.realmWriteAllowed && s.realmTime.available && s.realmTime.writable &&
        g.timeAppliedRev != rev) {
        if (g.engine->RequestSetTimeOfDayHour(rev, kTimePresetHours[g.cfg.timePreset])) g.timeAppliedRev = rev;
    }
}

// ------------------------------------------------------------------ layout
struct Layout {
    RECT map{};
    RECT msg{};
    RECT cfgBtn{};
    RECT listBtn{};
    RECT settingsBtn{};
    RECT closeBtn{};
    RECT zoomInBtn{};
    RECT zoomOutBtn{};
    RECT simBtn{};
    RECT mapCfg{};
    RECT list{};
    RECT settings{};
    int listH = 0;
    int totalH = 0;
};

int ListPanelHeight() {
    const int n = static_cast<int>(g.rows.size());
    return n > 0 ? (PANEL_PAD * 2 + n * RADAR_ROW_H + 4) : (44 + PANEL_PAD * 2);
}

// Circular rim button anchored on the minimap circumference (clockwise from 12 o'clock).
RECT RimButtonRect(int clockHour) {
    constexpr double kPi = 3.14159265358979323846;
    const double angle = static_cast<double>(clockHour) * kPi / 6.0;
    const int cx = MAP_CX + static_cast<int>(std::lround(MAP_RADIUS * std::sin(angle)));
    const int cy = MAP_CY - static_cast<int>(std::lround(MAP_RADIUS * std::cos(angle)));
    return Sc(cx - RIM_BTN_R, cy - RIM_BTN_R, cx + RIM_BTN_R, cy + RIM_BTN_R);
}

Layout ComputeLayout() {
    Layout L{};
    L.map = Sc(0, 0, WIN_W, MAP_AREA_H);
    L.msg = Sc(0, MAP_AREA_H, WIN_W, TOP_H);

    // Five circular buttons ride the minimap circle: close(4), minimap config(5),
    // list(6), settings(7), built-in loadout simulator(8).
    L.closeBtn = RimButtonRect(4);
    L.zoomInBtn = RimButtonRect(11);
    L.zoomOutBtn = RimButtonRect(1);
    L.cfgBtn = RimButtonRect(5);
    L.listBtn = RimButtonRect(6);
    L.settingsBtn = RimButtonRect(7);
    L.simBtn = RimButtonRect(8);

    int y = TOP_H;
    if (g.showMapCfg) {
        L.mapCfg = Sc(0, y, WIN_W, y + MAPCFG_H);
        y += MAPCFG_H;
    }
    if (g.showList) {
        L.listH = ListPanelHeight();
        L.list = Sc(0, y, WIN_W, y + L.listH);
        y += L.listH;
    }
    if (g.showSettings) {
        const int settingsH = ((g.snap.connected && g.snap.inWorld) ? CONTENT_H : 44) + PANEL_PAD * 2;
        L.settings = Sc(0, y, WIN_W, y + settingsH);
        y += settingsH;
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

// Zoom is session-only and context-bound: entering a building/cave resets it
// to the interior default, returning to the surface (or Black Trench) resets it
// to the surface default. Switching between two different interiors also resets.
void SyncZoomContext() {
    int ctx = -1; // -1 = outside the world, 0 = surface / Black Trench, 1 + map index = interior or cave
    if (g.snap.inWorld && g.snap.heroPosValid &&
        std::isfinite(g.snap.heroPosX) && std::isfinite(g.snap.heroPosZ)) {
        ctx = 0;
        if (const slim::InteriorMapInfo* interior = slim::FindInteriorMap(g.snap.heroPosX, g.snap.heroPosZ)) {
            ctx = interior->index + 1;
        }
    }
    static int lastCtx = -1;
    if (ctx == lastCtx) return;
    lastCtx = ctx;
    if (ctx < 0) return; // leaving the world: reset happens on next entry
    const int want = ctx == 0 ? slim::kDefaultMapRangeIndex : slim::kDefaultInteriorZoomIndex;
    g.cfg.zoom = want;
    slim::diag::Log(L"MAP", L"zoom reset ctx=%d zoom=%d range=%.1f m", ctx, g.cfg.zoom,
                    static_cast<double>(CurrentRangeMeters()));
    // Rebuild even when the preset index did not change: two interior maps have
    // different extents, so the absolute range and shortcut rows still change.
    RebuildRadarRows();
    if (g.showList) ResizeToContent();
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}

// ------------------------------------------------------------- control art
void DrawSwitch(HDC dc, const RECT& rc, bool on, bool enabled) {
    // Accent track only when switched on; off uses the neutral track, disabled dims it.
    const COLORREF track = on ? (enabled ? kAccent : kAccentDim)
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
        if (sel) FillSolidRect(dc, cell, enabled ? kAccent : kAccentDim);
        else if (hov) FillSolidRect(dc, cell, kCtlHover);
        COLORREF tc = kCtlLabel;
        if (!enabled) tc = sel ? kCtlTextDim : kCtlTextOff;
        else if (sel || hov) tc = kCtlTextOn;
        DrawText1(dc, labels[i], cell, g.fSmall, tc, DT_CENTER);
    }
}

// Plus (zoom in) / minus (zoom out) icon.
void DrawZoomIcon(HDC dc, int cx, int cy, COLORREF col, bool plus) {
    const int r = S(5);
    const int penW = std::max(1, S(2));
    HPEN pen = CreatePen(PS_SOLID, penW, col);
    HGDIOBJ op = SelectObject(dc, pen);
    MoveToEx(dc, cx - r, cy, nullptr);
    LineTo(dc, cx + r + 1, cy);
    if (plus) {
        MoveToEx(dc, cx, cy - r, nullptr);
        LineTo(dc, cx, cy + r + 1);
    }
    SelectObject(dc, op);
    DeleteObject(pen);
}

void DrawCloseIcon(HDC dc, int cx, int cy, COLORREF col, int radius = 0) {
    const int r = radius > 0 ? radius : S(3);
    HPEN pen = CreatePen(PS_SOLID, std::max(1, S(2)), col);
    HGDIOBJ op = SelectObject(dc, pen);
    MoveToEx(dc, cx - r, cy - r, nullptr);
    LineTo(dc, cx + r + 1, cy + r + 1);
    MoveToEx(dc, cx + r, cy - r, nullptr);
    LineTo(dc, cx - r - 1, cy + r + 1);
    SelectObject(dc, op);
    DeleteObject(pen);
}

// Gem / diamond icon for the built-in loadout simulator button.
void DrawSimulatorIcon(HDC dc, int cx, int cy, COLORREF col, int radius = 0) {
    const int r = radius > 0 ? radius : S(5);
    const int r2 = r / 2;
    HPEN pen = CreatePen(PS_SOLID, std::max(1, S(2)), col);
    HGDIOBJ op = SelectObject(dc, pen);
    POINT gem[5] = {
        {cx - r, cy - r2}, {cx - r2, cy - r}, {cx + r2, cy - r}, {cx + r, cy - r2}, {cx, cy + r},
    };
    Polyline(dc, gem, 5);
    MoveToEx(dc, gem[4].x, gem[4].y, nullptr);
    LineTo(dc, gem[0].x, gem[0].y);
    MoveToEx(dc, cx - r, cy - r2, nullptr);
    LineTo(dc, cx + r, cy - r2);
    MoveToEx(dc, cx, cy - r2, nullptr);
    LineTo(dc, cx, cy + r);
    SelectObject(dc, op);
    DeleteObject(pen);
}

void FillRoundedRect(HDC dc, const RECT& rc, int radius, COLORREF col);

void DrawCombatBlock(HDC dc, const RECT& c) {
    const int left = c.left, right = c.right;
    int y = c.top + S(4);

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
        {H_GATHER,  L"采集倍率", g.cfg.gather,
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

    // Weather: five choices in one row.
    {
        RECT lrc{left + S(4), y, right, y + S(16)};
        DrawText1(dc, L"天气", lrc, g.fSmall, kCtlLabel, DT_LEFT);
        y += S(16) + S(2);
    }
    const bool weatherOk = g.snap.inWorld && g.snap.realmWriteAllowed &&
                           g.snap.weather.available && g.snap.weather.writable;
    {
        std::vector<std::wstring> labels;
        for (int i = 0; i < kWeatherChoiceCount; ++i) labels.emplace_back(kWeatherChoiceZh[i]);
        const RECT box{left, y, right, y + S(26)};
        DrawSegmented(dc, box, labels, WeatherChoiceIndex(g.cfg.weatherPreset),
                      g.hoverId == H_WEATHER ? g.hoverArg : -1, weatherOk, kWeatherChoiceCount);
        for (int i = 0; i < kWeatherChoiceCount; ++i) {
            AddHit(H_WEATHER, SegCellRect(box, i, kWeatherChoiceCount, kWeatherChoiceCount), i, weatherOk);
        }
        y += S(26) + S(6);
    }

    // Time: five presets in one row.
    const bool timeOk = g.snap.inWorld && g.snap.realmWriteAllowed &&
                        g.snap.realmTime.available && g.snap.realmTime.writable;
    {
        RECT lrc{left + S(4), y, right, y + S(16)};
        DrawText1(dc, L"时间", lrc, g.fSmall, kCtlLabel, DT_LEFT);
        y += S(16) + S(2);
    }
    {
        std::vector<std::wstring> labels;
        for (int i = 0; i < kTimePresetCount; ++i) labels.emplace_back(kTimePresetZh[i]);
        const RECT box{left, y, right, y + S(26)};
        DrawSegmented(dc, box, labels, std::clamp(g.cfg.timePreset, 0, kTimePresetCount - 1),
                      g.hoverId == H_TIME ? g.hoverArg : -1, timeOk, kTimePresetCount);
        for (int i = 0; i < kTimePresetCount; ++i) {
            AddHit(H_TIME, SegCellRect(box, i, kTimePresetCount, kTimePresetCount), i, timeOk);
        }
        y += S(26) + S(6);
    }

    // Restock button
    const bool restockOk = g.snap.inWorld && g.snap.realmWriteAllowed &&
                           (g.snap.vendorsCanRestock || g.snap.finley.canRestock);
    {
        RECT btn{left, y, right, y + S(26)};
        const bool hov = IsHover(H_RESTOCK, 0);
        COLORREF fill = kCtlWell, tc = kCtlTextOff;
        if (restockOk) {
            fill = hov ? kCtlHover : kCtlWell;
            tc = hov ? kCtlTextOn : kCtlLabel;
        }
        FillSolidRect(dc, btn, fill);
        DrawText1(dc, L"立即补货 · 芬利与全部商人", btn, g.fSmall, tc, DT_CENTER);
        AddHit(H_RESTOCK, btn, 0, restockOk);
        y += S(26) + S(6);
    }

    // Calamity weather suppression switch (weather channels only). Does NOT
    // cleanse Pestilence outbreaks, so outbreak areas remain farmable.
    const bool calmOk = g.snap.inWorld && g.snap.realmWriteAllowed &&
                        g.snap.weather.available && g.snap.weather.writable;
    {
        RECT row{left, y, right, y + S(26)};
        const bool hov = IsHover(H_CALAMITY_WEATHER, 0);
        if (hov && calmOk) {
            FillRoundedRect(dc, RECT{row.left, row.top + S(1), row.right, row.bottom - S(1)},
                            S(8), kCtlHover);
        }
        DrawText1(dc, L"抑制灾厄天气", RECT{left + S(4), row.top, right - S(48), row.bottom},
                  g.fBody, calmOk ? kCtlLabel : kCtlTextOff, DT_LEFT);
        const RECT swrc{right - S(44), row.top + S(5), right - S(4), row.top + S(23)};
        DrawSwitch(dc, swrc, g.cfg.suppressCalamityWeather, calmOk);
        AddHit(H_CALAMITY_WEATHER, row, 0, calmOk);
        y += S(26);
    }
}

void DrawGearIcon(HDC dc, int cx, int cy, COLORREF col) {
    constexpr double kPi = 3.14159265358979323846;
    const int r = S(4);
    const int penW = std::max(1, S(2));
    HPEN pen = CreatePen(PS_SOLID, penW, col);
    HGDIOBJ op = SelectObject(dc, pen);
    HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    Ellipse(dc, cx - r, cy - r, cx + r + 1, cy + r + 1);
    for (int i = 0; i < 8; ++i) {
        const double a = i * kPi / 4.0;
        const int x0 = cx + static_cast<int>(std::lround(std::cos(a) * (r + S(1))));
        const int y0 = cy + static_cast<int>(std::lround(std::sin(a) * (r + S(1))));
        const int x1 = cx + static_cast<int>(std::lround(std::cos(a) * (r + S(5))));
        const int y1 = cy + static_cast<int>(std::lround(std::sin(a) * (r + S(5))));
        MoveToEx(dc, x0, y0, nullptr);
        LineTo(dc, x1, y1);
    }
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(pen);
}

RadarMarkerStyle CurrentMarkerStyle() {
    RadarMarkerStyle st{};
    st.rangeMeters = slim::kMapRangeLevels[std::clamp(g.cfg.zoom, 0, slim::kMapRangeCount - 1)];
    st.zoomLevel = std::clamp(g.cfg.zoom, 0, slim::kMapRangeCount - 1);
    st.showShortcuts = g.cfg.mmShortcuts;
    st.showVendor = g.cfg.mmVendor;
    st.showNpc = g.cfg.mmNpc;
    st.showQuest = g.cfg.mmQuest;
    st.showArea = g.cfg.mmArea;
    st.showChest = g.cfg.mmChest;
    return st;
}

// Opaque framed panel: dark fill + light 2 px rim with large rounded corners,
// matching the circular rim buttons. Registered so Present() keeps every pixel
// inside the rounded rect fully opaque (alpha 255) instead of deriving alpha
// from brightness.
void DrawPanelFrame(HDC dc, const RECT& rc) {
    const int d = S(PANEL_RADIUS) * 2;
    HBRUSH br = CreateSolidBrush(kPanelBg);
    HPEN pen = CreatePen(PS_SOLID, std::max(1, S(2)), kPanelRim);
    HGDIOBJ ob = SelectObject(dc, br);
    HGDIOBJ op = SelectObject(dc, pen);
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, d, d);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(pen);
    DeleteObject(br);
    g.opaquePanels.push_back({rc, S(PANEL_RADIUS)});
}

RECT PanelContent(const RECT& rc) {
    const int p = S(PANEL_PAD);
    return RECT{rc.left + p, rc.top + p, rc.right - p, rc.bottom - p};
}

void FillRoundedRect(HDC dc, const RECT& rc, int radius, COLORREF col) {
    HBRUSH br = CreateSolidBrush(col);
    HGDIOBJ ob = SelectObject(dc, br);
    HGDIOBJ op = SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, radius * 2, radius * 2);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(br);
}

// Minimap marker legend and visibility config. All eight marker classes are listed
// with the exact glyphs drawn by SlimRadar::PaintGlyph; shapes and colors are fixed.
void DrawMapCfgPanel(HDC dc, const RECT& outer) {
    DrawPanelFrame(dc, outer);
    const RECT c = PanelContent(outer);
    const int left = c.left, right = c.right;
    int y = c.top;
    const int labelRight = left + S(64);
    const int glyphStart = left + S(72);
    const int glyphStep = S(18);
    const int glyphR = S(5);
    const int switchLeft = right - S(36);

    using G = slim::SlimMarkerGlyph;
    auto row = [&](const wchar_t* label, bool on, int hitId,
                   std::initializer_list<G> glyphs) {
        const RECT rc{left, y, right, y + S(MAPCFG_ROW_H)};
        if (hitId >= 0 && IsHover(hitId, 0)) {
            FillRoundedRect(dc, RECT{rc.left, rc.top + S(2), rc.right, rc.bottom - S(2)}, S(10), kCtlHover);
        }
        const int cy = (rc.top + rc.bottom) / 2;
        DrawText1(dc, label, RECT{left + S(4), rc.top, labelRight, rc.bottom},
                  g.fBody, on ? kCtlLabel : kCtlTextOff, DT_LEFT);
        int gx = glyphStart;
        for (G gl : glyphs) {
            slim::SlimRadar::PaintGlyph(dc, gx, cy, glyphR, gl, on);
            gx += glyphStep;
        }
        if (hitId >= 0) {
            const RECT swrc{switchLeft, rc.top + S(4), right, rc.top + S(24)};
            DrawSwitch(dc, swrc, on, true);
            AddHit(hitId, rc, 0, true);
        } else {
            DrawText1(dc, L"常显", RECT{switchLeft - S(8), rc.top, right, rc.bottom},
                      g.fSmall, kCtlTextDim, DT_RIGHT);
        }
        y += S(MAPCFG_ROW_H);
    };

    row(L"捷径", g.cfg.mmShortcuts, H_MM_SHORTCUTS,
        {G::ShortcutClosed, G::ShortcutOpen, G::ShortcutReusable, G::ShortcutLocked});
    row(L"传送门宝箱", g.cfg.mmChest, H_MM_CHEST,
        {G::ChestUnlooted, G::ChestLooted});
    row(L"商人", g.cfg.mmVendor, H_MM_VENDOR, {G::Vendor});
    row(L"芬利", true, -1, {G::FinleyActive, G::FinleyTrapped});
    row(L"任务给予者", g.cfg.mmNpc, H_MM_NPC, {G::QuestNpc});
    row(L"任务目标", g.cfg.mmQuest, H_MM_QUEST, {G::QuestTarget});
    row(L"任务区域", g.cfg.mmArea, H_MM_AREA, {G::QuestArea});
    row(L"玩家", true, -1, {G::Player});
}

// Text drawn with a soft dark 1px outline (dark RGB -> half-opaque shadow) beneath
// the opaque foreground, so the map stays readable directly over any game scene.
void DrawTextShadowed(HDC dc, const std::wstring& text, RECT rc, HFONT font, COLORREF color, UINT flags);

// Shared waiting notice for the shortcut list and settings panels before entering a realm.
bool DrawWaitingNotice(HDC dc, const RECT& panel) {
    if (g.snap.connected && g.snap.inWorld) return false;
    const wchar_t* msg = g.snap.connected ? L"等待进入世界" : L"未连接游戏";
    DrawTextShadowed(dc, msg, panel, g.fSmall, kCtlLabel, DT_CENTER);
    return true;
}

void DrawSettings(HDC dc, const RECT& outer) {
    DrawPanelFrame(dc, outer);
    const RECT c = PanelContent(outer);
    if (DrawWaitingNotice(dc, c)) return;
    const RECT combat{c.left, c.top, c.right, c.top + S(COMBAT_H)};
    const RECT world{c.left, c.top + S(COMBAT_H), c.right, c.bottom};
    DrawCombatBlock(dc, combat);
    DrawWorldBlock(dc, world);
}

void DrawTextShadowed(HDC dc, const std::wstring& text, RECT rc, HFONT font, COLORREF color, UINT flags) {
    const int d = S(1);
    const COLORREF shadow = RGB(0x22, 0x22, 0x22);
    DrawText1(dc, text, RECT{rc.left - d, rc.top, rc.right - d, rc.bottom}, font, shadow, flags);
    DrawText1(dc, text, RECT{rc.left + d, rc.top, rc.right + d, rc.bottom}, font, shadow, flags);
    DrawText1(dc, text, RECT{rc.left, rc.top - d, rc.right, rc.bottom - d}, font, shadow, flags);
    DrawText1(dc, text, RECT{rc.left, rc.top + d, rc.right, rc.bottom + d}, font, shadow, flags);
    DrawText1(dc, text, rc, font, color, flags);
}

void DrawListIcon(HDC dc, int cx, int cy, COLORREF col) {
    const int len = S(9), thick = std::max(1, S(1)), gap = S(4);
    for (int i = -1; i <= 1; ++i) {
        const int y = cy + i * gap;
        FillSolidRect(dc, RECT{cx - len / 2, y - thick / 2, cx + len / 2, y - thick / 2 + thick}, col);
        FillSolidRect(dc, RECT{cx - len / 2 - S(3), y - S(1), cx - len / 2 - S(1), y + S(1)}, col);
    }
}

void DrawSlidersIcon(HDC dc, int cx, int cy, COLORREF col) {
    const int len = S(10), thick = std::max(1, S(1)), gap = S(4), knob = S(2);
    const int knobDx[3] = {-2, 2, 0};
    for (int i = -1; i <= 1; ++i) {
        const int y = cy + i * gap;
        FillSolidRect(dc, RECT{cx - len / 2, y - thick / 2, cx + len / 2, y - thick / 2 + thick}, col);
        const int kx = cx + S(knobDx[i + 1]);
        FillSolidRect(dc, RECT{kx - knob, y - knob, kx + knob, y + knob}, col);
    }
}

void DrawCircleButtonFace(HDC dc, const RECT& rc, bool hover, bool active) {
    const int cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2, r = S(RIM_BTN_R);
    const COLORREF fill = hover ? RGB(0x3A, 0x38, 0x3A)
                                : (active ? RGB(0x4A, 0x22, 0x14) : RGB(0x20, 0x1E, 0x20));
    const COLORREF rim = hover ? RGB(0xFF, 0xFF, 0xFF)
                               : (active ? kAccent : RGB(0xC8, 0xC4, 0xC4));
    HPEN pen = CreatePen(PS_SOLID, std::max(1, S(1)), rim);
    HBRUSH br = CreateSolidBrush(fill);
    HGDIOBJ op = SelectObject(dc, pen), ob = SelectObject(dc, br);
    Ellipse(dc, cx - r, cy - r, cx + r + 1, cy + r + 1);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(pen);
    DeleteObject(br);
}

// Single-line description of Finley's current known location, drawn from the
// read-only Finley snapshot and the bundled spot catalog. Empty when unknown.
std::wstring FinleyLocationText() {
    if (!g.snap.inWorld) return L"";
    const auto& f = g.snap.finley;
    if (!f.liveStateResolved || f.state == FinleyState::Unknown) return L"";
    if (f.state == FinleyState::Absent) return L"芬利：本轮未出现";
    const nrfw::FinleySpotEntry* spot = nullptr;
    size_t count = 0;
    const auto* spots = nrfw::GetFinleySpots(&count);
    if (spots) {
        for (size_t i = 0; i < count; ++i) {
            if (f.state == FinleyState::Trapped) {
                if (spots[i].kind == nrfw::FinleySpotKind::TrappedCell) { spot = &spots[i]; break; }
            } else if (f.state == FinleyState::ActiveAtSpot && f.activeSpotIndex >= 0 &&
                       spots[i].index == f.activeSpotIndex) {
                spot = &spots[i];
                break;
            }
        }
    }
    if (!spot) return L"";
    std::wstring text = L"芬利：";
    if (f.state == FinleyState::Trapped) {
        text += L"被困 · ";
        text += spot->regionZh ? spot->regionZh : L"";
        text += L"·";
        text += spot->nameZh;
        return text;
    }
    if (spot->regionZh && *spot->regionZh) {
        text += spot->regionZh;
        text += L"·";
    }
    text += spot->nameZh;
    if (g.snap.heroPosValid) {
        const float dx = f.x - g.snap.heroPosX, dz = f.z - g.snap.heroPosZ;
        const float horiz = std::hypot(dx, dz);
        if (std::isfinite(horiz)) {
            wchar_t db[64]{};
            swprintf(db, 64, L" · %ls %.0fm", CompassText(dx, dz).c_str(), static_cast<double>(horiz));
            text += db;
        }
    }
    return text;
}

// Current version plus update state for the strip. Normal state stays minimal
// ("v0.6.0 已是最新版本"); update problems surface the reason and manual download.
std::wstring VersionUpdateText(bool& warn) {
    std::wstring version = slim::diag::Version();
    const std::wstring suffix = L"-slim";
    if (version.size() > suffix.size() &&
        version.compare(version.size() - suffix.size(), suffix.size(), suffix) == 0) {
        version.resize(version.size() - suffix.size());
    }
    const std::wstring base = L"v" + version;
    if (!slim::AutoUpdateCanSelfReplace()) {
        warn = true;
        return base + L" · 自动更新不可用 · 点击手动下载";
    }
    if (slim::AutoUpdateLastCheckFailed()) {
        warn = true;
        return base + L" · 自动更新检查失败 · 点击手动下载";
    }
    warn = false;
    return base + L" 已是最新版本";
}

void DrawMinimapUi(HDC dc, const Layout& L) {
    const COLORREF iconCol = RGB(0xEC, 0xE8, 0xE8);
    const COLORREF iconHover = RGB(0xFF, 0xFF, 0xFF);

    // 4 o'clock: close (right-hand side, matching standard Windows window controls).
    {
        const bool hov = IsHover(H_CLOSE, 0);
        DrawCircleButtonFace(dc, L.closeBtn, hov, false);
        const int cx = (L.closeBtn.left + L.closeBtn.right) / 2, cy = (L.closeBtn.top + L.closeBtn.bottom) / 2;
        DrawCloseIcon(dc, cx, cy, hov ? iconHover : iconCol, S(4));
        AddHit(H_CLOSE, L.closeBtn, 0, true);
    }
    // 11 o'clock: zoom in (higher preset = smaller visible area).
    {
        const bool hov = IsHover(H_ZOOM_IN, 0);
        const bool can = g.cfg.zoom < slim::kMapRangeCount - 1;
        DrawCircleButtonFace(dc, L.zoomInBtn, hov, false);
        const int cx = (L.zoomInBtn.left + L.zoomInBtn.right) / 2, cy = (L.zoomInBtn.top + L.zoomInBtn.bottom) / 2;
        DrawZoomIcon(dc, cx, cy, can ? (hov ? iconHover : iconCol) : kCtlTextOff, true);
        AddHit(H_ZOOM_IN, L.zoomInBtn, 0, can);
    }
    // 1 o'clock: zoom out (lower preset = larger visible area).
    {
        const bool hov = IsHover(H_ZOOM_OUT, 0);
        const bool can = g.cfg.zoom > 0;
        DrawCircleButtonFace(dc, L.zoomOutBtn, hov, false);
        const int cx = (L.zoomOutBtn.left + L.zoomOutBtn.right) / 2, cy = (L.zoomOutBtn.top + L.zoomOutBtn.bottom) / 2;
        DrawZoomIcon(dc, cx, cy, can ? (hov ? iconHover : iconCol) : kCtlTextOff, false);
        AddHit(H_ZOOM_OUT, L.zoomOutBtn, 0, can);
    }
    // 5 o'clock: minimap marker config panel.
    {
        const bool hov = IsHover(H_MAPCFG, 0);
        DrawCircleButtonFace(dc, L.cfgBtn, hov, g.showMapCfg);
        const int cx = (L.cfgBtn.left + L.cfgBtn.right) / 2, cy = (L.cfgBtn.top + L.cfgBtn.bottom) / 2;
        DrawGearIcon(dc, cx, cy, hov ? iconHover : iconCol);
        AddHit(H_MAPCFG, L.cfgBtn, 0, true);
    }
    // 6 o'clock: shortcut message list panel.
    {
        const bool hov = IsHover(H_LIST, 0);
        DrawCircleButtonFace(dc, L.listBtn, hov, g.showList);
        const int cx = (L.listBtn.left + L.listBtn.right) / 2, cy = (L.listBtn.top + L.listBtn.bottom) / 2;
        DrawListIcon(dc, cx, cy, hov ? iconHover : iconCol);
        AddHit(H_LIST, L.listBtn, 0, true);
    }
    // 7 o'clock: settings panel.
    {
        const bool hov = IsHover(H_SETTINGS, 0);
        DrawCircleButtonFace(dc, L.settingsBtn, hov, g.showSettings);
        const int cx = (L.settingsBtn.left + L.settingsBtn.right) / 2, cy = (L.settingsBtn.top + L.settingsBtn.bottom) / 2;
        DrawSlidersIcon(dc, cx, cy, hov ? iconHover : iconCol);
        AddHit(H_SETTINGS, L.settingsBtn, 0, true);
    }
    // 8 o'clock: built-in loadout simulator window.
    {
        const bool hov = IsHover(H_SIMULATOR, 0);
        DrawCircleButtonFace(dc, L.simBtn, hov, slim::IsSimulatorWindowOpen());
        const int cx = (L.simBtn.left + L.simBtn.right) / 2, cy = (L.simBtn.top + L.simBtn.bottom) / 2;
        DrawSimulatorIcon(dc, cx, cy, hov ? iconHover : iconCol, S(5));
        AddHit(H_SIMULATOR, L.simBtn, 0, true);
    }

    // Message strip below the minimap: 30 s slots. The first three cycles each
    // launch include the clickable simulator announcement, the clickable version /
    // auto-update status and (when a previous abnormal exit is pending) the
    // clickable abnormal-log reminder; afterwards the strip cycles through the
    // latest message, Finley's location and the version/auto-update status, with
    // each special announcement still having a 10% chance per slot.
    if (!g.feedbackText.empty()) {
        if (GetTickCount64() < g.feedbackUntilMs) {
            RECT trc{L.msg.left + S(10), L.msg.top + S(2), L.msg.right - S(10), L.msg.bottom + S(2)};
            DrawTextShadowed(dc, g.feedbackText, trc, g.fSmall, kAccentSage,
                             DT_CENTER | DT_END_ELLIPSIS);
            return;
        }
        g.feedbackText.clear();
    }
    const auto upd = slim::AutoUpdateGetStatus();
    const bool hasAction = !g.snap.lastActionMessage.empty();
    const std::wstring msgText = hasAction ? g.snap.lastActionMessage : upd.message;
    const COLORREF msgCol = hasAction ? (g.snap.lastActionSuccess ? kAccentSage : kTextAlert)
                                      : (upd.isError ? kTextAlert : kAccent);
    const std::wstring finText = FinleyLocationText();
    const ULONGLONG elapsed = g.startTickMs ? (GetTickCount64() - g.startTickMs) : 0;
    const int slot = static_cast<int>((elapsed / kMsgRotateMs) % 100000ULL);

    // kind: 0 latest message/update status, 1 Finley, 2 simulator, 3 abnormal log, 4 version/auto-update
    const int baseKinds[3] = {0, 1, 4};
    int kinds[5] = {0, 1, 4, 0, 0};
    int kindCount = 3;
    kinds[kindCount++] = 2;
    if (g.launchHadPending) kinds[kindCount++] = 3;
    int wantKind = baseKinds[slot % 3];
    const int fixedSlots = kindCount * 3;
    if (slot < fixedSlots) {
        wantKind = kinds[slot % kindCount];
    } else {
        // Deterministic per-slot pseudo-random roll (stable across repaints).
        auto roll = [](uint64_t key) -> double {
            key += 0x9E3779B97F4A7C15ULL;
            key = (key ^ (key >> 30)) * 0xBF58476D1CE4E5B9ULL;
            key = (key ^ (key >> 27)) * 0x94D049BB133111EBULL;
            key ^= (key >> 31);
            return static_cast<double>(key >> 11) * (1.0 / 9007199254740992.0);
        };
        const uint64_t base = static_cast<uint64_t>(g.startTickMs) ^
                              (static_cast<uint64_t>(slot) * 0x9E3779B97F4A7C15ULL);
        const double rSim = roll(base);
        const double rAbn = roll(base ^ 0xD1B54A32D192ED03ULL);
        if (rSim < 0.10) wantKind = 2;
        else if (rAbn < 0.10 && slim::diag::HasPendingReport()) wantKind = 3;
    }

    std::wstring stripText;
    COLORREF col = msgCol;
    int clickHit = H_NONE;
    auto resolve = [&](int kind) -> bool {
        if (kind == 2) {
            stripText = L"恶意不息配装模拟器，点击打开";
            col = IsHover(H_MSG_SIM, 0) ? RGB(0xFF, 0xFF, 0xFF) : kSimLinkCol;
            clickHit = H_MSG_SIM;
            return true;
        }
        if (kind == 3) {
            if (!slim::diag::HasPendingReport()) return false;
            stripText = L"上次异常退出 · 点击查看日志包并复位";
            col = IsHover(H_MSG_ABNORMAL, 0) ? RGB(0xFF, 0xFF, 0xFF) : kPendingCol;
            clickHit = H_MSG_ABNORMAL;
            return true;
        }
        if (kind == 4) {
            bool warn = false;
            stripText = VersionUpdateText(warn);
            if (warn) {
                col = IsHover(H_MSG_UPDATE, 0) ? RGB(0xFF, 0xFF, 0xFF) : kUpdateWarnCol;
                clickHit = H_MSG_UPDATE;
            } else {
                col = kUpdateCol;
                clickHit = H_NONE;
            }
            return true;
        }
        if (kind == 1) {
            if (finText.empty()) return false;
            stripText = finText;
            col = kFinleyGold;
            clickHit = H_NONE;
            return true;
        }
        if (msgText.empty()) return false;
        stripText = msgText;
        col = msgCol;
        clickHit = H_NONE;
        return true;
    };
    if (!resolve(wantKind)) {
        clickHit = H_NONE;
        col = msgCol;
        stripText.clear();
        const int fallback[3] = {0, 1, 4};
        for (int k : fallback) {
            if (k != wantKind && resolve(k)) break;
        }
    }
    if (!stripText.empty()) {
        RECT trc{L.msg.left + S(10), L.msg.top + S(2), L.msg.right - S(10), L.msg.bottom + S(2)};
        DrawTextShadowed(dc, stripText, trc, g.fSmall, col, DT_CENTER | DT_END_ELLIPSIS);
        if (clickHit != H_NONE) AddHit(clickHit, trc, 0, true);
    }
}

void DrawListPanel(HDC dc, const RECT& outer) {
    DrawPanelFrame(dc, outer);
    const RECT content = PanelContent(outer);
    const int rowH = S(RADAR_ROW_H);
    const int total = static_cast<int>(g.rows.size());

    if (total == 0) {
        if (DrawWaitingNotice(dc, content)) return;
        std::wstring msg;
        if (!g.snap.realmWriteAllowed) msg = L"共享 / 联机模式 · 雷达不可用";
        else if (!g.snap.shortcuts) msg = L"雷达初始化中…";
        else {
            wchar_t buf[48]{};
            swprintf(buf, 48, L"%.0f 米内没有捷径", static_cast<double>(CurrentRangeMeters()));
            msg = buf;
        }
        DrawTextShadowed(dc, msg, content, g.fSmall, kCtlLabel, DT_CENTER);
        return;
    }

    const RECT inner{content.left + S(2), content.top, content.right - S(2), content.bottom};
    const int saved = SaveDC(dc);
    IntersectClipRect(dc, inner.left, inner.top, inner.right, inner.bottom);
    const int rowW = inner.right - inner.left;
    for (int i = 0; i < total; ++i) {
        const auto& r = g.rows[static_cast<size_t>(i)];
        const int ry = inner.top + i * rowH;
        const RECT row{inner.left, ry, inner.right, ry + rowH};
        wchar_t db[32]{};
        swprintf(db, 32, L"%.1fm", static_cast<double>(r.dist));
        DrawTextShadowed(dc, db, RECT{row.left, ry, row.left + S(44), ry + rowH}, g.fMono, kAccent, DT_LEFT);
        DrawTextShadowed(dc, r.dir, RECT{row.left + S(46), ry, row.left + S(66), ry + rowH},
                         g.fSmall, kCtlLabel, DT_LEFT);
        DrawTextShadowed(dc, r.desc, RECT{row.left + S(68), ry, row.left + rowW - S(42), ry + rowH},
                         g.fBody, kTextPrimary, DT_LEFT | DT_END_ELLIPSIS);
        const wchar_t* state = r.state == 1 ? L"已开" : (r.state == 2 ? L"锁定" : L"未开");
        const COLORREF scol = r.state == 1 ? kAccentSage : (r.state == 2 ? kTextAlert : kCtlLabel);
        DrawTextShadowed(dc, state, RECT{row.right - S(38), ry, row.right, ry + rowH},
                         g.fSmall, scol, DT_RIGHT);
    }
    RestoreDC(dc, saved);
}

// ------------------------------------------------------------------ paint
void PaintAll(HDC dc, const RECT& cr) {
    g.hits.clear();
    g.opaquePanels.clear();

    // Fully transparent base (alpha 0): no rectangular tint or plate outside
    // the circular minimap, buttons, text and hovered panel plates.
    FillSolidRect(dc, cr, RGB(0, 0, 0));
    const Layout L = ComputeLayout();

    // Circular terrain minimap is the core; everything outside the disc stays transparent.
    g.radarDisc = g.visualRadar.Paint(dc, L.map, 0, g.snap, g.dpi, g.assets, true, CurrentMarkerStyle());
    DrawMinimapUi(dc, L);
    if (g.showMapCfg) DrawMapCfgPanel(dc, L.mapCfg);
    if (g.showList) DrawListPanel(dc, L.list);
    if (g.showSettings) DrawSettings(dc, L.settings);
}

// ------------------------------------------------------------------ layered present
// Renders the frame onto a 32-bit DIB and derives per-pixel alpha from brightness:
// dark surfaces stay mostly transparent (game shows through), while text and icons
// (bright pixels) stay fully opaque so readability is not affected.
void Present() {
    if (!g.hwnd) return;
    RECT cr{};
    GetClientRect(g.hwnd, &cr);
    const int w = cr.right - cr.left, h = cr.bottom - cr.top;
    if (w <= 0 || h <= 0) return;

    HDC screen = GetDC(nullptr);
    if (!screen) return;
    static DWORD lastPresentErr = 0;
    auto logPresentFail = [](const wchar_t* where, DWORD err) {
        if (err == lastPresentErr) return;
        lastPresentErr = err;
        slim::diag::Log(L"UI", L"Present failed at %ls (win32=%lu)", where, err);
    };
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) {
        logPresentFail(L"CreateDIBSection", GetLastError());
        if (bmp) DeleteObject(bmp);
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        return;
    }
    HGDIOBJ old = SelectObject(mem, bmp);
    PaintAll(mem, cr);

    unsigned char* px = static_cast<unsigned char*>(bits);
    const int count = w * h;
    const auto disc = g.radarDisc;
    const int r2 = disc.radius * disc.radius;
    for (int i = 0; i < count; ++i) {
        unsigned char* p = px + static_cast<size_t>(i) * 4;
        int m = p[0];
        if (p[1] > m) m = p[1];
        if (p[2] > m) m = p[2];
        int a = m * 4; // empty pixels fully transparent, plates ~30-56%, any text/mark opaque
        if (a > 255) a = 255;
        const int x = i % w, y = i / w;
        if (disc.valid) {
            const int dx = x - disc.cx, dy = y - disc.cy;
            if (dx * dx + dy * dy <= r2) a = 255; // minimap disc stays opaque
        }
        for (const auto& op : g.opaquePanels) {
            if (x < op.rc.left || x >= op.rc.right || y < op.rc.top || y >= op.rc.bottom) continue;
            // Rounded-rect membership: inside the corner circles keeps alpha 255,
            // pixels in the corner cut-outs stay transparent.
            const int cxL = op.rc.left + op.radius, cxR = op.rc.right - 1 - op.radius;
            const int cyT = op.rc.top + op.radius, cyB = op.rc.bottom - 1 - op.radius;
            int ox = 0, oy = 0;
            if (x < cxL) ox = cxL - x; else if (x > cxR) ox = x - cxR;
            if (y < cyT) oy = cyT - y; else if (y > cyB) oy = y - cyB;
            const bool inside = !(ox > 0 && oy > 0 && ox * ox + oy * oy > op.radius * op.radius);
            a = inside ? 255 : 0;
            break;
        }
        p[3] = static_cast<unsigned char>(a);
    }

    RECT wr{};
    GetWindowRect(g.hwnd, &wr);
    POINT dst{wr.left, wr.top};
    POINT src{0, 0};
    SIZE size{w, h};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    if (!UpdateLayeredWindow(g.hwnd, screen, &dst, &size, mem, &src, 0, &blend, ULW_ALPHA)) {
        logPresentFail(L"UpdateLayeredWindow", GetLastError());
    }

    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

// ------------------------------------------------------------------ actions
// One-shot feedback: shown in the message strip immediately, then normal
// rotation resumes (appears once per click).
void SetFeedback(const std::wstring& text) {
    g.feedbackText = text;
    g.feedbackUntilMs = GetTickCount64() + 3500;
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}

void Activate(int id, int arg) {
    if (!g.engine) return;
    slim::diag::Log(L"UI", L"activate id=%d arg=%d", id, arg);
    const auto snap = g.engine->GetSnapshot();
    if (id == H_MSG_SIM) {
        slim::diag::Log(L"UI", L"open built-in simulator (message strip)");
        slim::OpenSimulatorWindow(g.inst, g.hwnd, g.prevForeground);
        InvalidateRect(g.hwnd, nullptr, FALSE);
        return;
    } else if (id == H_MSG_ABNORMAL) {
        slim::diag::Log(L"UI", L"open pending abnormal report and reset");
        slim::diag::OpenPendingReportAndReset(g.hwnd);
        InvalidateRect(g.hwnd, nullptr, FALSE);
        return;
    } else if (id == H_MSG_UPDATE) {
        slim::diag::Log(L"UI", L"open releases page: %ls", kReleasesUrl);
        ShellExecuteW(nullptr, L"open", kReleasesUrl, nullptr, nullptr, SW_SHOWNORMAL);
        InvalidateRect(g.hwnd, nullptr, FALSE);
        return;
    } else if (id == H_LIST) {
        const bool open = !g.showList;
        g.showList = open;
        if (open) { g.showSettings = false; g.showMapCfg = false; }
        g.hoverId = H_NONE;
        g.hoverArg = 0;
        g.hits.clear();
        SetFeedback(open ? L"已打开捷径列表" : L"已关闭捷径列表");
        ResizeToContent();
        InvalidateRect(g.hwnd, nullptr, FALSE);
        return;
    } else if (id == H_SETTINGS) {
        const bool open = !g.showSettings;
        g.showSettings = open;
        if (open) { g.showList = false; g.showMapCfg = false; }
        g.hoverId = H_NONE;
        g.hoverArg = 0;
        g.hits.clear();
        SetFeedback(open ? L"已打开设定" : L"已关闭设定");
        ResizeToContent();
        InvalidateRect(g.hwnd, nullptr, FALSE);
        return;
    } else if (id == H_MAPCFG) {
        const bool open = !g.showMapCfg;
        g.showMapCfg = open;
        if (open) { g.showList = false; g.showSettings = false; }
        g.hoverId = H_NONE;
        g.hoverArg = 0;
        g.hits.clear();
        SetFeedback(open ? L"已打开小地图标记" : L"已关闭小地图标记");
        ResizeToContent();
        InvalidateRect(g.hwnd, nullptr, FALSE);
        return;
    } else if (id == H_MM_SHORTCUTS) {
        g.cfg.mmShortcuts = !g.cfg.mmShortcuts;
        SaveConfig();
        SetFeedback(g.cfg.mmShortcuts ? L"捷径标记：已开启" : L"捷径标记：已关闭");
    } else if (id == H_MM_VENDOR) {
        g.cfg.mmVendor = !g.cfg.mmVendor;
        SaveConfig();
        SetFeedback(g.cfg.mmVendor ? L"商人标记：已开启" : L"商人标记：已关闭");
    } else if (id == H_MM_NPC) {
        g.cfg.mmNpc = !g.cfg.mmNpc;
        SaveConfig();
        SetFeedback(g.cfg.mmNpc ? L"任务给予者标记：已开启" : L"任务给予者标记：已关闭");
    } else if (id == H_MM_QUEST) {
        g.cfg.mmQuest = !g.cfg.mmQuest;
        SaveConfig();
        SetFeedback(g.cfg.mmQuest ? L"任务目标标记：已开启" : L"任务目标标记：已关闭");
    } else if (id == H_MM_AREA) {
        g.cfg.mmArea = !g.cfg.mmArea;
        SaveConfig();
        SetFeedback(g.cfg.mmArea ? L"任务区域标记：已开启" : L"任务区域标记：已关闭");
    } else if (id == H_MM_CHEST) {
        g.cfg.mmChest = !g.cfg.mmChest;
        SaveConfig();
        SetFeedback(g.cfg.mmChest ? L"传送门宝箱标记：已开启" : L"传送门宝箱标记：已关闭");
    } else if (id == H_CLOSE) {
        PostMessageW(g.hwnd, WM_CLOSE, 0, 0);
        return;
    } else if (id == H_ZOOM_IN) {
        if (g.cfg.zoom < slim::kMapRangeCount - 1) {
            ++g.cfg.zoom;
            RebuildRadarRows();
            if (g.showList) ResizeToContent();
            SetFeedback(L"小地图已放大 · 第 " + std::to_wstring(g.cfg.zoom + 1) + L" 档");
            InvalidateRect(g.hwnd, nullptr, FALSE);
        } else {
            SetFeedback(L"已是最大放大档");
        }
        return;
    } else if (id == H_ZOOM_OUT) {
        if (g.cfg.zoom > 0) {
            --g.cfg.zoom;
            RebuildRadarRows();
            if (g.showList) ResizeToContent();
            SetFeedback(L"小地图已缩小 · 第 " + std::to_wstring(g.cfg.zoom + 1) + L" 档");
            InvalidateRect(g.hwnd, nullptr, FALSE);
        } else {
            SetFeedback(L"已是最小放大档");
        }
        return;
    } else if (id == H_SIMULATOR) {
        slim::diag::Log(L"UI", L"open built-in simulator (8 o'clock)");
        SetFeedback(L"正在打开恶意不息配装模拟器");
        slim::OpenSimulatorWindow(g.inst, g.hwnd, g.prevForeground);
    } else if (id == H_PARRY) {
        g.cfg.parry = std::clamp(arg, 0, static_cast<int>(slim::kLevelCount) - 1);
        SaveConfig();
        SendSlimMerits(snap);
        SetFeedback(L"弹反窗口：已设为 " + FormatLevel(slim::kParryLevels[g.cfg.parry], true));
    } else if (id == H_EXP) {
        g.cfg.exp = std::clamp(arg, 0, static_cast<int>(slim::kLevelCount) - 1);
        SaveConfig();
        SendSlimMerits(snap);
        SetFeedback(L"经验倍率：已设为 " + FormatLevel(slim::kProgressionLevels[g.cfg.exp], false));
    } else if (id == H_INSIGHT) {
        g.cfg.insight = std::clamp(arg, 0, static_cast<int>(slim::kLevelCount) - 1);
        SaveConfig();
        SendSlimMerits(snap);
        SetFeedback(L"洞察倍率：已设为 " + FormatLevel(slim::kProgressionLevels[g.cfg.insight], false));
    } else if (id == H_GATHER) {
        g.cfg.gather = std::clamp(arg, 0, static_cast<int>(slim::kLevelCount) - 1);
        SaveConfig();
        SendSlimMerits(snap);
        SetFeedback(L"采集倍率：已设为 " +
                    FormatLevel(static_cast<float>(slim::kGatherLevels[g.cfg.gather]), true));
    } else if (id == H_WEATHER) {
        const int choice = std::clamp(arg, 0, kWeatherChoiceCount - 1);
        g.cfg.weatherPreset = kWeatherChoicePreset[choice];
        SaveConfig();
        if (snap.inWorld && snap.realmWriteAllowed && snap.weather.available && snap.weather.writable) {
            if (g.engine->RequestSetWeatherPreset(snap.worldRevision, g.cfg.weatherPreset))
                g.weatherAppliedRev = snap.worldRevision;
        }
        SetFeedback(std::wstring(L"天气：") + kWeatherChoiceZh[choice]);
    } else if (id == H_TIME) {
        g.cfg.timePreset = std::clamp(arg, 0, kTimePresetCount - 1);
        g.timeAppliedRev = 0;
        SaveConfig();
        SendSlimMerits(snap);
        SetFeedback(std::wstring(L"时间：") + kTimePresetZh[g.cfg.timePreset]);
    } else if (id == H_RESTOCK) {
        if (snap.inWorld && snap.realmWriteAllowed) {
            g.engine->RequestRestockAllVendors(snap.worldRevision);
            SetFeedback(L"已请求立即补货");
        } else {
            SetFeedback(L"当前无法补货");
        }
    } else if (id == H_CALAMITY_WEATHER) {
        g.cfg.suppressCalamityWeather = !g.cfg.suppressCalamityWeather;
        SaveConfig();
        g.weatherAppliedRev = 0;
        const bool on = g.cfg.suppressCalamityWeather;
        if (snap.inWorld && snap.realmWriteAllowed && snap.weather.available && snap.weather.writable) {
            const int preset = on ? 1 : g.cfg.weatherPreset; // ON: force Clear; OFF: restore chosen preset
            if (g.engine->RequestSetWeatherPreset(snap.worldRevision, preset))
                g.weatherAppliedRev = snap.worldRevision;
        }
        SetFeedback(on ? L"灾厄天气抑制：已开启（保留爆发，仅压住天气）"
                       : L"灾厄天气抑制：已关闭");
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

// Remembers the last non-overlay foreground window so a mouse click on the
// external trainer never leaves game focus stolen by this tool window.
void TrackForegroundWindow() {
    const HWND fg = GetForegroundWindow();
    if (!fg || fg == g.hwnd) return;
    DWORD fgPid = 0;
    GetWindowThreadProcessId(fg, &fgPid);
    if (fgPid == GetCurrentProcessId()) return;
    if (IsWindow(fg)) g.prevForeground = fg;
}

// Hides the whole overlay while any in-game player menu (inventory, map, trade,
// vendor, enchant, repair, crafting...), cinematic or loading screen is active;
// restores it when the game returns to normal gameplay.
void SyncMenuVisibility() {
    if (!g.hwnd) return;
    const bool transitioningOut = g.snap.connected && g.everInWorld && !g.snap.inWorld;
    const bool hide = g.snap.connected &&
                      (g.snap.slim.loadingScreen || transitioningOut ||
                       (g.snap.inWorld && (g.snap.slim.playerMenuOpen || g.snap.slim.cinematicPlaying)));
    if (hide == g.menuHidden) return;
    g.menuHidden = hide;
    slim::diag::Log(L"UI", L"menu=%d cinematic=%d loading=%d inWorld=%d -> overlay %ls",
                    g.snap.slim.playerMenuOpen ? 1 : 0, g.snap.slim.cinematicPlaying ? 1 : 0,
                    g.snap.slim.loadingScreen ? 1 : 0, g.snap.inWorld ? 1 : 0,
                    hide ? L"hidden" : L"shown");
    if (hide) {
        g.dragging = false;
        g.mouseInside = false;
        g.cursorX = g.cursorY = -1;
        g.hoverId = H_NONE;
        g.hoverArg = 0;
        ShowWindow(g.hwnd, SW_HIDE);
    } else {
        ShowWindow(g.hwnd, SW_SHOWNA);
        const BOOL posOk = SetWindowPos(g.hwnd, g.topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                                        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        slim::diag::Log(L"UI", L"show window topmost=%d ok=%d err=%lu", g.topmost ? 1 : 0,
                        posOk ? 1 : 0, posOk ? 0UL : GetLastError());
        POINT pt{};
        RECT wr{};
        if (GetCursorPos(&pt) && GetWindowRect(g.hwnd, &wr) && PtInRect(&wr, pt)) {
            g.mouseInside = true;
        }
        InvalidateRect(g.hwnd, nullptr, FALSE);
    }
}

// ------------------------------------------------------------------ wndproc
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g.hwnd = hwnd;
        g.startTickMs = GetTickCount64();
        g.dpi = GetDpiForWindow(hwnd);
        if (g.dpi == 0) g.dpi = 96;
        CreateFonts();
        PlaceWindowInitially();
        SetTimer(hwnd, 1, 100, nullptr);
        // One-shot idle prewarm for the embedded simulator (WebView2) so the
        // first click opens quickly without delaying startup.
        SetTimer(hwnd, 2, 3500, nullptr);
        slim::diag::Log(L"UI", L"WM_CREATE hwnd=%p dpi=%u rect=(%d,%d %dx%d)", hwnd, g.dpi,
                        g.cfg.posX, g.cfg.posY, S(WIN_W), S(ComputeLayout().totalH));
        return 0;
    }
    case WM_DPICHANGED: {
        g.dpi = HIWORD(wp);
        slim::diag::Log(L"UI", L"WM_DPICHANGED dpi=%u", g.dpi);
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
        slim::AutoUpdateRequestCheck();
        TrackForegroundWindow();
        if (wp == 2) {
            KillTimer(hwnd, 2);
            slim::PrewarmSimulator(g.inst);
            return 0;
        }
        if (wp == 1 && g.engine) {
            const ULONGLONG hbNow = GetTickCount64();
            static ULONGLONG lastHbMs = 0;
            if (lastHbMs != 0 && hbNow - lastHbMs > 1500) {
                slim::diag::Log(L"UI", L"timer stall %.0f ms", static_cast<double>(hbNow - lastHbMs));
            }
            lastHbMs = hbNow;
            g.snap = g.engine->GetSnapshot();
            SyncZoomContext();
            static int lastConn = -1, lastWorld = -1;
            const int conn = g.snap.connected ? 1 : 0;
            if (conn != lastConn) {
                lastConn = conn;
                slim::diag::Log(L"ENGINE", L"connected=%d status=%ls", conn, g.snap.statusMessage.c_str());
            }
            if (g.snap.inWorld) g.everInWorld = true;
            const int inWorld = g.snap.inWorld ? 1 : 0;
            if (inWorld != lastWorld) {
                lastWorld = inWorld;
                slim::diag::Log(L"ENGINE", L"inWorld=%d rev=%llu access=%d", inWorld,
                                static_cast<unsigned long long>(g.snap.worldRevision),
                                static_cast<int>(g.snap.accessMode));
                if (g.showSettings) ResizeToContent();
                // Auto topmost: only while inside the game world; drop back to a
                // normal window when leaving so it never covers other apps.
                const bool wantTopmost = g.snap.inWorld;
                if (wantTopmost != g.topmost) {
                    g.topmost = wantTopmost;
                    const BOOL ok = SetWindowPos(hwnd, g.topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
                                                 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    slim::diag::Log(L"UI", L"topmost=%d (inWorld=%d) ok=%d", g.topmost ? 1 : 0,
                                    inWorld, ok ? 1 : 0);
                }
            }
            SyncMenuVisibility();
            if (!g.menuHidden && g.topmost) {
                static ULONGLONG lastTopmostMs = 0;
                const ULONGLONG nowMs = GetTickCount64();
                if (lastTopmostMs == 0 || nowMs - lastTopmostMs >= 1000) {
                    lastTopmostMs = nowMs;
                    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                }
            }
            SendSlimMerits(g.snap);
            if (g.snap.shortcutsRevision != g.lastShortcutsRev) {
                g.lastShortcutsRev = g.snap.shortcutsRevision;
                if (RebuildRadarRows() && g.showList) ResizeToContent();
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
        BeginPaint(hwnd, &ps);
        Present();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEACTIVATE:
        // Activate for the click duration so the game is inactive while the
        // click is processed (matches the original no-attack behaviour).
        TrackForegroundWindow();
        return MA_ACTIVATE;
    case WM_MOUSEMOVE: {
        if (g.dragging) {
            POINT pt{};
            if (GetCursorPos(&pt)) {
                const int dx = pt.x - g.dragCursorStart.x;
                const int dy = pt.y - g.dragCursorStart.y;
                SetWindowPos(hwnd, nullptr, g.dragWinStart.left + dx, g.dragWinStart.top + dy,
                             0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            return 0;
        }
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        g.mouseInside = true;
        g.cursorX = x;
        g.cursorY = y;
        RefreshHover(x, y);
        InvalidateRect(hwnd, nullptr, FALSE); // panel plates follow cursor in/out
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_CAPTURECHANGED:
        g.dragging = false;
        return 0;
    case WM_MOUSELEAVE:
        g.hoverId = H_NONE;
        g.hoverArg = 0;
        g.mouseInside = false;
        g.cursorX = g.cursorY = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_SETCURSOR: {
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            if (HitTest(pt.x, pt.y) != H_NONE) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            return TRUE;
        }
        break;
    }
    case WM_LBUTTONDOWN: {
        TrackForegroundWindow();
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        for (auto it = g.hits.rbegin(); it != g.hits.rend(); ++it) {
            if (x >= it->rc.left && x < it->rc.right && y >= it->rc.top && y < it->rc.bottom) {
                if (!it->enabled) return 0; // focus stays on the overlay until the user clicks the game
                Activate(it->id, it->arg);
                return 0; // focus stays on the overlay until the user clicks the game
            }
        }
        // Any non-interactive area drags the frameless window without ever
        // activating it (manual move loop, no HTCAPTION activation).
        if (!g.dragging && GetCursorPos(&g.dragCursorStart) && GetWindowRect(hwnd, &g.dragWinStart)) {
            g.dragging = true;
            SetCapture(hwnd);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (g.dragging) {
            g.dragging = false;
            ReleaseCapture();
            RECT wr{};
            if (GetWindowRect(hwnd, &wr)) {
                g.cfg.posX = wr.left;
                g.cfg.posY = wr.top;
                SaveConfig();
            }
        }
        // Focus is intentionally left on the overlay: the user returns to the
        // game with a normal click on the game window (verified not to trigger
        // an attack). Any programmatic or simulated activation while the click
        // is still recent was observed to make the character attack.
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
    case WM_SIZE:
        slim::diag::Log(L"UI", L"WM_SIZE %dx%d minimized=%d", LOWORD(lp), HIWORD(lp), wp == SIZE_MINIMIZED ? 1 : 0);
        if (g.engine) g.engine->SetShortcutsScanEnabled(wp != SIZE_MINIMIZED);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_QUERYENDSESSION:
        slim::diag::Log(L"UI", L"WM_QUERYENDSESSION");
        return TRUE;
    case WM_ENDSESSION:
        if (wp) {
            slim::diag::Log(L"UI", L"WM_ENDSESSION -> shutting down cleanly");
            slim::diag::Shutdown();
        }
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, 1);
        KillTimer(hwnd, 3);
        if (g.engine) {
            g.engine->SetShortcutsScanEnabled(false);
            g.engine->RequestStop();
            g.engine->Stop();
        }
        slim::diag::Shutdown();
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Give the slim overlay its own taskbar identity so Windows does not merge it
// with the upstream trainer (different executable, different icon and title).
void ApplySlimTaskbarIdentity() {
    HMODULE shell = GetModuleHandleW(L"shell32.dll");
    if (!shell) return;
    using SetAumidFn = HRESULT(WINAPI*)(PCWSTR);
    auto fn = reinterpret_cast<SetAumidFn>(
        reinterpret_cast<void*>(GetProcAddress(shell, "SetCurrentProcessExplicitAppUserModelID")));
    if (fn) fn(L"Yeci.NRFW.SlimMinimap.Slim");
}

// Tell Explorer the executable's icon may have changed after an auto-update or
// rebuild so cached taskbar/desktop icons refresh instead of showing the old art.
void NotifyShellIconRefresh() {
    wchar_t path[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, path, MAX_PATH)) {
        SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, path, nullptr);
    }
}

HANDLE g_instanceMutex = nullptr;

// Only one overlay instance at a time: multiple copies fight over the shared
// WebView2 profile / loader file and look like random crashes.
bool AcquireSingleInstance() {
    g_instanceMutex = CreateMutexW(nullptr, TRUE, L"Local\\NrfwSlimTrainer_SingleInstance");
    if (!g_instanceMutex) return true;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(L"NrfwSlimTrainer", nullptr);
        if (existing && IsWindow(existing)) {
            ShowWindow(existing, SW_SHOW);
            SetWindowPos(existing, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        CloseHandle(g_instanceMutex);
        g_instanceMutex = nullptr;
        return false;
    }
    return true;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    if (!AcquireSingleInstance()) return 0;
    g.inst = hInst;
    slim::diag::Init(hInst);
    // Keep the upstream freeware/anti-resale attribution embedded in the binary
    // for the provenance audit even though the compact window title is personal.
    slim::diag::Log(L"APP", L"%ls", moonknight_venompool::provenance::ResolveVerifiedFreewareBanner(false).c_str());
    ApplySlimTaskbarIdentity();
    NotifyShellIconRefresh();
    LoadConfig();
    slim::diag::Log(L"CFG", L"config loaded: pos=(%d,%d) topmost=%d mm=%d%d%d%d%d", g.cfg.posX, g.cfg.posY,
                    g.topmost ? 1 : 0, g.cfg.mmShortcuts ? 1 : 0, g.cfg.mmVendor ? 1 : 0, g.cfg.mmNpc ? 1 : 0,
                    g.cfg.mmQuest ? 1 : 0, g.cfg.mmArea ? 1 : 0);

    const int bigIconW = std::max(32, GetSystemMetrics(SM_CXICON));
    const int bigIconH = std::max(32, GetSystemMetrics(SM_CYICON));
    const int smallIconW = std::max(16, GetSystemMetrics(SM_CXSMICON));
    const int smallIconH = std::max(16, GetSystemMetrics(SM_CYSMICON));
    HICON appIconBig = static_cast<HICON>(
        LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, bigIconW, bigIconH, LR_DEFAULTCOLOR));
    HICON appIconSmall = static_cast<HICON>(
        LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, smallIconW, smallIconH, LR_DEFAULTCOLOR));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = appIconBig ? appIconBig : LoadIconW(hInst, MAKEINTRESOURCEW(101));
    wc.hIconSm = appIconSmall;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"NrfwSlimTrainer";
    if (!RegisterClassExW(&wc)) return 1;

    const UINT sysDpi = GetDpiForSystem() ? GetDpiForSystem() : 96;
    const int initW = MulDiv(WIN_W, static_cast<int>(sysDpi), 96);
    const int initH = MulDiv(ComputeLayout().totalH, static_cast<int>(sysDpi), 96);
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_LAYERED, wc.lpszClassName,
                                L"恶意不息职业测试版小地图",
                                WS_POPUP, CW_USEDEFAULT, CW_USEDEFAULT, initW, initH,
                                nullptr, nullptr, hInst, nullptr);
    if (!hwnd) return 1;
    if (appIconBig) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(appIconBig));
    if (appIconSmall) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(appIconSmall));

    g.assets.Initialize(hInst, nrfw::kAssetPakResourceId);
    g.engine = std::make_unique<TrainerEngine>();
    g.engine->SetEnglishUi(false);
    if (!g.engine->Start(reinterpret_cast<uintptr_t>(hwnd))) {
        slim::diag::Log(L"ENGINE", L"engine Start failed");
        MessageBoxW(hwnd, L"引擎启动失败", L"恶意不息职业测试版小地图", MB_ICONERROR);
        DestroyWindow(hwnd);
        return 1;
    }
    slim::diag::Log(L"ENGINE", L"engine started");
    g.engine->SetShortcutsScanEnabled(true);
    // Built-in simulator "sync from game" button: read the latest snapshot on demand.
    slim::SetSimulatorSyncProvider([]() -> std::string {
        if (!g.engine) return {};
        const LiveSnapshot snap = g.engine->GetSnapshot();
        return slim::BuildSimulatorSyncPayload(snap);
    });
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    SetWindowPos(hwnd, g.topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    UpdateWindow(hwnd);
    slim::diag::NotifyWindowReady(hwnd);
    g.launchHadPending = slim::diag::HasPendingReport();
    slim::AutoUpdateStart(hwnd, g.cfg.updateManifestUrl);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    slim::ShutdownSimulator();
    g.engine.reset();
    g.visualRadar.Invalidate();
    slim::ShutdownInteriorMaps();
    g.assets.Shutdown();
    DestroyFonts();
    if (appIconBig) DestroyIcon(appIconBig);
    if (appIconSmall) DestroyIcon(appIconSmall);
    slim::diag::Shutdown();
    return 0;
}
