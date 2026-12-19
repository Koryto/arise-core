#pragma once
// ALootPile: the ground loot pile retail drops when a harvest's rolled items
// do not fit the harvester's bags (docs/gathering-wire.md "Loot piles across
// all captures", docs/open-defects.md "Gathering: the ground LootPile is
// parked"). Pure world logic -- no wire format here
// (protocol/emit/loot_pile_codec.h is the codec this feeds).
//
// Retail's own take flow is not evidenced by any capture
// (docs/gathering-wire.md "A take with full bags is in no capture") --
// `take` below is this server's own reading of the user's observation of
// retail (docs/open-defects.md, 2026-09-23): "the pile's loot window opens
// and lists the resource, but the resource cannot be taken while the bags
// are full." Whether the bags have room is a caller concern (equipment_service.h),
// not this class's -- `take` only checks that the slot/instance/owner named
// in the request actually match what is sitting in the pile, and that the
// requested quantity actually fits inside what the slot holds. A partial
// quantity decrements the slot in place, keeping the same instance id; a
// full quantity erases the slot exactly as before.
#include "items/inventory.h"
#include "items/item_definition_catalog.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace aoc::world {

// Whose a pile is to take from (loot_piles.kind, migration 134). Ordinary is a harvest's leftover pile: only the harvester takes from it (docs/gathering-wire.md "The
// willow pile"). Player is a killed player's ash pile: anyone may loot it (docs/player-death-ashes.md, R2, the project owner's rule of 2026-10-31).
enum class LootPileKind : uint8_t { Ordinary = 0, Player = 1 };

// One rolled item sitting in one pile slot: item id + variation, quantity
// and quality (the same fields `RolledItem` carries, gathering.h:520), plus
// the instance GUID it was minted with so a take request naming both a slot
// and an instance (docs/gathering-wire.md "ServerRequestLootStorageEvents")
// can be checked against the actual occupant, not just the slot number.
struct LootPileItem {
    items::ItemVariant variant;
    uint32_t quantity = 0;
    uint32_t quality = 0;
    std::string instance_id;
    // The real item a Player pile keeps whole (GUID, durability, creation state, crate origin, custom data and enchantment: loot_pile_items.item, migration 133), which
    // `grant_item` would mint afresh and retail's pile item does not (it keeps its Durability 33, captured_playerlootpile_payload_224_pkt72.meta.txt). Empty for a
    // freshly rolled leftover. `variant`, `quantity`, `quality` and `instance_id` above stay the pile's own reading of it (`from_instance` fills them); `quantity` is the
    // canonical count, and `take` keeps the instance's in step with it.
    std::optional<items::ItemInstance> instance = std::nullopt;

    // A pile item holding `item` whole. `quality` is the creation state's, 0 for an item that has none.
    static LootPileItem from_instance(items::ItemInstance item) {
        LootPileItem out;
        out.variant = item.variant;
        out.quantity = item.quantity;
        out.quality = item.creation ? item.creation->quality : 0;
        out.instance_id = item.id;
        out.instance = std::move(item);
        return out;
    }
};

// A ground loot pile: one harvester's own leftover items, one per slot, that
// did not fit their bags at harvest time.
class LootPile {
public:
    // How long an unclaimed pile survives before despawning.
    // ponytail: no capture ever runs a pile's lifetime out
    // (docs/gathering-wire.md "Q4, lifetime" -- every captured pile is
    // either taken or the capture ends first), so 300s is an unevidenced
    // placeholder, not a retail-measured value. Upgrade the day a capture
    // (or a live probe) shows one actually expire.
    // The live value is AOC_LOOT_PILE_SECONDS (config/dev_settings.h), which
    // defaults to this; it is emulator policy until then.
    static constexpr uint32_t kDefaultExpirySeconds = 300;

