// ============================================================================
//  features/freeholds/net/freehold_buildings.cpp -- see freehold_buildings.h and docs/freeholds.md, "What stands".
// ============================================================================
#include "features/freeholds/net/freehold_buildings.h"

#include "features/freeholds/data/freehold_layout.h"
#include "features/freeholds/net/freehold_views.h"
#include "features/freeholds/wire/freehold_open_codec.h"
#include "net/emitters/quest_object_emitter.h"
#include "net/npc/npc_emitter.h"
#include "world/monster_population.h"
#include "world/within_radius.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace aoc::freeholds {

using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::FreeholdOpenCodec;

namespace {

// The Blueprint's origin and yaw: where the buildings are opened, and where the estate is for the radius (aoc::world::within_radius
// takes anything with x_cm, y_cm and z_cm). The well and the buildings are within about 40 m of it, and the radius is 250 m.
FreeholdTransform origin_of(const EstatePlacement& placement) {
    return FreeholdTransform{placement.x, placement.y, placement.z, placement.yaw};
}

// Where the well is opened: the layout's offset turned by the yaw, at the height the generator found the ground under the well plus
// FreeholdLayout::kWellZ (docs/freeholds.md, "Placement": z is the ground under the house centre, well_z the ground under the well).
FreeholdTransform well_at(const EstatePlacement& placement) {
    auto at = FreeholdLayout::part_at(origin_of(placement), FreeholdLayout::kWellX, FreeholdLayout::kWellY, FreeholdLayout::kWellZ);
    at.z_cm = placement.well_z;
    return at;
}

// Where the chest of the Blueprint `variant` is opened: its offset turned by the placement's yaw, at the placement's z plus the
// offset's, with the chest's own yaw added to the placement's (FreeholdLayout::chest_offset). The probe of 2026-10-14 opened
// Miraleth_S_101's chest so, and F on it reached the server (docs/freeholds.md, "Probe 2026-10-14").
FreeholdTransform chest_at(const EstatePlacement& placement, FreeholdVariant variant) {
    return FreeholdLayout::part_at(origin_of(placement), FreeholdLayout::chest_offset(variant));
}

// Where the bed of the Blueprint `variant` is opened: the house's place composed with the bed's own in the house, turned by the
// placement's yaw, at the placement's z plus the offset's, with the bed's own yaw added to the placement's
// (FreeholdLayout::bed_offset). It stands on top of the bed the client builds with the house, which took no F (docs/freeholds.md,
// "Probe 2026-10-14").
FreeholdTransform bed_at(const EstatePlacement& placement, FreeholdVariant variant) {
    return FreeholdLayout::part_at(origin_of(placement), FreeholdLayout::bed_offset(variant));
}

// The name of an estate's part: in the key its GUID block is allocated under and in the log lines of its open and close.
const char* part_name(FreeholdBuildings::Kind kind) {
    switch (kind) {
    case FreeholdBuildings::Kind::Well: return "well";
    case FreeholdBuildings::Kind::House: return "house";
    case FreeholdBuildings::Kind::Chest: return "chest";
    case FreeholdBuildings::Kind::Bed: return "bed";
    }
    return "house";
}

// The pieces of furniture a pawn's 78 can name, in the order they are looked up in: a component names exactly one of them.
constexpr std::array<FreeholdBuildings::Kind, 2> kFurniture{FreeholdBuildings::Kind::Chest, FreeholdBuildings::Kind::Bed};

std::string_view blueprint_of(FreeholdBuilding building) {
    switch (building) {
    case FreeholdBuilding::Freehold01: return "BP_MvP_Freehold_01";
    case FreeholdBuilding::Freehold02: return "BP_MvP_Freehold_02";
    case FreeholdBuilding::Freehold03: return "BP_MvP_Freehold_03";
    }
    return "BP_MvP_Freehold";
}

// An estate for a log line: its name, or its id for one the catalog does not hold.
std::string label_of(const FreeholdEstate* estate, int64_t id) {
    return estate ? estate->name : fmt::format("estate {:#x}", static_cast<uint64_t>(id));
}

// Whether `part` is the actor `actor` and its open is whole: the client has it.
bool whole_open(const std::optional<FreeholdViews::Part>& part, uint64_t actor) {
    return part && part->actor == actor && part->delivery.opened;
}

}  // namespace

