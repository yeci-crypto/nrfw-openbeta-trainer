// ============================================================================
// Slim-only read bridge: player menu / options / NPC dialogue / container state,
// cinematic timeline state and world map markers. All lookups are dynamic
// (class + field names with current-build fallbacks); nothing is written to the
// game process. Keeping this entire surface in slim_bridge.cpp means upstream
// engine refactors no longer collide with slim code.
// ============================================================================
#include "slim_bridge.hpp"

#include "il2cpp_resolver.hpp"
#include "memory_engine.hpp"
#include "slim_npc_catalog.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace nrfw::slim {
namespace {

std::atomic<bool> g_loadingActive{false};
std::atomic<uint64_t> g_loadingEndTick{0};
constexpr uint64_t kSlimWriteGraceMs = 2000;

// Current-build fallbacks, only used when field-name resolution fails.
// Review this table first after a game or upstream update.
struct OverlayReader {
    // Legacy PlayerViewState -> PlayerControllerView -> PlayerMenu chain.
    bool uiMenuResolved = false;
    ULONGLONG uiMenuLastResolveMs = 0;
    uintptr_t uiViewsApiClass = 0;
    uintptr_t uiViewStateClass = 0;
    uintptr_t uiControllerViewClass = 0;
    uintptr_t uiPlayerMenuClass = 0;
    int32_t offUiPlayerRefToState = 0x38;        // PlayerViewsAPI.m_playerRefToState
    int32_t offUiEntityToState = 0x30;           // PlayerViewsAPI.m_entityToState
    int32_t offUiViewStateControllerView = 0x30; // PlayerViewState.M_PlayerControllerView
    int32_t offUiControllerViewMenu = 0x410;     // PlayerControllerView.m_menu
    int32_t offUiMenuStateMachine = 0x260;       // PlayerMenu.m_uiStateMachine
    int32_t offUiMenuClosedState = 0x28;         // PlayerMenu.ClosedState
    int32_t offUiStateMachineCurrentState = 0x10; // StackedStateMachine.<CurrentState>k__BackingField

    // Authoritative UI model: ViewFrame.UserInterface -> UserInterfaceAPI.Menu ->
    // PlayerMenuModel.IsOpen (covers options, dialogue, chests and every menu).
    bool uiModelResolved = false;
    ULONGLONG uiModelLastResolveMs = 0;
    uintptr_t uiUserInterfaceClass = 0;
    uintptr_t uiMenuModelClass = 0;
    int32_t offViewFrameUserInterface = 0x2B0; // ViewFrame.UserInterface
    int32_t offUiUserInterfaceMenu = 0x18;     // UserInterfaceAPI.Menu
    int32_t offUiMenuModelIsOpen = 0x1C;       // PlayerMenuModel.<IsOpen>k__BackingField

    // Cinematic playback: ViewFrame.CinematicTimeline -> CinematicTimelineAPI.
    bool cinematicResolved = false;
    ULONGLONG cinematicLastResolveMs = 0;
    uintptr_t uiCinematicTimelineClass = 0;
    int32_t offViewFrameCinematicTimeline = 0x100; // ViewFrame.CinematicTimeline
    int32_t offCinematicRef = 0x40;                // CinematicTimelineAPI.CinematicRef
    int32_t offIsNanoCinematic = 0x48;             // CinematicTimelineAPI.IsNanoCinematic
    int32_t offVignettePlayingLocally = 0x49;      // CinematicTimelineAPI.VignettePlayingLocally

    // Loading screen: ViewFrame.LoadingScreen -> Moon.LoadingScreen.LoadingScreenAPI.
    bool loadingResolved = false;
    ULONGLONG loadingLastResolveMs = 0;
    uintptr_t loadingApiClass = 0;
    int32_t offViewFrameLoadingScreen = 0x228;      // ViewFrame.LoadingScreen
    int32_t offLoadingFinished = 0x68;              // LoadingScreenAPI.LoadingFinished
    int32_t offLoadingInitComplete = 0x69;          // LoadingScreenAPI.InitializationComplete
    int32_t offLoadingCalculatingProgress = 0x3C;   // LoadingScreenAPI.CalculatingProgress
    int32_t offLoadingAsyncInit = 0xA8;             // LoadingScreenAPI.AsyncInitializerInProgress
    int32_t offLoadingFadeActive = 0xB8;            // LoadingScreenAPI.FadeActive
    int32_t offLoadingCurrentData = 0xC0;           // LoadingScreenAPI.CurrentLoadingScreenData

    // World map markers: SessionViewBinding -> m_mapMarkersAggregator -> MapMarkers.
    bool mapMarkerResolved = false;
    ULONGLONG mapMarkerLastResolveMs = 0;
    uintptr_t mapMarkerBindingClass = 0;
    uintptr_t mapMarkerDataClass = 0;
    uintptr_t mapMarkerLocalizedClass = 0;
    int32_t offSvbMapMarkers = 0x80;          // SessionViewBinding.m_mapMarkersAggregator
    int32_t offMarkerPosition = 0x10;         // MapMarkerData.Position (Vector3 float)
    int32_t offMarkerLocalizedName = 0x40;    // MapMarkerData.LocalizedName
    int32_t offMarkerName = 0x50;             // MapMarkerData.Name
    int32_t offMarkerHidden = 0xB9;           // MapMarkerData.Hidden
    int32_t offMarkerShowCircle = 0xBD;       // MapMarkerData.ShowCircle
    int32_t offMarkerCircleRadius = 0xC0;     // MapMarkerData.CircleRadius (float meters)
    int32_t offMsgId = 0x18;                  // LocalizedMessage.Id
    int32_t offMsgEnglish = 0x28;             // LocalizedMessage.English
    int32_t offMsgChinese = 0x60;             // LocalizedMessage.SimplifiedChinese
    // UI-sourced markers (MapMarkersAggregator) and the merged output list are
    // kept separate: merging Quantum chests must never feed back into the source.
    SharedMapMarkerList cachedUiMarkers{};
    SharedMapMarkerList cachedMapMarkers{};
    uint64_t mapMarkersRevision = 0;
    uint64_t lastMapMarkersHash = 0;
    ULONGLONG lastMapMarkerScanMs = 0;

    uintptr_t viewFrameClass = 0;