    // When a pile with `remaining_seconds` left at `now` despawns: a fresh
    // pile gets the whole configured lifetime, a pile read back after a
    // restart gets what its row still had (zero or less: already due).
    static std::chrono::steady_clock::time_point expires_at(std::chrono::steady_clock::time_point now,
                                                             double remaining_seconds) {
        return now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                         std::chrono::duration<double>(remaining_seconds));
    }
    // Whether a pile due at `expires_at` is gone by `now` (the due moment
    // itself counts: a pile lives exactly its lifetime, not a tick more).
    static bool expired(std::chrono::steady_clock::time_point expires_at, std::chrono::steady_clock::time_point now) {
        return now >= expires_at;
    }

    // `owner_name` is the owner's PlayerName a Player pile is drawn with (docs/gathering-wire.md:659-661); an ordinary pile has none. `owner_corrupted` is whether the owner
    // held a corruption tier above 0 when they died: the pile is drawn with bIsOwnerCorrupted for it (docs/gathering-wire.md:671, pkt 308 and pkt 72); an ordinary pile has none.
    LootPile(std::string owner_character_id, std::map<uint32_t, LootPileItem> items,
             LootPileKind kind = LootPileKind::Ordinary, std::string owner_name = {}, bool owner_corrupted = false)
        : owner_character_id_(std::move(owner_character_id)), items_(std::move(items)), kind_(kind),
          owner_name_(std::move(owner_name)), owner_corrupted_(owner_corrupted) {
        if (owner_character_id_.empty()) throw std::invalid_argument("LootPile needs an owner");
    }

    const std::string& owner_character_id() const { return owner_character_id_; }
    LootPileKind kind() const { return kind_; }
    const std::string& owner_name() const { return owner_name_; }
    bool owner_corrupted() const { return owner_corrupted_; }
    const std::map<uint32_t, LootPileItem>& items() const { return items_; }
    bool empty() const { return items_.empty(); }

    // ULootComponent.CosmeticData.TopRarity (h9, 4 bits): the highest
    // rarity among the pile's remaining items, the colour the ground pile
    // shows (docs/gathering-wire.md "Loot piles across all captures").
    // Returns 0 (Common) once the pile is empty. Retail's dedicated "nothing
    // left" sentinel (EItemRarity::cCount, 7,
    // captured_playerlootpile_emptied_pkt188.meta.txt) is an
    // APlayerLootPile property update this server never sends for our plain
    // ALootPile -- an emptying take destroys the pile instead
    // (docs/gathering-wire.md "Ground LootPile"), so nothing here needs it.
    uint8_t top_rarity(const items::ItemDefinitionCatalog& catalog) const;
    /// ULootComponent.CosmeticData.bHasEquipment (h10): whether any item in the pile is gear.
    bool has_equipment(const items::ItemDefinitionCatalog& catalog) const;

    // Removes and returns `quantity` of one item, refusing anything that
    // does not exactly match what is actually sitting in that slot: a
    // non-owner of an ordinary pile (docs/gathering-wire.md "The willow pile" -- the pile's IC
    // is IndividualInteractionOnly for the harvester alone, so nobody
    // else's request should reach this far, but the check belongs here too,
    // not only at the caller; a Player pile has no such check, anyone may loot it
    // -- docs/player-death-ashes.md, R2 -- but a taker with no id is refused
    // for both kinds), a slot with no item, a slot whose current
    // item has a different instance GUID (someone else already took it, or
    // the request is stale), or a slot already taken (the same check as "no
    // item", since a full-quantity `take` erases the slot). `quantity` must
    // be more than zero and no more than the slot holds; a quantity equal
    // to the slot's own erases the slot, a smaller one decrements it in
    // place (same slot, same instance id) and returns a copy holding only
    // the taken amount. A partial take of a Player pile's item copies its instance
    // id along (so does the remainder): a caller that grants the copy as an item of
    // its own mints it a new id, the remainder keeps the pile's.
    LootPileItem take(uint32_t slot, const std::string& instance_id, const std::string& taker_character_id,
                      uint32_t quantity);

private:
    std::string owner_character_id_;
    std::map<uint32_t, LootPileItem> items_;
    LootPileKind kind_ = LootPileKind::Ordinary;
    std::string owner_name_;
    bool owner_corrupted_ = false;
};
}
