#include "net/npc/player_body.h"
#include "world/stealth_perception.h"

#include "features/guilds/wire/guild_data_codec.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/ability_component_codec.h"
#include "protocol/emit/alignment_codec.h"
#include "protocol/emit/appearance_replication_codec.h"
#include "protocol/emit/character_info_codec.h"
#include "protocol/emit/character_replication_codec.h"
#include "protocol/emit/class_identity_codec.h"
#include "protocol/emit/combat_info_codec.h"
#include "protocol/emit/held_items_replication_codec.h"
#include "protocol/emit/stealth_codec.h"
#include "world/character.h"

namespace aoc::net {

using protocol::emit::BunchWriter;
using protocol::emit::FIntrepidNetworkGUID;

namespace {

// ReplicatedMovement and RemoteRole, as the mount's open writes them
// (NpcEmitter::build_mount_payload).
constexpr uint32_t kReplicatedMovementHandle = 7, kRemoteRoleHandle = 8;
// ReplicatedMovementMode (ACharacter handle 33, uint8, COND_SimulatedOnly: docs/game/re/other-player-layout.json,
// "layouts" APlayerPawn_C). Every retail open of another player carries it (docs/game/re/other-player-layout.md:156-163,
// "actor ... Always"): decoded 1 for ManiakoXII pkt 1324 and Darkmago pkt 15, both on the ground, 3 for Turtell, Abnormal
// and Arga, 0 for TippyToez riding (`detail`). On a proxy it reaches the movement component through SimulatedTick
// (protocol notes; the character's +0x4AC, client type layout), the
// animation proxy copies the component's MovementMode, and its walk flag needs MovementMode == 1
// (protocol notes, :749-753) -- without it the remote body stood T-posed.
// We send retail's literal byte for a body on the ground, 1, and do not decide how the byte is packed: the docs
// disagree (docs/replicated-movement.md:365-370: mode | ground_mode << 3; docs/mounts.md:1613-1617: ground mode in
// the low nibble, mode in the high one).
// The four alignments retail gives another player's AlignmentComponent (UAlignmentComponent::Alignments, handle 4), in
// this order, in all 18 opens of other players (docs/game/re/other-player-layout.md, "AlignmentComponent ... Always";
// decoded to the last bit with design generator `retail_blocks`, 977 bits = this four-alignment form,
// e.g. captures.zip marketplace_buy pkt 1578, aoc_tank_marketplace_buy_20260203_163226.pcap). Player, NonCombatant and
// PVPSuppressed_Perceiver each carry one all-zero instance guid; Instigator carries the pawn's own CharacterGuid
// (words A, B, C, D), as the goblin's own Instigator does (npc_emitter.cpp). Without them the client logs
// "Relationship between PlayerPawn_C ... is undefined" and draws the nameplate friendly green
// (alignment_codec.h; docs/open-defects.md:1657; docs/abilities.md:1313-1314).
constexpr uint64_t kPlayerAlignment = 0x5429e45921710000ULL;
constexpr uint64_t kNonCombatantAlignment = 0x5429e458e6d70009ULL;
constexpr uint64_t kPvPSuppressedPerceiverAlignment = 0x5429e6a793e70000ULL;
// ReplicatedBasedMovement.BaseID (uint16) and .MovementBase (UPrimitiveComponent*, an object reference) are handles 23 and 28
// of APlayerPawn_C (docs/game/re/other-player-layout.json, layouts.actor.handles; every field COND_SimulatedOnly). Darkmago's
// open (Lance Bulk Pcap Feb 5, transport_caravans/Wagon Unstuck/Caravan Wagon UNSTUCK.pcap pkt 15, `detail`; the bits are
// pinned in net/captured_floor_samples.h) sends BaseID 105 and MovementBase = a static odd id 15563028905446250017/0/0
// between RemoteRole and h31/h33; the same two handles ride in retail's movement updates when the floor changes
// (NpcEmitter::movement_update).
constexpr uint32_t kBaseIdHandle = 23, kMovementBaseHandle = 28;
constexpr uint32_t kReplicatedMovementModeHandle = 33;
constexpr uint32_t kReplicatedMovementModeOnGround = 1;
constexpr uint32_t kSimulatedProxy = 1;
// UPlayerInfo's own handles past the shared identity ones
// (docs/game/re/other-player-layout.md, the UPlayerInfo table).
constexpr uint32_t kHasBeenPossessedHandle = 22;
// bShowGMTag, the nameplate's GM tag: PlayerInfo handle 23, offset 0x1d1 bit 1, RepNotify (live RepLayout,
// docs/gm-tag-replication.md; docs/game/re/other-player-layout.json "bShowGMTag"). The owner's own stream writes the
// same handle (CharacterReplicationCodec::identity_properties).
constexpr uint32_t kShowGmTagHandle = 23;
// CharacterTitle: PlayerInfo handle 26, offset 0x1d8, FString (design generator handles CharacterTitle).
// Carries "DEV" when the player's <DEV> nameplate badge is active (`!dev on`).
constexpr uint32_t kCharacterTitleHandle = 26;
// UPlayerCombatInfo's bInCombat (the same table).
constexpr uint32_t kInCombatHandle = 16;

// One stably named component's block: bound under the actor by its export,
// with whatever this server can say in it (the mount's `bind`).
void bind(BunchWriter& out, const FIntrepidNetworkGUID& guid, const BunchWriter& properties) {
    out.write_bit(properties.bit_pos() != 0);
    out.write_bit(0);
    protocol::emit::write_intrepid_guid(out, guid);
    out.write_bit(1);
    out.write_sip(properties.bit_pos());
    out.write_bit_range(properties.data(), 0, properties.bit_pos());
}

}  // namespace

std::vector<std::pair<std::string, uint64_t>> PlayerBody::components() {
    return {{"BaseCharacterInfo", kCharacterInfo}, {"CombatInfo", kCombatInfo},
            {"Character Appearance", kAppearance}, {"AlignmentComponent", kAlignment},
            {"InteractInfo", kInteractInfo},       {"AbilityComponent", kAbility},
            {"StatsComponent", kStats},            {"ActorTrackingComponent", kActorTracking},
            {"GuildComponent", kGuild},            {"MantleComponent", kMantle},
            {"CollisionCylinder", kCollisionCylinder}, {"FloatingText", kFloatingText}};
}

BunchWriter PlayerBody::identity(const world::PlayerBodyLook& look, uint32_t server_id) {
    using Codec = protocol::emit::CharacterReplicationCodec;
    BunchWriter out;
    out.write_bit(0);  // no checksum
    for (uint32_t word = 0; word < 4; ++word) {
        out.write_sip(protocol::emit::CharacterInfoCodec::kCharacterGuid + word);
        out.write_uint32(look.character_guid[word]);
    }
    out.write_sip(Codec::kCharacterName);
    out.write_fstring_ansi(look.name);
    // The race and gender the borrowed body was made for: the customization
    // is only right on its own skeleton.
    if (look.customization) {
        out.write_sip(Codec::kRace);
        out.write_bits(look.customization->race, Codec::kRaceBits);
        out.write_sip(Codec::kGender);
        out.write_bits(look.customization->gender, Codec::kGenderBits);
    }
    out.write_sip(protocol::emit::CharacterInfoCodec::kServerId);
    out.write_uint32(server_id);
    out.write_sip(Codec::kLevel);
    out.write_uint32(static_cast<uint32_t>(look.level));
    out.write_sip(kHasBeenPossessedHandle);
    out.write_bit(1);
    if (look.gm_tag) {
        out.write_sip(kShowGmTagHandle);
        out.write_bit(1);
    }
    const std::string_view title = look.dev_tag ? std::string_view("DEV")
                                 : (look.gm_tag ? std::string_view{} : std::string_view(look.character_title));
    if (!title.empty()) {
        out.write_sip(kCharacterTitleHandle);
        out.write_fstring_ansi(std::string(title));
    }
    out.write_sip(0);
    return out;
}

BunchWriter PlayerBody::guild(const std::string& name) {
    protocol::emit::GuildComponentState state;
    state.name = name;
    return protocol::emit::GuildDataCodec::component_properties(state);
}

BunchWriter PlayerBody::appearance(const std::vector<world::AppearanceEntry>& worn) {
    return protocol::emit::AppearanceReplicationCodec::properties(worn);
}

BunchWriter PlayerBody::level(int32_t level) {
    BunchWriter out;
    out.write_bit(0);  // no checksum
    out.write_sip(protocol::emit::CharacterReplicationCodec::kLevel);
    out.write_uint32(static_cast<uint32_t>(level));
    out.write_sip(0);
    return out;
}

BunchWriter PlayerBody::gm_tag(bool shown) {
    BunchWriter out;
    out.write_bit(0);  // no checksum
    out.write_sip(kShowGmTagHandle);
    out.write_bit(shown);
    out.write_sip(0);
    return out;
}

BunchWriter PlayerBody::title_tag(bool shown, std::string_view title) {
    BunchWriter out;
    out.write_bit(0);  // no checksum
    out.write_sip(kShowGmTagHandle);
    out.write_bit(shown);
    out.write_sip(kCharacterTitleHandle);
    out.write_fstring_ansi(std::string(title));
    out.write_sip(0);
    return out;
}

BunchWriter PlayerBody::staff_tag(bool shown, bool dev_tag) {
    return title_tag(shown, dev_tag ? "DEV" : "");
}

namespace {

BunchWriter build_alignments(const world::PlayerBodyLook& look, bool include_pvp_suppressed_perceiver) {
    // Instigator is the pawn's own identity; the other three have no instance of their own. A flagged player's tier
    // takes NonCombatant's slot, and Combatant brings its timer: what the victim's client is sent of the attacker in
    // retail (Lance Feb 5 combat_pvp "Flagged Against" pkt 456 ch15, docs/pvp-flag.md).
    const uint64_t tier = look.pvp.record ? look.pvp.record : kNonCombatantAlignment;
    std::vector<protocol::emit::AlignmentTimer> timers;
    if (look.pvp.timer) timers.push_back({*look.pvp.timer, tier});
    std::vector<protocol::emit::Alignment> list{{kPlayerAlignment, {}},
                                                {tier, {}},
                                                {world::MonsterDefinition::kInstigatorAlignment, {look.character_guid}}};
    if (include_pvp_suppressed_perceiver) list.push_back({kPvPSuppressedPerceiverAlignment, {}});
    // A guild member: GuildMember with the guild's FGuid, so the viewer's client resolves `Friendly_Guild`
    // and applies the custom guild nameplate color to remote players just like their mounts (#2011).
    if (look.guild) list.push_back({look.guild->record, {look.guild->guid}});
    // A party member: Party (or Raid) with the group's GroupGuid, last, as in the own pawn's list (INVITE pkt 284, where it
    // follows NodeCitizen). INFERRED for another player's body: no capture opens a party member's body to its group.
    if (look.group) list.push_back({look.group->record, {look.group->guid}});
    // The caravan events it is in (Event_Attacker / Event_Defender with the event's guid), after the group as in the own pawn's
    // list (GameServer::pawn_alignments). INFERRED for another player's body: the retail attacker's own container holds Event_Attacker
    // (docs/caravans-kill.md "Alignment containers"); that a viewer's body carries it is the same list read for a view.
    // The Duel alignment (docs/duels.md): its one timer, as the own pawn's container holds it (captured_duel_alignments_view_duel_f598).
    for (const auto& event : look.events) {
        list.push_back({event.record, {event.guid}});
        if (event.timer_set_at) timers.push_back({*event.timer_set_at, event.record, event.timer_key});
    }
    return protocol::emit::AlignmentCodec::alignments_properties(list, timers);
}

}  // namespace

BunchWriter PlayerBody::alignments(const world::PlayerBodyLook& look) {
    return build_alignments(look, true);
}

BunchWriter PlayerBody::alignments_nudge(const world::PlayerBodyLook& look) {
    return build_alignments(look, false);
}

std::vector<protocol::emit::Alignment> PlayerBody::own_alignments(const std::vector<uint64_t>& starting,
                                                                   const std::array<uint32_t, 4>& own_guid) {
    std::vector<protocol::emit::Alignment> out;
    for (const auto record : starting) out.push_back({record, {}});
    out.push_back({world::MonsterDefinition::kInstigatorAlignment, {own_guid}});
    return out;
}

BunchWriter PlayerBody::combat_info(const std::string& class_name, std::optional<bool> ranged_weapon, bool dead,
                                    bool in_combat, bool in_pvp_combat) {
    using protocol::emit::ClassIdentityCodec;
    BunchWriter out;
    out.write_bit(0);  // no checksum
    out.write_sip(protocol::emit::CombatInfoCodec::kIsDead);
    out.write_bit(dead);
    out.write_sip(kInCombatHandle);
    out.write_bit(in_combat);
    if (in_pvp_combat) {
        out.write_sip(protocol::emit::CombatInfoCodec::kInPvpCombat);
        out.write_bit(1);
    }
    if (const auto record = ClassIdentityCodec::record_guid(class_name)) {
        out.write_sip(ClassIdentityCodec::kPrimaryClassId);
        out.write_uint64(*record);
    }
    // client_routine picks the hand set from this flag (protocol notes,80-96): melee keys 15/16
    // when false, ranged 17/18 when true. Handle 29 (ClassIdentityCodec::kUsingRangedWeapon), after 23.
    if (ranged_weapon) {
        out.write_sip(protocol::emit::ClassIdentityCodec::kUsingRangedWeapon);
        out.write_bit(*ranged_weapon);
    }
    out.write_sip(0);
    return out;
}

BunchWriter PlayerBody::weapon_set(bool ranged_weapon) {
    BunchWriter out;
    out.write_bit(0);  // no checksum
    out.write_sip(protocol::emit::ClassIdentityCodec::kUsingRangedWeapon);
    out.write_bit(ranged_weapon);
    out.write_sip(0);
    return out;
}

BunchWriter PlayerBody::actor_state(double x_cm, double y_cm, double z_cm, double yaw_deg,
                                     const NpcEmitter::MovementBase* base, bool in_stealth) {
    BunchWriter state;
    state.write_bit(0);
    state.write_sip(kReplicatedMovementHandle);
    const auto movement = NpcEmitter::rep_movement(x_cm, y_cm, z_cm, yaw_deg);
    state.write_bit_range(movement.data(), 0, movement.bit_pos());
    state.write_sip(kRemoteRoleHandle);
    state.write_bits(kSimulatedProxy, 3);
    if (base) {
        state.write_sip(kBaseIdHandle);
        state.write_bits(base->id, 16);
        state.write_sip(kMovementBaseHandle);
        protocol::emit::write_intrepid_guid(state, base->object);   // an object reference is the whole 128-bit GUID
    }
    state.write_sip(kReplicatedMovementModeHandle);   // handles ascend: 7, 8, (23, 28,) 33
    state.write_bits(kReplicatedMovementModeOnGround, 8);   // a raw byte (npc_emitter.cpp summoned_actor_state)
    // bInStealth (handle 66), after 33. Omitted when false: optional, default not in stealth.
    // Another player's open carries it as StealthInfo.bInStealth, "optional" (docs/game/re/other-player-layout.md:124,
    // TippyToez's retail open); the bit is the same one StealthCodec::payload writes for the owner's pawn.
    if (in_stealth) {
        state.write_sip(protocol::emit::StealthCodec::kInStealth);
        state.write_bit(1);
    }
    state.write_sip(0);
    return state;
}

size_t PlayerBody::build_payload(const FIntrepidNetworkGUID& actor, const world::NpcPlacement& placement,
                                 BunchWriter& out, size_t* split) {
    if (!placement.player_look) throw std::invalid_argument("a player body needs its look");
    const auto& look = *placement.player_look;
    ClassSpawnOptions options;
    options.archetype = {kPlayerPawnArchetype, 0, 0};
    for (const auto& [name, offset] : components()) options.components.push_back({name, at(actor, offset)});

    {
        // HeldItems is a custom delta, so it follows the property stream's terminator inside the same +4 block
        // (docs/game/re/other-player-layout.json `detail`: stream 362 bits, then field 28). Complete state with
        // key 1, the form the own pawn's weapons were live-verified with (docs/held-items-wire.md "Status").
        auto character_info = identity(look, actor.ServerId);
        if (!look.held_items.empty()) {
            const auto held = protocol::emit::HeldItemsReplicationCodec::fields(look.held_items, 1);
            character_info.write_bit_range(held.data(), 0, held.bit_pos());
        }
        bind(options.blocks, at(actor, kCharacterInfo), character_info);
    }
    {
        const auto block = protocol::emit::write_subobject_rep_layout_block(at(actor, kCombatInfo),
                                                                             combat_info(look.class_name, look.ranged_weapon, look.dead, look.in_combat, look.in_pvp_combat));
        options.blocks.write_bit_range(block.data(), 0, block.bit_pos());
    }
    bind(options.blocks, at(actor, kAppearance),
         protocol::emit::AppearanceReplicationCodec::properties(look.appearance,
                                                                 look.customization ? &*look.customization : nullptr));
    bind(options.blocks, at(actor, kAlignment), alignments(look));
    bind(options.blocks, at(actor, kInteractInfo), BunchWriter{});
    // Retail sends ReplicatedRecordsToLoad in every open of another player (docs/game/re/other-player-layout.md:141,162);
    // without its records a client fails creature shots ("Invalid projectile"). No records (a bot): the empty block as before.
    bind(options.blocks, at(actor, kAbility),
         look.records.empty() ? BunchWriter{} : protocol::emit::AbilityComponentCodec::records_to_load_properties(look.records));
    {
        // Replication7 uses one everyone-proxy array for vitals and StealthLevel. Keep stable item IDs across both writers.
        const auto stats = at(actor, kStats);
        const float health = static_cast<float>(placement.health);
        const float mana = static_cast<float>(placement.mana);
        std::vector<aoc::wire::StatArrayItem> items;
        if (look.stealth_level) items.push_back({1, world::kStealthLevelStat, *look.stealth_level});
        items.insert(items.end(), {{2, world::kMaxHealthStat, health},
                                  {3, world::kHealthStat, health},
                                  {4, world::kMaxManaStat, mana},
                                  {5, world::kManaStat, mana}});
        const auto block = protocol::emit::CharacterReplicationCodec::stats_component_at(
            items,
            stats.ObjectId, stats.ServerId, stats.Randomizer, 1, -1,
            protocol::emit::CharacterReplicationCodec::kEveryoneStats);
        options.blocks.write_bit_range(block.data(), 0, block.bit_pos());
    }
    // The guild component carries the guild name where the look has one; every other one, and it without, the empty block.
    for (const uint64_t offset : {kActorTracking, kGuild, kMantle, kCollisionCylinder, kFloatingText})
        bind(options.blocks, at(actor, offset),
             offset == kGuild && look.guild_name ? guild(*look.guild_name) : BunchWriter{});

    // The floor, when the look has one: named in the actor block and its chain exported so the client can resolve the
    // reference (a look without one: no handles, no export -- retail's own shape for a body that stands on nothing).
    NpcEmitter::MovementBase base;
    if (!look.floor.empty()) {
        base = {look.floor_base_id, NpcEmitter::chain_reference(look.floor)};
        options.object_chains.push_back(look.floor);
    }
    const auto state = actor_state(placement.x_cm, placement.y_cm, placement.z_cm, placement.yaw_deg,
                                   look.floor.empty() ? nullptr : &base, look.in_stealth);
    return NpcEmitter::build_class_payload(kPlayerPawnClass, actor, placement.x_cm, placement.y_cm, placement.z_cm,
                                           placement.yaw_deg, out, split, &state, &options);
}

std::vector<BunchWriter> PlayerBody::build_open(const FIntrepidNetworkGUID& actor,
                                                const world::NpcPlacement& placement, uint32_t channel,
                                                uint32_t ch_sequence) {
    BunchWriter payload;
    size_t split = 0;
    build_payload(actor, placement, payload, &split);
    return NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

}  // namespace aoc::net