    void Reset() {
        uiMenuResolved = false;
        uiMenuLastResolveMs = 0;
        uiViewsApiClass = 0;
        uiViewStateClass = 0;
        uiControllerViewClass = 0;
        uiPlayerMenuClass = 0;
        offUiPlayerRefToState = 0x38;
        offUiEntityToState = 0x30;
        offUiViewStateControllerView = 0x30;
        offUiControllerViewMenu = 0x410;
        offUiMenuStateMachine = 0x260;
        offUiMenuClosedState = 0x28;
        offUiStateMachineCurrentState = 0x10;
        uiModelResolved = false;
        uiModelLastResolveMs = 0;
        uiUserInterfaceClass = 0;
        uiMenuModelClass = 0;
        offViewFrameUserInterface = 0x2B0;
        offUiUserInterfaceMenu = 0x18;
        offUiMenuModelIsOpen = 0x1C;
        cinematicResolved = false;
        cinematicLastResolveMs = 0;
        uiCinematicTimelineClass = 0;
        offViewFrameCinematicTimeline = 0x100;
        offCinematicRef = 0x40;
        offIsNanoCinematic = 0x48;
        offVignettePlayingLocally = 0x49;
        loadingResolved = false;
        loadingLastResolveMs = 0;
        loadingApiClass = 0;
        offViewFrameLoadingScreen = 0x228;
        offLoadingFinished = 0x68;
        offLoadingInitComplete = 0x69;
        offLoadingCalculatingProgress = 0x3C;
        offLoadingAsyncInit = 0xA8;
        offLoadingFadeActive = 0xB8;
        offLoadingCurrentData = 0xC0;
        mapMarkerResolved = false;
        mapMarkerLastResolveMs = 0;
        mapMarkerBindingClass = 0;
        mapMarkerDataClass = 0;
        mapMarkerLocalizedClass = 0;
        offSvbMapMarkers = 0x80;
        offMarkerPosition = 0x10;
        offMarkerLocalizedName = 0x40;
        offMarkerName = 0x50;
        offMarkerHidden = 0xB9;
        offMarkerShowCircle = 0xBD;
        offMarkerCircleRadius = 0xC0;
        offMsgId = 0x18;
        offMsgEnglish = 0x28;
        offMsgChinese = 0x60;
        cachedUiMarkers.reset();
        cachedMapMarkers.reset();
        cachedQuantumChests.clear();
        cachedCatalogNpcs.clear();
        ++mapMarkersRevision;
        lastMapMarkersHash = 0;
        lastMapMarkerScanMs = 0;
        viewFrameClass = 0;
    }

    template <typename Proc>
    uintptr_t FindClassOf(const Proc& proc, const Il2CppResolver& il2cpp,
                          const char* imageName, const char* ns, const char* name) const {
        uintptr_t c = il2cpp.FindClass(proc, imageName, ns, name);
        if (c == 0) c = il2cpp.FindClass(proc, "", ns, name);
        return c;
    }

    bool EnsureUiMenuResolved(const ProcessMemory& proc, const Il2CppResolver& il2cpp) {
        if (uiMenuResolved) return true;
        const ULONGLONG now = GetTickCount64();
        if (uiMenuLastResolveMs != 0 && now - uiMenuLastResolveMs < 500) return false;
        uiMenuLastResolveMs = now;
        if (!il2cpp.IsInitialized()) return false;
        if (uiViewsApiClass == 0)
            uiViewsApiClass = FindClassOf(proc, il2cpp, "__forsaken.dll", "Moon.ViewSynchronization.Player", "PlayerViewsAPI");
        if (uiViewStateClass == 0)
            uiViewStateClass = FindClassOf(proc, il2cpp, "__forsaken.dll", "Moon.ViewSynchronization.Player", "PlayerViewState");
        if (uiControllerViewClass == 0)
            uiControllerViewClass = FindClassOf(proc, il2cpp, "__forsaken.dll", "Moon.Forsaken", "PlayerControllerView");
        if (uiPlayerMenuClass == 0)
            uiPlayerMenuClass = FindClassOf(proc, il2cpp, "__forsaken.dll", "Moon.Forsaken", "PlayerMenu");
        if (uiViewsApiClass == 0 || uiViewStateClass == 0 || uiControllerViewClass == 0 || uiPlayerMenuClass == 0)
            return false;
        int32_t dyn = 0;
        auto pick = [&](uintptr_t klass, const char* field, int32_t& target, int32_t hi) {
            if (il2cpp.GetFieldOffset(proc, klass, field, dyn, true) && dyn >= 0x10 && dyn <= hi)
                target = dyn;
        };
        pick(uiViewsApiClass, "m_playerRefToState", offUiPlayerRefToState, 0x400);
        pick(uiViewsApiClass, "m_entityToState", offUiEntityToState, 0x400);
        pick(uiViewStateClass, "M_PlayerControllerView", offUiViewStateControllerView, 0x400);
        pick(uiControllerViewClass, "m_menu", offUiControllerViewMenu, 0x2000);
        pick(uiPlayerMenuClass, "m_uiStateMachine", offUiMenuStateMachine, 0x2000);
        pick(uiPlayerMenuClass, "ClosedState", offUiMenuClosedState, 0x2000);
        uiMenuResolved = true;
        return true;
    }

    bool EnsureUiStateModelResolved(const ProcessMemory& proc, const Il2CppResolver& il2cpp) {
        if (uiModelResolved) return true;
        const ULONGLONG now = GetTickCount64();
        if (uiModelLastResolveMs != 0 && now - uiModelLastResolveMs < 1000) return false;
        uiModelLastResolveMs = now;
        if (!il2cpp.IsInitialized()) return false;
        if (viewFrameClass == 0)
            viewFrameClass = FindClassOf(proc, il2cpp, "__forsaken.dll", "Moon.TheLoop", "ViewFrame");
        if (uiUserInterfaceClass == 0)
            uiUserInterfaceClass = FindClassOf(proc, il2cpp, "__forsaken.dll", "Moon.Ui", "UserInterfaceAPI");
        if (uiMenuModelClass == 0)
            uiMenuModelClass = FindClassOf(proc, il2cpp, "__forsaken.dll", "Moon.Forsaken", "PlayerMenuModel");
        if (viewFrameClass == 0 || uiUserInterfaceClass == 0 || uiMenuModelClass == 0) return false;
        int32_t dyn = 0;
        auto pick = [&](uintptr_t klass, const char* field, int32_t& target, int32_t lo, int32_t hi) {
            if (il2cpp.GetFieldOffset(proc, klass, field, dyn, true) && dyn >= lo && dyn <= hi)
                target = dyn;
        };
        pick(viewFrameClass, "UserInterface", offViewFrameUserInterface, 0x10, 0x1000);
        pick(uiUserInterfaceClass, "Menu", offUiUserInterfaceMenu, 0x10, 0x200);
        pick(uiMenuModelClass, "IsOpen", offUiMenuModelIsOpen, 0x10, 0x200);
        uiModelResolved = true;
        return true;
    }

