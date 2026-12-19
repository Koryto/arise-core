#pragma once
// A character's ships, and the rules a harbour applies to them
// (docs/boats.md 4.1, 6.2-6.9): the row migration 57 keeps
// (storage/postgres/stabled_ship_store.h), what each request is refused
// for, and how a ship's stats come out of its template and its parts. Pure
// functions: the server's boats.inl and test_stabled_vehicles call the same.
//
// Retail keeps a ship per node (FCaravanInstData.StabledNode); the window
// (283, 510, 235) lists those at the harbour asked about, a launch (700)
// takes one out of there and hands its deed over, the deed's use puts it on
// the water, and a dock puts it back -- at the harbour it docked at.
#include "items/inventory.h"
#include "items/item_instance_json.h"
#include "world/boats/boat_catalog.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::world::boats {

/// EAoCCaravanState (client type layout), 4 bits on the wire.
enum class CaravanState : uint8_t {
    Undefined = 0, Stabled = 1, WaitingDeploy = 2, Active = 3, TurnedIn = 4, Destroyed = 5, FadingOut = 6,
    PendingRecovery = 7
};
inline std::string_view caravan_state_name(CaravanState state) {
    switch (state) {
    case CaravanState::Stabled: return "Stabled";
    case CaravanState::WaitingDeploy: return "WaitingDeploy";
    case CaravanState::Active: return "Active";
    case CaravanState::TurnedIn: return "TurnedIn";
    case CaravanState::Destroyed: return "Destroyed";
    case CaravanState::FadingOut: return "FadingOut";
    case CaravanState::PendingRecovery: return "PendingRecovery";
    case CaravanState::Undefined: break;
    }
    return "Undefined";
}

/// EStabledVehicleErrorType: no RPC carries it, so it names a refusal in the
/// log; the player sees `refusal_text`.
enum class StabledVehicleError : uint8_t {
    GeneralError = 0, OutOfInteractDistance = 1, InsufficientCurrencyPurchase = 2, AlreadyActiveVehiclePurchase = 3,
    NoAvailableVehicleSlots = 4, NoInventoryRoom = 5, AlreadyActiveVehicleLaunch = 6, LaunchingAtWrongNode = 7,
    InsufficientCurrencyLaunch = 8, NoStorageRoom = 9, StorageNotEmpty = 10
};
inline std::string_view error_name(StabledVehicleError error) {
    switch (error) {
    case StabledVehicleError::OutOfInteractDistance: return "OutOfInteractDistance";
    case StabledVehicleError::InsufficientCurrencyPurchase: return "InsufficientCurrencyPurchase";
    case StabledVehicleError::AlreadyActiveVehiclePurchase: return "AlreadyActiveVehiclePurchase";
    case StabledVehicleError::NoAvailableVehicleSlots: return "NoAvailableVehicleSlots";
    case StabledVehicleError::NoInventoryRoom: return "NoInventoryRoom";
    case StabledVehicleError::AlreadyActiveVehicleLaunch: return "AlreadyActiveVehicleLaunch";
    case StabledVehicleError::LaunchingAtWrongNode: return "LaunchingAtWrongNode";
    case StabledVehicleError::InsufficientCurrencyLaunch: return "InsufficientCurrencyLaunch";
    case StabledVehicleError::NoStorageRoom: return "NoStorageRoom";
    case StabledVehicleError::StorageNotEmpty: return "StorageNotEmpty";
    case StabledVehicleError::GeneralError: break;
    }
    return "GeneralError";
}

/// One refusal: the error retail's enum would name, the callout the player
/// sees (UIEconomyStringTable's where there is one, docs/boats.md 5.1) and
/// what the log says about it.
struct Refusal {
    StabledVehicleError error = StabledVehicleError::GeneralError;
    std::string callout;
    std::string why;
};

/// One part of a ship: its slot (EEquipSlot), whether it is the template's own
/// base part, and the item instance itself.
struct StabledComponent {
    uint8_t slot = 0;
    bool base = false;
    aoc::items::ItemInstance item;
    bool operator==(const StabledComponent&) const = default;
};

