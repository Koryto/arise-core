#pragma once
// What a boat's opens carry besides their class and where they stand
// (docs/boats.md 5.2-5.4), built here so a test builds the very opens the
// server sends (test_boat_codecs), the way net/npc/summoned_mount.h builds a
// mount's:
//
//  * the ship's (BP_CorsairBase, BP_NodeCaravel, BP_RowBoatBase): its parts
//    named under the actor at ShipLayout's offsets and bound by retail's
//    blocks -- the AlignmentComponent, InteractInfo's CreatureOwnerGuid,
//    BaseCharacterInfo, CombatInfo, the AbilityComponent's RecordsToLoad,
//    the nine stat rows and the rider's InteractableComponent. The rider's
//    animation class goes out with them (ClassSpawnOptions::class_exports).
//  * the rest of its parts, in bunches of their own on the ship's channel
//    right after the open (`ship_extras_payloads`): every boat's body --
//    CharacterMesh0 and the WaterShapeComponent named only, the
//    StabledVehicleComponent bound and empty -- and the Corsair's other ten.
//    Retail's first fragment carries fourteen exports and its second its own
//    export section with the rest, which NpcEmitter::open_pieces cannot cut:
//    its exports must fit one 7000-bit piece.
//  * a fish tank's and the radar station's: attached to the ship's mesh at
//    the "Hull" socket, with their own parts; a tank's StorageComponent too.
#include "net/boats/ship_layout.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/ability_component_codec.h"
#include "protocol/emit/alignment_codec.h"
#include "protocol/emit/boats/ship_open_codec.h"
#include "protocol/emit/mount_link_codec.h"
#include "protocol/emit/package_map_exporter.h"
#include "world/boats/boat_catalog.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::net::boats {

using Guid = std::array<uint32_t, 4>;

/// The Instigator alignment (world::MonsterDefinition::kInstigatorAlignment):
/// every boat actor's own, keyed by its CharacterGuid.
inline constexpr uint64_t kInstigatorAlignment = 0x5429e51308810000ULL;
/// Combatant: a boat actor's own while it stands in a lawless zone that assigns
/// it, keyed by a guid of its own and with no timer (the Corsair, its tanks and
/// its radar in deploy_open_*_pkt26xx; docs/lawless-zones.md section 2.2).
inline constexpr uint64_t kCombatantAlignment = 0x5429e458e6930008ULL;

/// A boat actor's own alignment list: Combatant with `zone_combatant` while a
/// lawless zone holds the boat (all zero: none), then Instigator with
/// `instigator` -- the ship's CharacterGuid, or a part's and then the ship's.
/// Retail's order in all four captured opens (docs/boats.md 4.3).
inline std::vector<protocol::emit::Alignment> boat_own_alignments(const Guid& zone_combatant, std::vector<Guid> instigator) {
    std::vector<protocol::emit::Alignment> out;
    if (zone_combatant != Guid{}) out.push_back({kCombatantAlignment, {zone_combatant}});
    out.push_back({kInstigatorAlignment, std::move(instigator)});
    return out;
}

/// A ship's AlignmentComponent block (its open's, and the whole container
/// again when it changes, `GameServer::refresh_ship_alignment`): inherited, its
/// owner's live list as the owner's own pawn carries it; own, `boat_own_alignments`.
inline protocol::emit::BunchWriter ship_alignment_block(const protocol::emit::FIntrepidNetworkGUID& ship,
                                                        const std::vector<protocol::emit::Alignment>& owner_alignments,
                                                        const Guid& character_guid, const Guid& zone_combatant) {
    return protocol::emit::write_subobject_rep_layout_block(
        ShipLayout::at(ship, ShipLayout::kAlignment),
        protocol::emit::AlignmentCodec::inherited_and_own_properties(
            owner_alignments, boat_own_alignments(zone_combatant, {character_guid})));
}