    bool EnsureCinematicResolved(const ProcessMemory& proc, const Il2CppResolver& il2cpp) {
        if (cinematicResolved) return true;
        const ULONGLONG now = GetTickCount64();
        if (cinematicLastResolveMs != 0 && now - cinematicLastResolveMs < 1000) return false;
        cinematicLastResolveMs = now;
        if (!il2cpp.IsInitialized()) return false;
        if (viewFrameClass == 0)
            viewFrameClass = FindClassOf(proc, il2cpp, "__forsaken.dll", "Moon.TheLoop", "ViewFrame");
        if (uiCinematicTimelineClass == 0)
            uiCinematicTimelineClass = FindClassOf(proc, il2cpp, "__forsaken.dll", "Moon.CinematicTimelineSystem", "CinematicTimelineAPI");
        if (viewFrameClass == 0 || uiCinematicTimelineClass == 0) return false;
        int32_t dyn = 0;
        auto pick = [&](uintptr_t klass, const char* field, int32_t& target, int32_t lo, int32_t hi) {
            if (il2cpp.GetFieldOffset(proc, klass, field, dyn, true) && dyn >= lo && dyn <= hi)
                target = dyn;
        };
        pick(viewFrameClass, "CinematicTimeline", offViewFrameCinematicTimeline, 0x10, 0x1000);
        pick(uiCinematicTimelineClass, "CinematicRef", offCinematicRef, 0x10, 0x200);
        pick(uiCinematicTimelineClass, "IsNanoCinematic", offIsNanoCinematic, 0x10, 0x200);
        pick(uiCinematicTimelineClass, "VignettePlayingLocally", offVignettePlayingLocally, 0x10, 0x200);
        cinematicResolved = true;
        return true;
    }

    bool ReadCinematicPlaying(const ProcessMemory& proc, const Il2CppResolver& il2cpp,
                              const OverlayWorldView& world) {
        if (!world.viewFrame || !EnsureCinematicResolved(proc, il2cpp)) return false;
        uintptr_t api = 0;
        if (!proc.ReadPointer(world.viewFrame + static_cast<size_t>(offViewFrameCinematicTimeline), api) ||
            api < 0x10000 || !ProcessMemory::IsValidUserAddress(api)) return false;
        uintptr_t cinRef = 0;
        if (proc.ReadPointer(api + static_cast<size_t>(offCinematicRef), cinRef) && cinRef != 0)
            return true;
        uint8_t nano = 0, vignette = 0;
        if (proc.Read<uint8_t>(api + static_cast<size_t>(offIsNanoCinematic), nano) && nano != 0)
            return true;
        if (proc.Read<uint8_t>(api + static_cast<size_t>(offVignettePlayingLocally), vignette) && vignette != 0)
            return true;
        return false;
    }

    bool EnsureLoadingScreenResolved(const ProcessMemory& proc, const Il2CppResolver& il2cpp) {
        if (loadingResolved) return true;
        const ULONGLONG now = GetTickCount64();
        if (loadingLastResolveMs != 0 && now - loadingLastResolveMs < 1000) return false;
        loadingLastResolveMs = now;
        if (!il2cpp.IsInitialized()) return false;
        if (viewFrameClass == 0)
            viewFrameClass = FindClassOf(proc, il2cpp, "__forsaken.dll", "Moon.TheLoop", "ViewFrame");
        if (loadingApiClass == 0)
            loadingApiClass = FindClassOf(proc, il2cpp, "__forsaken.dll", "Moon.LoadingScreen", "LoadingScreenAPI");
        if (viewFrameClass == 0 || loadingApiClass == 0) return false;
        int32_t dyn = 0;
        auto pick = [&](uintptr_t klass, const char* field, int32_t& target, int32_t lo, int32_t hi) {
            if (il2cpp.GetFieldOffset(proc, klass, field, dyn, true) && dyn >= lo && dyn <= hi)
                target = dyn;
        };
        pick(viewFrameClass, "LoadingScreen", offViewFrameLoadingScreen, 0x10, 0x1000);
        pick(loadingApiClass, "LoadingFinished", offLoadingFinished, 0x10, 0x200);
        pick(loadingApiClass, "InitializationComplete", offLoadingInitComplete, 0x10, 0x200);
        pick(loadingApiClass, "CalculatingProgress", offLoadingCalculatingProgress, 0x10, 0x200);
        pick(loadingApiClass, "AsyncInitializerInProgress", offLoadingAsyncInit, 0x10, 0x200);
        pick(loadingApiClass, "FadeActive", offLoadingFadeActive, 0x10, 0x200);
        pick(loadingApiClass, "CurrentLoadingScreenData", offLoadingCurrentData, 0x10, 0x200);
        loadingResolved = true;
        return true;
    }

    bool ReadLoadingScreenActive(const ProcessMemory& proc, const Il2CppResolver& il2cpp,
                                 const OverlayWorldView& world) {
        if (!world.viewFrame || !EnsureLoadingScreenResolved(proc, il2cpp)) return false;
        uintptr_t api = 0;
        if (!proc.ReadPointer(world.viewFrame + static_cast<size_t>(offViewFrameLoadingScreen), api) ||
            api < 0x10000 || !ProcessMemory::IsValidUserAddress(api)) {
            return false;
        }
        uintptr_t klass = 0;
        if (!proc.ReadPointer(api, klass) || klass != loadingApiClass) return false;
        uint8_t finished = 1, initComplete = 1, calculating = 0, asyncInit = 0, fadeActive = 0;
        uintptr_t currentData = 0;
        proc.Read<uint8_t>(api + static_cast<size_t>(offLoadingFinished), finished);
        proc.Read<uint8_t>(api + static_cast<size_t>(offLoadingInitComplete), initComplete);
        proc.Read<uint8_t>(api + static_cast<size_t>(offLoadingCalculatingProgress), calculating);
        proc.Read<uint8_t>(api + static_cast<size_t>(offLoadingAsyncInit), asyncInit);
        proc.Read<uint8_t>(api + static_cast<size_t>(offLoadingFadeActive), fadeActive);
        proc.ReadPointer(api + static_cast<size_t>(offLoadingCurrentData), currentData);
        return finished == 0 || initComplete == 0 || calculating != 0 || asyncInit != 0 ||
               fadeActive != 0 || currentData != 0;
    }