std::optional<FreeholdBuilding> FreeholdBuildings::building_for(const FreeholdEstate& estate) {
    if (!estate.placement || !sink_.owned(estate.id)) return std::nullopt;
    const auto variant = FreeholdLayout::variant_of(estate.name);
    if (!variant || !FreeholdLayout::house_stands(*variant, estate.placement->spread, estate.placement->house_decal_depth))
        return std::nullopt;
    switch (*variant) {
    case FreeholdVariant::Freehold01: return FreeholdBuilding::Freehold01;
    case FreeholdVariant::Freehold02: return FreeholdBuilding::Freehold02;
    case FreeholdVariant::Freehold03: return FreeholdBuilding::Freehold03;
    }
    return std::nullopt;
}

std::optional<FreeholdTransform> FreeholdBuildings::place_of(const FreeholdEstate& estate, Kind kind) {
    if (!estate.placement) return std::nullopt;
    switch (kind) {
    case Kind::Well: return well_at(*estate.placement);
    case Kind::Chest:
    case Kind::Bed: {
        // The Blueprint of the estate's size decides the offset; a name with no size letter has none to pick.
        const auto variant = FreeholdLayout::variant_of(estate.name);
        if (!variant) return std::nullopt;
        if (kind == Kind::Bed) return bed_at(*estate.placement, *variant);
        return chest_at(*estate.placement, *variant);
    }
    case Kind::House: break;
    }
    return std::nullopt;
}

std::optional<FIntrepidNetworkGUID> FreeholdBuildings::guid_of(const FreeholdEstate& estate, Kind kind) {
    // A well, a chest or a bed is recorded where it stands, so that the pawn's 78 can name it; one that has no place is not shown.
    std::optional<FreeholdTransform> place;
    if (kind != Kind::House) {
        place = place_of(estate, kind);
        if (!place) return std::nullopt;
    }
    auto& slots = guids_[estate.id];
    auto& slot = kind == Kind::Well    ? slots.well
                 : kind == Kind::Chest ? slots.chest
                 : kind == Kind::Bed   ? slots.bed
                                       : slots.house;
    if (slot) return slot;
    const auto key = fmt::format("freehold:{:#x}:{}", static_cast<uint64_t>(estate.id), part_name(kind));
    const auto block = sink_.allocate_block(key);
    if (!block.is_valid()) {
        spdlog::warn("[Freehold] {}: no NetGUID block for {}, so it is not shown", estate.name, key);
        return std::nullopt;
    }
    slot = aoc::net::NpcEmitter::mint(block, /*component_count=*/0, /*has_appearance=*/false).actor;
    if (place) sites_.insert_or_assign(slot->ObjectId, Site{kind, estate.id, *slot, *place});
    return slot;
}

const FreeholdBuildings::Site* FreeholdBuildings::site_of(uint64_t actor, Kind kind) const {
    const auto found = sites_.find(actor);
    if (found == sites_.end() || found->second.kind != kind) return nullptr;
    return &found->second;
}

const FreeholdBuildings::Site* FreeholdBuildings::site_named(const FIntrepidNetworkGUID& interactable, Kind kind) const {
    constexpr uint64_t offset = aoc::net::QuestObjectEmitter::kInteractableOffset;
    if (interactable.ObjectId < offset) return nullptr;
    const auto* site = site_of(interactable.ObjectId - offset, kind);
    if (!site) return nullptr;
    // The id, the server id and the randomizer of the component the open names, not just the id: the actor's own GUID, which is two
    // lower, has none of the three of any component.
    const auto expected = aoc::net::QuestObjectEmitter::interactable(site->actor);
    if (interactable.ObjectId != expected.ObjectId || interactable.ServerId != expected.ServerId ||
        interactable.Randomizer != expected.Randomizer)
        return nullptr;
    return site;
}

std::optional<FreeholdBuildings::NamedWell> FreeholdBuildings::well_named(const FIntrepidNetworkGUID& interactable) const {
    const auto* site = site_named(interactable, Kind::Well);
    if (!site) return std::nullopt;
    return NamedWell{site->estate, site->actor};
}