/// A fish crate in one of a ship's tanks: the tank's ship slot (62
/// Auxiliary_1, 63 Auxiliary_2), the slot in the tank, and the crate.
struct StoredFish {
    uint8_t tank_slot = 0;
    uint32_t slot = 0;
    aoc::items::ItemInstance item;
    bool operator==(const StoredFish&) const = default;
};

struct StabledVehicle {
    std::string guid;                      // FGuid as 32 lowercase hex digits
    std::string character_id;
    uint64_t template_id = 0;
    uint8_t vehicle_type = 2;              // EAoCStabledVehicleType Boat
    uint64_t home_node = 0;                // where it is stabled, or where it was launched from
    CaravanState state = CaravanState::Stabled;
    std::string deed_instance_id;          // while WaitingDeploy: the deed in the backpack
    std::vector<StabledComponent> components;
    std::vector<StoredFish> fish;
    double created_at = 0, updated_at = 0; // the synchronized clock (world/game_clock.h)
    // When it sank at sea, on the same clock; none: it is sound (migration 203, docs/boats.md 4.15). A sunk ship is Stabled at
    // its harbour and is launched again only once repaired (`launch_refusal`'s repair, `repair_due`).
    std::optional<double> sunk_at;
    bool out() const { return state == CaravanState::WaitingDeploy || state == CaravanState::Active; }
    bool operator==(const StabledVehicle&) const = default;
};

// ---- lookups ----------------------------------------------------------------

inline bool any_out(const std::vector<StabledVehicle>& ships) {
    return std::any_of(ships.begin(), ships.end(), [](const StabledVehicle& ship) { return ship.out(); });
}
/// The 235's bHasActive (StabledVehicleCodec::vehicle_list): whether one of the character's own stabled ships is
/// Active (at sea). The client reads it only to grey out the window's "Purchase" entry with "Unable to purchase
/// another caravan while one is active." (UCaravanMenu::HandleReceiveCaravansAtNode protocol-ref, the +0x859 test at
/// protocol-ref-protocol-ref). Retail sets the flag only for an Active stabled vehicle in every capture
/// (docs/caravans-master.md A.10, "the flag is 1 only with an Active caravan"), and this server's caravan list does
/// the same (caravan_master.cpp any_active). So neither of these sets it, INFERRED for ships (no retail 235 was
/// captured with either):
///  - a ship WaitingDeploy, launched from one harbour with its deed in the backpack. On 2026-10-02 kenwaysmage's
///    Corsair, launched from Turquoise Sea Trading Post, greyed out Purchase at Western Anvils ("lists 0 ship(s) at
///    Western Anvils Harbor; a ship out: yes") until AR_ResetShips;
///  - a Rowboat, an item-deployed boat with no stabled row.
/// A launch still refuses while any ship is out (launch_refusal's any_out).
inline bool listing_has_active(const std::vector<StabledVehicle>& ships) {
    return std::any_of(ships.begin(), ships.end(),
                       [](const StabledVehicle& ship) { return ship.state == CaravanState::Active; });
}
inline size_t stabled_at(const std::vector<StabledVehicle>& ships, uint64_t node) {
    return static_cast<size_t>(std::count_if(ships.begin(), ships.end(), [&](const StabledVehicle& ship) {
        return ship.home_node == node && ship.state != CaravanState::Destroyed;
    }));
}
inline size_t kept(const std::vector<StabledVehicle>& ships) {
    return static_cast<size_t>(std::count_if(ships.begin(), ships.end(), [](const StabledVehicle& ship) {
        return ship.state != CaravanState::Destroyed;
    }));
}
inline StabledVehicle* find_ship(std::vector<StabledVehicle>& ships, std::string_view guid) {
    for (auto& ship : ships)
        if (ship.guid == guid) return &ship;
    return nullptr;
}
inline StabledVehicle* find_ship_by_deed(std::vector<StabledVehicle>& ships, std::string_view deed) {
    if (deed.empty()) return nullptr;
    for (auto& ship : ships)
        if (ship.deed_instance_id == deed) return &ship;
    return nullptr;
}
/// The window's list (235): the ships stabled at `node`, in the order they
/// were bought.
inline std::vector<const StabledVehicle*> listed_at(const std::vector<StabledVehicle>& ships, uint64_t node) {
    std::vector<const StabledVehicle*> out;
    for (const auto& ship : ships)
        if (ship.home_node == node && ship.state != CaravanState::Destroyed) out.push_back(&ship);
    return out;
}