    bool ReadPlayerMenuOpen(const ProcessMemory& proc, const Il2CppResolver& il2cpp,
                            const OverlayWorldView& world) {
        // Prefer the game's own PlayerMenuModel.IsOpen flag (covers options, dialogue,
        // container chests and every menu screen). Fall back to the view-state chain.
        if (world.viewFrame && EnsureUiStateModelResolved(proc, il2cpp)) {
            uintptr_t ui = 0, model = 0;
            auto validModelPtr = [](uintptr_t p) noexcept {
                return p >= 0x10000 && ProcessMemory::IsValidUserAddress(p);
            };
            if (proc.ReadPointer(world.viewFrame + static_cast<size_t>(offViewFrameUserInterface), ui) &&
                validModelPtr(ui) &&
                proc.ReadPointer(ui + static_cast<size_t>(offUiUserInterfaceMenu), model) &&
                validModelPtr(model)) {
                uint8_t open = 0;
                if (proc.Read<uint8_t>(model + static_cast<size_t>(offUiMenuModelIsOpen), open))
                    return open != 0;
            }
        }
        const uintptr_t api = world.playersApi;
        if (!ProcessMemory::IsValidUserAddress(api) || !EnsureUiMenuResolved(proc, il2cpp)) return false;
        auto validPtr = [](uintptr_t p) noexcept {
            return p >= 0x10000 && ProcessMemory::IsValidUserAddress(p);
        };
        const int32_t dictOffsets[2] = {offUiEntityToState, offUiPlayerRefToState};
        for (int d = 0; d < 2; ++d) {
            if (dictOffsets[d] < 0x10) continue;
            uintptr_t dict = 0;
            if (!proc.ReadPointer(api + static_cast<size_t>(dictOffsets[d]), dict) || !validPtr(dict)) continue;
            uintptr_t entries = 0;
            int32_t count = 0;
            if (!proc.ReadPointer(dict + 0x18, entries) || !validPtr(entries)) continue;
            if (!proc.Read<int32_t>(dict + 0x20, count) || count <= 0 || count > 32) continue;
            for (int32_t i = 0; i < count && i < 8; ++i) {
                uintptr_t state = 0;
                if (!proc.ReadPointer(entries + 0x20 + static_cast<size_t>(i) * 0x18 + 0x10, state) ||
                    !validPtr(state)) continue;
                uintptr_t klass = 0;
                if (!proc.ReadPointer(state, klass) || klass != uiViewStateClass) continue;
                int32_t owner = 0;
                if (!proc.Read<int32_t>(state + 0x20, owner) || owner != world.playerRef) continue;
                uintptr_t controller = 0, menu = 0;
                if (!proc.ReadPointer(state + static_cast<size_t>(offUiViewStateControllerView), controller) ||
                    !validPtr(controller)) continue;
                if (!proc.ReadPointer(controller, klass) || klass != uiControllerViewClass) continue;
                if (!proc.ReadPointer(controller + static_cast<size_t>(offUiControllerViewMenu), menu) ||
                    !validPtr(menu)) continue;
                if (!proc.ReadPointer(menu, klass) || klass != uiPlayerMenuClass) continue;
                uintptr_t stateMachine = 0, closedState = 0, currentState = 0;
                if (!proc.ReadPointer(menu + static_cast<size_t>(offUiMenuStateMachine), stateMachine) ||
                    !validPtr(stateMachine)) return false;
                if (!proc.ReadPointer(menu + static_cast<size_t>(offUiMenuClosedState), closedState)) return false;
                if (!proc.ReadPointer(stateMachine + static_cast<size_t>(offUiStateMachineCurrentState),
                                      currentState)) return false;
                return currentState != 0 && currentState != closedState;
            }
        }
        return false;
    }

    bool EnsureMapMarkerResolved(const ProcessMemory& proc, const Il2CppResolver& il2cpp) {
        if (mapMarkerResolved) return true;
        const ULONGLONG now = GetTickCount64();
        if (mapMarkerLastResolveMs != 0 && now - mapMarkerLastResolveMs < 1000) return false;
        mapMarkerLastResolveMs = now;
        if (!il2cpp.IsInitialized()) return false;
        if (mapMarkerBindingClass == 0)
            mapMarkerBindingClass = FindClassOf(proc, il2cpp, "__forsaken.dll", "frameworks.session", "SessionViewBinding");
        if (mapMarkerDataClass == 0)
            mapMarkerDataClass = FindClassOf(proc, il2cpp, "__forsaken.dll", "Moon.Forsaken", "MapMarkerData");
        if (mapMarkerLocalizedClass == 0)
            mapMarkerLocalizedClass = FindClassOf(proc, il2cpp, "__forsaken.dll", "Moon.Forsaken", "LocalizedMessage");
        if (mapMarkerBindingClass == 0 || mapMarkerDataClass == 0 || mapMarkerLocalizedClass == 0)
            return false;
        int32_t dyn = 0;
        auto pick = [&](uintptr_t klass, const char* field, int32_t& target, int32_t lo, int32_t hi) {
            if (il2cpp.GetFieldOffset(proc, klass, field, dyn, true) && dyn >= lo && dyn <= hi)
                target = dyn;
        };
        pick(mapMarkerBindingClass, "m_mapMarkersAggregator", offSvbMapMarkers, 0x10, 0x400);
        pick(mapMarkerDataClass, "Position", offMarkerPosition, 0x0, 0x80);
        pick(mapMarkerDataClass, "LocalizedName", offMarkerLocalizedName, 0x0, 0xC0);
        pick(mapMarkerDataClass, "Name", offMarkerName, 0x0, 0xC0);
        pick(mapMarkerDataClass, "Hidden", offMarkerHidden, 0x0, 0xD0);
        pick(mapMarkerDataClass, "ShowCircle", offMarkerShowCircle, 0x0, 0xD0);
        pick(mapMarkerDataClass, "CircleRadius", offMarkerCircleRadius, 0x0, 0xD0);
        pick(mapMarkerLocalizedClass, "Id", offMsgId, 0x10, 0xA0);
        pick(mapMarkerLocalizedClass, "English", offMsgEnglish, 0x10, 0xA0);
        pick(mapMarkerLocalizedClass, "SimplifiedChinese", offMsgChinese, 0x10, 0xA0);
        mapMarkerResolved = true;
        return true;
    }

    static bool ReadManagedString(const ProcessMemory& proc, uintptr_t ptr, std::wstring& out) {
        out.clear();
        if (!ProcessMemory::IsValidUserAddress(ptr)) return false;
        int32_t len = 0;
        if (!proc.Read<int32_t>(ptr + 0x10, len) || len <= 0 || len > 128) return false;
        std::wstring tmp(static_cast<size_t>(len), L'\0');
        if (!proc.ReadBytes(ptr + 0x14, tmp.data(), static_cast<size_t>(len) * sizeof(wchar_t))) return false;
        out = std::move(tmp);
        return true;
    }

