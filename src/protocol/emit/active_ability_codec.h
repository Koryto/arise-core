#pragma once
// The abilities a character is running, as the client learns about them.
//
// A player's client predicts an ability, sends `ServerTriggerAbility` and
// waits for the server to confirm it. Without that confirmation it ends the
// ability again ("ClearStaleQueuedData(): Ending unsynced ability") and no
// effect happens (docs/abilities.md).
//
// The confirmation is not an RPC but replicated state:
// `UAoCAbilityComponent::ReplicatedActiveAbilities`, an
// `FReplicatedAbilityArray` of `FReplicatedAbilityInfo`. A fast array
// travels as a custom delta, the shape the experience and skill deltas
// already use live (protocol/emit/experience_replication_codec.h).
//
// ## The field number
//
// A custom delta names its property by its index in the component's class
// net cache. Those indices are the class's replicated properties in
// declaration order, counted from zero, read out of the running client with
// `design generator --properties`:
//
//   ULevelingComponent    0 bReplicates, 1 bIsActive, 2 ExperienceFastMap, ...
//   UAoCAbilityComponent  0 bReplicates, 1 bIsActive, 2 KnownAbilities,
//                         3 Cooldowns, 4 ReplicatedActiveAbilities,
//                         5 ReplicatedRecordsToLoad
//
// `ExperienceFastMap` is field 2 and works live, which fixes the counting;
// `ReplicatedActiveAbilities` is therefore field 4. The bound the client
// reads the index with is its cache size plus one: 6 properties and 24 net
// functions make 31, the same way the leveling component's 7 and 3 make the
// 11 the experience delta uses.
//
// ## The item
//
// `FReplicatedAbilityInfo` from the client's own SDK dump (docs/client type layout),
// flattened into its leaves in declaration order.
//
// ## What the item says an ability is aimed at
//
// The two arrays at the front are not decoration and they are not both empty.
// Retail fills exactly one of them, and which one is decided by the ability
// record's `bIsAOEClickedAbility` -- 55 of the game's 2128 abilities carry it
// and they are the ground-placed ones (Magma Field, Hallowed Ground, Black
// Hole, Bear Trap, Caltrops, Wall):
//
//   Mage_Frostbolt      Targets 1 (the struck component)  TargetTransforms 0
//   Mage_ArcaneVolley   Targets 1                          TargetTransforms 0
//   General_Sprint      Targets 0                          TargetTransforms 0
//   Mage_MagmaField     Targets 0                          TargetTransforms 1
//
// read out of `pcaps/mage_combat_ability_rotation.zip`, which carries one
// capture per ability. Sending both empty is what left a ground-placed cast
// standing in its first pose: the client predicted the ability with a
// location, the confirmation came back without one, and the animation never
// reached the branch that ends the cast.
//
// ## An FTransform on this wire is nine doubles, not ten
//
// Rotation, translation, scale -- three each. The rotation is an `FRotator`,
// so there is no fourth quaternion component, and writing one is what made
// the client answer "NetDeltaSerialize - Mismatch read" both times this was
// attempted before. The arithmetic is the check and it is exact: the retail
// item for `General_Guard` below is 828 bits with both arrays empty, retail's
// Frostbolt item is 1085 - 128 - 1 = 956 = 828 + 128 for one target
// reference, and retail's Magma Field item is 1533 - 128 - 1 = 1404 = 828 +
// 576 for one transform. Ten doubles would need 640.
#include "protocol/emit/bunch_writer.h"
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace aoc::protocol::emit {

// A reference to an actor the client already knows: the whole
// FIntrepidNetworkGUID, not just its object id. A reference whose server id
// and randomizer are missing resolves to nothing, which is how the first
// confirmation reached the client with an empty instigator.
struct ObjectReference {
    uint64_t object_id = 0;
    uint32_t server_id = 0;
    uint32_t randomizer = 0;

    bool empty() const { return object_id == 0; }
};

// One entry of ReplicatedActiveAbilities.
struct ActiveAbility {
    uint64_t ability_id = 0;        // the design record the client asked for
    int64_t server_instance_id = 0; // what the client binds as RemoteInstanceId
    ObjectReference instigator;     // the casting actor
    // What the ability is aimed at. A targeted ability names the component
    // it struck; a ground-placed one carries the point the player clicked,
    // and never both (see the header).
    std::vector<ObjectReference> targets;
    bool has_placement = false;
    double place_x = 0, place_y = 0, place_z = 0;
    bool pvp_forced = false;
    // ReplicatedProgressInfo.NumDisruptiveHits and .TotalDisruptionSeconds:
    // what has been done to the cast's progress since it began. Zero for
    // every use but one whose cast a progress modifier struck -- Divine
    // Infusion's `Generic_CompleteCast` -- where retail re-sends the running
    // cast's item with 1 and -999.0, its counter unchanged, and the jump
    // carries them too (retail's null-montage end does as well; this server
    // ends a use the client predicted by deleting its item, `ability_ended`,
    // so here the jump is the last update that carries them)
    // ("Divine_infusion+Judgement_50%_divine_power.pcap", packets 337, 343,
    // 422; abilities/cast_progress.h).
    int32_t disruptive_hits = 0;
    float disruption_seconds = 0.0f;
    // ReplicatedProgressInfo.CastDuration. Retail sends 0.0 for Frostbolt,
    // Sprint and an NPC's alert, and 1.0 for Magma Field -- never a length in
    // seconds -- so whatever it scales, it is not the bar this server was
    // filling it for.
    float cast_duration = 0.0f;
    float play_rate = 1.0f;
    // Where to put the montage, and whether the client may move it there. A
    // cast montage loops its middle section until it is told to jump to the
    // one after it (abilities/cast_section_catalog.h); these two fields are
    // how it is told.
    float montage_position = 0.0f;
    bool may_jump = false;
    // The montage the position above belongs to. Retail fills it on every
    // update that sets `may_jump` -- Sprint, Frostbolt and Magma Field all
    // carry a real reference there -- and leaves it null only on the update
    // that ends the use. A jump with no montage names nothing to jump.
    ObjectReference montage;
    int32_t animation_counter = 0;
    uint16_t mesh_yaw = 0;
    // The montage slot group the ability animates in. Retail writes the name
    // rather than NAME_None -- decoded out of a capture of a block, where
    // `General_Guard` carries "DefaultGroup" -- and this is the only thing in
    // the confirmation that tells the client which animation the server is
    // talking about, since `Montage` itself is null even in retail.
    std::string montage_group = "DefaultGroup";
    // bBranchPredictedOnAutonomous: confirmations and locally predicted
    // branches retain1. A server-only conditional jump sets0.
    //
    // The name says what it means, and the client takes it literally: the
    // autonomous proxy already branched by itself, so do not apply the
    // server's montage state to it. The montage block at the end of
    // `ApplyReplicatedAbilityAnimationState` skips its call when
    // `pred(OwningChar) && bBranchPredictedOnAutonomous`, and that whole path
    // is silent -- none of the five refusals it can log fires. Measured: with
    // the flag at 1 the caster's client logged `PlayMontage_Local()` once,
    // for its own prediction; with it at 0 it logged it twice, the second at
    // `StartTime 2.932727` (protocol notes).
    //
    // So it is true on a confirmation and false on a server-only jump. Sending0
    // on the confirmation made the client obey that too, and a confirmation
    // carries `MontagePosition 0` -- it replayed the cast from the start,
    // 70 ms in, every time.
    bool branch_predicted = true;
};

class ActiveAbilityCodec {
public:
    static constexpr uint32_t kActiveAbilitiesField = 4;
    static constexpr uint32_t kCooldownsField = 3;
    // 6 replicated properties + 24 net functions + 1, the client's own bound.
    static constexpr uint32_t kFieldMax = 31;

    // One changed item of the fast array, as a content block on the stably
    // named ability component. `array_key` counts up per send, `item_id` is
    // the item's stable replication id and stays the same while the ability
    // runs, so a later change replaces it rather than adding a second one.
    static BunchWriter active_ability(uint64_t component_guid, uint32_t array_key, uint32_t item_id,
                                      const ActiveAbility& ability) {
        return active_ability_at(component_guid, 0, 0, array_key, item_id, ability);
    }

    // The same, on a component that is not the player's own.
    //
    // A player's ability component is reached with a bare object id: a
    // player's components are stably named and a stably named reference
    // carries no server id and no randomizer. An NPC's is not -- its actor
    // was opened dynamically and its components travel as the full owner
    // triple, exactly as `replicate_npc_health` sends a mob's health and
    // `EffectInstanceCodec::current_effect_at` sends a mob's buff. A mob's
    // swing sent down the player's addressing resolves to nothing on the
    // client.
    //
    // That an NPC's attack travels this way at all is not a guess: a retail
    // capture of a guard killing a player
    // (pcaps/Lance Bulk Pcap Feb 5, combat_npc_trigger) puts
    // `Bandit_Raider_BrutalCleave` in this array on the guard's own ability
    // component 0.607 s before the blow lands, and a second item with the
    // same id, the counter one higher and a null `Montage` when the
    // animation is over. Both carry `Instigator` = the guard's actor.
    static BunchWriter active_ability_at(uint64_t component_guid, uint32_t server_id,
                                         uint32_t randomizer, uint32_t array_key, uint32_t item_id,
                                         const ActiveAbility& ability) {
        if (!component_guid || !array_key || array_key > 0x7fffffff || !item_id)
            throw std::invalid_argument("Invalid active ability delta");
        if (!ability.ability_id) throw std::invalid_argument("An active ability needs a record");
        BunchWriter item;
        write_item(item, ability);
        return component(component_guid, server_id, randomizer, array_key, kActiveAbilitiesField,
                         item_id, item, 0);
    }

    // The ability ended: the same item, deleted.
    // A creature's use is never deleted -- retail ends it with an update that
    // nulls the montage -- so there is no owner-triple form of this one.
    static BunchWriter ability_ended(uint64_t component_guid, uint32_t array_key, uint32_t item_id) {
        if (!component_guid || !array_key || !item_id) throw std::invalid_argument("Invalid active ability delta");
        BunchWriter empty;
        return component(component_guid, 0, 0, array_key, kActiveAbilitiesField, item_id, empty, 1);
    }

    // A monster's use, exactly as retail sends one (the rogue captures' bear,
    // wolf, rabid and minotaur): one changed item, and with it the item it
    // replaces deleted in the same delta when there is one -- `deletes 1
    // changes 1` as a swing follows a swing. The swing's end is the same item
    // changed again with its montage null. `deleted_item` zero deletes
    // nothing.
    //
    // The bit ahead of the delta is 1 here, as it is on every delta in every
    // protocol observations, the players' included. This server's pawn deltas send
    // 0 and the client takes those too; the monster's follow retail.
    //
    // What a creature (npc_attacks.inl announce_npc_attack), a Summoner's pet
    // and a caravan swing with -- addressed by the whole triple, on the
    // component their open minted.
    static BunchWriter monster_ability(const ObjectReference& component_ref, uint32_t array_key,
                                       uint32_t deleted_item, uint32_t item_id,
                                       const ActiveAbility& ability) {
        if (component_ref.empty() || !array_key || array_key > 0x7fffffff || !item_id ||
            deleted_item == item_id)
            throw std::invalid_argument("Invalid active ability delta");
        if (!ability.ability_id) throw std::invalid_argument("An active ability needs a record");
        BunchWriter delta;
        delta.write_uint32(array_key);
        delta.write_uint32(array_key - 1);
        delta.write_uint32(deleted_item ? 1 : 0);   // deleted items
        delta.write_uint32(1);                      // changed items
        if (deleted_item) delta.write_uint32(deleted_item);
        delta.write_uint32(item_id);
        write_item(delta, ability);
        return wrap(component_ref.object_id, component_ref.server_id, component_ref.randomizer,
                    kActiveAbilitiesField, delta, 1);
    }

private:
    // FReplicatedAbilityInfo, leaf by leaf.
    static void write_item(BunchWriter& out, const ActiveAbility& ability) {
        out.write_uint64(ability.ability_id);
        out.write_uint64(static_cast<uint64_t>(ability.server_instance_id));
        out.write_uint16(static_cast<uint16_t>(ability.targets.size()));
        for (const auto& target : ability.targets) write_object(out, target);
        out.write_uint16(ability.has_placement ? 1 : 0);
        if (ability.has_placement) {
            // FRotator, FVector, FVector -- identity, the point, unit scale.
            for (int index = 0; index < 3; ++index) out.write_double(0.0);
            out.write_double(ability.place_x);
            out.write_double(ability.place_y);
            out.write_double(ability.place_z);
            for (int index = 0; index < 3; ++index) out.write_double(1.0);
        }
        out.write_bit(ability.pvp_forced);
        // ReplicatedProgressInfo: NumDisruptiveHits, TotalDisruptionSeconds,
        // CastDuration. The cast duration is what a progress bar needs; the
        // other two are what was done to it (Divine Infusion).
        out.write_int32(ability.disruptive_hits);
        out.write_float(ability.disruption_seconds);
        out.write_float(ability.cast_duration);
        out.write_bit(ability.branch_predicted);
        out.write_fname_string(ability.montage_group);
        // Montage: 0xfd15bc0d5f627219 for Frostbolt in retail,
        // 0xcdb36e974a9590c5 for Magma Field, null on the update that ends
        // the use. The asset has to be exported as a stably named NetGUID
        // first; `montage` is empty for anyone who has not done that.
        write_object(out, ability.montage);
        out.write_float(ability.play_rate);
        out.write_float(ability.montage_position);
        out.write_bit(ability.may_jump);
        out.write_int32(ability.animation_counter);
        out.write_uint16(ability.mesh_yaw);
        write_object(out, ability.instigator);
    }

    // An object reference is the 128-bit FIntrepidNetworkGUID: object id,
    // server id and randomizer, the same three parts an export carries. All
    // zero means "no object".
    static void write_object(BunchWriter& out, const ObjectReference& reference) {
        out.write_uint64(reference.object_id);
        out.write_uint32(reference.server_id);
        out.write_uint32(reference.randomizer);
    }

    static BunchWriter component(uint64_t component_guid, uint32_t server_id, uint32_t randomizer,
                                 uint32_t array_key, uint32_t field,
                                 uint32_t item_id, const BunchWriter& item, uint32_t deleted) {
        BunchWriter delta;
        delta.write_uint32(array_key);
        // The key this delta builds on, which retail sets to the one it sent
        // before: 1092 on 1091, 1093 on 1092, 1096 on 1093. Sending -1 says
        // "a complete state instead of a delta" and is the safer-looking
        // choice, but it is not what the client is shown in a capture, and a
        // receiver that cannot chain a delta onto what it already has is
        // entitled to ignore it.
        delta.write_uint32(array_key - 1);
        delta.write_uint32(deleted);      // deleted items
        delta.write_uint32(deleted ? 0 : 1);
        delta.write_uint32(item_id);      // the item's stable replication id
        if (!deleted) delta.write_bit_range(item.data(), 0, item.bit_pos());
        return wrap(component_guid, server_id, randomizer, field, delta);
    }

    // A fast array delta as a content block on the component, addressed by
    // the whole triple (a stably named player component's server id and
    // randomizer are zero).
    static BunchWriter wrap(uint64_t component_guid, uint32_t server_id, uint32_t randomizer,
                            uint32_t field, const BunchWriter& delta, int lead_bit = 0) {
        BunchWriter fields;
        fields.write_serialize_int(field, kFieldMax);
        fields.write_sip(1 + delta.bit_pos());
        // The legacy fast array path: 0 on the pawn's deltas, 1 in retail
        // (see monster_ability).
        fields.write_bit(lead_bit);
        fields.write_bit_range(delta.data(), 0, delta.bit_pos());
        BunchWriter out;
        out.write_bit(0); out.write_bit(0); // a custom delta on a subobject
        out.write_uint64(component_guid);
        out.write_uint32(server_id); out.write_uint32(randomizer);
        out.write_bit(1);                 // the component is stably named
        out.write_sip(fields.bit_pos());
        out.write_bit_range(fields.data(), 0, fields.bit_pos());
        return out;
    }
};
}
