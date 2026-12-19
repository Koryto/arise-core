// LootPile (src/world/loot_pile.h): the ground pile a harvest's leftover
// items sit in when they do not fit the harvester's bags
// (docs/gathering-wire.md "Loot piles across all captures").
#include "items/item_definition_catalog.h"
#include "world/loot_pile.h"
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <nlohmann/json.hpp>

using namespace aoc::world;
using namespace aoc::items;

template <class F> static void rejects(F f) {
    bool rejected = false;
    try { f(); } catch (const std::invalid_argument&) { rejected = true; }
    assert(rejected);
}

int main() {
    // Two item definitions with fixed (quality-independent) rarities, so
    // top_rarity() can be checked without a real quality curve: 0x1 is
    // Common, 0x2 is Rare.
    const nlohmann::json document = nlohmann::json::parse(R"({
        "items": [
            {"item_id":"0x1","default_quality":1,"rarity_min":0,"rarity_max":0,"stats":[]},
            {"item_id":"0x2","default_quality":1,"rarity_min":2,"rarity_max":2,"stats":[]}
        ]
    })");
    const auto items = ItemDefinitionCatalog::from_json(document);

    // A fresh pile with an owner but no items needs no items: empty() true,
    // top_rarity() the Common default.
    {
        LootPile empty("owner-guid", {});
        assert(empty.empty());
        assert(empty.top_rarity(items) == 0);
    }

    rejects([&] { LootPile bad("", {}); }); // no owner

    LootPile pile("owner-guid", {
        {0, LootPileItem{{0x1, 0}, 5, 1, "inst-common"}},
        {1, LootPileItem{{0x2, 0}, 3, 1, "inst-rare"}},
    });
    assert(!pile.empty());
    assert(pile.items().size() == 2);
    // Common (0) and Rare (2): the pile shows the highest of the two.
    assert(pile.top_rarity(items) == 2);

    // A non-owner never gets anything, regardless of how well the rest of
    // the request matches.
    rejects([&] { pile.take(0, "inst-common", "someone-else", 5); });
    // Right owner, wrong slot.
    rejects([&] { pile.take(9, "inst-common", "owner-guid", 5); });
    // Right owner, right slot, stale/wrong instance GUID.
    rejects([&] { pile.take(0, "not-the-instance", "owner-guid", 5); });
    // An empty taker id is never a valid owner match, even against an empty
    // owner_character_id (which the constructor already refuses to create).
    rejects([&] { pile.take(0, "inst-common", "", 5); });

    const auto taken = pile.take(0, "inst-common", "owner-guid", 5);
    assert(taken.variant.item_id == 0x1 && taken.quantity == 5 && taken.instance_id == "inst-common");
    assert(pile.items().size() == 1);
    assert(!pile.empty());
    // Highest rarity left is now the Rare item alone.
    assert(pile.top_rarity(items) == 2);

    // The same slot cannot be taken twice.
    rejects([&] { pile.take(0, "inst-common", "owner-guid", 5); });

    const auto taken2 = pile.take(1, "inst-rare", "owner-guid", 3);
    assert(taken2.variant.item_id == 0x2);
    assert(pile.empty());
    assert(pile.items().empty());
    assert(pile.top_rarity(items) == 0); // nothing left: the Common default

    assert(LootPile::kDefaultExpirySeconds == 300);

    // An item id the catalog does not carry -- a stale export, a typo in a
    // GM spawn, or a restored row from a database older than the current
    // catalog -- makes `top_rarity` throw rather than silently pick a
    // rarity. That is deliberate here (rejects() below); the fallback to
    // Common lives one level up, at the call site that cannot afford to
    // propagate it: `pile_top_rarity` in loot_piles.inl catches this and
    // logs once per pile instead of taking the combat loop down with it
    // (review of MR !30, finding 2).
    LootPile unknown_item("owner-guid", {
        {0, LootPileItem{{0x99, 0}, 1, 1, "inst-unknown"}},
    });
    rejects([&] { unknown_item.top_rarity(items); });

    // A quantity smaller than the slot's own decrements it in place --
    // same slot, same instance id -- and returns a copy holding only the
    // taken amount.
    {
        LootPile partial("owner-guid", {
            {0, LootPileItem{{0x1, 0}, 5, 1, "inst-partial"}},
        });
        const auto sliver = partial.take(0, "inst-partial", "owner-guid", 3);
        assert(sliver.quantity == 3 && sliver.instance_id == "inst-partial");
        assert(!partial.empty());
        assert(partial.items().size() == 1);
        const auto& remaining = partial.items().at(0);
        assert(remaining.quantity == 2 && remaining.instance_id == "inst-partial");

        // Taking exactly what is left erases the slot, same as a full take.
        const auto rest = partial.take(0, "inst-partial", "owner-guid", 2);
        assert(rest.quantity == 2 && rest.instance_id == "inst-partial");
        assert(partial.empty());
    }

    // quantity must be more than zero and no more than what the slot holds.
    {
        LootPile bounds("owner-guid", {
            {0, LootPileItem{{0x1, 0}, 5, 1, "inst-bounds"}},
        });
        rejects([&] { bounds.take(0, "inst-bounds", "owner-guid", 0); });
        rejects([&] { bounds.take(0, "inst-bounds", "owner-guid", 6); });
        // Both rejections left the slot untouched.
        assert(bounds.items().at(0).quantity == 5);
    }

    // A pile's kind says whose it is to take (docs/player-death-ashes.md, R2): an ordinary pile refuses anyone but its owner, a Player's pile (a killed
    // player's ash pile) is anyone's. Ordinary is the default kind, as it is for every pile written before migration 133.
    {
        const auto fresh = [&](LootPileKind kind) {
            return LootPile("owner-guid", {{0, LootPileItem{{0x1, 0}, 5, 1, "inst-ash"}}}, kind, kind == LootPileKind::Player ? "Ashen" : "");
        };
        const LootPile by_default("owner-guid", {{0, LootPileItem{{0x1, 0}, 5, 1, "inst-ash"}}});
        assert(by_default.kind() == LootPileKind::Ordinary && by_default.owner_name().empty());
        auto ordinary = fresh(LootPileKind::Ordinary);
        rejects([&] { ordinary.take(0, "inst-ash", "someone-else", 5); });
        assert(ordinary.items().size() == 1 && ordinary.items().at(0).quantity == 5);

        auto ash = fresh(LootPileKind::Player);
        assert(ash.kind() == LootPileKind::Player && ash.owner_name() == "Ashen" && ash.owner_character_id() == "owner-guid");
        // Not the owner's alone, and the owner may take from it too; a taker with no id is still nobody.
        rejects([&] { ash.take(0, "inst-ash", "", 1); });
        assert(ash.items().at(0).quantity == 5);
        const auto stolen = ash.take(0, "inst-ash", "someone-else", 2);
        assert(stolen.quantity == 2 && stolen.instance_id == "inst-ash");
        assert(ash.items().at(0).quantity == 3);
        // The other checks hold for a Player pile as for any: a wrong slot, a stale instance and a bad quantity are refused.
        rejects([&] { ash.take(9, "inst-ash", "someone-else", 1); });
        rejects([&] { ash.take(0, "not-the-instance", "someone-else", 1); });
        rejects([&] { ash.take(0, "inst-ash", "someone-else", 4); });
        const auto mine = ash.take(0, "inst-ash", "owner-guid", 3);
        assert(mine.quantity == 3 && ash.empty());
    }

    // A pile item can keep the whole item it was (the GUID, the durability, the creation state): `from_instance` reads the pile's fields off it, and a take
    // keeps the instance's quantity in step with the count it hands back and the count that is left.
    {
        ItemInstance sword;
        sword.id = "0123456789abcdef0123456789abcdef";
        sword.variant = {0x1, 0};
        sword.creation = ItemCreationState{3, 33.0f, 777};
        sword.quantity = 4;
        auto item = LootPileItem::from_instance(sword);
        assert(item.instance && *item.instance == sword);
        assert(item.variant == sword.variant && item.quantity == 4 && item.quality == 3 && item.instance_id == sword.id);
        ItemInstance plain;
        plain.id = "fedcba9876543210fedcba9876543210";
        plain.variant = {0x2, 0};
        assert(LootPileItem::from_instance(plain).quality == 0);  // no creation state, no quality

        LootPile ash("owner-guid", {{0, std::move(item)}}, LootPileKind::Player, "Ashen");
        const auto part = ash.take(0, sword.id, "someone-else", 1);
        assert(part.quantity == 1 && part.instance && part.instance->quantity == 1 && part.instance->id == sword.id);
        assert(part.instance->creation && part.instance->creation->durability == 33.0f);
        const auto& left = ash.items().at(0);
        assert(left.quantity == 3 && left.instance && left.instance->quantity == 3 && left.instance->creation->durability == 33.0f);
        const auto rest = ash.take(0, sword.id, "someone-else", 3);
        assert(rest.instance && rest.instance->quantity == 3 && ash.empty());
    }

    // ULootComponent::UpdateCosmeticData (protocol-ref): when equipment is present, TopRarity
    // reflects the best equipment rarity only (not higher-rarity materials); once gear is taken,
    // bHasEquipment drops to false and TopRarity falls back to the best remaining material.
    {
        const auto gear_catalog = ItemDefinitionCatalog::from_json(nlohmann::json::parse(R"({
            "items": [
                {"item_id":"0x10","name":"Gear_Test_Sword","default_quality":1,"rarity_min":0,"rarity_max":0,"item_type_tags":["Item.Gear.Weapon"],"stats":[]},
                {"item_id":"0x11","name":"Mat_Epic_Ore","default_quality":1,"rarity_min":4,"rarity_max":4,"item_type_tags":["Item.Resource"],"stats":[]}
            ]
        })"));
        LootPile mixed("owner-guid", {
            {0, LootPileItem{{0x10, 0}, 1, 1, "inst-gear"}},   // Common (0) gear
            {1, LootPileItem{{0x11, 0}, 5, 1, "inst-mat"}},    // Epic (4) material
        });
        assert(mixed.has_equipment(gear_catalog));
        assert(mixed.top_rarity(gear_catalog) == 0);  // gear rarity wins for ribbon
        (void)mixed.take(0, "inst-gear", "owner-guid", 1);
        assert(!mixed.has_equipment(gear_catalog));
        assert(mixed.top_rarity(gear_catalog) == 4);  // falls back to Epic spark
    }

    std::printf("loot_pile: owner/slot/instance checks, top_rarity, take, partial take, empty, a player's pile is anyone's\n");
    return 0;
}