    static MapMarkerKind ClassifyMapMarker(const std::string& id, bool showCircle) {
        if (showCircle) return MapMarkerKind::Area;
        if (id.find("bounties.") != std::string::npos) return MapMarkerKind::Area;
        if (id.find("vendors.") != std::string::npos || id.find("vendor.") != std::string::npos)
            return MapMarkerKind::Vendor;
        if (id.find("activities.npc.") != std::string::npos || id.find(".npc.") != std::string::npos)
            return MapMarkerKind::Npc;
        if (id.find("quest") != std::string::npos) return MapMarkerKind::Quest;
        return MapMarkerKind::Unknown;
    }

    void RefreshMapMarkers(const ProcessMemory& proc, const Il2CppResolver& il2cpp) {
        auto list = std::make_shared<std::vector<MapMarkerSnapshot>>();
        do {
            if (!EnsureMapMarkerResolved(proc, il2cpp)) break;
            uintptr_t sf = 0, binding = 0, aggregator = 0, outer = 0;
            if (!il2cpp.GetStaticFields(proc, mapMarkerBindingClass, sf) ||
                !ProcessMemory::IsValidUserAddress(sf)) break;
            if (!proc.ReadPointer(sf, binding) || !ProcessMemory::IsValidUserAddress(binding)) break;
            if (!proc.ReadPointer(binding + static_cast<size_t>(offSvbMapMarkers), aggregator) ||
                !ProcessMemory::IsValidUserAddress(aggregator)) break;
            if (!proc.ReadPointer(aggregator + 0x20, outer) || !ProcessMemory::IsValidUserAddress(outer)) break;
            int32_t outerCount = 0, outerLen = 0;
            uintptr_t outerEntries = 0;
            if (!proc.Read<int32_t>(outer + 0x20, outerCount) || outerCount <= 0 || outerCount > 256) break;
            if (!proc.ReadPointer(outer + 0x18, outerEntries) ||
                !ProcessMemory::IsValidUserAddress(outerEntries)) break;
            if (!proc.Read<int32_t>(outerEntries + 0x18, outerLen) || outerLen <= 0 || outerLen > 2048) break;
            const int32_t outerSlots = std::min(outerLen, 256);
            std::vector<uint8_t> outerRaw(static_cast<size_t>(outerSlots) * 0x18);
            if (!proc.ReadBytes(outerEntries + 0x20, outerRaw.data(), outerRaw.size())) break;

            constexpr size_t kInnerStride = 0xD8; // hashCode+next(8) + MapMarkerData inline
            constexpr size_t kInnerValueRel = 8;  // struct field offsets are relative to entry+8
            for (int32_t oi = 0; oi < outerSlots; ++oi) {
                uintptr_t innerDict = 0;
                std::memcpy(&innerDict, outerRaw.data() + static_cast<size_t>(oi) * 0x18 + 0x10, 8);
                if (!ProcessMemory::IsValidUserAddress(innerDict)) continue;
                int32_t innerCount = 0, innerLen = 0;
                uintptr_t innerEntries = 0;
                if (!proc.Read<int32_t>(innerDict + 0x20, innerCount) || innerCount <= 0 || innerCount > 256) continue;
                if (!proc.ReadPointer(innerDict + 0x18, innerEntries) ||
                    !ProcessMemory::IsValidUserAddress(innerEntries)) continue;
                if (!proc.Read<int32_t>(innerEntries + 0x18, innerLen) || innerLen <= 0 || innerLen > 512) continue;
                const int32_t slots = std::min(innerLen, 128);
                std::vector<uint8_t> raw(static_cast<size_t>(slots) * kInnerStride);
                if (!proc.ReadBytes(innerEntries + 0x20, raw.data(), raw.size())) continue;
                for (int32_t j = 0; j < slots; ++j) {
                    const uint8_t* base = raw.data() + static_cast<size_t>(j) * kInnerStride + kInnerValueRel;
                    const int32_t hash = *reinterpret_cast<const int32_t*>(base - 8);
                    const int32_t next = *reinterpret_cast<const int32_t*>(base - 4);
                    if (hash < 0 && next == -1) continue; // free slot
                    if (base[offMarkerHidden] != 0) continue;
                    float pos[3] = {0, 0, 0};
                    std::memcpy(pos, base + offMarkerPosition, sizeof(pos));
                    if (!std::isfinite(pos[0]) || !std::isfinite(pos[2])) continue;
                    if (pos[0] == 0.0f && pos[2] == 0.0f) continue;
                    uintptr_t lm = 0;
                    std::memcpy(&lm, base + offMarkerLocalizedName, 8);
                    if (!ProcessMemory::IsValidUserAddress(lm)) continue;
                    uintptr_t idPtr = 0;
                    if (!proc.ReadPointer(lm + static_cast<size_t>(offMsgId), idPtr) ||
                        !ProcessMemory::IsValidUserAddress(idPtr)) continue;
                    std::wstring idW;
                    if (!ReadManagedString(proc, idPtr, idW) || idW.empty() || idW.size() > 120) continue;
                    for (wchar_t ch : idW) {
                        if (ch < 0x20 || ch > 0x7E) { idW.clear(); break; }
                    }
                    if (idW.empty()) continue;
                    std::string id;
                    id.reserve(idW.size());
                    for (wchar_t ch : idW) id.push_back(static_cast<char>(ch));
                    const bool showCircle = base[offMarkerShowCircle] != 0;
                    MapMarkerKind kind = ClassifyMapMarker(id, showCircle);
                    if (kind == MapMarkerKind::Unknown) continue;
                    float radius = 0.0f;
                    std::memcpy(&radius, base + offMarkerCircleRadius, sizeof(radius));
                    if (!std::isfinite(radius) || radius < 0.0f || radius > 5000.0f) radius = 0.0f;
                    MapMarkerSnapshot mk{};
                    mk.kind = kind;
                    mk.x = pos[0];
                    mk.z = pos[2];
                    mk.showCircle = showCircle;
                    mk.radius = kind == MapMarkerKind::Area ? (radius > 0.0f ? radius : 15.0f) : 0.0f;
                    mk.id = std::move(id);
                    uintptr_t zhPtr = 0, enPtr = 0;
                    if (proc.ReadPointer(lm + static_cast<size_t>(offMsgChinese), zhPtr) &&
                        ProcessMemory::IsValidUserAddress(zhPtr)) {
                        ReadManagedString(proc, zhPtr, mk.nameZh);
                    }
                    if (proc.ReadPointer(lm + static_cast<size_t>(offMsgEnglish), enPtr) &&
                        ProcessMemory::IsValidUserAddress(enPtr)) {
                        ReadManagedString(proc, enPtr, mk.nameEn);
                    }
                    if (mk.nameZh.empty()) mk.nameZh = mk.nameEn;
                    if (mk.nameZh.empty() && (mk.kind == MapMarkerKind::Vendor || mk.kind == MapMarkerKind::Npc))
                        continue;
                    // Skip exact duplicates (same id and position) that can appear in multiple sources.
                    bool dup = false;
                    for (const auto& prev : *list) {
                        if (prev.id == mk.id && std::fabs(prev.x - mk.x) < 0.05f && std::fabs(prev.z - mk.z) < 0.05f) {
                            dup = true;
                            break;
                        }
                    }
                    if (dup) continue;
                    list->push_back(std::move(mk));
                }
            }
        } while (false);

        // Cheap content hash to avoid pointless snapshot churn.
        uint64_t h = 1469598103934665603ULL;
        auto mix = [&h](const void* p, size_t n) {
            const auto* b = static_cast<const uint8_t*>(p);
            for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ULL; }
        };
        for (const auto& mk : *list) {
            mix(&mk.kind, 1);
            mix(&mk.x, sizeof(mk.x));
            mix(&mk.z, sizeof(mk.z));
            mix(&mk.radius, sizeof(mk.radius));
            mix(mk.nameZh.data(), mk.nameZh.size() * sizeof(wchar_t));
        }
        if (h != lastMapMarkersHash) {
            lastMapMarkersHash = h;
            cachedUiMarkers = list;
            ++mapMarkersRevision;
        } else if (!cachedUiMarkers) {
            cachedUiMarkers = list;
        }
    }

