#include "features/deconstruction/net/deconstruction_service.h"

#include "items/item_creation_rules.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/item_instance_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include "world/gathering/gathering.h"

#include <spdlog/spdlog.h>

#include <exception>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace aoc::net {

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::CharacterGuidCodec;
using aoc::protocol::emit::DeconstructionCodec;
using aoc::protocol::emit::DeconstructionError;
using aoc::protocol::emit::DeconstructRequest;
using aoc::protocol::emit::ItemInstanceCodec;
using aoc::protocol::emit::PlainItemWireState;

namespace {

// The client's names of EDeconstructionError (client type layout), by value, for the log.
constexpr const char* kErrorNames[] = {
    "None",
    "DeconstructionConsumableMissingOrMoved",
    "TargetItemMissingOrMoved",
    "InvalidConsumable",
    "InvalidTargetItem",
    "StorageError",
    "InsufficientCertification",
    "CharacterDataError",
    "ContextError",
    "InsufficientInventorySpace",
    "TradeInProgress",
    "FailedToRemoveConsumable",
    "FailedToRemoveTargetItem",
    "FailedToAwardItem",
    "TargetIsConsumable",
    "ItemNotDeconstructable",
    "RewardError",
    "PlayerBackpackNotFound",
    "DeconstructionDisabled",
    "ItemDataError",
    "TargetItemDisabled",
    "DeconstructionConsumableDisabled",
};
static_assert(std::size(kErrorNames) == static_cast<size_t>(DeconstructionError::DeconstructionConsumableDisabled) + 1,
              "one name for every EDeconstructionError");

const char* name_of(DeconstructionError error) {
    const auto value = static_cast<size_t>(error);
    return value < std::size(kErrorNames) ? kErrorNames[value] : "?";
}

int number_of(DeconstructionError error) {
    return static_cast<int>(error);
}

DeconstructionService::Decision refusal(DeconstructionError answer, DeconstructionError checked) {
    DeconstructionService::Decision out;
    out.answer = answer;
    out.checked = checked;
    return out;
}

// What the backpack holds in the slot the client names; nothing for an empty slot and for one that cannot exist.
const aoc::items::ItemInstance* backpack_item(const aoc::items::InventorySnapshot& inventory, int32_t slot) {
    if (slot < 0) return nullptr;
    const auto found = inventory.backpack.find(static_cast<uint32_t>(slot));
    return found == inventory.backpack.end() ? nullptr : &found->second;
}

// "The one the client named" (retail protocol-ref, docs/item-deconstruction.md, "The request, step by step", 3): the same Guid
// and the same Quality, EnchantmentLevel and TemperingValue as the instance held. The Guid is compared as its four words, so
// the case of a hex digit does not matter, and an id that is not a 32-digit guid names nothing (GameServer::same_item_guid
// passes any id of another length). An instance without creation state has no quality to compare, only its guid; the tests
// after this one refuse such an item for the reason that is theirs. An instance WITH a creation state that the codec refuses
// (ItemCreationState::validate throws) is none the client could have been shown, and names nothing.
bool names(const std::optional<PlainItemWireState>& named, const aoc::items::ItemInstance& held) {
    if (!named) return false;
    const auto wanted = CharacterGuidCodec::parse(named->instance.id);
    const auto owned = CharacterGuidCodec::parse(held.id);
    if (!wanted || !owned || *wanted != *owned) return false;
    if (!held.creation) return true;
    try {
        const auto told = ItemInstanceCodec::from_owned(held);
        return named->quality == told.quality && named->enchantment == told.enchantment && named->tempering == told.tempering;
    } catch (const std::invalid_argument&) {
        return false;
    }
}

// The leveling type the recipe's profession experience goes to (its XP entry of EExperienceContextType::Profession): the
// profession whose certification the recipe asks for.
std::optional<uint64_t> profession_of(const aoc::world::CraftingRecipe& recipe) {
    for (const auto& entry : recipe.xp)
        if (entry.type == aoc::world::kExperienceContextProfession) return entry.leveling_type;
    return std::nullopt;
}

// The request's own bits from its first, byte-aligned, for the log: what a 462 this server cannot read looks like is the only
// capture of the layout there will be until one exists (docs/item-deconstruction.md, "Sources and their standing").
std::string payload_hex(const uint8_t* data, size_t end_bit, size_t pos) {
    if (!data || end_bit <= pos) return std::string();
    BunchWriter copy;
    copy.write_bit_range(data, pos, end_bit - pos);
    return ::ue5::hex_dump(copy.data(), copy.byte_size(), 512);
}

}  // namespace

