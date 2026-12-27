// ============================================================================
// Copyright (c) 2026 MoonKnight (Venompool888 / venompool). All Rights Reserved.
// NON-COMMERCIAL ATTRIBUTION LICENSE - 100% FREE / NOT FOR SALE.
// Slim personal build (NRFW_SLIM_BUILD): lock HP, five-step parry window,
// five-step exp/insight/gather multipliers, weather + time + vendor restock,
// and a compact nearby-shortcut radar. Every other capability is compiled out.
// ============================================================================
#ifndef NRFW_SLIM_BUILD
#error "slim_main.cpp is only built with -DNRFW_SLIM_BUILD"
#endif

#include "slim_config.hpp"
#include "theme.hpp"
#include "trainer_api.hpp"

#include <windows.h>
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

enum : int {
    IDC_STATUS = 1001,
    IDC_TOPMOST,
    IDC_LOCKHP,
    IDC_PARRY,
    IDC_EXP,
    IDC_INSIGHT,
    IDC_GATHER,
    IDC_WEATHER,
    IDC_HOUR,
    IDC_APPLY_TIME,
    IDC_RESTOCK,
    IDC_RADAR_INFO,
    IDC_RADAR_LIST,
    IDC_TOAST,
    IDC_FOOTER,
    IDT_POLL = 2001,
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
    HFONT font = nullptr;
    HFONT fontBold = nullptr;
    HBRUSH bgBrush = nullptr;
    HBRUSH cardBrush = nullptr;
    std::unique_ptr<TrainerEngine> engine;
    SlimConfig cfg;
    bool topmost = false;
    uint64_t lastShortcutRev = ~0ULL;
    uint64_t weatherAppliedRev = 0;
    uint64_t timeAppliedRev = 0;
    uint64_t lastActionSeq = 0;
    ULONGLONG lastRadarRefreshMs = 0;
    bool suppressComboSync = false;
};

App g;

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

std::wstring FormatLevel(float v, bool whole) {
    wchar_t b[32]{};
    if (whole) swprintf(b, 32, L"%.0f×", static_cast<double>(v));
    else if (std::fabs(v - std::round(v)) < 0.01f) swprintf(b, 32, L"%.0f×", static_cast<double>(v));
    else swprintf(b, 32, L"%.1f×", static_cast<double>(v));
    return b;
}

HWND AddCombo(int id, int x, int y, int w, int h, const std::vector<std::wstring>& items) {
    HWND c = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                             x, y, w, h, g.hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(id)), g.inst, nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
    for (const auto& it : items) SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(it.c_str()));
    return c;
}

HWND AddStatic(int id, int x, int y, int w, int h, const wchar_t* text) {
    HWND s = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT,
                             x, y, w, h, g.hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(id)), g.inst, nullptr);
    SendMessageW(s, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
    return s;
}

HWND AddButton(int id, int x, int y, int w, int h, const wchar_t* text) {
    HWND b = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                             x, y, w, h, g.hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(id)), g.inst, nullptr);
    SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
    return b;
}

std::vector<std::wstring> ParryItems() {
    std::vector<std::wstring> v;
    for (size_t i = 0; i < slim::kLevelCount; ++i) v.push_back(FormatLevel(slim::kParryLevels[i], true));
    return v;
}
std::vector<std::wstring> ProgressionItems() {
    std::vector<std::wstring> v;
    for (size_t i = 0; i < slim::kLevelCount; ++i) v.push_back(FormatLevel(slim::kProgressionLevels[i], false));
    return v;
}
std::vector<std::wstring> GatherItems() {
    std::vector<std::wstring> v;
    for (size_t i = 0; i < slim::kLevelCount; ++i) v.push_back(FormatLevel(static_cast<float>(slim::kGatherLevels[i]), true));
    return v;
}
std::vector<std::wstring> WeatherItems() {
    std::vector<std::wstring> v;
    for (const auto& p : kWeatherPresets) v.push_back(p.zh);
    return v;
}