    // Unique portal-activation chest (one per scene). Identified purely by the
    // Quantum ECS component signature observed in the live Open Beta build:
    // Container + LootContainer + Interactable + RespawnableEntity +
    // LocalTransform. Coordinates come from TransformComponent's FPVector
    // (FP / 65536 = meters). ContainerComponent.+0x0C is NOT part of the
    // signature: it is 0 while the chest is still unopened and becomes 0x100
    // once opened, so requiring it != 0 hid every unopened chest. A chest whose
    // LootContainerComponent bytes are all zero has already been looted and is
    // still reported with looted=true so the minimap draws a hollow outline.
    // Read-only: no writes to the game process.
    std::vector<MapMarkerSnapshot> cachedQuantumChests{};

    // Cold-start fallback markers (static GUID catalog matched against the
    // always-resident Quantum NPC entities). Used only while the UI map marker
    // dictionary is empty; see RefreshCatalogNpcs().
    std::vector<MapMarkerSnapshot> cachedCatalogNpcs{};

    static int32_t FindComponentId(const std::unordered_map<std::string, int32_t>& nameToId,
                                   const char* name) {
        auto it = nameToId.find(name);
        return it == nameToId.end() ? 0 : it->second;
    }

    void RefreshQuantumChests(const ProcessMemory& proc, const Il2CppResolver& il2cpp,
                              const OverlayWorldView& world) {
        cachedQuantumChests.clear();
        const uintptr_t vf = world.viewFrame;
        uintptr_t sh = 0, session = 0, game = 0, frames = 0, frame = 0;
        if (!ProcessMemory::IsValidUserAddress(vf) ||
            !proc.ReadPointer(vf + 0x1B0, sh) || !ProcessMemory::IsValidUserAddress(sh) ||
            !proc.ReadPointer(sh + 0x28, session) || !ProcessMemory::IsValidUserAddress(session) ||
            !proc.ReadPointer(session + 0x448, game) || !ProcessMemory::IsValidUserAddress(game) ||
            !proc.ReadPointer(game + 0x10, frames) || !ProcessMemory::IsValidUserAddress(frames) ||
            !proc.ReadPointer(frames + 0x10, frame) || !ProcessMemory::IsValidUserAddress(frame)) return;
        int32_t cap = 0, ssLen = 0;
        uintptr_t pSparse = 0;
        proc.Read<int32_t>(frame + 0x94, cap);
        proc.ReadPointer(frame + 0xC8, pSparse);
        proc.Read<int32_t>(frame + 0xD0, ssLen);
        if (!ProcessMemory::IsValidUserAddress(pSparse) || ssLen <= 0 || ssLen > 4096 ||
            cap <= 0 || cap > 20000) return;

        std::unordered_map<std::string, int32_t> nameToId;
        const uintptr_t ctid = FindClassOf(proc, il2cpp, "Quantum.Engine.dll", "Quantum", "ComponentTypeId");
        if (!ctid) return;
        il2cpp.ReadComponentTypeIds(proc, ctid, nameToId);
        const int32_t cidContainer = FindComponentId(nameToId, "ContainerComponent");
        const int32_t cidLoot = FindComponentId(nameToId, "LootContainerComponent");
        const int32_t cidInteract = FindComponentId(nameToId, "InteractableComponent");
        const int32_t cidRespawn = FindComponentId(nameToId, "RespawnableEntityComponent");
        const int32_t cidTransform = FindComponentId(nameToId, "TransformComponent");
        const int32_t cidLocalTransform = FindComponentId(nameToId, "LocalTransformComponent");
        if (cidContainer <= 0 || cidLoot <= 0 || cidInteract <= 0 ||
            cidRespawn <= 0 || cidTransform <= 0 || cidLocalTransform <= 0 ||
            cidContainer >= ssLen || cidLoot >= ssLen || cidInteract >= ssLen ||
            cidRespawn >= ssLen || cidTransform >= ssLen || cidLocalTransform >= ssLen) return;

        auto scan = [&](int32_t cid, const std::function<void(int32_t, const uint8_t*, int32_t)>& fn) {
            uint8_t s[0x60] = {};
            if (!proc.ReadBytes(pSparse + static_cast<size_t>(cid) * 0x60, s, sizeof(s))) return;
            int32_t compId = 0, stride = 0, blockCap = 0, blockOffset = 0;
            uintptr_t blockArr = 0;
            int32_t blockArrCount = 0, count = 0;
            std::memcpy(&compId, s + 0x00, 4);
            std::memcpy(&stride, s + 0x04, 4);
            std::memcpy(&blockCap, s + 0x0C, 4);
            std::memcpy(&blockOffset, s + 0x14, 4);
            std::memcpy(&blockArr, s + 0x38, 8);
            std::memcpy(&blockArrCount, s + 0x40, 4);
            std::memcpy(&count, s + 0x50, 4);
            if (compId != cid || stride <= 0 || stride > 8192 || blockCap <= 0 || blockCap > 1024 ||
                count <= 0 || count > 20000 || blockArrCount <= 0 || blockArrCount > 4096 ||
                !ProcessMemory::IsValidUserAddress(blockArr)) return;
            for (int32_t bi = 0; bi < blockArrCount; ++bi) {
                const int32_t blockStart = bi * blockCap;
                if (blockStart >= count) break;
                uintptr_t bp = 0;
                if (!proc.ReadPointer(blockArr + static_cast<size_t>(bi) * 8, bp) ||
                    !ProcessMemory::IsValidUserAddress(bp)) continue;
                const int32_t slots = std::min(blockCap, count - blockStart);
                const size_t entsBytes = static_cast<size_t>(slots) * 8;
                const size_t compsBytes = static_cast<size_t>(slots) * static_cast<size_t>(stride);
                size_t off = static_cast<size_t>(blockOffset);
                if (off < entsBytes || off > entsBytes + 4096 || off + compsBytes > 262144) off = entsBytes;
                std::vector<uint8_t> raw(off + compsBytes);
                if (!proc.ReadBytes(bp, raw.data(), raw.size())) continue;
                for (int32_t k = 0; k < slots; ++k) {
                    int32_t ei = 0;
                    std::memcpy(&ei, raw.data() + static_cast<size_t>(k) * 8, 4);
                    if (ei < 0 || ei >= cap) continue;
                    fn(ei, raw.data() + off + static_cast<size_t>(k) * static_cast<size_t>(stride), stride);
                }
            }
        };

        std::vector<uint8_t> mContainer(cap, 0), mLoot(cap, 0), mInteract(cap, 0),
                              mRespawn(cap, 0), mLocalTransform(cap, 0),
                              lootNonEmpty(cap, 0), hasTransform(cap, 0);
        std::vector<float> chestX(cap, 0.0f), chestZ(cap, 0.0f);

        scan(cidContainer, [&](int32_t ei, const uint8_t*, int32_t) { mContainer[ei] = 1; });
        scan(cidInteract,      [&](int32_t ei, const uint8_t*, int32_t) { mInteract[ei] = 1; });
        scan(cidRespawn,       [&](int32_t ei, const uint8_t*, int32_t) { mRespawn[ei] = 1; });
        scan(cidLocalTransform,[&](int32_t ei, const uint8_t*, int32_t) { mLocalTransform[ei] = 1; });
        scan(cidLoot, [&](int32_t ei, const uint8_t* p, int32_t stride) {
            mLoot[ei] = 1;
            for (int32_t b = 0; b < stride; ++b) {
                if (p[b] != 0) { lootNonEmpty[ei] = 1; break; }
            }
        });
        scan(cidTransform, [&](int32_t ei, const uint8_t* p, int32_t stride) {
            if (stride < 12) return;
            int32_t fp[3] = {};
            std::memcpy(fp, p, sizeof(fp));
            const float x = static_cast<float>(fp[0]) / 65536.0f;
            const float z = static_cast<float>(fp[2]) / 65536.0f;
            if (!std::isfinite(x) || !std::isfinite(z)) return;
            hasTransform[ei] = 1;
            chestX[ei] = x;
            chestZ[ei] = z;
        });

        for (int32_t ei = 0; ei < cap; ++ei) {
            if (!mContainer[ei] || !mLoot[ei] || !mInteract[ei] || !mRespawn[ei] ||
                !mLocalTransform[ei] || !hasTransform[ei]) continue;
            MapMarkerSnapshot mk{};
            mk.kind = MapMarkerKind::Chest;
            mk.x = chestX[ei];
            mk.z = chestZ[ei];
            mk.looted = lootNonEmpty[ei] ? false : true;
            mk.id = "portal.chest";
            cachedQuantumChests.push_back(std::move(mk));
        }
    }