int64_t FreeholdBuildings::estate_of_well(uint64_t actor) const {
    const auto* site = site_of(actor, Kind::Well);
    return site ? site->estate : 0;
}

std::optional<FreeholdBuildings::WellAnchor> FreeholdBuildings::well_anchor(const ClientState& cs, uint64_t actor) const {
    const auto* site = site_of(actor, Kind::Well);
    if (!site) return std::nullopt;
    WellAnchor anchor;
    anchor.x = site->at.x_cm;
    anchor.y = site->at.y_cm;
    anchor.well_z = site->at.z_cm;
    const auto seen = cs.freehold_views.estates.find(site->estate);
    anchor.open = seen != cs.freehold_views.estates.end() && whole_open(seen->second.well, actor);
    return anchor;
}

std::optional<FreeholdBuildings::NamedFurniture> FreeholdBuildings::furniture_named(const FIntrepidNetworkGUID& interactable) const {
    // Each kind is asked for by itself: a component that names a chest is never answered as a bed, nor the reverse.
    for (const auto kind : kFurniture) {
        if (const auto* site = site_named(interactable, kind)) return NamedFurniture{site->estate, site->actor, kind};
    }
    return std::nullopt;
}

std::optional<FreeholdBuildings::FurnitureAnchor> FreeholdBuildings::furniture_anchor(const ClientState& cs, uint64_t actor) const {
    for (const auto kind : kFurniture) {
        const auto* site = site_of(actor, kind);
        if (!site) continue;
        FurnitureAnchor anchor;
        anchor.x = site->at.x_cm;
        anchor.y = site->at.y_cm;
        anchor.z = site->at.z_cm;
        anchor.kind = kind;
        const auto seen = cs.freehold_views.estates.find(site->estate);
        anchor.open = seen != cs.freehold_views.estates.end() &&
                      whole_open(kind == Kind::Chest ? seen->second.chest : seen->second.bed, actor);
        return anchor;
    }
    return std::nullopt;
}

bool FreeholdBuildings::close_part(ClientState& cs, const std::string& client_key, std::optional<FreeholdViews::Part>& part,
                                   const std::string& what) {
    // Never mid-delivery: an open whose fragments are still going out is finished first (push_parts) and closed on a later tick,
    // as every other pool user does (src/net/world_state/skeletal_mesh_actors.cpp:51-53). A close on a channel the client has no
    // actor on answers with a lost connection.
    if (!part->delivery.opened) return false;
    // Closed, or abandoned where the close could not go out: either way nothing is left of it here to close again.
    const bool closed = sink_.close_and_release(cs, client_key, part->channel, part->actor);
    spdlog::info("[Freehold] close {} actor={:#x} ch={} to {}{}", what, part->actor, part->channel, client_key,
                 closed ? "" : " (abandoned: the close could not be sent)");
    part.reset();
    return true;
}

void FreeholdBuildings::close_parts(ClientState& cs, const std::string& client_key, const FreeholdEstateCatalog& catalog,
                                    const std::array<double, 3>& position, double close_radius_cm) {
    auto& estates = cs.freehold_views.estates;
    for (auto it = estates.begin(); it != estates.end();) {
        const auto* estate = catalog.find(it->first);
        const bool inside =
            estate && estate->placement && aoc::world::within_radius(origin_of(*estate->placement), position, close_radius_cm);
        auto& parts = it->second;
        // The house that stands against the one that should: gone with the estate beyond the band, and closed when the estate was
        // given up. The chest and the bed stand with the house and go with it: wherever no house is wanted, they are closed too.
        // The well stays while the estate is near.
        std::optional<FreeholdBuilding> wanted;
        if (inside && (parts.building || parts.chest || parts.bed)) wanted = building_for(*estate);
        if (parts.building && parts.building->building != wanted)
            close_part(cs, client_key, parts.building,
                       label_of(estate, it->first) + " " + std::string(blueprint_of(*parts.building->building)));
        if (parts.chest && !wanted) close_part(cs, client_key, parts.chest, label_of(estate, it->first) + " chest");
        if (parts.bed && !wanted) close_part(cs, client_key, parts.bed, label_of(estate, it->first) + " bed");
        if (parts.well && !inside) close_part(cs, client_key, parts.well, label_of(estate, it->first) + " well");
        if (parts.well || parts.building || parts.chest || parts.bed) ++it;
        else it = estates.erase(it);
    }
}

