// ============================================================================
//  features/caravans/net/caravan_collect.cpp -- see caravan_collect.h and docs/caravans.md (M7.3 "Collect Cargo").
// ============================================================================
#include "features/caravans/net/caravan_collect.h"

#include "features/caravans/net/caravan_cargo.h"
#include "features/caravans/net/caravan_master.h"
#include "features/caravans/net/caravan_util.h"
#include "features/caravans/net/crate_rules.h"
#include "features/caravans/wire/caravan_cargo_codec.h"
#include "features/caravans/wire/caravan_open_codec.h"
#include "protocol/emit/cooldown_codec.h"
#include "protocol/emit/guid_hex.h"
#include "protocol/emit/item_instance_codec.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <exception>
#include <utility>

namespace aoc::net {

using aoc::protocol::emit::AbilityCooldown;
using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::CaravanCargoCodec;
using aoc::protocol::emit::CaravanCollectCodec;
using aoc::protocol::emit::CaravanOpenCodec;
using aoc::protocol::emit::CooldownCodec;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::GuidHex;
using aoc::protocol::emit::ItemInstanceCodec;
using aoc::protocol::emit::ItemStorageEventCodec;
using aoc::protocol::emit::LootCalloutWire;
using aoc::protocol::emit::PlainItemWireState;
using caravan_util::place_of;
using caravan_util::seconds_between;
using caravan_util::seconds_of;

namespace {

double distance_cm(const std::array<double, 3>& a, const std::array<double, 3>& b) {
    const double dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// A crate near the wagon, and how far.
struct Near {
    const GroundCrate* crate = nullptr;
    double apart_cm = 0;
};

// The crates of `ground` within the reach of `at` that nobody is picking up by hand, nearest first, at most kMaxListed. A crate at a place that is no number is near nothing.
std::vector<Near> near_crates(const std::vector<GroundCrate>& ground, const std::array<double, 3>& at) {
    std::vector<Near> out;
    for (const auto& crate : ground) {
        if (crate.picker) continue;
        const double apart = distance_cm(at, crate.at);
        if (apart <= CaravanCollect::kReachCm) out.push_back({&crate, apart});
    }
    std::stable_sort(out.begin(), out.end(), [](const Near& a, const Near& b) { return a.apart_cm < b.apart_cm; });
    if (out.size() > CaravanCollect::kMaxListed) out.resize(CaravanCollect::kMaxListed);
    return out;
}

}  // namespace

std::string CaravanCollect::why_not(const CollectWagon& wagon, const std::optional<WagonDriver>& driver, TimePoint now) {
    if (!driver) return "its connection plays no character in the world";
    if (driver->guid != wagon.owner_guid) return fmt::format("the wagon is {}'s", wagon.owner_name);
    if (wagon.under_construction) return "the wagon is under construction";
    if (wagon.unstuck_in_progress) return "its Unstuck is in progress (the cast, or the preview of the place the wagon is to be moved to)";
    if (wagon.state.cooling(now))
        return fmt::format("it is on cooldown: {:.1f} of its {:.0f} s are left", seconds_between(now, wagon.state.ready_at), static_cast<double>(CaravanCollectCodec::kCooldownSeconds));
    return std::string();
}

void CaravanCollect::trigger(const std::string& client_key, const std::optional<WagonDriver>& driver, const CollectWagon& wagon, TimePoint now) {
    const std::string who = driver ? driver->name : client_key;
    const uint64_t id = wagon.actor.ObjectId;
    if (const auto refusal = why_not(wagon, driver, now); !refusal.empty()) {
        spdlog::info("[Caravan] {}'s Caravan_CollectCargo on the wagon actor={:#x} is refused: {}; nothing is sent", who, id, refusal);
        return;
    }

    // The crates near the wagon, and everything that is sent is written before anything is: a wagon or a crate the wire cannot say sends nothing and starts no cooldown.
    const auto ground = sink_.ground();
    const auto nearby = near_crates(ground, wagon.at);
    AbilityCooldown cooldown;
    cooldown.ability_id = CaravanCollectCodec::kAbility;
    cooldown.seconds = CaravanCollectCodec::kCooldownSeconds;
    cooldown.started = sink_.effect_seconds();
    cooldown.ends = cooldown.started + static_cast<double>(CaravanCollectCodec::kCooldownSeconds);
    cooldown.charges = 0;
    BunchWriter list, entry;
    try {
        std::vector<PlainItemWireState> items;
        items.reserve(nearby.size());
        for (const auto& found : nearby) items.push_back(ItemInstanceCodec::from_owned(found.crate->item));
        list = CaravanCollectCodec::loot_crates(CaravanMaster::vehicle_data(wagon.vehicle, CaravanCollectCodec::kLootVehicleType), items);
        entry = CooldownCodec::cooldown_at(CaravanOpenCodec::component_at(wagon.actor, CaravanOpenCodec::kAbilityOffset), wagon.cooldown_key + 1, CaravanCollectCodec::kCooldownItem, cooldown);
    } catch (const std::exception& error) {
        spdlog::warn("[Caravan] the answer to {}'s Caravan_CollectCargo on the wagon actor={:#x} cannot be written: {}; nothing is sent", who, id, error.what());
        return;
    }

    // In retail's order (pkt260, pkt261): the list on the controller, then the cooldown on the wagon's own AbilityComponent.
    ++wagon.cooldown_key;
    const bool listed = sink_.controller_rpc(client_key, CaravanCollectCodec::kClientReceiveStabledVehicleLootCrates, list);
    const bool cooled = sink_.wagon_unreliable(client_key, wagon.channel, entry);
    wagon.state.ready_at = now + seconds_of(CaravanCollectCodec::kCooldownSeconds);
    wagon.state.listing = true;

    std::string lying;
    for (const auto& found : nearby)
        lying += fmt::format("{}{} at {}, {:.0f} cm away, dropped by {}", lying.empty() ? "" : "; ", CaravanCargo::label(found.crate->item), place_of(found.crate->at), found.apart_cm, found.crate->dropped_by);
    spdlog::info("[Caravan] {} triggered Caravan_CollectCargo on the wagon actor={:#x} standing at {}: {} crate(s) lie within {:.0f} cm of it{}{}; the list (234, {} bits) is {}; the ability's {:.0f} s cooldown is entry {} of the "
                 "wagon's Cooldowns, key {}, and is {}",
                 who, id, place_of(wagon.at), nearby.size(), kReachCm, nearby.empty() ? "" : ": ", lying, list.bit_pos(), listed ? "sent" : "NOT sent",
                 static_cast<double>(CaravanCollectCodec::kCooldownSeconds), CaravanCollectCodec::kCooldownItem, wagon.cooldown_key, cooled ? "sent" : "NOT sent");
    if (!listed) spdlog::warn("[Caravan] the list of the crates near the wagon actor={:#x} could not be sent to {}", id, who);
    if (!cooled) spdlog::warn("[Caravan] the cooldown of {}'s Caravan_CollectCargo could not be sent", who);
}

void CaravanCollect::pick_up(const std::string& client_key, const std::optional<WagonDriver>& driver, const CollectWagon& wagon, const std::array<uint32_t, 4>& crate_guid) {
    const std::string who = driver ? driver->name : client_key;
    const uint64_t id = wagon.actor.ObjectId;
    const std::string guid = GuidHex::format(crate_guid);
    const auto deny = [&](const std::string& why) {
        spdlog::info("[Caravan] {}'s collection of the crate {} by the wagon actor={:#x} is refused: {}; nothing changes", who, guid.empty() ? std::string("(none named)") : guid, id, why);
    };
    if (!driver) return deny("its connection plays no character in the world");
    if (driver->guid != wagon.owner_guid) return deny(fmt::format("the wagon is {}'s", wagon.owner_name));
    if (driver->dead) return deny("the character is dead");
    // A list that was open when the turn-in began: a crate collected now would be written into a vehicle that is going into the stable, and the owner is told of that vehicle's crates once, at the set-down.
    if (wagon.turning_in) return deny("the wagon is being turned in");
    if (guid.empty()) return deny("the request names no crate");

    // The crate on the ground, by its CrateGuid: the guid of the 990 is the item's CrateGuid and not its instance guid (CaravanCollectCodec).
    const auto ground = sink_.ground();
    const auto found = std::find_if(ground.begin(), ground.end(), [&](const GroundCrate& candidate) { return candidate.item.crate && candidate.item.crate->crate_guid == guid; });
    if (found == ground.end()) return deny("no crate with that CrateGuid lies on the ground (it was picked up, or its time on the ground is up)");
    const GroundCrate& crate = *found;
    if (crate.picker) return deny(fmt::format("it is being picked up by hand ({})", *crate.picker));
    const double apart = distance_cm(wagon.at, crate.at);
    if (!(apart <= kReachCm)) return deny(fmt::format("it lies {:.1f} cm from the wagon, past its reach of {:.0f} cm", apart, kReachCm));

    // A free slot of the wagon's store, the first, and a crate the wire can tell.
    CrateStore& store = wagon.vehicle.crates;
    const auto slot = store.first_free();
    if (!slot) return deny(fmt::format("the store is full: {} of {} slots hold a crate", store.held(), store.capacity()));
    if (const auto refusal = crate_rules::crate_can_be_told(crate.item)) return deny(refusal->why);

    // The Add is written before anything changes: an item or an instigator the wire cannot say refuses the pick-up whole.
    const FIntrepidNetworkGUID container = CaravanCargoCodec::container_guid(wagon.actor);
    std::optional<BunchWriter> add;
    try {
        auto event = CaravanCargoCodec::added(container, static_cast<uint32_t>(*slot), crate.item, GuidHex::format(driver->guid));
        event.loot = sink_.loot_toast(*event.item, LootCalloutWire::kLoot);
        std::string why;
        add = ItemStorageEventCodec::try_encode(event, &why);
        if (!add) return deny("the Add cannot be written: " + why);
    } catch (const std::exception& error) {
        return deny(std::string("the Add cannot be written: ") + error.what());
    }

    // ONE transaction: the crate becomes a row of the wagon's vehicle, in the complete store as it is to be. The ground has not let go of it, and the wagon's copy has not changed.
    CrateStore next = store;
    next.slots[*slot] = crate.item;
    // A crate with a row on the ground (#646) gives it up in this transaction: the row is the crate's `item.id`, the key it was laid under.
    const CrateStored stored = sink_.store(client_key, wagon.vehicle.guid, next, crate.stored ? std::optional<std::string>(crate.item.id) : std::nullopt);
    // The copy is what the database holds now -- `next` after a commit, the store as it was after a refusal, what was read again after an unknown outcome --, so that the next move of the F window
    // computes its store from a copy that has the crate and `write_crates` does not delete it.
    if (stored.store) store = *stored.store;
    if (!stored.done) {
        // An outcome that could not be read is NOT a refusal (the reviewer review CR4b, finding B): the transaction may have committed, and then the crate is a row of the vehicle -- in the rows, and in the registry once --
        // while it still lies here, with no row of the ground and no registry entry if it had none: it could be picked up by hand and sold, and the one in the rows unpacked and sold. A refusal leaves the crate on the ground; this lets
        // go of it in memory -- its row of the ground, if it has one, went with a commit and stands after a rollback for the next start, so only a crate with no row is lost in a double fault, the smaller harm than a duplicate -- and the driver is told nothing: nothing says the crate was collected, and nothing says it was not. The wagon's copy of its store
        // is left as it was (the sink answered no store) and so is untold of the crate; the persistence refuses every later write until the vehicles are read again, and the next login's read brings the copy to it.
        if (stored.unresolved) {
            spdlog::error("[Caravan] {}'s collection of {} by the wagon actor={:#x} ENDED IN DOUBT: the transaction that stores the crate in slot {} of the caravan {} may have committed and the database could not be read to say so ({}) -- "
                          "the outcome is UNKNOWN. The crate is taken off the ground, because one that is in the vehicle's rows AND on the ground could be sold twice; the driver is told nothing",
                          who, CaravanCargo::label(crate.item), id, *slot, wagon.vehicle.guid, stored.why);
            sink_.lift(crate.serial, fmt::format("its transaction into the store of the caravan {} ended in doubt and could not be read", wagon.vehicle.guid));
            return;
        }
        spdlog::info("[Caravan] {}'s collection of {} by the wagon actor={:#x} is refused: the crate could not be stored in slot {} of the caravan {}: {}; it stays on the ground, {} of {} slots of the store are held", who,
                     CaravanCargo::label(crate.item), id, *slot, wagon.vehicle.guid, stored.why, store.held(), store.capacity());
        return;
    }

    // Committed: only now does the ground let go of it, and the driver is told.
    spdlog::info("[Caravan] {} collects {} into slot {} of the wagon actor={:#x}'s store: it lay at {}, {:.0f} cm from the wagon, dropped by {}; {} of {} slots of the store held{}", who, CaravanCargo::label(crate.item), *slot, id,
                 place_of(crate.at), apart, crate.dropped_by, store.held(), store.capacity(), stored.healed ? " (the outcome was unknown: the database was read again and says it happened)" : "");
    sink_.lift(crate.serial, fmt::format("collected by {} into the store of the caravan {}", who, wagon.vehicle.guid));
    if (!sink_.container_ready(client_key, id)) {
        spdlog::warn("[Caravan] the crate container of the wagon actor={:#x} cannot be made known to {}'s pawn: the Add of the crate is not sent; the next F shows the store", id, who);
        return;
    }
    if (sink_.controller_rpc(client_key, CaravanCargoCodec::kClientReceiveStorageEvent, *add)) return;
    spdlog::warn("[Caravan] the crate's Add to the wagon actor={:#x} could not be sent to {}; the whole store is sent instead", id, who);
    try {
        if (!sink_.pawn_rpc(client_key, CaravanCargoCodec::kPawnClientReceiveStoragePayload, CaravanCargoCodec::storage_payload(container, store)))
            spdlog::warn("[Caravan] the crate store of the wagon actor={:#x} could not be sent to {}", id, who);
    } catch (const std::exception& error) {
        spdlog::warn("[Caravan] the crate store of the wagon actor={:#x} cannot be written for {}: {}", id, who, error.what());
    }
}

bool CaravanCollect::close_list(CollectState& state, const std::string& who, uint64_t actor) {
    if (!state.listing) return false;
    state.listing = false;
    spdlog::info("[Caravan] {} closes the list of the crates near the wagon actor={:#x} (438)", who, actor);
    return true;
}

}  // namespace aoc::net