// ---- the rules ----------------------------------------------------------------

/// Whether this server sells and sails `vessel`: one seen in retail always; the Caravel, whose open was never
/// captured, only with config/boats.json `caravel`. What a purchase (752) and a launch (700) ask.
inline bool vessel_on(const Vessel& vessel, bool caravel) { return vessel.seen_in_retail || caravel; }

/// The display names of the vessels this server sells and sails other than `except`: "Corsair", several as
/// "Corsair or the ...". What the refusal of a vessel that is off names instead.
inline std::string vessels_instead(const std::vector<Vessel>& vessels, const Vessel* except, bool caravel) {
    std::string out;
    for (const auto& each : vessels)
        if (&each != except && vessel_on(each, caravel))
            out += (out.empty() ? "" : " or the ") + each.display_name;
    return out;
}

/// The callout of a vessel config/boats.json keeps off. Retail sells it: the client's Purchase Vessel window lists
/// CaravanConstants.DefaultVesselsIds, the Caravel first and selected, priced from the client's own CacheDB
/// (docs/boats.md 4.1), so "That vessel is not sold here." would be untrue, and read as "this harbour sells no ships".
/// The callout says it is this server that cannot sail it, then `tail` ("; choose the Corsair").
inline std::string vessel_off_callout(std::string_view vessel, std::string_view tail) {
    return "The " + std::string(vessel) + " cannot sail on this server yet" + std::string(tail) + ".";
}
/// Why, for the log (docs/boats.md 9, `caravel`).
inline constexpr std::string_view kVesselOffWhy =
    "off on this server (config/boats.json caravel): BP_NodeCaravel's open was never captured, and its Blueprint has "
    "none of the Corsair's ramps, ladder, ports, radar and harpoon";

/// 752 (the Caravan's is captured, docs/caravans-master.md; the Boat's never was: docs/boats.md 4.1), checked in this
/// order.
struct PurchaseAsk {
    const Vessel* vessel = nullptr;        // the template the 752 names, nullptr: not a vessel
    bool vessel_allowed = true;            // vessel_on: the Caravel needs config's `caravel`
    std::string instead;                   // vessels_instead: what the refusal of a vessel that is off names
    bool within_harbour = false;
    uint32_t max_here = 2, max_total = 4;
    uint32_t hulls_held = 0;
    uint64_t copper_held = 0;
};
inline std::optional<Refusal> purchase_refusal(const std::vector<StabledVehicle>& ships, uint64_t node,
                                               const PurchaseAsk& ask) {
    using E = StabledVehicleError;
    if (!ask.vessel) return Refusal{E::GeneralError, "That vessel is not sold here.", "the record is no vessel"};
    if (!ask.vessel_allowed)
        return Refusal{E::GeneralError,
                       vessel_off_callout(ask.vessel->display_name,
                                          ask.instead.empty() ? std::string() : "; choose the " + ask.instead),
                       ask.vessel->name + " is " + std::string(kVesselOffWhy)};
    if (!ask.within_harbour)
        return Refusal{E::OutOfInteractDistance, "You are too far from the Harbor.", "not within the harbour's radius"};
    if (stabled_at(ships, node) >= ask.max_here || kept(ships) >= ask.max_total)
        return Refusal{E::NoAvailableVehicleSlots, "You have no room for another vessel at this Harbor.",
                       std::to_string(stabled_at(ships, node)) + " ship(s) here of " + std::to_string(ask.max_here) +
                           ", " + std::to_string(kept(ships)) + " in all of " + std::to_string(ask.max_total)};
    if (ask.hulls_held < ask.vessel->purchase.hull_count)
        return Refusal{E::InsufficientCurrencyPurchase, "You need a Medium-sized Ship Hull.",
                       "holds " + std::to_string(ask.hulls_held) + " hull(s) of " +
                           std::to_string(ask.vessel->purchase.hull_count)};
    if (ask.copper_held < ask.vessel->purchase.copper)
        return Refusal{E::InsufficientCurrencyPurchase, "You do not have enough copper.",
                       "holds " + std::to_string(ask.copper_held) + " copper of " +
                           std::to_string(ask.vessel->purchase.copper)};
    return std::nullopt;
}

