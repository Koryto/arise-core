#include "features/enchanting/net/enchanting_service.h"

#include <algorithm>
#include <exception>
#include <string>
#include <utility>
#include <fmt/format.h>
#include <spdlog/spdlog.h>

namespace aoc::enchanting {
namespace {

using BackpackEntry = std::pair<const uint32_t, aoc::items::ItemInstance>;

const BackpackEntry* find_backpack(const aoc::items::InventorySnapshot& inventory, const std::string& id) {
    const auto found = std::find_if(inventory.backpack.begin(), inventory.backpack.end(),
                                    [&](const auto& entry) { return entry.second.id == id; });
    return found == inventory.backpack.end() ? nullptr : &*found;
}

const char* refusal_name(EnchantRefusal refusal) {
    switch (refusal) {
    case EnchantRefusal::ItemNotEnchantable: return "item not enchantable";
    case EnchantRefusal::ItemBlacklisted: return "item blacklisted";
    case EnchantRefusal::ScrollInvalid: return "scroll invalid";
    case EnchantRefusal::ScrollBlacklisted: return "scroll blacklisted";
    case EnchantRefusal::CharmWithoutDef: return "charm without definition";
    case EnchantRefusal::CharmBlacklisted: return "charm blacklisted";
    case EnchantRefusal::ScrollGradeTooLow: return "scroll grade too low";
    case EnchantRefusal::AtMaxLevel: return "no next level";
    case EnchantRefusal::CharmGradeTooLow: return "charm grade too low";
    case EnchantRefusal::NoCost: return "cost lookup failed";
    }
    return "unknown refusal";
}

const char* result_name(EnchantmentResult result) {
    switch (result) {
    case EnchantmentResult::Failure: return "Failure";
    case EnchantmentResult::FailureBreak: return "FailureBreak";
    case EnchantmentResult::FailureLevelLoss: return "FailureLevelLoss";
    case EnchantmentResult::FailureLevelLossAll: return "FailureLevelLossAll";
    case EnchantmentResult::EnchantmentCanceled: return "EnchantmentCanceled";
    case EnchantmentResult::Success: return "Success";
    }
    return "unknown result";
}

}  // namespace

bool EnchantingService::on_item_used(const std::string& character, uint64_t item_id, const std::string& instance_id) {
    const auto* item = catalog_.item(item_id);
    if (!item || item->scroll_def == 0) return false;
    if (!sink_.send_controller_rpc(character, EnchantingRpcCodec::kClientOpenEnchantmentUI,
                                   EnchantingRpcCodec::open_enchantment_ui(instance_id)))
        spdlog::warn("[Enchanting] {} could not be sent 196", character);
    return true;
}

void EnchantingService::on_enchant_request(const std::string& character, const uint8_t* data,
                                            size_t bit_count, size_t pos) {
    spdlog::info("[Enchanting] 502 from {} has {} parameter bits", character, bit_count >= pos ? bit_count - pos : 0);
    EnchantItemRequest request;
    try {
        request = EnchantingRpcCodec::decode_enchant_item(data, bit_count, pos);
    } catch (const std::exception& ex) {
        spdlog::info("[Enchanting] {} refused: 502 could not be decoded ({})", character, ex.what());
        return;
    }
    attempt(character, request, true);
}

std::string EnchantingService::attempt(const std::string& character, const EnchantItemRequest& request,
                                       bool from_window) {
    // How the attempt ended: logged here, and handed back to the caller that tells a person.
    const auto ended = [&character](std::string line) {
        spdlog::info("[Enchanting] {} {}", character, line);
        return line;
    };
    // An attempt that does not roll still ends the window's: after its 502 the menu waits for a 176 and does not recover
    // from silence (live 2026-10-11, docs/enchanting.md section 10). So every refusal answers ENCHANTMENT_CANCELED with
    // no gain for the item asked about, where retail's body answers most refusals with nothing (section 4).
    const auto refused = [&](std::string line) {
        line = ended(std::move(line));
        if (!sink_.send_controller_rpc(character, EnchantingRpcCodec::kClientItemEnchantmentStatusResult,
                EnchantingRpcCodec::item_enchantment_status_result(request.item_id,
                    EnchantmentResult::EnchantmentCanceled, 0)))
            spdlog::warn("[Enchanting] {} could not be sent 176", character);
        return line;
    };
    // The window keeps its own copy of the scroll it chose, and its pre-check passes on that copy once the backpack no
    // longer holds the scroll (live 2026-10-11). The 196 with the zero guid empties that copy; the charm's copy has no
    // such message (docs/enchanting.md section 10). Only the window's own attempt sends it: a closed window would open
    // for the GM command's, and the command's scroll need not be the one the window chose.
    const auto let_go_of_scroll = [&] {
        return sink_.send_controller_rpc(character, EnchantingRpcCodec::kClientOpenEnchantmentUI,
                                         EnchantingRpcCodec::open_enchantment_ui(""));
    };
    // While the player's trade flag is set the attempt is refused first, before the item is read: the 176 with result 4 and
    // no text (docs/player-trade.md:3242-3249, docs/enchanting.md:431-442). The stock menu does not test the flag.
    if (sink_.trade_in_progress(character)) return refused("refused: trade in progress");
    std::optional<EnchantingInventory> inventory;
    try {
        inventory = sink_.inventory_snapshot(character);
    } catch (const std::exception& ex) {
        return refused(fmt::format("refused: backpack snapshot unavailable ({})", ex.what()));
    }
    if (!inventory) return refused("refused: no pawn or backpack snapshot");
    const auto* item = find_backpack(inventory->items, request.item_id);
    if (!item) return refused("refused: item not in backpack");
    const auto* scroll = find_backpack(inventory->items, request.scroll_id);
    if (!scroll) {
        auto line = refused("refused: scroll not in backpack");
        if (from_window && !let_go_of_scroll()) spdlog::warn("[Enchanting] {} could not be sent 196", character);
        return line;
    }
    const auto* charm = request.has_charm() ? find_backpack(inventory->items, request.charm_id) : nullptr;
    if (request.has_charm() && !charm)
        spdlog::info("[Enchanting] {} charm not in backpack: rolling without one", character);
    EnchantRequest values;
    values.item_id = item->second.variant.item_id;
    values.item_level = item->second.enchantment;
    values.item_quantity = item->second.quantity;
    values.scroll_id = scroll->second.variant.item_id;
    if (charm) {
        values.has_charm = true;
        values.charm_id = charm->second.variant.item_id;
    }
    auto found = rules_.lookup(values);
    if (found.refusal) {
        const char* key = message_key_for(*found.refusal);
        return refused(fmt::format("refused: {}{}{}", refusal_name(*found.refusal), key ? "; message key " : "",
                                   key ? key : ""));
    }
    if (charm) {
        if (!inventory->definitions) return refused("refused: charm rarity unavailable (no item definitions)");
        try {
            values.charm_rarity = inventory->definitions->rarity(values.charm_id,
                charm->second.creation ? charm->second.creation->quality : 0);
        } catch (const std::exception& ex) {
            return refused(fmt::format("refused: charm rarity unavailable ({})", ex.what()));
        }
        found = rules_.lookup(values);
    }
    std::optional<uint64_t> copper;
    try {
        copper = sink_.copper(character);
    } catch (const std::exception& ex) {
        return refused(fmt::format("refused: purse unavailable ({})", ex.what()));
    }
    if (!copper || static_cast<uint64_t>(found.lookup.cost) > *copper)
        return refused(fmt::format("refused: cost {} exceeds available copper{}", found.lookup.cost,
                                   copper ? "" : " (purse unavailable)"));
    const uint32_t roll = sink_.roll15();
    const uint32_t pick = sink_.roll15();
    const auto outcome = EnchantingRules::resolve(found.lookup, roll, pick);
    std::optional<EnchantingSave> saved;
    try {
        saved = sink_.save(character, found.lookup.cost, request.item_id, request.scroll_id,
                           charm ? std::optional(request.charm_id) : std::nullopt,
                           outcome.new_level, outcome.item_removed);
    } catch (const std::exception& ex) {
        spdlog::warn("[Enchanting] {} save failed: {}", character, ex.what());
    }
    if (!saved) {
        spdlog::warn("[Enchanting] {} refused: save failed", character);
        sink_.redeliver_purse_and_containers(character);
        return refused("save failed: nothing changed");
    }
    // How the roll went: the result, the item's level before and after (a broken item has no after), what it cost,
    // the chance it had and the roll it met.
    const std::string change = outcome.result == EnchantmentResult::FailureBreak
        ? std::string("the item is destroyed") : fmt::format("level {} -> {}", found.lookup.level, outcome.new_level);
    const std::string rolled = fmt::format("{}: {}, cost {} copper, chance {}, roll {}", result_name(outcome.result),
                                           change, found.lookup.cost, found.lookup.chance, EnchantingRules::roll(roll));
    bool sent = sink_.send_purse(character);
    if (sent) sent = sink_.send_stack_change(character, *saved, request.scroll_id);
    if (sent && charm) sent = sink_.send_stack_change(character, *saved, request.charm_id);
    if (sent && outcome.item_removed) sent = sink_.send_stack_change(character, *saved, request.item_id);
    if (sent && !outcome.item_removed) {
        ItemEnchantmentUpdate update;
        update.container = sink_.backpack_reference(character);
        update.container_slot = saved->item_slot;
        update.item_id = request.item_id;
        update.enchantment_level = outcome.new_level;
        sent = sink_.send_controller_rpc(character, EnchantingRpcCodec::kClientUpdateItemEnchantment,
                                          EnchantingRpcCodec::update_item_enchantment(update));
    }
    if (sent) sent = sink_.send_controller_rpc(character, EnchantingRpcCodec::kClientItemEnchantmentStatusResult,
        EnchantingRpcCodec::item_enchantment_status_result(request.item_id, outcome.result, outcome.gain));
    if (sent && from_window && !find_backpack(saved->after, request.scroll_id)) sent = let_go_of_scroll();
    if (!sent) {
        spdlog::warn("[Enchanting] {} result delivery failed; purse and containers queued again", character);
        sink_.redeliver_purse_and_containers(character);
        return ended(rolled + "; the answer could not be delivered, purse and containers are sent again");
    }
    return ended(rolled);
}

}  // namespace aoc::enchanting