void CreateControls() {
    const int X = 14;
    const int W = 344;
    AddStatic(IDC_STATUS, X, 10, W, 20, L"正在连接游戏…");

    int y = 38;
    AddButton(IDC_TOPMOST, X, y, 110, 26, L"置顶窗口");
    AddButton(IDC_LOCKHP, X + 118, y, 110, 26, L"锁血：关");
    AddButton(IDC_RESTOCK, X + 236, y, 108, 26, L"商人补货");
    y += 38;

    AddStatic(0, X, y, 120, 18, L"弹反窗口倍率");
    AddCombo(IDC_PARRY, X + 132, y - 3, 212, 200, ParryItems());
    y += 30;

    AddStatic(0, X, y, 120, 18, L"经验倍率");
    AddCombo(IDC_EXP, X + 132, y - 3, 212, 200, ProgressionItems());
    y += 30;

    AddStatic(0, X, y, 120, 18, L"洞察倍率");
    AddCombo(IDC_INSIGHT, X + 132, y - 3, 212, 200, ProgressionItems());
    y += 30;

    AddStatic(0, X, y, 120, 18, L"采集掉落倍率");
    AddCombo(IDC_GATHER, X + 132, y - 3, 212, 200, GatherItems());
    y += 36;

    AddStatic(0, X, y, 120, 18, L"天气");
    AddCombo(IDC_WEATHER, X + 132, y - 3, 212, 200, WeatherItems());
    y += 32;

    AddStatic(0, X, y, 64, 20, L"时间 (0–24)");
    HWND edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"12.0",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                X + 132, y - 2, 100, 24, g.hwnd,
                                reinterpret_cast<HMENU>(static_cast<intptr_t>(IDC_HOUR)), g.inst, nullptr);
    SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
    SendMessageW(edit, EM_SETLIMITTEXT, 8, 0);
    AddButton(IDC_APPLY_TIME, X + 240, y - 3, 104, 26, L"应用时间");
    y += 38;

    AddStatic(IDC_RADAR_INFO, X, y, W, 18, L"附近捷径（进入世界后显示）");
    y += 20;
    HWND list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                                WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOINTEGRALHEIGHT,
                                X, y, W, 132, g.hwnd,
                                reinterpret_cast<HMENU>(static_cast<intptr_t>(IDC_RADAR_LIST)), g.inst, nullptr);
    SendMessageW(list, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
    y += 140;

    AddStatic(IDC_TOAST, X, y, W, 32, L"");
    y += 36;
    AddStatic(IDC_FOOTER, X, y, W, 18, L"MoonKnight (Venompool888) · 免费 严禁倒卖");

    wchar_t hb[32]{};
    swprintf(hb, 32, L"%.2f", static_cast<double>(g.cfg.hour));
    SetWindowTextW(GetDlgItem(g.hwnd, IDC_HOUR), hb);
    SendMessageW(GetDlgItem(g.hwnd, IDC_PARRY), CB_SETCURSEL, g.cfg.parry, 0);
    SendMessageW(GetDlgItem(g.hwnd, IDC_EXP), CB_SETCURSEL, g.cfg.exp, 0);
    SendMessageW(GetDlgItem(g.hwnd, IDC_INSIGHT), CB_SETCURSEL, g.cfg.insight, 0);
    SendMessageW(GetDlgItem(g.hwnd, IDC_GATHER), CB_SETCURSEL, g.cfg.gather, 0);
    SendMessageW(GetDlgItem(g.hwnd, IDC_WEATHER), CB_SETCURSEL, g.cfg.weatherPreset, 0);
}

void SetComboSel(int id, int sel) {
    HWND c = GetDlgItem(g.hwnd, id);
    if (c && static_cast<int>(SendMessageW(c, CB_GETCURSEL, 0, 0)) != sel) {
        SendMessageW(c, CB_SETCURSEL, sel, 0);
    }
}