/// 700 (captured, docs/boats.md 6.3), checked in this order.
struct LaunchAsk {
    std::string guid;                      // the 700's StabledVehicleInstanceGuid
    uint64_t window_node = 0;              // the harbour the window was opened at
    bool within_harbour = false;
    bool rowboat_out = false;
    bool vessel_allowed = true;            // vessel_on
    std::string vessel_name, instead;      // the ship's vessel's display name, and vessels_instead
    uint64_t copper_held = 0;
    uint64_t fee = 0;                      // the launch fee, and a sunk ship's repair with it
    bool backpack_room = true;
    double now = 0;                        // the synchronized clock (world/game_clock.h), what `sunk_at` is on
    double repair_seconds = 0;             // config/boats.json sunk_repair_seconds
};

/// How long a ship that sank at `sunk_at` still waits at its harbour at `now` before it may be launched again (docs/boats.md 4.15):
/// 0 for a sound ship and once `repair_seconds` have passed.
inline double repair_left_seconds(const StabledVehicle& ship, double now, double repair_seconds) {
    return ship.sunk_at ? std::max(0.0, *ship.sunk_at + repair_seconds - now) : 0.0;
}
inline std::optional<Refusal> launch_refusal(std::vector<StabledVehicle>& ships, const LaunchAsk& ask) {
    using E = StabledVehicleError;
    const auto* ship = find_ship(ships, ask.guid);
    if (!ship || ship->state == CaravanState::Destroyed)
        return Refusal{E::GeneralError, "Must select a stabled vessel in order to launch.",
                       "no ship " + ask.guid + " of this character's"};
    if (!ask.vessel_allowed) {
        if (ask.vessel_name.empty())
            return Refusal{E::GeneralError, "That vessel cannot be launched here.", "its template is no vessel"};
        return Refusal{E::GeneralError,
                       vessel_off_callout(ask.vessel_name, ask.instead.empty()
                                                               ? std::string()
                                                               : "; only the " + ask.instead + " can be launched"),
                       ask.vessel_name + " is " + std::string(kVesselOffWhy)};
    }
    if (const double left = repair_left_seconds(*ship, ask.now, ask.repair_seconds); left > 0) {
        // The words are this server's (docs/boats.md 4.15): retail's refusal of a sunk ship was never captured.
        const auto minutes = static_cast<long long>(std::ceil(left / 60.0));
        return Refusal{E::GeneralError,
                       "That vessel sank and is under repair; it can sail again in " + std::to_string(minutes) +
                           (minutes == 1 ? " minute." : " minutes."),
                       "it sank; " + std::to_string(static_cast<long long>(std::ceil(left))) + " s of its repair left"};
    }
    if (ship->home_node != ask.window_node)
        return Refusal{E::LaunchingAtWrongNode, "That vessel is not stabled at this Harbor.",
                       "it is stabled elsewhere"};
    if (!ask.within_harbour)
        return Refusal{E::OutOfInteractDistance, "You are too far from the Harbor.", "not within the harbour's radius"};
    if (any_out(ships) || ask.rowboat_out)
        return Refusal{E::AlreadyActiveVehicleLaunch, "Unable to launch another vessel while one is active.",
                       ask.rowboat_out ? "a Rowboat is out" : "a ship is launched or at sea"};
    if (ask.copper_held < ask.fee)
        return Refusal{E::InsufficientCurrencyLaunch, "You do not have enough copper.",
                       "holds " + std::to_string(ask.copper_held) + " copper of the " + std::to_string(ask.fee) +
                           " fee"};
    if (!ask.backpack_room) return Refusal{E::NoInventoryRoom, "Your backpack is full.", "no room for the deed"};
    return std::nullopt;
}