/// A fish tank's or the radar's AlignmentComponent block. A tank inherits the
/// ship's own list (pkt2701, pkt2703); the radar carries its own alone
/// (pkt2705). Its own: `boat_own_alignments` with its CharacterGuid and the ship's.
inline protocol::emit::BunchWriter part_alignment_block(const protocol::emit::FIntrepidNetworkGUID& part, bool tank,
                                                        const Guid& own_guid, const Guid& zone_combatant,
                                                        const Guid& ship_guid, const Guid& ship_zone_combatant) {
    namespace emit = protocol::emit;
    const auto own = boat_own_alignments(zone_combatant, {own_guid, ship_guid});
    return emit::write_subobject_rep_layout_block(
        ShipLayout::at(part, AttachmentLayout::kAlignment),
        tank ? emit::AlignmentCodec::inherited_and_own_properties(boat_own_alignments(ship_zone_combatant, {ship_guid}), own)
             : emit::AlignmentCodec::alignments_properties(own));
}
inline constexpr uint64_t kHealthStat = 0x0000631f5cd65678ULL, kMaxHealthStat = 0x0000631f5d125679ULL,
                          kManaStat = 0x0000634d48455678ULL, kMaxManaStat = 0x0000634d486d5679ULL,
                          kMoveSpeedMultStat = 0x00006357c09a5679ULL, kPhysicalPenetrationStat = 0x000063727e7656d0ULL,
                          kMagicalPenetrationStat = 0x000063727e7756e2ULL, kStealthLevelStat = 0x5429e7c0562f018eULL,
                          kCharacterTypeStat = 0x5429e594439b0079ULL;
/// The row MoveSpeedMult has in a boat's everyone-proxy array: what an anchor
/// sets to 0 and its raise back to 1 (anchor_stats_corsair_pkt145).
inline constexpr uint32_t kMoveSpeedMultRow = 8;

/// The nine rows retail's boat opens carry on StatRepInt32EveryoneProxy
/// (deploy_open_corsair_pkt2669 block 6, row_open_rowboat_pkt555 block 6,
/// deploy_open_radar_pkt2705 block 6): health, mana 1, MoveSpeedMult 1,
/// penetration 1, stealth 1 and, in row 16, the stat that tells the boats
/// apart -- Naval_SailSpeedMax on a ship, CharacterType 2 on the radar.
inline std::vector<protocol::emit::ShipOpenCodec::StatRow> everyone_stats(float max_health, uint64_t row16_stat,
                                                                          float row16_value) {
    return {{17, kHealthStat, max_health},       {3, kMaxHealthStat, max_health},
            {18, kManaStat, 1.0f},               {6, kMaxManaStat, 1.0f},
            {kMoveSpeedMultRow, kMoveSpeedMultStat, 1.0f},
            {10, kPhysicalPenetrationStat, 1.0f}, {12, kMagicalPenetrationStat, 1.0f},
            {14, kStealthLevelStat, 1.0f},       {16, row16_stat, row16_value}};
}
inline std::vector<protocol::emit::ShipOpenCodec::StatRow> radar_stats() {
    return everyone_stats(4500000.0f, kCharacterTypeStat, 2.0f);
}

/// The rider's interaction point and who may use it.
struct RiderPoint {
    uint64_t definition = 0;               // NavalVessel_Interaction
    std::string socket, detach_socket;
    uint32_t rotation_leaf = 24;           // 24 (Corsair) or 23 (Rowboat)
    double rotation_yaw = 180;
    std::string animation_class;           // "<package>.<Class>"; empty: no AttachmentAnimation
    // Individual to the owner (the Corsair's, retail), or Public with one
    // empty guid as retail's Rowboat carries it.
    bool individual = true;
};

struct ShipOpen {
    protocol::emit::FIntrepidNetworkGUID actor{};
    std::string class_path;
    std::array<double, 3> location{};
    double yaw = 0;
    std::optional<std::array<double, 3>> scale3;          // the Rowboat's 0.5 x 0.4 x 0.75
    uint8_t movement_mode = protocol::emit::ShipOpenCodec::kMoveSwimming;
    std::optional<bool> swimming_at_top;
    std::optional<float> transform_time;
    uint64_t guid_handle = protocol::emit::ShipOpenCodec::kVehicleOwnersGuid;
    Guid actor_guid{};                     // VehicleOwnersGuid (the owner) or ItemInstanceGuid (the Rowboat item)
    Guid owner{};                          // CreatureOwnerGuid, the ride input's owner
    std::string owner_name;
    Guid character_guid{};                 // the ship's own CharacterGuid
    std::string name;                      // CharacterName; empty: not sent (the Rowboat)
    std::vector<protocol::emit::Alignment> owner_alignments;   // inherited: the owner's live list
    Guid zone_combatant{};                 // its own Combatant's guid while a lawless zone holds it; all zero: none
    std::vector<uint64_t> records_to_load;
    std::vector<protocol::emit::ShipOpenCodec::StatRow> stats;
    uint32_t stat_key = 19;
    std::optional<RiderPoint> rider;
    std::vector<std::pair<std::string, uint64_t>> exports;   // the parts the open names
    bool stabled_vehicle_component = true;
};