    // Cold-start vendors / quest NPCs / quest targets. The in-game map marker
    // dictionary stays empty until the map is opened once; the Quantum NPC
    // entities are resident regardless. Match the NPC's attachment GUID
    // (NpcAttachmentComponent.+0x50 == MapMarkerData.TargetInstanceId) against
    // the static slim catalog and use the live Transform position. Read-only.
    void RefreshCatalogNpcs(const ProcessMemory& proc, const Il2CppResolver& il2cpp,
                            const OverlayWorldView& world) {
        cachedCatalogNpcs.clear();
        const uintptr_t vf = world.viewFrame;
        uintptr_t sh = 0, session = 0, game = 0, frames = 0, frame = 0;
        if (!ProcessMemory::IsValidUserAddress(vf) ||
            !proc.ReadPointer(vf + 0x1B0, sh) || !ProcessMemory::IsValidUserAddress(sh) ||
            !proc.ReadPointer(sh + 0x28, session) || !ProcessMemory::IsValidUserAddress(session) ||
            !proc.ReadPointer(session + 0x448, game) || !ProcessMemory::IsValidUserAddress(game) ||
            !proc.ReadPointer(game + 0x10, frames) || !ProcessMemory::IsValidUserAddress(frames) ||
            !proc.ReadPointer(frames + 0x10, frame) || !ProcessMemory::IsValidUserAddress(frame)) return;
        int32_t cap = 0, ssLen = 0;
        uintptr_t pSparse = 0;
        proc.Read<int32_t>(frame + 0x94, cap);
        proc.ReadPointer(frame + 0xC8, pSparse);
        proc.Read<int32_t>(frame + 0xD0, ssLen);
        if (!ProcessMemory::IsValidUserAddress(pSparse) || ssLen <= 0 || ssLen > 4096 ||
            cap <= 0 || cap > 20000) return;

        std::unordered_map<std::string, int32_t> nameToId;
        const uintptr_t ctid = FindClassOf(proc, il2cpp, "Quantum.Engine.dll", "Quantum", "ComponentTypeId");
        if (!ctid) return;
        il2cpp.ReadComponentTypeIds(proc, ctid, nameToId);
        const int32_t cidNpcAttach = FindComponentId(nameToId, "NpcAttachmentComponent");
        const int32_t cidTransform = FindComponentId(nameToId, "TransformComponent");
        if (cidNpcAttach <= 0 || cidTransform <= 0 ||
            cidNpcAttach >= ssLen || cidTransform >= ssLen) return;

        auto scan = [&](int32_t cid, const std::function<void(int32_t, const uint8_t*, int32_t)>& fn) {
            uint8_t s[0x60] = {};
            if (!proc.ReadBytes(pSparse + static_cast<size_t>(cid) * 0x60, s, sizeof(s))) return;
            int32_t compId = 0, stride = 0, blockCap = 0, blockOffset = 0;
            uintptr_t blockArr = 0;
            int32_t blockArrCount = 0, count = 0;
            std::memcpy(&compId, s + 0x00, 4);
            std::memcpy(&stride, s + 0x04, 4);
            std::memcpy(&blockCap, s + 0x0C, 4);
            std::memcpy(&blockOffset, s + 0x14, 4);
            std::memcpy(&blockArr, s + 0x38, 8);
            std::memcpy(&blockArrCount, s + 0x40, 4);
            std::memcpy(&count, s + 0x50, 4);
            if (compId != cid || stride <= 0 || stride > 8192 || blockCap <= 0 || blockCap > 1024 ||
                count <= 0 || count > 20000 || blockArrCount <= 0 || blockArrCount > 4096 ||
                !ProcessMemory::IsValidUserAddress(blockArr)) return;
            for (int32_t bi = 0; bi < blockArrCount; ++bi) {
                const int32_t blockStart = bi * blockCap;
                if (blockStart >= count) break;
                uintptr_t bp = 0;
                if (!proc.ReadPointer(blockArr + static_cast<size_t>(bi) * 8, bp) ||
                    !ProcessMemory::IsValidUserAddress(bp)) continue;
                const int32_t slots = std::min(blockCap, count - blockStart);
                const size_t entsBytes = static_cast<size_t>(slots) * 8;
                const size_t compsBytes = static_cast<size_t>(slots) * static_cast<size_t>(stride);
                size_t off = static_cast<size_t>(blockOffset);
                if (off < entsBytes || off > entsBytes + 4096 || off + compsBytes > 262144) off = entsBytes;
                std::vector<uint8_t> raw(off + compsBytes);
                if (!proc.ReadBytes(bp, raw.data(), raw.size())) continue;
                for (int32_t k = 0; k < slots; ++k) {
                    int32_t ei = 0;
                    std::memcpy(&ei, raw.data() + static_cast<size_t>(k) * 8, 4);
                    if (ei < 0 || ei >= cap) continue;
                    fn(ei, raw.data() + off + static_cast<size_t>(k) * static_cast<size_t>(stride), stride);
                }
            }
        };

        std::vector<uint8_t> hasGuid(cap, 0), hasTransform(cap, 0);
        std::vector<uint64_t> npcGuid(cap, 0);
        std::vector<float> npcX(cap, 0.0f), npcZ(cap, 0.0f);
        scan(cidNpcAttach, [&](int32_t ei, const uint8_t* p, int32_t stride) {
            if (stride < 0x58) return;
            uint64_t g = 0;
            std::memcpy(&g, p + 0x50, 8);
            if (g == 0) return;
            hasGuid[ei] = 1;
            npcGuid[ei] = g;
        });
        scan(cidTransform, [&](int32_t ei, const uint8_t* p, int32_t stride) {
            if (stride < 12) return;
            int32_t fp[3] = {};
            std::memcpy(fp, p, sizeof(fp));
            const float x = static_cast<float>(fp[0]) / 65536.0f;
            const float z = static_cast<float>(fp[2]) / 65536.0f;
            if (!std::isfinite(x) || !std::isfinite(z)) return;
            hasTransform[ei] = 1;
            npcX[ei] = x;
            npcZ[ei] = z;
        });

        for (int32_t ei = 0; ei < cap; ++ei) {
            if (!hasGuid[ei] || !hasTransform[ei]) continue;
            const SlimNpcCatalogEntry* entry = FindSlimNpcCatalogByGuid(npcGuid[ei]);
            if (!entry || entry->kind == MapMarkerKind::Unknown || !entry->id) continue;
            const float x = npcX[ei], z = npcZ[ei];
            if (x == 0.0f && z == 0.0f) continue;
            // The same NPC GUID can be carried by two nearby entities (map-matched
            // point + body). Merge entries of the same id within 3 m.
            bool dup = false;
            for (const auto& prev : cachedCatalogNpcs) {
                if (prev.id == entry->id &&
                    std::hypot(prev.x - x, prev.z - z) < 3.0f) {
                    dup = true;
                    break;
                }
            }
            if (dup) continue;
            MapMarkerSnapshot mk{};
            mk.kind = entry->kind;
            mk.x = x;
            mk.z = z;
            mk.id = entry->id;
            if (entry->nameEn) mk.nameEn = entry->nameEn;
            mk.nameZh = mk.nameEn;
            cachedCatalogNpcs.push_back(std::move(mk));
        }
    }

};