/// 167 on a ship's deed (docs/boats.md 4.2), checked in this order: the ship the deed names, WaitingDeploy; no boat
/// out; the player within the deployable's radius of the harbour the ship was launched from (skipped while the harbour,
/// the radius or the player's position is unknown).
struct DeedUseAsk {
    const StabledVehicle* ship = nullptr;  // find_ship_by_deed
    std::string boat_out;                  // the name of the boat out on this connection, empty: none
    const Harbor* harbor = nullptr;        // the ship's home harbour
    const Deployable* deployable = nullptr;
    std::optional<std::array<double, 3>> at;
};
/// What a deed's use comes to: a refusal, or the node the controller's CaravanLaunchNode must hold before the preview
/// (286). The client measures the placement from that node against its VehicleDeployRadius ("Too far from deploy
/// radius!"), and what it holds may be another's by then -- 0 after a relog or a Rowboat, a caravan's node after one
/// is placed -- so a use sends it again (caravan_master.inl `send_launch_node`).
struct DeedUse {
    std::optional<Refusal> refusal;
    uint64_t launch_node = 0;
};
inline DeedUse deed_use(const DeedUseAsk& ask) {
    using E = StabledVehicleError;
    if (!ask.ship) return {Refusal{E::GeneralError, "This deed names no vessel of yours.", "no ship waits for it"}};
    if (ask.ship->state != CaravanState::WaitingDeploy)
        return {Refusal{E::GeneralError, "This deed names no vessel of yours.",
                        "its ship is " + std::string(caravan_state_name(ask.ship->state)) + ", not WaitingDeploy"}};
    if (!ask.boat_out.empty())
        return {Refusal{E::AlreadyActiveVehicleLaunch, "Unable to launch another vessel while one is active.",
                        ask.boat_out + " is out"}};
    if (ask.harbor && ask.deployable && ask.at && ask.deployable->radius_cm > 0) {
        const double distance = std::hypot((*ask.at)[0] - ask.harbor->center_cm[0], (*ask.at)[1] - ask.harbor->center_cm[1]);
        // The harbour named: a deed is used only within reach of the one its ship was launched from, which the player
        // may not know (the words are this server's, INFERRED; retail's refusal was never captured).
        if (distance > ask.deployable->radius_cm)
            return {Refusal{E::OutOfInteractDistance, "Deploy your vessel within range of " + ask.harbor->display + ".",
                            std::to_string(static_cast<long long>(std::llround(distance))) + " cm from " +
                                ask.harbor->display + ", past the deployable's " +
                                std::to_string(static_cast<long long>(std::llround(ask.deployable->radius_cm)))}};
    }
    return {std::nullopt, ask.ship->home_node};
}