void SendSlimMerits(const LiveSnapshot& s) {
    if (!s.inWorld || !s.writeAllowed || s.worldRevision == 0) return;
    const uint64_t rev = s.worldRevision;

    // Lock HP follows the saved preference.
    if (g.cfg.lockHp != s.lockHp) {
        g.engine->SetLockHp(rev, g.cfg.lockHp);
    }
    // Parry window (solo-only; waits for bridge availability).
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

    // Weather + time restore once per world revision.
    if (s.realmWriteAllowed && s.weather.available && s.weather.writable && g.weatherAppliedRev != rev) {
        if (g.engine->RequestSetWeatherPreset(rev, g.cfg.weatherPreset)) g.weatherAppliedRev = rev;
    }
    if (s.realmWriteAllowed && s.realmTime.available && s.realmTime.writable && g.timeAppliedRev != rev) {
        if (g.engine->RequestSetTimeOfDayHour(rev, g.cfg.hour)) g.timeAppliedRev = rev;
    }
}

std::wstring CompassText(float dx, float dz) {
    const wchar_t* ns = dz >= 0 ? L"北" : L"南";
    const wchar_t* ew = dx >= 0 ? L"东" : L"西";
    const float ax = std::fabs(dx), az = std::fabs(dz);
    if (ax > az * 2.2f) return ew;
    if (az > ax * 2.2f) return ns;
    return std::wstring(ew) + ns;
}

void RefreshRadar(const LiveSnapshot& s) {
    HWND list = GetDlgItem(g.hwnd, IDC_RADAR_LIST);
    if (!list) return;

    wchar_t info[256]{};
    if (!s.inWorld) {
        swprintf(info, 256, L"附近捷径（等待进入世界）");
    } else if (!s.shortcuts) {
        swprintf(info, 256, L"附近捷径（雷达初始化中…）");
    } else {
        const size_t n = s.shortcuts->size();
        if (s.heroPosValid) {
            swprintf(info, 256, L"附近捷径 %zu 项 · 位置 (%.0f, %.0f)", n, s.heroPosX, s.heroPosZ);
        } else {
            swprintf(info, 256, L"附近捷径 %zu 项", n);
        }
    }
    SetWindowTextW(GetDlgItem(g.hwnd, IDC_RADAR_INFO), info);

    if (s.shortcutsRevision == g.lastShortcutRev) return;
    g.lastShortcutRev = s.shortcutsRevision;
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    if (!s.shortcuts || s.shortcuts->empty()) {
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"（范围内没有捷径）"));
        return;
    }
    std::vector<const ShortcutSnapshot*> rows;
    rows.reserve(s.shortcuts->size());
    for (const auto& sc : *s.shortcuts) {
        if (sc.distance <= 120.0f) rows.push_back(&sc);
    }
    std::sort(rows.begin(), rows.end(), [](const ShortcutSnapshot* a, const ShortcutSnapshot* b) {
        return a->distance < b->distance;
    });
    const size_t maxRows = 40;
    for (size_t i = 0; i < rows.size() && i < maxRows; ++i) {
        const auto& sc = *rows[i];
        wchar_t line[256]{};
        const wchar_t* state = sc.isOpen ? L"已开" : (sc.isDisabled ? L"锁定" : L"未开");
        swprintf(line, 256, L"%5.1fm %s  %s [%s]", static_cast<double>(sc.distance),
                 CompassText(sc.dx, sc.dz).c_str(),
                 sc.descZh.empty() ? L"捷径" : sc.descZh.c_str(), state);
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line));
    }
    if (rows.empty()) {
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"（120 米内没有捷径）"));
    }
}

