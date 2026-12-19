#pragma once
// Who a character is, as far as combat is concerned (docs/abilities.md).
//
// `UAlignmentComponent::Alignments` (handle 4, live RepLayout) is an
// `FAlignmentContainer` whose two maps are `RepSkip`, so the container writes
// itself. Both captured NPC opens decode with this shape and consume their
// 529 payload bits exactly:
//
//   [0][SIP 4][u32 alignment count]
//     per alignment: [u64 record guid][u32 instance count][128-bit FGuid each]
//   [u32 instance timer count]
//     per timer: [u32 key][f64 SetTimeStamp][u64 record guid][u64 record type]
//   [SIP 0]
//
// The goblin carries `NPC_PlayerEnemy` with a single all-zero instance guid
// and `Instigator` with its own actor guid; the villager the same shape with
// `NPC_Questgiver`. A character without any of this has no relationship to
// anyone: the client logs "Relationship between ... is undefined", draws
// every nameplate friendly and refuses to attack. The player's own
// alignments are what its blueprint names in `StartingAlignments` -- `Player`
// and `NonCombatant` -- and the goblin's record maps `Player` to `Hostile`.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include <array>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace aoc::protocol::emit {

// One alignment and the instances that granted it. An empty instance list is
// written as one all-zero guid, the way a class's own alignment travels.
struct Alignment {
    uint64_t record_id = 0;
    std::vector<std::array<uint32_t, 4>> instances;
    bool operator==(const Alignment&) const = default;
};

// One `FAlignmentInstanceTimer` of the container's `InstanceTimers` map: when
// the alignment was last set, on the world clock. Retail carries exactly one,
// for `Combatant`, while a player is flagged by the PvP flag (docs/pvp-flag.md).
// The Combatant a lawless zone gives carries none (sf08 pkt 1589 and the Corsair's
// lists, docs/lawless-zones.md section 2.2): the timer belongs to the flag's swap.
//
// The `InstanceTimers` TMap key (`FAlignmentInstanceTimer`): UE combines
// `GetTypeHash(int64(AlignmentId.Guid))` with `(uint32)CityHash64(InstanceGuid, 16)`
// via `HashCombine`. Verified against both protocol observations:
//   - Combatant (`0x5429e458e6930008`, zero FGuid) -> `0x71918548` (all 7 Combatant captures)
//   - Duel (`0x5429e464a054037d`, QiyanaSupport FGuid `{0x45865549, 0xee9b4acb, 0x853fd8bd, 0x0543c3ce}`)
//     -> `0x34fb862d` (`captured_duel_alignments_own_duel_f595`, `docs/duels.md`).
uint32_t alignment_timer_key(uint64_t record_id, const std::array<uint32_t, 4>& instance = {});

inline constexpr uint32_t kCombatantTimerKey = 0x71918548u;
// The captured Duel timer key for QiyanaSupport's CharacterGuid (frame 595, record 0x5429e464a054037d).
// Live duels compute `alignment_timer_key(kDuelAlignmentRecord, instigator_guid)` per duel.
inline constexpr uint32_t kDuelTimerKey = 0x34fb862du;

struct AlignmentTimer {
    double set_at = 0;          // SetTimeStamp
    uint64_t record_id = 0;     // AlignmentId's record guid
    uint32_t key = kCombatantTimerKey;  // the InstanceTimers map key
};

class AlignmentCodec {
public:
    static constexpr uint32_t kAlignments = 4;        // UAlignmentComponent::Alignments
    static constexpr uint32_t kInheritedAlignments = 3;

    // A timer entry, as all seven retail containers that carry one write it
    // (Lance Feb 5 combat_pvp "Flagging Up" pkt 412, "Go Corrupt" pkt 115-276,
    // "Flagged Against" pkt 456, the guard capture's pkt 137, pcap_zip_all
    // Action/PvP purple hit pkt 296 and corrupt red hit; docs/pvp-flag.md):
    // the map key and then the value. The key is the same in every one of them,
    // across players and days; what it is a hash of is not known, so it is
    // written as retail writes it. AlignmentId is an FDesignDataObjectId,
    // the record and then the record's type -- the alignment table's type id,
    // world::kAlignmentRecordType (relationships.h).
    static constexpr uint32_t kTimerKey = kCombatantTimerKey;
    static constexpr uint64_t kTimerAlignmentType = 0x5658480119c3516fULL;