/// 695 (INFERRED, docs/boats.md 6.9).
struct InstallAsk {
    std::string vehicle_guid;
    uint64_t window_node = 0;
    const Vessel* vessel = nullptr;
    uint8_t slot = 0;
    std::vector<uint8_t> item_slots;       // the item's own equip slots (design/item-definitions.json)
    bool item_is_ship_part = false;
    // Whether the part's equipable component is a fish tank: the Caravel's
    // BlockedComponentTypeTags names Vehicle.Equipment.Auxiliary.FishTank,
    // a tag of the component the item installs, not of the item.
    bool item_is_fish_tank = false;
};
inline std::optional<Refusal> install_refusal(std::vector<StabledVehicle>& ships, const InstallAsk& ask) {
    using E = StabledVehicleError;
    auto* ship = find_ship(ships, ask.vehicle_guid);
    if (!ship || !ask.vessel) return Refusal{E::GeneralError, "Select a stabled vessel first.", "no such ship"};
    if (ship->state != CaravanState::Stabled || ship->home_node != ask.window_node)
        return Refusal{E::LaunchingAtWrongNode, "That vessel is not stabled at this Harbor.",
                       std::string("it is ") + std::string(caravan_state_name(ship->state)) + " elsewhere"};
    if (!ask.item_is_ship_part) return Refusal{E::GeneralError, "That is not a ship part.", "not a ship part"};
    if (!ask.vessel->has_slot(ask.slot))
        return Refusal{E::GeneralError, "That part does not fit this vessel.",
                       std::string(equip_slot_name(ask.slot)) + " is not one of " + ask.vessel->name + "'s slots"};
    if (std::find(ask.item_slots.begin(), ask.item_slots.end(), ask.slot) == ask.item_slots.end())
        return Refusal{E::GeneralError, "That part does not go there.",
                       std::string("the item has no ") + std::string(equip_slot_name(ask.slot)) + " slot"};
    // A tank that holds crates is not replaced: they would stay in the row with no tank, or a smaller one, to hold them.
    const auto held = std::count_if(ship->fish.begin(), ship->fish.end(),
                                    [&](const StoredFish& fish) { return fish.tank_slot == ask.slot; });
    if (held > 0)
        return Refusal{E::StorageNotEmpty, "Empty the holding tank first.",
                       std::string("the tank in ") + std::string(equip_slot_name(ask.slot)) + " still holds " +
                           std::to_string(held) + " crate(s)"};
    for (const auto& blocked : ask.vessel->blocked_component_tags)
        if (ask.item_is_fish_tank && blocked.find("FishTank") != std::string::npos)
            return Refusal{E::GeneralError, "That part does not fit this vessel.",
                           ask.vessel->name + " blocks " + blocked};
    return std::nullopt;
}

/// An install's change to the ship, after install_refusal let it through:
/// retail's replacement destroys the part it replaces. The client asks first
/// with UIEconomyStringTable's Modal_ConfirmComponentReplacement_Messaging,
/// "Replacing {ReplacementComponentName} will destroy {OriginalComponentName}."
/// (header Modal_ReplaceComponent_Header "Replace Component"), so the old part
/// goes back to no inventory slot and the install needs no backpack room. A
/// base part is never removed: 235 keeps listing it beside the installed one
/// (docs/boats.md 3). Returns the parts destroyed (empty for a first install).
inline std::vector<StabledComponent> stage_install(StabledVehicle& ship, uint8_t slot, const aoc::items::ItemInstance& part,
                                                   double now) {
    std::vector<StabledComponent> destroyed;
    auto& components = ship.components;
    for (auto it = components.begin(); it != components.end();)
        if (!it->base && it->slot == slot) {
            destroyed.push_back(*it);
            it = components.erase(it);
        } else {
            ++it;
        }
    components.push_back({slot, false, part});
    ship.updated_at = now;
    return destroyed;
}

// ---- parts and stats --------------------------------------------------------

/// What actually works in each slot: the last part installed there that is
/// not the base, else the base part (docs/boats.md 3, "a non-base part
/// replaces the base part of its slot"). Both stay listed in 235.
inline std::map<uint8_t, const StabledComponent*> effective_components(const StabledVehicle& ship) {
    std::map<uint8_t, const StabledComponent*> out;
    for (const auto& component : ship.components)
        if (component.base && !out.count(component.slot)) out[component.slot] = &component;
    for (const auto& component : ship.components)
        if (!component.base) out[component.slot] = &component;
    return out;
}

/// A part's stat at its quality: `stat_of(item_id, quality, stat name)`,
/// the item catalog's own (design/item-definitions.json, the minimum of the
/// quality's rarity), nothing when the part has no such stat.
using PartStat = std::function<std::optional<double>(uint64_t item_id, uint32_t quality, const std::string& stat)>;

/// A ship's stat: the template's own initializer value (none: 0;
/// NavalVehicleBaseStats is not added) plus each effective part's. Retail's
/// Corsair sails at 100 + its Basic Sails' 120 = 220 (board_stats_corsair_pkt3000).
inline double ship_stat(const Vessel& vessel, const StabledVehicle& ship, const std::string& stat,
                        const PartStat& stat_of) {
    double value = 0;
    if (const auto it = vessel.stats.find(stat); it != vessel.stats.end()) value = it->second;
    for (const auto& [slot, component] : effective_components(ship)) {
        const uint32_t quality = component->item.creation ? component->item.creation->quality : 1;
        if (const auto part = stat_of(component->item.variant.item_id, quality, stat)) value += *part;
    }
    return value;
}