void FreeholdBuildings::push_parts(ClientState& cs, const std::string& client_key) {
    for (auto& entry : cs.freehold_views.estates) {
        for (auto* part : {&entry.second.building, &entry.second.well, &entry.second.chest, &entry.second.bed})
            if (*part && !(*part)->delivery.opened) sink_.deliver(cs, client_key, (*part)->channel, (*part)->delivery);
    }
}

FreeholdBuildings::Outcome FreeholdBuildings::open_building(ClientState& cs, const std::string& client_key,
                                                            const FreeholdEstate& estate, FreeholdBuilding building) {
    const auto actor = guid_of(estate, Kind::House);
    if (!actor) return Outcome::Waiting;
    // An actor whose last channel the client has not acknowledged the close of, or that was stranded, waits: acquire_channel
    // answers 0 for it as well, and that must not be read as a spent pool.
    if (!cs.population_channels.may_open(actor->ObjectId)) return Outcome::Waiting;
    const auto channel = sink_.acquire_channel(cs, actor->ObjectId);
    if (!channel) return Outcome::PoolSpent;
    // A bare class open with no property block: how the probe's four Blueprints drew (docs/freeholds.md, "Building probe
    // 2026-10-10"; freehold_open_codec.h).
    auto fragments = FreeholdOpenCodec::building_open(building, *actor, origin_of(*estate.placement), channel,
                                                      sink_.open_sequence(cs, channel));
    auto& part = cs.freehold_views.estates[estate.id].building.emplace();
    part.channel = channel;
    part.actor = actor->ObjectId;
    part.building = building;
    part.delivery.fragments = std::move(fragments);
    sink_.deliver(cs, client_key, channel, part.delivery);
    spdlog::info("[Freehold] open {} {} actor={:#x} ch={} to {}", estate.name, blueprint_of(building), actor->ObjectId, channel,
                 client_key);
    return Outcome::Opened;
}

FreeholdBuildings::Outcome FreeholdBuildings::open_interactable(ClientState& cs, const std::string& client_key,
                                                                const FreeholdEstate& estate, Kind kind) {
    const auto inputs = sink_.well_inputs();
    if (!inputs) {
        if (!well_inputs_warned_) {
            well_inputs_warned_ = true;
            spdlog::warn("[Freehold] no well, chest or bed is opened: the quest objects give them no default input and no class checksum");
        }
        return Outcome::Waiting;
    }
    const auto viewer = sink_.viewer(client_key);
    if (!viewer) return Outcome::Waiting;
    const auto actor = guid_of(estate, kind);
    if (!actor) return Outcome::Waiting;
    // The place guid_of recorded with the actor is the one opened and the one the anchors answer with.
    const auto* site = site_of(actor->ObjectId, kind);
    if (!site) return Outcome::Waiting;
    if (!cs.population_channels.may_open(actor->ObjectId)) return Outcome::Waiting;
    const auto channel = sink_.acquire_channel(cs, actor->ObjectId);
    if (!channel) return Outcome::PoolSpent;
    const auto sequence = sink_.open_sequence(cs, channel);
    // The bed's own input is the Blueprint's (FreeholdOpenCodec::kBedPid), so it is not handed the quest objects' default one.
    auto fragments = kind == Kind::Well
                         ? FreeholdOpenCodec::well_open(*actor, site->at, inputs->pid, *viewer, inputs->class_checksum, channel,
                                                        sequence)
                     : kind == Kind::Chest
                         ? FreeholdOpenCodec::chest_open(*actor, site->at, inputs->pid, *viewer, inputs->class_checksum, channel,
                                                         sequence)
                         : FreeholdOpenCodec::bed_open(*actor, site->at, *viewer, inputs->class_checksum, channel, sequence);
    auto& view = cs.freehold_views.estates[estate.id];
    auto& part = (kind == Kind::Well ? view.well : kind == Kind::Chest ? view.chest : view.bed).emplace();
    part.channel = channel;
    part.actor = actor->ObjectId;
    part.delivery.fragments = std::move(fragments);
    sink_.deliver(cs, client_key, channel, part.delivery);
    spdlog::info("[Freehold] open {} {} actor={:#x} ch={} to {}", estate.name, part_name(kind), actor->ObjectId, channel, client_key);
    return Outcome::Opened;
}