/// The parts the open itself names: those its blocks bind and the rider's
/// interaction needs at once -- the AlignmentComponent, InteractInfo,
/// BaseCharacterInfo, CombatInfo, AbilityComponent, StatsComponent and the
/// helm's InteractableComponent. With the class and the rider's animation
/// class that is about 6500 bits of exports; one part more of the Corsair's
/// passes the 7000-bit piece an open's exports must fit
/// (NpcEmitter::open_pieces; ten came to 8081). Every other part goes in
/// bunches of its own on the ship's channel right after the open
/// (`ship_extras_payloads`), as retail's second fragment carries the rest of
/// its exports in a section of its own.
inline bool exported_in_open(uint64_t offset) {
    switch (offset) {
    case ShipLayout::kAlignment:
    case ShipLayout::kInteractInfo:
    case ShipLayout::kCharacterInfo:
    case ShipLayout::kCombatInfo:
    case ShipLayout::kAbility:
    case ShipLayout::kStats:
    case ShipLayout::kInteractable:
        return true;
    default:
        return false;
    }
}
/// Every boat's body, named right after its open whatever else is sent:
/// CharacterMesh0 (what the rider's seat, the climb splines, the ports and
/// the tanks and radar hang on), the StabledVehicleComponent (bound, empty),
/// the WaterShapeComponent (the helmsman's controller attaches to it), and
/// for the Corsair its Pawn-blocking hull/wheel/rudder StaticMeshComponents.
inline bool body_part(uint64_t offset) {
    return offset == ShipLayout::kMesh || offset == ShipLayout::kStabledVehicle || offset == ShipLayout::kWaterShape ||
           offset == ShipLayout::kSmHull || offset == ShipLayout::kSmWheel || offset == ShipLayout::kSmRudder;
}