DeconstructionService::Decision DeconstructionService::decide(const std::string& client_key, const DeconstructRequest& asked,
                                                              const aoc::items::InventorySnapshot& inventory) {
    // The kit, read from the backpack by its slot (the core, protocol-ref, step 2): 3 for an empty slot, for another item than
    // the one the client named, for an instance that is invalid (here: one without creation state) and for an item whose
    // record has no deconstruction-consumable definition (here: one that is not a kit of the catalog).
    const auto* kit = backpack_item(inventory, asked.kit_slot);
    const auto* kit_definition = kit ? catalog_.kit(kit->variant.item_id) : nullptr;
    if (!kit || !names(asked.kit, *kit) || !kit->creation || !kit_definition)
        return refusal(DeconstructionError::InvalidConsumable, DeconstructionError::InvalidConsumable);
    // The gear, read the same way (step 3): 4 for an empty slot or another item. Both slots index the backpack; worn gear has
    // to be taken off first.
    const auto* target = backpack_item(inventory, asked.target_slot);
    if (!target || !names(asked.target, *target))
        return refusal(DeconstructionError::InvalidTargetItem, DeconstructionError::InvalidTargetItem);

    // CanDeconstructItem (step 4, protocol-ref), every refusal of which the core answers 15 (protocol-ref). Its tests, numbered
    // as the document's table has them ("The check"), with the code each gives, which only the log gets.
    constexpr auto kAnswer = DeconstructionError::ItemNotDeconstructable;
    // Not made, because nothing here can fail them: 1 (the client's feature byte, 18: the feature is on), 2 and 3 (a
    // Blacklisted item record, 20 and 21: none of the 10,568 is), 7 (no expression context, 8) and 13 (no artisan
    // component, 7).
    // 4: the kit's slot and the gear's are one.
    if (asked.kit_slot == asked.target_slot) return refusal(kAnswer, DeconstructionError::TargetIsConsumable);
    // 6: a trade is open, the player's trade flag is set (10). Answered 15 like any refusal of the check, the 10 in the
    // log alone. It comes once the kit and the gear have resolved above, after test 4 and before test 9
    // (docs/item-deconstruction.md:626-640, docs/player-trade.md:3254-3265).
    if (sink_.trade_in_progress(client_key)) return refusal(kAnswer, DeconstructionError::TradeInProgress);
    // 8, the kit instance is invalid (1): refused above, as the core's step 2 has it. 9: the gear's is.
    if (!target->creation) return refusal(kAnswer, DeconstructionError::TargetItemMissingOrMoved);
    // 10, the kit's record has no DeconstructItem archetype or definition (3): refused above. 11: the gear's record is not
    // Deconstructable.
    const auto* gear = catalog_.item(target->variant.item_id);
    if (!gear) return refusal(kAnswer, DeconstructionError::ItemNotDeconstructable);
    // 12: the record names no DeconstructionRecipeId.
    if (!gear->recipe) return refusal(kAnswer, DeconstructionError::InvalidTargetItem);
    // 14 and 15 both read the recipe; one this server does not hold is 15 failing (GetDeconstructionReturnedItems says no).
    const auto* recipe = sink_.recipe(gear->recipe);
    if (!recipe) return refusal(kAnswer, DeconstructionError::RewardError);
    // 14: the record asks for the crafting certification and the character's tier in the recipe's profession is below the
    // recipe's. A recipe with no profession experience names no profession to hold one in: only a requirement of tier 0
    // passes. The character is the inventory's owner: a trainer promotes one character, not the server.
    if (gear->requires_certification) {
        const auto profession = profession_of(*recipe);
        const int held = profession ? sink_.held_certification_tier(inventory.owner_id, *profession) : 0;
        if (held < recipe->certification_tier) return refusal(kAnswer, DeconstructionError::InsufficientCertification);
    }
    // 15: GetDeconstructionReturnedItems, which here is the yield. It throws for a target or a primary ingredient the item
    // definitions do not know, which this server reads as the check's test 16, an invalid entry of the room list (19, the
    // code `store` logs for a reward that cannot be made; deconstruction_rewards.h). It is the first thing to draw from the
    // dice, and a throw gives back what it drew.
    // 16 and 17, the room list is invalid or does not fit (19 and 9): both are made in `store`, which builds every reward
    // before anything is stored (one that cannot be made is answered 15 and logs 19) and then places them for real (9 when
    // they do not fit whole).
    Decision out;
    const auto dice_before = dice_;
    try {
        out.yield = aoc::world::deconstruction_yield(catalog_, *kit_definition, *gear, *recipe, target->variant.item_id,
                                                     target->creation->quality, definitions_, dice_);
    } catch (const std::invalid_argument&) {
        dice_ = dice_before;
        return refusal(kAnswer, DeconstructionError::ItemDataError);
    }
    out.kit_item = kit->variant.item_id;
    out.target_item = target->variant.item_id;
    // One kit is removed (the core's step 9, quantity 1), and the gear.
    out.takes = {{kit->id, 1}, {target->id, 1}};
    return out;
}