    static BunchWriter alignments_properties(const std::vector<Alignment>& alignments,
                                             const std::vector<AlignmentTimer>& timers = {});

    // Both containers in one stream: what the character inherits (handle 3)
    // and its own (handle 4), each in the shape above. A summoned mount
    // carries both in retail's open (pcaps/captures.zip,
    // captures/movement_mounts, all six opens): its owner's alignments as
    // inherited ones, and as its own `Instigator` with two instances, the
    // mount's CharacterGuid and then the owner's. Those 1849 bits decode with
    // this codec's shape to the last bit (docs/mounts.md).
    static BunchWriter inherited_and_own_properties(const std::vector<Alignment>& inherited,
                                                    const std::vector<Alignment>& own);

    // An owned creature's two containers in that shape: the owner's whole
    // container inherited, and its own `instigator` record naming the
    // creature and then the owner. A summoned pet with only the own half
    // has no relationship to anything but its owner, so the client's
    // MayHarm finds no enemy for its shots (docs/fix-patterns.md P310).
    struct Owned {
        std::vector<Alignment> inherited, own;
    };
    static Owned owned_creature(std::vector<Alignment> owner_alignments, uint64_t instigator,
                                const std::array<uint32_t, 4>& creature, const std::array<uint32_t, 4>& owner) {
        return {std::move(owner_alignments), {{instigator, {creature, owner}}}};
    }

    // A creature's alignment list as its open writes it (NpcEmitter::build_monster_payload) and as a change to it is
    // written again (GameServer::creature_alignments_changed): each of `records` in the order given with no instance (a
    // class's own alignment travels with one all-zero guid, above), then `instigator` with the creature's own
    // `identity` -- the FGuid its CharacterInfo carries. `records` may name `instigator` itself (the list a creature
    // holds ends with it, world::creature_side): it is left out where it stands and written once, last.
    static std::vector<Alignment> creature_alignments(const std::vector<uint64_t>& records, uint64_t instigator,
                                                      const std::array<uint32_t, 4>& identity);

    // The block that gives a creature's alignments to a client that has it open: `creature_alignments` as the
    // container's property stream, in the block of the AlignmentComponent `component` (a creature's is actor + 6,
    // NpcEmitter::component_offset(0)). The whole container, as retail resends it on every change (docs/pvp-flag.md).
    static BunchWriter creature_alignments_block(const FIntrepidNetworkGUID& component,
                                                 const std::vector<uint64_t>& records, uint64_t instigator,
                                                 const std::array<uint32_t, 4>& identity);

    // The stably named subobject block the property stream travels in.
    static BunchWriter alignments_block(uint64_t component_guid, const std::vector<Alignment>& alignments,
                                        const std::vector<AlignmentTimer>& timers = {}) {
        if (!component_guid) throw std::invalid_argument("AlignmentComponent GUID must be set");
        return write_subobject_rep_layout_block({component_guid, 0, 0}, alignments_properties(alignments, timers));
    }

    // How long the property stream of n alignments is, each with one
    // instance guid, and `timers` timer entries: the captured NPC block is
    // 529 bits for two, Flagging Up's 1649 for six and a timer.
    static constexpr size_t properties_bits(size_t alignments, size_t timers = 0) {
        return 1 + 8 + 32 + alignments * (64 + 32 + 128) + 32 + timers * (32 + 64 + 64 + 64) + 8;
    }

private:
    // One FAlignmentContainer: [u32 count], per alignment [u64 record]
    // [u32 instance count][128-bit FGuid each], then [u32 timer count] and
    // the timers.
    static void write_container(BunchWriter& out, const std::vector<Alignment>& alignments,
                                const std::vector<AlignmentTimer>& timers = {});
};
}