inline ClassSpawnOptions ship_open_options(const ShipOpen& ship) {
    namespace emit = protocol::emit;
    using emit::ShipOpenCodec;
    const auto part = [&](uint64_t offset) { return ShipLayout::at(ship.actor, offset); };
    ClassSpawnOptions options;
    for (const auto& [name, offset] : ship.exports)
        if (exported_in_open(offset)) options.components.push_back({name, part(offset)});
    if (ship.scale3) options.scale3 = *ship.scale3;
    const auto append = [&options](const emit::BunchWriter& written) {
        options.blocks.write_bit_range(written.data(), 0, written.bit_pos());
    };
    const auto named = [&](uint64_t offset) {
        for (const auto& [name, at] : ship.exports)
            if (at == offset) return true;
        return false;
    };
    // Who it stands with: its owner's alignments, inherited, and its own.
    if (named(ShipLayout::kAlignment))
        append(ship_alignment_block(ship.actor, ship.owner_alignments, ship.character_guid, ship.zone_combatant));
    if (named(ShipLayout::kInteractInfo))
        append(emit::MountLinkCodec::creature_owner(
            {part(ShipLayout::kInteractInfo).ObjectId, ship.actor.ServerId, ship.actor.Randomizer}, ship.owner));
    if (named(ShipLayout::kCharacterInfo))
        append(ShipOpenCodec::character_info(part(ShipLayout::kCharacterInfo), ship.character_guid, ship.name,
                                             ship.owner_name, ship.actor.ServerId));
    if (named(ShipLayout::kCombatInfo))
        append(ShipOpenCodec::combat_info(part(ShipLayout::kCombatInfo), emit::MountLinkCodec::kMountAlignmentContext));
    if (named(ShipLayout::kAbility) && !ship.records_to_load.empty())
        append(emit::AbilityComponentCodec::records_to_load_block_at(part(ShipLayout::kAbility), ship.records_to_load));
    if (named(ShipLayout::kStats) && !ship.stats.empty())
        append(ShipOpenCodec::delta_block(part(ShipLayout::kStats),
                                          ShipOpenCodec::stat_rows(ShipOpenCodec::kEveryoneStats, ship.stat_key, 0,
                                                                   ship.stats)));
    if (named(ShipLayout::kInteractable) && ship.rider) {
        const auto& rider = *ship.rider;
        ShipOpenCodec::InteractionPoint point;
        point.element = emit::MountLinkCodec::kRiderZone;
        point.definition = rider.definition;
        point.can_attach = true;
        point.socket = rider.socket;
        if (!rider.animation_class.empty()) {
            options.class_exports.push_back(rider.animation_class);
            point.animation = NpcEmitter::class_reference(rider.animation_class);
        }
        point.detach_socket = rider.detach_socket;
        if (rider.rotation_leaf == 23) point.rotation_yaw = rider.rotation_yaw;
        else point.interaction_rotation_yaw = rider.rotation_yaw;
        ShipOpenCodec::InputState ride;
        ride.element = emit::MountLinkCodec::kRiderZone;
        if (rider.individual) {
            ride.current = ShipOpenCodec::kIndividual;
            ride.current_guids = std::vector<Guid>{ship.owner};
            ride.cached = ShipOpenCodec::kIndividual;
            ride.cached_guids = std::vector<Guid>{ship.owner};
        } else {
            ride.current = ShipOpenCodec::kPublic;
            ride.current_guids = std::vector<Guid>{Guid{}};
            ride.cached = ShipOpenCodec::kPublic;
        }
        append(ShipOpenCodec::interactable(part(ShipLayout::kInteractable), {point},
                                           ShipOpenCodec::public_except({ride})));
    }
    return options;
}

inline protocol::emit::BunchWriter ship_actor_state(const ShipOpen& ship) {
    protocol::emit::ShipOpenCodec::ShipActor actor;
    actor.actor = ship.actor;
    actor.location = ship.location;
    actor.yaw = ship.yaw;
    actor.movement_mode = ship.movement_mode;
    actor.swimming_at_top = ship.swimming_at_top;
    actor.transform_time = ship.transform_time;
    actor.guid_handle = ship.guid_handle;
    actor.guid = ship.actor_guid;
    return protocol::emit::ShipOpenCodec::ship_actor_state(actor);
}

/// The parts the open does not name, by retail's names, in bunches of their
/// own for the ship's channel right after it (each an export section, the
/// ship as every export's outer, then its blocks; under 7000 bits):
///  * first the body (`body_part`), every boat's: CharacterMesh0 and the
///    WaterShapeComponent named only, the StabledVehicleComponent bound and
///    empty (`stabled_vehicle_component`);
///  * then, with `deck_parts` (the Corsair's, config/boats.json
///    ship_extra_components), its other ten, five a bunch: the climb splines
///    and the ports attached to the mesh at "Hull", the ramps' and the
///    ladder's climb interactables (PID_Climb).
struct StabledBoatData {
    Guid owner{};
    uint64_t caravan_base = 0;
    /// Its parts, the Sail among them (#1821): after the body, `kPartsPerBunch` a bunch (ShipOpenCodec::stabled_vehicle_parts).
    std::vector<protocol::emit::StabledVehicleCodec::Component> parts;
};
/// Parts a bunch: five of retail's (about 1100 bits each) stay under the 7000 bits of one.
inline constexpr size_t kPartsPerBunch = 5;