void DeconstructionService::request(const std::string& client_key, const uint8_t* data, size_t end_bit, size_t pos) {
    try {
        const auto asked = DeconstructionCodec::read_request(data, end_bit, pos);
        if (!asked) {
            // No answer: the layout of a 462 is derived, never captured, and a client that sent one this server cannot read
            // is better told nothing than something wrong. The hex is what turns the first live one into a fixture.
            spdlog::warn("[Deconstruction] {}'s ServerDeconstructItem (462) could not be read ({} bits from bit {}); not answered: {}",
                         client_key, end_bit > pos ? end_bit - pos : 0, pos, payload_hex(data, end_bit, pos));
            return;
        }
        // The core's step 1: no character is 7, no backpack to read is 5.
        const auto player = sink_.player(client_key);
        if (!player) {
            spdlog::info("[Deconstruction] {} has no character; answered 7 ({})", client_key,
                         name_of(DeconstructionError::CharacterDataError));
            reply(client_key, DeconstructionError::CharacterDataError);
            return;
        }
        std::optional<aoc::items::InventorySnapshot> carried;
        try {
            carried = sink_.inventory(player->id);
            if (!carried) spdlog::warn("[Deconstruction] The store holds no inventory for {}", player->name);
        } catch (const std::exception& ex) {
            spdlog::warn("[Deconstruction] What {} carries could not be read: {}", player->name, ex.what());
        }
        if (!carried) {
            spdlog::info("[Deconstruction] {}'s request answered 5 ({})", player->name, name_of(DeconstructionError::StorageError));
            reply(client_key, DeconstructionError::StorageError);
            return;
        }
        const auto decision = decide(client_key, *asked, *carried);
        if (decision.answer != DeconstructionError::None) {
            spdlog::info("[Deconstruction] {}'s request (kit in slot {}, gear in slot {}) is refused: answered {} ({}), checked {} ({})",
                         player->name, asked->kit_slot, asked->target_slot, number_of(decision.answer), name_of(decision.answer),
                         number_of(decision.checked), name_of(decision.checked));
            reply(client_key, decision.answer);
            return;
        }
        store(client_key, *player, decision);
    } catch (const std::exception& ex) {
        spdlog::error("[Deconstruction] {}'s request could not be handled: {}", client_key, ex.what());
    }
}