void UpdateUi(const LiveSnapshot& s) {
    HWND st = GetDlgItem(g.hwnd, IDC_STATUS);
    std::wstring status = s.statusMessage.empty() ? L"等待游戏…" : s.statusMessage;
    if (s.inWorld) {
        status += s.realmWriteAllowed ? L" · 离线单人" : L" · 只读/非单人";
    }
    SetWindowTextW(st, status.c_str());

    SetWindowTextW(GetDlgItem(g.hwnd, IDC_LOCKHP), s.lockHp ? L"锁血：开" : L"锁血：关");
    SetWindowTextW(GetDlgItem(g.hwnd, IDC_TOPMOST), g.topmost ? L"已置顶" : L"置顶窗口");

    const bool personal = s.inWorld && s.writeAllowed;
    const bool realm = personal && s.realmWriteAllowed;
    EnableWindow(GetDlgItem(g.hwnd, IDC_LOCKHP), personal ? TRUE : FALSE);
    const bool parryOk = realm && s.qol.parryWindowAvailable;
    EnableWindow(GetDlgItem(g.hwnd, IDC_PARRY), parryOk ? TRUE : FALSE);
    EnableWindow(GetDlgItem(g.hwnd, IDC_EXP), (personal && s.qol.expMultiplierAvailable) ? TRUE : FALSE);
    EnableWindow(GetDlgItem(g.hwnd, IDC_INSIGHT), (personal && s.qol.insightMultiplierAvailable) ? TRUE : FALSE);
    EnableWindow(GetDlgItem(g.hwnd, IDC_GATHER), (realm && s.qol.gatherDropAvailable) ? TRUE : FALSE);
    const bool weatherOk = realm && s.weather.available && s.weather.writable;
    EnableWindow(GetDlgItem(g.hwnd, IDC_WEATHER), weatherOk ? TRUE : FALSE);
    const bool timeOk = realm && s.realmTime.available && s.realmTime.writable;
    EnableWindow(GetDlgItem(g.hwnd, IDC_HOUR), timeOk ? TRUE : FALSE);
    EnableWindow(GetDlgItem(g.hwnd, IDC_APPLY_TIME), timeOk ? TRUE : FALSE);
    EnableWindow(GetDlgItem(g.hwnd, IDC_RESTOCK),
                 (realm && (s.vendorsCanRestock || s.finley.canRestock)) ? TRUE : FALSE);

    // Reflect engine-side level (which also snaps to the five presets).
    if (!g.suppressComboSync) {
        SetComboSel(IDC_PARRY, slim::ParryIndex(s.qol.parryWindowMultiplier));
        SetComboSel(IDC_EXP, slim::ProgressionIndex(s.qol.expMultiplier));
        SetComboSel(IDC_INSIGHT, slim::ProgressionIndex(s.qol.insightMultiplier));
        SetComboSel(IDC_GATHER, slim::GatherIndex(s.qol.gatherDropMultiplier));
    }

    if (s.lastActionSeq != g.lastActionSeq) {
        g.lastActionSeq = s.lastActionSeq;
        SetWindowTextW(GetDlgItem(g.hwnd, IDC_TOAST), s.lastActionMessage.c_str());
    }
    RefreshRadar(s);
}