inline std::vector<protocol::emit::BunchWriter> ship_extras_payloads(
        const protocol::emit::FIntrepidNetworkGUID& actor, const std::vector<std::pair<std::string, uint64_t>>& exports,
        bool deck_parts = true, bool stabled_vehicle_component = true,
        std::optional<StabledBoatData> stabled_boat = std::nullopt) {
    namespace emit = protocol::emit;
    using emit::ShipOpenCodec;
    constexpr uint64_t kClimb = 0x5429e8b84afd0001ULL;   // PID_Climb
    const auto mesh = ShipLayout::at(actor, ShipLayout::kMesh);
    std::vector<std::pair<std::string, uint64_t>> body, deck;
    bool has_naval_deck = false;
    auto has_offset = [&](uint64_t off) {
        return std::any_of(body.begin(), body.end(), [off](const auto& p) { return p.second == off; });
    };
    for (const auto& entry : exports) {
        if (entry.second == ShipLayout::kRampSpline1) has_naval_deck = true;
        if (exported_in_open(entry.second)) continue;
        if (body_part(entry.second)) body.push_back(entry);
        else if (deck_parts) deck.push_back(entry);
    }
    // BP_CorsairBase's walkable hull, wheel and rudder static meshes (BP_CorsairBase.json): always exported in the body
    // bunch for Corsair ships so deck MovementBase references resolve by GUID on both owner and observers (#1333).
    // BP_NodeCaravel / BP_CaravelBase have no SM_Hull/SM_Wheel/SM_Rudder subobjects (walkable hull is CharacterMesh0).
    if (has_naval_deck) {
        for (const auto& [name, off] : std::array<std::pair<const char*, uint64_t>, 3>{
                 {{"SM_Hull", ShipLayout::kSmHull}, {"SM_Wheel", ShipLayout::kSmWheel}, {"SM_Rudder", ShipLayout::kSmRudder}}})
            if (!has_offset(off)) body.emplace_back(name, off);
    }
    std::vector<emit::BunchWriter> out;
    const auto bunch = [&](const std::vector<std::pair<std::string, uint64_t>>& parts) {
        std::vector<emit::ExportEntry> entries;
        emit::BunchWriter blocks;
        for (const auto& [name, offset] : parts) {
            const auto guid = ShipLayout::at(actor, offset);
            entries.push_back(emit::ExportEntry::subobject(guid, actor, name, std::nullopt));
            emit::BunchWriter block;
            if (offset == ShipLayout::kMesh || offset == ShipLayout::kWaterShape ||
                offset == ShipLayout::kSmHull || offset == ShipLayout::kSmWheel || offset == ShipLayout::kSmRudder ||
                offset == ShipLayout::kCaravelClimbSpline1 || offset == ShipLayout::kCaravelClimbSpline2) {
                continue;   // named only: preserves SCS attachment (Caravel splines hang on Ladder1/2) or MovementBase refs
            } else if (offset == ShipLayout::kStabledVehicle) {
                if (!stabled_vehicle_component) continue;
                block = stabled_boat
                            ? ShipOpenCodec::stabled_vehicle_boat(guid, stabled_boat->owner, stabled_boat->caravan_base)
                            : ShipOpenCodec::bound_empty(guid);
            } else if (offset == ShipLayout::kRampInteract1 || offset == ShipLayout::kRampInteract2 ||
                       offset == ShipLayout::kLadderInteract1 || offset == ShipLayout::kCaravelLadderInteract1 ||
                       offset == ShipLayout::kCaravelLadderInteract2) {
                ShipOpenCodec::InteractionPoint point;
                point.element = 0;
                point.definition = kClimb;
                block = ShipOpenCodec::interactable(guid, {point}, ShipOpenCodec::public_except({}));
            } else {
                block = ShipOpenCodec::scene_attachment(guid, mesh, "Hull");
            }
            blocks.write_bit_range(block.data(), 0, block.bit_pos());
        }
        emit::BunchWriter payload;
        emit::PackageMapExporter::write_export_section(payload, entries);
        payload.write_bit_range(blocks.data(), 0, blocks.bit_pos());
        out.push_back(std::move(payload));
    };
    if (!body.empty()) bunch(body);
    if (stabled_vehicle_component && stabled_boat && has_offset(ShipLayout::kStabledVehicle)) {
        const auto& parts = stabled_boat->parts;
        const auto component = ShipLayout::at(actor, ShipLayout::kStabledVehicle);
        for (size_t first = 0; first < parts.size(); first += kPartsPerBunch) {
            const std::vector slice(parts.begin() + static_cast<std::ptrdiff_t>(first),
                                    parts.begin() + static_cast<std::ptrdiff_t>(std::min(parts.size(), first + kPartsPerBunch)));
            const auto block = ShipOpenCodec::stabled_vehicle_parts(component, parts.size(), first, slice);
            emit::BunchWriter payload;
            emit::PackageMapExporter::write_export_section(payload, {});
            payload.write_bit_range(block.data(), 0, block.bit_pos());
            out.push_back(std::move(payload));
        }
    }
    constexpr size_t kPerBunch = 5;
    for (size_t first = 0; first < deck.size(); first += kPerBunch)
        bunch({deck.begin() + static_cast<std::ptrdiff_t>(first),
               deck.begin() + static_cast<std::ptrdiff_t>(std::min(deck.size(), first + kPerBunch))});
    return out;
}