OverlayReader& Instance() {
    static OverlayReader reader;
    return reader;
}

} // namespace

void ResetOverlayReader() {
    Instance().Reset();
}

void ReadOverlayState(const ProcessMemory& proc, const Il2CppResolver& il2cpp,
                      const OverlayWorldView& world, SlimOverlayState& out) {
    OverlayReader& r = Instance();
    out.playerMenuOpen = r.ReadPlayerMenuOpen(proc, il2cpp, world);
    out.cinematicPlaying = r.ReadCinematicPlaying(proc, il2cpp, world);
    out.loadingScreen = r.ReadLoadingScreenActive(proc, il2cpp, world);
    if (out.loadingScreen) {
        g_loadingActive.store(true, std::memory_order_relaxed);
    } else if (g_loadingActive.exchange(false, std::memory_order_relaxed)) {
        g_loadingEndTick.store(GetTickCount64(), std::memory_order_relaxed);
    }
    const ULONGLONG nowMs = GetTickCount64();
    // Skip the heavy ECS scans while the game is loading a new area: the
    // overlay is hidden then, and avoiding thousands of cross-process reads
    // during scene teardown keeps the tool out of the game's way.
    if (!out.loadingScreen &&
        (r.lastMapMarkerScanMs == 0 || nowMs - r.lastMapMarkerScanMs >= 900)) {
        r.lastMapMarkerScanMs = nowMs;
        r.RefreshMapMarkers(proc, il2cpp);
        r.RefreshQuantumChests(proc, il2cpp, world);
        r.RefreshCatalogNpcs(proc, il2cpp, world);
        auto merged = std::make_shared<std::vector<MapMarkerSnapshot>>();
        if (r.cachedUiMarkers && !r.cachedUiMarkers->empty()) {
            *merged = *r.cachedUiMarkers;
        } else {
            // UI dictionary not populated yet (map never opened this session):
            // fall back to the static GUID catalog matched against resident ECS NPCs.
            *merged = r.cachedCatalogNpcs;
        }
        for (const auto& chest : r.cachedQuantumChests) merged->push_back(chest);
        r.cachedMapMarkers = merged;
        ++r.mapMarkersRevision;
    }
    out.mapMarkers = r.cachedMapMarkers;
    out.mapMarkersRevision = r.mapMarkersRevision;
}

bool IsLoadingScreenActive() {
    return g_loadingActive.load(std::memory_order_relaxed);
}

bool IsSlimWriteDeferred() {
    if (g_loadingActive.load(std::memory_order_relaxed)) return true;
    const uint64_t ended = g_loadingEndTick.load(std::memory_order_relaxed);
    return ended != 0 && GetTickCount64() - ended < kSlimWriteGraceMs;
}

} // namespace nrfw::slim