void ApplyComboChange(int id) {
    const int sel = static_cast<int>(SendMessageW(GetDlgItem(g.hwnd, id), CB_GETCURSEL, 0, 0));
    if (sel < 0) return;
    if (id == IDC_PARRY) g.cfg.parry = std::clamp(sel, 0, static_cast<int>(slim::kLevelCount) - 1);
    if (id == IDC_EXP) g.cfg.exp = std::clamp(sel, 0, static_cast<int>(slim::kLevelCount) - 1);
    if (id == IDC_INSIGHT) g.cfg.insight = std::clamp(sel, 0, static_cast<int>(slim::kLevelCount) - 1);
    if (id == IDC_GATHER) g.cfg.gather = std::clamp(sel, 0, static_cast<int>(slim::kLevelCount) - 1);
    if (id == IDC_WEATHER) {
        g.cfg.weatherPreset = std::clamp(sel, 0, static_cast<int>(std::size(kWeatherPresets)) - 1);
        const auto snap = g.engine->GetSnapshot();
        if (snap.inWorld && snap.realmWriteAllowed && snap.weather.available && snap.weather.writable) {
            if (g.engine->RequestSetWeatherPreset(snap.worldRevision, g.cfg.weatherPreset))
                g.weatherAppliedRev = snap.worldRevision;
        }
    }
    SaveConfig();
    const auto snap = g.engine->GetSnapshot();
    SendSlimMerits(snap);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        g.hwnd = hwnd;
        CreateControls();
        SetTimer(hwnd, IDT_POLL, 100, nullptr);
        return 0;
    case WM_TIMER:
        if (wp == IDT_POLL && g.engine) {
            const auto snap = g.engine->GetSnapshot();
            SendSlimMerits(snap);
            UpdateUi(snap);
            const ULONGLONG nowMs = GetTickCount64();
            if (snap.inWorld && nowMs - g.lastRadarRefreshMs >= 900) {
                g.lastRadarRefreshMs = nowMs;
                g.engine->RequestRefreshShortcuts();
            }
        }
        return 0;
    case WM_COMMAND: {
        const int id = LOWORD(wp);
        const int code = HIWORD(wp);
        if (id == IDC_TOPMOST && code == BN_CLICKED) {
            g.topmost = !g.topmost;
            SetWindowPos(hwnd, g.topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            SetWindowTextW(GetDlgItem(hwnd, IDC_TOPMOST), g.topmost ? L"已置顶" : L"置顶窗口");
            return 0;
        }
        if (id == IDC_LOCKHP && code == BN_CLICKED) {
            g.cfg.lockHp = !g.cfg.lockHp;
            SaveConfig();
            const auto snap = g.engine->GetSnapshot();
            if (snap.inWorld && snap.writeAllowed) g.engine->SetLockHp(snap.worldRevision, g.cfg.lockHp);
            return 0;
        }
        if (id == IDC_RESTOCK && code == BN_CLICKED) {
            const auto snap = g.engine->GetSnapshot();
            if (snap.inWorld && snap.realmWriteAllowed) g.engine->RequestRestockAllVendors(snap.worldRevision);
            return 0;
        }
        if (id == IDC_APPLY_TIME && code == BN_CLICKED) {
            wchar_t buf[32]{};
            GetWindowTextW(GetDlgItem(hwnd, IDC_HOUR), buf, 32);
            wchar_t* end = nullptr;
            const double h = wcstod(buf, &end);
            if (end != buf && std::isfinite(h) && h >= 0.0 && h < 24.0) {
                g.cfg.hour = static_cast<float>(h);
                SaveConfig();
                const auto snap = g.engine->GetSnapshot();
                if (snap.inWorld && snap.realmWriteAllowed && snap.realmTime.available && snap.realmTime.writable) {
                    if (g.engine->RequestSetTimeOfDayHour(snap.worldRevision, g.cfg.hour))
                        g.timeAppliedRev = snap.worldRevision;
                }
            }
            return 0;
        }
        if (id >= IDC_PARRY && id <= IDC_WEATHER && code == CBN_SELCHANGE) {
            g.suppressComboSync = true;
            ApplyComboChange(id);
            g.suppressComboSync = false;
            return 0;
        }
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetTextColor(hdc, kTextPrimary);
        SetBkColor(hdc, kBgWindow);
        return reinterpret_cast<LRESULT>(g.bgBrush);
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetTextColor(hdc, kTextPrimary);
        SetBkColor(hdc, kBgInput);
        return reinterpret_cast<LRESULT>(g.bgBrush);
    }
    case WM_SIZE:
        if (g.engine) g.engine->SetShortcutsScanEnabled(wp != SIZE_MINIMIZED);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, IDT_POLL);
        if (g.engine) {
            g.engine->SetShortcutsScanEnabled(false);
            g.engine->RequestStop();
            g.engine->Stop();
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    g.inst = hInst;
    LoadConfig();

    g.font = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                         DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    g.fontBold = CreateFontW(-13, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    g.bgBrush = CreateSolidBrush(kBgWindow);
    g.cardBrush = CreateSolidBrush(kBgCard);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(101));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = g.bgBrush;
    wc.lpszClassName = L"NrfwSlimTrainer";
    if (!RegisterClassExW(&wc)) return 1;

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc{0, 0, 372, 592};
    AdjustWindowRect(&rc, style, FALSE);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName,
                                L"NRFW 精简版 v0.4.6 · 弹反/天气/锁血 · MoonKnight (Venompool888)",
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
    if (g.font) DeleteObject(g.font);
    if (g.fontBold) DeleteObject(g.fontBold);
    if (g.bgBrush) DeleteObject(g.bgBrush);
    if (g.cardBrush) DeleteObject(g.cardBrush);
    return 0;
}
