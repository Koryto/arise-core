// "Equip a Tool" (the crafting tutorials 1440-1443's ToolEquipped
// objective): when a gathering tool counts as put on (items/gathering_
// tools.h), and that both ways a tool goes on ask it. The right-click way,
// ServerActivateItem, never did: live 2026-10-01 kenwaysmage right-clicked
// all five FTUE tools on and Buckle Down (1442) stayed at 0/1. GameServer
// needs a database to construct, so its two call sites are read from source,
// as test_weapon_set_policy reads its own; test_equipment_service shows a
// right-click activation itself producing a put-on.
// The reconcile of a tool worn before the quest started is driven for real in test_combat_delivery
// (group story_tool_worn).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "items/gathering_tools.h"

#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

using aoc::items::EquipSlot;
using aoc::items::gathering_tool_put_on;
using aoc::items::InventorySnapshot;
using aoc::items::ItemInstance;

namespace {

std::string read_source(const std::string& relative) {
    std::ifstream file(std::string(AOC_REPO_ROOT) + "/" + relative, std::ios::binary);
    assert(file.good());
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

std::string_view between(std::string_view source, std::string_view begin, std::string_view end) {
    const auto from = source.find(begin);
    assert(from != std::string_view::npos);
    const auto to = source.find(end, from + begin.size());
    assert(to != std::string_view::npos);
    return source.substr(from, to - from);
}

bool has(std::string_view text, std::string_view what) { return text.find(what) != std::string_view::npos; }

// Gear_Artisan_Mining_Tool_Pickaxe_T1_Rare_FTUE and the starter's own.
constexpr uint64_t kFtuePickaxe = 0x5429e9319c92002aULL, kStarterPickaxe = 0x5429e92b1b6f0143ULL;
ItemInstance item(const char* id, uint64_t item_id) { return ItemInstance{id, {item_id, 0}}; }

}  // namespace

int main() {
    // ---- What counts ---------------------------------------------------------
    {
        InventorySnapshot bare;
        // Into an empty tool slot: each of the five.
        for (const auto slot : aoc::items::kGatheringToolSlots) {
            auto worn = bare;
            worn.equipment[slot] = item("00000000000000000000000000000001", kFtuePickaxe);
            assert(gathering_tool_put_on(bare, worn));
            // Taken off again is not.
            assert(!gathering_tool_put_on(worn, bare));
            // Nor is nothing changing.
            assert(!gathering_tool_put_on(worn, worn));
        }
        assert(aoc::items::kGatheringToolSlots.size() == 5);
        assert(static_cast<int>(EquipSlot::Pickaxe) == 26 && static_cast<int>(EquipSlot::Axe) == 29 &&
               static_cast<int>(EquipSlot::Sickle) == 33 && static_cast<int>(EquipSlot::FishingRod) == 35 &&
               static_cast<int>(EquipSlot::HuntingBow) == 38);

        // In place of another tool: the live case -- the starter's pickaxe
        // worn, the FTUE one right-clicked on over it.
        InventorySnapshot starter;
        starter.equipment[EquipSlot::Pickaxe] = item("00000000000000000000000000000002", kStarterPickaxe);
        auto ftue = starter;
        ftue.equipment[EquipSlot::Pickaxe] = item("97d73365000000000000000000000000", kFtuePickaxe);
        assert(gathering_tool_put_on(starter, ftue));
        // And back again: a swap the other way is a tool put on too.
        assert(gathering_tool_put_on(ftue, starter));

        // A change to any other slot is not, a worn tool or not.
        auto chest = starter;
        chest.equipment[EquipSlot::Chest] = item("00000000000000000000000000000003", 0x5429e50c59040156ULL);
        assert(!gathering_tool_put_on(starter, chest));
        InventorySnapshot bare_chest;
        bare_chest.equipment[EquipSlot::Chest] = chest.equipment[EquipSlot::Chest];
        // A tool already worn (the quest started after it went on) is told apart from bare hands.
        assert(aoc::items::gathering_tool_worn(starter) && !aoc::items::gathering_tool_worn(InventorySnapshot{}));
        assert(!aoc::items::gathering_tool_worn(bare_chest));
        std::printf("  [ok] a tool into an empty slot or over another counts; off, unchanged or elsewhere does not\n");
    }

    // ---- Both ways a tool goes on ask it ----------------------------------
    {
        const auto inventory = read_source("src/features/inventory/net/game_server_inventory.cpp");
        const auto quests = read_source("src/net/game_server/story_quests.cpp");
        // The right-click: once the activation is applied and sent.
        const auto activation = between(inventory, "void GameServer::handle_item_activation(", "} catch (const std::exception& ex)");
        assert(has(activation, "story_tool_put_on(cs, client_key, result.previous, result.inventory);"));
        assert(activation.find("send_storage_change(") < activation.find("story_tool_put_on("));
        // The drag.
        const auto storage = between(inventory, "void GameServer::handle_storage_event(", "spdlog::error(\"[StorageEvent] Applying the change");
        assert(has(storage, "story_tool_put_on(cs, client_key, applied->previous, applied->inventory);"));
        // And the one place that turns it into the quest's event.
        const auto put_on = between(quests, "void GameServer::story_tool_put_on(", "\n}");
        assert(has(put_on, "aoc::items::gathering_tool_put_on(before, after)"));
        assert(has(put_on, "story_event(cs, client_key, \"ToolEquipped\")"));
        std::printf("  [ok] the right-click and the drag both raise ToolEquipped\n");
    }

    std::printf("test_gathering_tools: ok\n");
    return 0;
}