void DeconstructionService::store(const std::string& client_key, const IDeconstructionSink::Player& player,
                                  const Decision& decision) {
    // First everything that can fail for want of a reward that can be made, before anything is stored: each reward as the
    // yield gives it, one instance with its own id and the whole rounded quantity (the placement splits it over the cells, the
    // first stack keeps this id), the entry the 243 lists for it, and the item it acquires. One that cannot be made (its item
    // is unknown or has no creation policy, its creation state is refused) is retail's test 16, an invalid entry of the room
    // list: answered 15 like every refusal of the check, 19 in the log, and not 9, which tells the player there is no room.
    // The 243 that will report them is encoded here too, so nothing after the save can fail to answer.
    std::vector<aoc::items::ItemInstance> rewards;
    std::vector<uint64_t> acquired;
    BunchWriter answer;
    try {
        const aoc::items::ItemCreationRules rules(definitions_);
        const uint64_t now = sink_.now_ticks();
        std::vector<PlainItemWireState> listed;
        for (const auto& entry : decision.yield.items) {
            const auto creation = rules.create(entry.item_id, now, entry.quality);
            if (!creation) throw std::invalid_argument("A reward has no creation policy");
            rewards.push_back(aoc::items::ItemInstance{sink_.new_item_id(), {entry.item_id, 0}, creation, entry.quantity});
            listed.push_back(ItemInstanceCodec::from_owned(rewards.back()));
            acquired.push_back(entry.item_id);
        }
        answer = DeconstructionCodec::results(DeconstructionError::None, listed);
    } catch (const std::exception& ex) {
        constexpr auto kAnswer = DeconstructionError::ItemNotDeconstructable;
        constexpr auto kChecked = DeconstructionError::ItemDataError;
        spdlog::info("[Deconstruction] {}'s gear and kit are kept, a reward cannot be made ({}): answered {} ({}), checked {} ({})",
                     player.name, ex.what(), number_of(kAnswer), name_of(kAnswer), number_of(kChecked), name_of(kChecked));
        reply(client_key, kAnswer);
        return;
    }
    // One save: the kit and the gear leave, the rewards come in (EquipmentService::grant_all, the kit and the gear its takes,
    // so the cells they empty are room). A list that does not fit whole stores nothing (NoRoom: the core's 9, which here keeps
    // the gear), and neither does a reward or a take the store refuses (invalid_argument, 9 as well) or a store that fails
    // (5). After it only the notes, the announcement and the 243 are left.
    aoc::items::EquipmentService::GrantAllResult stored;
    try {
        sink_.saving([&] {
            stored = equipment_.grant_all(player.id, player.class_name, backpack_capacity_, rewards,
                                          [this] { return sink_.new_item_id(); }, decision.takes);
        });
    } catch (const std::invalid_argument& ex) {
        spdlog::info("[Deconstruction] {}'s gear and kit are kept: {}; answered 9 ({})", player.name, ex.what(),
                     name_of(DeconstructionError::InsufficientInventorySpace));
        reply(client_key, DeconstructionError::InsufficientInventorySpace);
        return;
    } catch (const std::exception& ex) {
        spdlog::error("[Deconstruction] {}'s deconstruction could not be stored: {}; answered 5 ({})", player.name, ex.what(),
                      name_of(DeconstructionError::StorageError));
        reply(client_key, DeconstructionError::StorageError);
        return;
    }
    if (stored.status == aoc::items::EquipmentService::GrantAllResult::Status::NoRoom) {
        spdlog::info("[Deconstruction] {}'s gear and kit are kept: the rewards do not fit whole into the bags; answered 9 ({})",
                     player.name, name_of(DeconstructionError::InsufficientInventorySpace));
        reply(client_key, DeconstructionError::InsufficientInventorySpace);
        return;
    }
    for (const auto& note : decision.yield.notes) spdlog::warn("[Deconstruction] The bonus roll for {}: {}", player.name, note);
    spdlog::info("[Deconstruction] {} takes {:#x} apart with {:#x}: {} reward(s)", player.name, decision.target_item,
                 decision.kit_item, rewards.size());
    sink_.inventory_changed(client_key, stored.before, stored.inventory, acquired);
    sink_.rewards_made(client_key, decision.target_item, rewards);
    send(client_key, DeconstructionError::None, answer);
}

void DeconstructionService::reply(const std::string& client_key, DeconstructionError error) {
    send(client_key, error, DeconstructionCodec::results(error, {}));
}

void DeconstructionService::send(const std::string& client_key, DeconstructionError error, const BunchWriter& parameters) {
    if (!sink_.send_controller_rpc(client_key, DeconstructionCodec::kClientReportDeconstructionResults, parameters))
        spdlog::warn("[Deconstruction] The answer {} ({}) to {} was not sent", number_of(error), name_of(error), client_key);
}

}  // namespace aoc::net
