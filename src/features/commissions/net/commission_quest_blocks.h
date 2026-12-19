#pragma once
// A character's held commissions on the controller's QuestConsumerComponent, as the blocks that carry them.
//
// A commission lives in three caches of that one component: its quest (field 2, ReplicatedQuestCache), the map circles
// of its objective (field 3, ObjectiveMarkerCache) and its eleven variables (field 4, RepQuestVariables). An accept, a
// count, a completion sends the items of one commission in one block. World entry sends every commission the character
// holds, and that is the block that can outgrow a reliable payload: ReliableActorFragments::encode takes at most
// ReliableActorFragments::kMaxPayloadBits of it (64 fragments) and throws past that. With the data in
// design/commissions.json a commission's block is 6 191 to 16 285 bits, a kill with 50 circles the most; a character may
// hold 30 (CommissionBook::kMaxActive), and 30 of the heavy ones come to some 413 000 bits, 151 000 past the cap. So the
// items are dealt into as many blocks as the cap needs: two for those 30, never more than two for any 30 of that data.
// How many is not a count per block: each block is built with the codec, a commission at a time is added while the
// block still fits, and the next one starts where the cap stopped it. A commission whose block alone is past the cap
// is refused (`refused`), not thrown at the encoder; none is, with that data.
//
// Each block is a normal delta, what one accept's block is:
//  * the fields in retail's order, 2, 3, 4 (rottenrogues pkt202);
//  * field 3 only for a commission whose objective has circles or is a Gather (an item of no cluster, as retail's
//    pkt476 holds ANV Eastern Hemlock and Western Larch), is not done, and whose circles the client does not hold yet
//    (`held_markers`); a count or a re-send of a commission the client holds adds none; a multi-step go-to has one item for each
//    of its active points (awake and not reached) under that point's own ReplicationID (the request's `replication_id` of the
//    point's InstanceGuid, world/commission_state.h `commission_step_guid`), each held or not on its own;
//  * each cache's array key one above its base, and the base the key the block before left: the first block's bases are
//    the keys the caller holds, the next block's the previous block's `after`. A cache a block has no item for keeps its
//    key: a count's block has no field 2, and a block with no circle no field 3.
//
// The measure is what ReliableActorFragments::encode measures: the payload GameServer::send_reliable_blocks hands it,
// which is this block as it is. Nothing is added to it before the cap is read, so `bits()` against kMaxPayloadBits is
// the whole test, with no margin.
//
// Pure: GameServer sends the blocks in order and, as each one goes, moves its keys and its marker ids on; nothing here
// touches a connection or a clock.
#include "protocol/emit/bunch_writer.h"
#include "world/commission_catalog.h"
#include "world/commission_state.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <vector>

namespace aoc::net {

/// The array keys of the three caches a commission's items live in (ClientState::QuestReplication's cache_key,
/// markers_key and variables_key).
struct QuestCacheKeys {
    uint32_t cache = 0;      // field 2, ReplicatedQuestCache
    uint32_t markers = 0;    // field 3, ObjectiveMarkerCache
    uint32_t variables = 0;  // field 4, RepQuestVariables
    bool operator==(const QuestCacheKeys&) const = default;
};

/// A field-3 item a block carries: the ReplicationID the client holds the circles under, and the commission they are the
/// circles of -- a point's of a multi-step go-to, `step` set, or the commission's own.
struct CommissionMapItem {
    uint32_t id = 0;
    const aoc::world::Commission* commission = nullptr;
    const aoc::world::CommissionGoToPoint* step = nullptr;
};

/// One block for the controller's channel.
struct CommissionQuestBlock {
    /// The QuestConsumerComponent's block, as send_reliable_blocks takes it.
    aoc::protocol::emit::BunchWriter payload;
    /// The keys once this block went.
    QuestCacheKeys after;
    /// The commissions whose items it carries, in the order they were given.
    std::vector<const aoc::world::CommissionInstance*> commissions;
    /// Its field-3 items; empty when it has no field 3.
    std::vector<CommissionMapItem> markers;
    /// Field 3's own bits, 0 without one.
    size_t markers_bits = 0;

    size_t bits() const { return payload.bit_pos(); }
};

/// A commission whose block alone is past the cap, and how big it came to.
struct RefusedCommission {
    const aoc::world::CommissionInstance* instance = nullptr;
    size_t bits = 0;
};

class CommissionQuestBlocks {
public:
    /// The ReplicationID a commission's instance goes by in the three caches, minted on the first ask and the same
    /// after (GameServer::quest_replication_id). It is asked once for each commission the catalog knows.
    using ReplicationId = std::function<uint32_t(const aoc::world::CommissionGuid&)>;

    struct Request {
        /// The commissions whose items go, in the order they go. One the catalog does not know is left out, as it
        /// always was.
        std::vector<const aoc::world::CommissionInstance*> commissions;
        /// Field 2, the quest, as well as field 4; false sends field 4 alone (a count that does not finish the
        /// commission).
        bool with_quest = true;
        /// config/crafting.json's commission_map_markers. Circles ride with the quest: without `with_quest` none go.
        bool map_markers = false;
        /// The ReplicationIDs whose circles the client holds (ClientState::QuestReplication::marker_ids); none when
        /// null.
        const std::set<uint32_t>* held_markers = nullptr;
        /// What the reward preview's items are made with (`items::created_durability`); none shows durability 0.
        const aoc::items::ItemDefinitionCatalog* definitions = nullptr;
        /// Who holds the commissions, at a commission's node (`node`): a mayoral commission's quest shows the Currency it
        /// pays them (world::commission_currency_paid). Null, or a nullopt from it, shows none.
        std::function<std::optional<aoc::world::CommissionPayee>(uint64_t node)> payee;
        /// Live XP scaling applied to the reward preview so it matches complete_commission (#1995).
        aoc::world::CommissionXpScale xp_scale;
        ReplicationId replication_id;
        /// The keys the first block builds on.
        QuestCacheKeys keys;
        /// The component's NetGUID (GameServer::quest_component_guid).
        uint64_t component = 0;
    };

    struct Result {
        /// In the order to send them. Block k builds on the keys block k-1 left: send one only after the one before it
        /// went.
        std::vector<CommissionQuestBlock> blocks;
        /// The commissions left out because their block alone does not fit.
        std::vector<RefusedCommission> refused;
    };

    static Result build(const aoc::world::CommissionCatalog& catalog, const Request& request);
};

}  // namespace aoc::net
