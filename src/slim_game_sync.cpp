// ============================================================================
// Slim-only: builds the game -> simulator sync payload (UTF-8 JSON).
// ============================================================================
#include "slim_game_sync.hpp"

#include <windows.h>

#include "class_catalog.hpp"
#include "item_catalog.hpp"

#include <algorithm>
#include <cstdio>

namespace nrfw::slim {
namespace {

std::string Utf8(const wchar_t* s) {
    if (!s || !*s) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), n - 1, nullptr, nullptr);
    return out;
}

std::string J(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
    }
    out.push_back('"');
    return out;
}

std::string ItemJson(const BagItemSnapshot& it) {
    const CatalogItem* ci = FindCatalogItemByGuid(it.itemGuid);
    std::string o = "{";
    o += "\"guid\":" + J(std::to_string(static_cast<long long>(it.itemGuid)));
    o += ",\"zh\":" + J(ci ? Utf8(ci->nameZh) : std::string());
    o += ",\"en\":" + J(ci ? Utf8(ci->nameEn) : std::string());
    o += ",\"cat\":" + std::to_string(ci ? static_cast<int>(ci->cat) : -1);
    o += ",\"rarity\":" + std::to_string(static_cast<int>(it.rarity));
    o += ",\"potential\":" + std::to_string(static_cast<int>(it.potentialGemSlots));
    o += ",\"extra\":" + std::to_string(static_cast<int>(it.extraGemSlots));
    o += ",\"fusion\":" + std::to_string(static_cast<int>(it.fusionLinks));
    // Actual socket count: Unique gear = 1 base + extraGemSlots; otherwise potentialGemSlots.
    int sockets = (ci && ci->isUnique) ? (1 + static_cast<int>(it.extraGemSlots))
                                       : static_cast<int>(it.potentialGemSlots);
    if (sockets <= 0) {
        for (int i = 0; i < static_cast<int>(kMaxItemGems); ++i) {
            if (it.gems[static_cast<size_t>(i)].gemGuid != 0) sockets = i + 1;
        }
    }
    sockets = std::clamp(sockets, 0, static_cast<int>(kMaxItemGems));
    o += ",\"sockets\":" + std::to_string(sockets);

    // Gems: socketed gem GUIDs resolved to catalog names (for name matching in the page).
    o += ",\"gems\":[";
    bool first = true;
    for (size_t i = 0; i < kMaxItemGems; ++i) {
        const int64_t gg = it.gems[i].gemGuid;
        if (gg == 0) continue;
        const CatalogItem* gi = FindCatalogItemByGuid(gg);
        if (!first) o += ",";
        first = false;
        o += "{\"guid\":" + J(std::to_string(static_cast<long long>(gg)));
        o += ",\"zh\":" + J(gi ? Utf8(gi->nameZh) : std::string());
        o += ",\"en\":" + J(gi ? Utf8(gi->nameEn) : std::string());
        o += ",\"dl\":" + std::to_string(gi ? static_cast<int>(gi->dropLevel) : 0) + "}";
    }
    o += "]";

    // Affixes / enchantments (GUID strings directly match the simulator's AFFIX_DB keys).
    o += ",\"affixes\":[";
    first = true;
    for (size_t i = 0; i < kMaxItemAffixes; ++i) {
        const int64_t ag = it.affixes[i].guid;
        if (ag == 0) continue;
        if (!first) o += ",";
        first = false;
        o += J(std::to_string(static_cast<long long>(ag)));
    }
    o += "]";

    // Weapon runes (unlocked, guid != 0).
    o += ",\"runes\":[";
    first = true;
    if (it.hasWeapon) {
        for (size_t i = 0; i < kMaxItemRunes; ++i) {
            const auto& rn = it.runes[i];
            if (rn.runeGuid == 0 || !rn.unlocked) continue;
            if (!first) o += ",";
            first = false;
            o += "{\"guid\":" + J(std::to_string(static_cast<long long>(rn.runeGuid))) + "}";
        }
    }
    o += "]";
    o += "}";
    return o;
}

std::string GuidArray(const int64_t* values, size_t count) {
    std::string out = "[";
    bool first = true;
    for (size_t i = 0; i < count; ++i) {
        if (values[i] == 0) continue;
        if (!first) out += ",";
        first = false;
        out += J(std::to_string(static_cast<long long>(values[i])));
    }
    out += "]";
    return out;
}

} // namespace

std::string BuildSimulatorSyncPayload(const LiveSnapshot& snap) {
    if (!snap.connected || !snap.inWorld) {
        return "{\"ok\":false,\"reason\":\"not_in_world\"}";
    }

    const BagItemSnapshot* byEquipSlot[36] = {};
    for (const auto& it : snap.bagItems) {
        if (!it.equipped) continue;
        if (it.equipSlotIndex < 0 || it.equipSlotIndex >= 36) continue;
        byEquipSlot[it.equipSlotIndex] = &it;
    }

    const int rhIdx = std::clamp(snap.activeHandIndex, 0, 2);
    int lhIdx = snap.activeOffhandIndex;
    if (lhIdx < 0 || lhIdx > 2) lhIdx = rhIdx;

    auto itemAt = [&](int slot) -> std::string {
        const BagItemSnapshot* it = byEquipSlot[slot];
        return it ? ItemJson(*it) : std::string("null");
    };

    const trainer::ClassCatalogEntry* cls = nullptr;
    for (const auto& e : trainer::kPlayableClasses) {
        if (e.classId == snap.activeClassId) {
            cls = &e;
            break;
        }
    }

    std::string o = "{\"ok\":true";
    o += ",\"classId\":" + std::to_string(snap.activeClassId);
    o += ",\"classEn\":" + J(cls ? Utf8(cls->nameEn) : std::string());
    o += ",\"classZh\":" + J(cls ? Utf8(cls->nameZh) : std::string());
    o += ",\"activeHand\":" + std::to_string(rhIdx);
    o += ",\"activeOffhand\":" + std::to_string(lhIdx);

    // Equipment slot mapping (Quantum.EquipmentSlot):
    // 0 Helm, 1 Body, 2 Pants, 3 Gloves, 9..11 RightHand, 5..7 LeftHand, 12..14 Ring.
    o += ",\"gear\":{";
    o += "\"head\":" + itemAt(0);
    o += ",\"chest\":" + itemAt(1);
    o += ",\"legs\":" + itemAt(2);
    o += ",\"hands\":" + itemAt(3);
    o += ",\"weapon\":" + itemAt(9 + rhIdx);
    o += ",\"offhand\":" + itemAt(5 + lhIdx);
    o += ",\"rings\":[" + itemAt(12) + "," + itemAt(13) + "," + itemAt(14) + "]";
    o += "}";

    o += ",\"utilityRunes\":" + GuidArray(snap.utilityRunes.data(), snap.utilityRunes.size());
    o += ",\"classTraits\":" + GuidArray(snap.classTraits.data(), snap.classTraits.size());
    o += ",\"cores\":" + GuidArray(snap.equippedCores.data(), snap.equippedCores.size());
    o += "}";
    return o;
}

} // namespace nrfw::slim