/// A fish tank, radar station or potion launcher attached to a ship's hull.
struct AttachmentOpen {
    world::boats::BoatAttachment::Kind kind = world::boats::BoatAttachment::Kind::FishTank;
    protocol::emit::FIntrepidNetworkGUID actor{};
    protocol::emit::FIntrepidNetworkGUID ship{};
    std::string class_path;
    std::array<double, 3> offset_cm{};
    double yaw = 0;
    Guid ship_guid{};                      // the ship's CharacterGuid: its owner and its ride key
    Guid ship_zone_combatant{};            // the ship's own Combatant (ShipOpen::zone_combatant), a tank's inherited
    Guid own_guid{};                       // its own CharacterGuid (and a tank's HoldingTankGuid)
    Guid zone_combatant{};                 // its own Combatant's guid while a lawless zone holds the ship; all zero: none
    std::string ship_name;
};

inline protocol::emit::BunchWriter attachment_actor_state(const AttachmentOpen& open) {
    protocol::emit::ShipOpenCodec::AttachedActor attached;
    attached.ship = open.ship;
    attached.mesh = ShipLayout::at(open.ship, ShipLayout::kMesh);
    attached.offset_cm = open.offset_cm;
    attached.yaw = open.yaw;
    if (open.kind == world::boats::BoatAttachment::Kind::FishTank) attached.holding_tank = open.own_guid;
    return protocol::emit::ShipOpenCodec::attached_actor_state(attached);
}