/// EFishSize's bit for a sport-fishing crate by its record name
/// (Crate_Fishing_Small_*, _Medium_, _Large_: the Titanic ones); 0 for
/// anything that is no fish crate.
inline uint32_t fish_size_bit(std::string_view record_name) {
    if (record_name.rfind("Crate_Fishing_Small", 0) == 0) return 2;
    if (record_name.rfind("Crate_Fishing_Medium", 0) == 0) return 4;
    if (record_name.rfind("Crate_Fishing_Large", 0) == 0) return 8;
    return 0;
}

/// What a tank refuses a crate for; nothing when it takes it.
inline std::optional<std::string> tank_refusal(const FishTank& tank, size_t held, uint32_t size_bit,
                                               bool allow_titanic) {
    if (!size_bit) return std::string("Only fish crates go in the holding tank.");
    const bool allowed = (tank.allowed_sizes_mask & size_bit) != 0 || (allow_titanic && size_bit == 8);
    if (!allowed) return std::string("This fish is too large for the holding tank.");
    if (held >= tank.max_fish) return std::string("The holding tank is full.");
    return std::nullopt;
}

// ---- a new ship -------------------------------------------------------------

/// A ship as a purchase makes it: Stabled at `node`, the template's base
/// parts as new item instances (quality 1, durability 0, created now),
/// each marked base, in the record's order.
inline StabledVehicle new_ship(const std::string& guid, const std::string& character_id, const Vessel& vessel,
                               uint64_t node, double now_seconds, const std::function<std::string()>& new_id,
                               uint64_t creation_ticks) {
    StabledVehicle ship;
    ship.guid = guid;
    ship.character_id = character_id;
    ship.template_id = vessel.template_id;
    ship.home_node = node;
    ship.state = CaravanState::Stabled;
    ship.created_at = ship.updated_at = now_seconds;
    for (const auto& part : vessel.base_components) {
        StabledComponent component;
        component.slot = part.slot;
        component.base = true;
        component.item.id = new_id();
        component.item.variant = {part.item_id, 0};
        component.item.creation = aoc::items::ItemCreationState{1, 0.0f, creation_ticks};
        component.item.quantity = 1;
        ship.components.push_back(std::move(component));
    }
    return ship;
}

// ---- the jsonb columns ------------------------------------------------------
// A part is items::item_json (items/item_instance_json.h) with its slot and whether it is the template's own.

inline nlohmann::json components_json(const std::vector<StabledComponent>& components) {
    auto out = nlohmann::json::array();
    for (const auto& component : components) {
        auto entry = aoc::items::item_json(component.item);
        entry["slot"] = component.slot;
        entry["base"] = component.base;
        out.push_back(std::move(entry));
    }
    return out;
}
inline std::vector<StabledComponent> components_from_json(const nlohmann::json& in) {
    if (!in.is_array()) throw std::runtime_error("a ship's components are an array");
    std::vector<StabledComponent> out;
    for (const auto& entry : in)
        out.push_back({entry.at("slot").get<uint8_t>(), entry.value("base", false), aoc::items::item_from_json(entry)});
    return out;
}
inline nlohmann::json fish_json(const std::vector<StoredFish>& fish) {
    auto out = nlohmann::json::array();
    for (const auto& each : fish)
        out.push_back({{"tank_slot", each.tank_slot}, {"slot", each.slot}, {"item", aoc::items::item_json(each.item)}});
    return out;
}
inline std::vector<StoredFish> fish_from_json(const nlohmann::json& in) {
    if (!in.is_array()) throw std::runtime_error("a ship's fish are an array");
    std::vector<StoredFish> out;
    for (const auto& entry : in)
        out.push_back({entry.at("tank_slot").get<uint8_t>(), entry.at("slot").get<uint32_t>(),
                       aoc::items::item_from_json(entry.at("item"))});
    return out;
}

}  // namespace aoc::world::boats