void FreeholdBuildings::open_parts(ClientState& cs, const std::string& client_key, const FreeholdEstateCatalog& catalog,
                                   const std::array<double, 3>& position, double radius_cm, int opens_per_tick) {
    int opened = 0;
    for (const auto& estate : catalog.estates()) {
        if (opened >= opens_per_tick) return;
        if (!estate.placement || !aoc::world::within_radius(origin_of(*estate.placement), position, radius_cm)) continue;
        const auto seen = cs.freehold_views.estates.find(estate.id);
        const bool has_building = seen != cs.freehold_views.estates.end() && seen->second.building;
        const bool has_well = seen != cs.freehold_views.estates.end() && seen->second.well;
        const bool has_chest = seen != cs.freehold_views.estates.end() && seen->second.chest;
        const bool has_bed = seen != cs.freehold_views.estates.end() && seen->second.bed;
        // The house that should stand: the chest and the bed stand where it does, and nowhere else.
        const auto wanted = building_for(estate);
        // Whether the house stands for this connection: in its view, or opened in this pass. One that waits keeps its chest and bed away.
        bool shows_house = has_building;
        // A house that is still going out holds its place, even if the estate was given up meanwhile: close_parts closes it once it
        // is whole. So does a chest, and so does a bed.
        if (!has_building && wanted) {
            const auto outcome = open_building(cs, client_key, estate, *wanted);
            if (outcome == Outcome::PoolSpent) return;
            if (outcome == Outcome::Opened) {
                ++opened;
                shows_house = true;
            }
        }
        if (opened >= opens_per_tick) return;
        if (!has_well) {
            const auto outcome = open_interactable(cs, client_key, estate, Kind::Well);
            if (outcome == Outcome::PoolSpent) return;
            if (outcome == Outcome::Opened) ++opened;
        }
        if (opened >= opens_per_tick) return;
        if (!has_chest && wanted && shows_house) {
            const auto outcome = open_interactable(cs, client_key, estate, Kind::Chest);
            if (outcome == Outcome::PoolSpent) return;
            if (outcome == Outcome::Opened) ++opened;
        }
        if (opened >= opens_per_tick) return;
        if (!has_bed && wanted && shows_house) {
            const auto outcome = open_interactable(cs, client_key, estate, Kind::Bed);
            if (outcome == Outcome::PoolSpent) return;
            if (outcome == Outcome::Opened) ++opened;
        }
    }
}

void FreeholdBuildings::tick(::ClientTable& clients, double radius_cm, int tick_ms, int opens_per_tick) {
    const auto now = std::chrono::steady_clock::now();
    if (now < next_tick_) return;
    next_tick_ = now + std::chrono::milliseconds(tick_ms);

    const auto& catalog = sink_.estates();
    const double close_radius_cm = radius_cm * aoc::world::MonsterPopulation::kCloseRadiusScale;
    for (auto& [client_key, cs] : clients) {
        if (cs.phase < ClientState::CONNECTED || !cs.world_bootstrap_complete || !cs.position_current) continue;
        const std::array<double, 3> position = *cs.position_current;
        // What the client has acknowledged the close of goes back to the pool first, so that this tick can use it.
        sink_.reclaim_channels(cs);
        close_parts(cs, client_key, catalog, position, close_radius_cm);
        // A full ack window holds every send below (world_traffic_window.h); the closes above are not held.
        if (!cs.world_traffic_ready(client_key)) continue;
        push_parts(cs, client_key);
        open_parts(cs, client_key, catalog, position, radius_cm, opens_per_tick);
    }
}

}  // namespace aoc::freeholds