inline ClassSpawnOptions attachment_open_options(const AttachmentOpen& open) {
    namespace emit = protocol::emit;
    using emit::ShipOpenCodec;
    using Kind = world::boats::BoatAttachment::Kind;
    constexpr uint64_t kDismountGrounded = 0x5429e8664dcf0000ULL;    // General_Dismount_Grounded
    constexpr uint64_t kPotionLauncher = 0x5429e7d96f9e0000ULL;      // PotionLauncher_Explosive
    constexpr uint64_t kTankPid = 0x5429e8da5a190001ULL;             // PID_FishHoldingTank_OpenInventory_Interaction
    constexpr uint64_t kWeaponPid = 0x5429e88a1ef90000ULL;           // NavalPotionLauncher_Interaction
    constexpr const char* kRadarSeatAnimation =
        "/Game/ENV/Races/World_Props/Boats/Attachments/Radar/Animation/PC_Radar_AnimBP.PC_Radar_AnimBP_C";
    constexpr const char* kPotionLauncherSeatAnimation =
        "/Game/Vehicle/Ballistas/PotionLaunchers/ABP_PC_PotionLauncher.ABP_PC_PotionLauncher_C";
    const bool is_tank = open.kind == Kind::FishTank;
    const auto part = [&](uint64_t offset) { return ShipLayout::at(open.actor, offset); };
    ClassSpawnOptions options;
    options.components = {{"AlignmentComponent", part(AttachmentLayout::kAlignment)},
                          {"InteractInfo", part(AttachmentLayout::kInteractInfo)},
                          {"BaseCharacterInfo", part(AttachmentLayout::kCharacterInfo)},
                          {"CombatInfo", part(AttachmentLayout::kCombatInfo)},
                          {"AbilityComponent", part(AttachmentLayout::kAbility)},
                          {"StatsComponent", part(AttachmentLayout::kStats)},
                          {"InteractableComponent", part(AttachmentLayout::kInteractable)}};
    if (is_tank) options.components.push_back({"StorageComponent", part(AttachmentLayout::kStorage)});
    const auto append = [&options](const emit::BunchWriter& written) {
        options.blocks.write_bit_range(written.data(), 0, written.bit_pos());
    };
    // BP_RadarStation and BP_PotionLauncherBase both set bInheritAlignmentsFromOwner = false, so both carry own
    // alignments alone (deploy_open_radar_pkt2705; BP_PotionLauncherBase.uasset).
    append(part_alignment_block(open.actor, is_tank, open.own_guid, open.zone_combatant, open.ship_guid,
                                open.ship_zone_combatant));
    append(emit::MountLinkCodec::creature_owner(
        {part(AttachmentLayout::kInteractInfo).ObjectId, open.actor.ServerId, open.actor.Randomizer}, open.ship_guid));
    append(ShipOpenCodec::character_info(part(AttachmentLayout::kCharacterInfo), open.own_guid, "", open.ship_name,
                                         open.actor.ServerId));
    append(ShipOpenCodec::combat_info(part(AttachmentLayout::kCombatInfo),
                                      is_tank ? emit::MountLinkCodec::kMountAlignmentContext : 0));
    append(emit::AbilityComponentCodec::records_to_load_block_at(
        part(AttachmentLayout::kAbility),
        is_tank ? std::vector<uint64_t>{kDismountGrounded} : std::vector<uint64_t>{kDismountGrounded, kPotionLauncher}));
    if (!is_tank)
        append(ShipOpenCodec::delta_block(
            part(AttachmentLayout::kStats),
            ShipOpenCodec::stat_rows(ShipOpenCodec::kEveryoneStats, 18, 0, radar_stats())));
    ShipOpenCodec::InteractionPoint point;
    ShipOpenCodec::InputState state;
    state.current = ShipOpenCodec::kPublic;
    state.cached = ShipOpenCodec::kIndividual;
    state.cached_guids = std::vector<Guid>{open.ship_guid};
    if (is_tank) {
        point.element = 0;
        point.icon_package = "/Game/UI/Icons/InteractPrompt/TUI_Icon_Interaction_PlaceCaravaninCrate";
        point.icon_asset = "TUI_Icon_Interaction_PlaceCaravaninCrate";
        point.definition = kTankPid;
        point.socket = "CargoInteraction";
        point.fail_message_bits = ShipOpenCodec::fish_tank_fail_message();
        state.element = 0;
    } else {
        // Weapon seat (docs/boats.md 4.16): both BP_RadarStation and BP_PotionLauncherBase use
        // NavalPotionLauncher_Interaction (0x5429e88a1ef90000) attaching/detaching at AttachSocket with
        // bDoesAttachmentRealignCamera=false and bHasCustomAttachmentUI=false. BP_PotionLauncherBase overrides
        // AttachmentAnimation to ABP_PC_PotionLauncher_C and sets InteractionRotation.Yaw = 180.0
        // (BP_PotionLauncherBase.uasset InteractableComponent.InteractionPoints[0]).
        const bool is_launcher = open.kind == Kind::PotionLauncher;
        const char* seat_anim = is_launcher ? kPotionLauncherSeatAnimation : kRadarSeatAnimation;
        point.element = emit::MountLinkCodec::kRiderZone;
        options.class_exports.push_back(seat_anim);
        point.animation = NpcEmitter::class_reference(seat_anim);
        point.definition = kWeaponPid;
        point.can_attach = true;
        point.socket = "AttachSocket";
        point.detach_socket = "AttachSocket";
        point.realign_camera = false;
        point.custom_ui = false;
        if (is_launcher) point.interaction_rotation_yaw = 180.0;
        state.element = emit::MountLinkCodec::kRiderZone;
    }
    append(ShipOpenCodec::interactable(part(AttachmentLayout::kInteractable), {point},
                                       ShipOpenCodec::public_except({state})));
    if (is_tank) append(ShipOpenCodec::bound_empty(part(AttachmentLayout::kStorage)));
    return options;
}

}  // namespace aoc::net::boats
