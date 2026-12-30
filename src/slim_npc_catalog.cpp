// ============================================================================
// Slim-only static NPC marker catalog — see slim_npc_catalog.hpp.
// Captured read-only from the live Open Beta build (2026-12-30) via
// MapMarkerData.{LocalizedName.Id, TargetInstanceId} while the in-game map was
// open. Finley (0xFFFFFFFFE2370277) is intentionally omitted: the radar draws
// Finley from the engine's always-on snapshot (snap.finley), so the fallback
// must not add a second vendor marker for it.
// ============================================================================
#include "slim_npc_catalog.hpp"

namespace nrfw {
namespace {

constexpr SlimNpcCatalogEntry kSlimNpcCatalog[] = {
    { 0x000000002310D69AULL, MapMarkerKind::Npc, "activities.npc.grinnich.grinnich", L"Grinnich" },
    { 0xFFFFFFFFAA26773FULL, MapMarkerKind::Npc, "activities.npc.markos.markos", L"Markos" },
    { 0x000000004D21CC1EULL, MapMarkerKind::Npc, "activities.npc.eleanor.eleanor", L"Eleanor" },
    { 0x0000000069E19493ULL, MapMarkerKind::Vendor, "entities.npcs.friendly.vendors.sacramentVendors.filmore.name", L"Fillmore" },
    { 0x0000000033D1B085ULL, MapMarkerKind::Npc, "activities.npc.gordon.gordon", L"Gordon" },
    { 0x00000000103FB002ULL, MapMarkerKind::Npc, "activities.npc.caroline.caroline", L"Caroline" },
    { 0x00000000473235ACULL, MapMarkerKind::Quest, "entities.npcs.friendly.quest.rootsThatBindNPCs.marinVillagers.trello.name", L"Trelo" },
    { 0x000000002396ACDDULL, MapMarkerKind::Quest, "entities.npcs.friendly.quest.rootsThatBindNPCs.marinVillagers.dolan.name", L"Dolan" },
    { 0xFFFFFFFFD0CF4F4EULL, MapMarkerKind::Quest, "entities.npcs.friendly.quest.rootsThatBindNPCs.marinVillagers.cyrielView.Cyriel", L"Cyriel" },
    { 0x0000000055F142B6ULL, MapMarkerKind::Quest, "quests.spilledBlood.spilledBloodStep100GetFirstInjection.questTitle", L"Spilled Blood" },
};

} // namespace

const SlimNpcCatalogEntry* GetSlimNpcCatalog(size_t* outCount) noexcept {
    if (outCount) {
        *outCount = sizeof(kSlimNpcCatalog) / sizeof(kSlimNpcCatalog[0]);
    }
    return kSlimNpcCatalog;
}

const SlimNpcCatalogEntry* FindSlimNpcCatalogByGuid(uint64_t targetGuid) noexcept {
    if (targetGuid == 0) {
        return nullptr;
    }
    for (const auto& entry : kSlimNpcCatalog) {
        if (entry.targetGuid == targetGuid) {
            return &entry;
        }
    }
    return nullptr;
}

} // namespace nrfw
