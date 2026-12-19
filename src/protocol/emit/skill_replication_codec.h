#pragma once
// The skill tree state of ULevelingComponent, the component the server
// already exports as "XPTracker" (docs/abilities.md).
//
// Its replicated fields sit in the component's own class net cache, whose
// ExperienceFastMap is field 2 — verified live by the working experience
// delta (protocol/emit/experience_replication_codec.h). The class declares
// them in this order, so:
//
//   2 ExperienceFastMap, 3 SkillPointFastMap, 4 ExperienceDebtFastMap,
//   5 LevelingCertificationsFastMap, 6 SkillTreePurchasesFastMap
//
// Retail never sends field 3 for a player; the client counts its points
// itself (docs/experience-progress.md, "Retail sends no skill points").
//
// Every one of them is an Intrepid FastMap: a fast array of key/value items
// sent as a custom delta, with the key an FDesignDataObjectId
// ([u64 Guid][u64 TypeId][FName Name]) exactly as the client writes it in
// ServerPurchaseSkillBuild.
#include "protocol/emit/bunch_writer.h"
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace aoc::protocol::emit {

class SkillReplicationCodec {
public:
    static constexpr uint32_t kSkillPurchaseField = 6;
    static constexpr uint32_t kFieldMax = 11; // the component's live class net cache maximum
    static constexpr size_t kMaxRanks = 256;

    // A design record reference on the wire; the name travels as NAME_None,
    // the way the experience delta writes its key, because the client matches
    // the record by its GUID.
    struct RecordKey {
        uint64_t guid = 0;
        uint64_t type_id = 0;
    };

    // SkillTreePurchasesFastMap: the ranks bought in one skill tree (the
    // key). The value is an FPurchasedSkillRanks, a single array of
    // FSkillRankId written as [u16 count] and then the ids.
    //
    // One item of the FastMap: a custom delta block on the stably named
    // component, carrying the array key, a base and the single changed item.
    //
    // `base_key` is that array's own BaseReplicationKey. -1 says this delta
    // is the whole array, and the receiving FFastArraySerializer then treats
    // any item it already knows whose own key falls after `base_key` and is
    // missing from this delta as removed (docs/stat-system.md;
    // test_stat_int32_delta.cpp: "base -1 resets the array"). Sending every
    // tree that way, one tree per call, deleted whatever tree went out
    // before it in the same session: the second call's base -1 has nothing
    // in its own delta but that one tree, so the first tree -- sent under an
    // earlier key -- fell inside the "missing, so removed" range (found live
    // 2026-09-25). The caller instead chains this call's base to the key its
    // own last call returned, the way `replicate_stat_array` already does
    // for the stat sheet (game_server.h): every earlier tree's key is then
    // at or before this delta's base, so none of them is in range to be
    // dropped. Retail's own purchase answer does the same --
    // `aoc_tank_skill_tree_assign_abilities.pcap` #225 is key 72, base 70 --
    // and its login sends every held tree at once instead
    // (captures.zip, unstuck_death_dying/aoc_tank_dying_20260203_172417.pcap
    // frames 3154-3156, key 11, base 0).
    //
    // `item_id` is that item's own stable replication id, the field
    // FFastArraySerializerItem starts with (docs/client type layout's
    // client type layout). It used to be hardcoded to 1: every tree
    // landed on the same FastMap element on the server's own side (found
    // live 2026-09-25). Whether the client's `FFastMapHelper` LookUp then
    // shows only whichever tree was sent last is not established here --
    // its `Add`/`LookUp` (`protocol-ref`) has no dump -- but the server's
    // replicated Items array is wrong regardless. The caller now hands out
    // one id per tree, in the order first sent, which is what retail's own
    // purchase answer does (#225 above sends the Tank tree as id 1;
    // `aoc_axe_weapon_tree_assign_abilities.pcap` #371 sends Weapon_1H_Axe
    // as id 7).
    static BunchWriter skill_purchases(uint64_t component_guid, uint32_t array_key, int32_t base_key,
                                       uint32_t item_id, const RecordKey& skill_tree,
                                       const std::vector<RecordKey>& ranks);

private:
    // [u64 Guid][u64 TypeId][FName NAME_None]
    static void write_record(BunchWriter& out, const RecordKey& record);
};
}
