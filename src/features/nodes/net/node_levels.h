#pragma once
// A node's level, in memory, and what a connection needs sent to catch it up
// or follow a change (protocol notes, idx 26's `CurrentLevel`, idx
// 28's `NodePercentLevelCompleteFastMap`, idx 29's
// `NodeNumberOfCitizensFastMap`). No database here -- `NodeLevelStore`
// (storage/postgres/node_level_store.h) is what makes a level survive a
// restart; this only holds the live map and builds the field records.
#include "features/nodes/wire/node_summary_codec.h"
#include "features/nodes/wire/node_table_codec.h"
#include "world/city_node_catalog.h"
#include "features/nodes/data/node_experience.h"
#include "features/nodes/data/node_level_names.h"
#include "features/nodes/data/node_mayor.h"
#include "features/nodes/data/node_vassalship.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

namespace aoc::net::world_state {

// What field records a connection has already been sent for the node table,
// so the next update can pick the right key/base pair. 0 = never sent (goes
// out as key 1 / base 0, the same "first send" shape `initial_records` uses).
struct NodeFieldKeys {
    uint32_t table = 0;    // idx 26, NodeIDToClientNodeData
    uint32_t percent = 0;  // idx 28, NodePercentLevelCompleteFastMap
    uint32_t citizens = 0; // idx 29, NodeNumberOfCitizensFastMap
};

// One node field's part of an update: its ClassNetCache index (idx 26, 28 or
// 29) and its custom-delta payload, `[flag][FastArray delta]` as
// NodeTableCodec's delta()/percent_delta()/citizens_delta() write it.
// protocol/emit/actor_content_block.h writes each one's field header, and
// one actor-channel envelope around all of an update's records
// (protocol notes, "Native").
struct NodeFieldRecord {
    uint32_t index = 0;
    aoc::protocol::emit::BunchWriter delta;
};

// FClientNodeData.VehicleDeployRadius (idx 26's last leaf): how far from the
// node the client lets a ship or caravan be deployed --
// AAoCPlayerController::IsInNodeDeployRadius refuses every placement past it,
// so 0 refuses them all ("Too far from deploy radius!"). Retail's GameState
// opens (captured_trade_node_table_tankcaravans_pkt8860.meta.txt, the
// replay's 46 rows) carry 20000 on each of the ten harbours, 40000 on every
// node at Village (3) or above and 0 everywhere else; retail's own source is
// FNodeModificationRecordBase.VehicleDeployRadius, which this server has no
// export of, so the numbers are the captured ones (docs/boats.md 4.2, "The
// node table's deploy radius"; config/boats.json).
struct VehicleDeployRadii {
    std::map<int64_t, float> nodes;  // a node's own, whatever its level (the harbours)
    uint8_t from_level = 0;          // 0: no level gives one
    float level_radius = 0.0f;       // every other node at from_level or above

    float radius(int64_t key, uint8_t level) const {
        if (const auto it = nodes.find(key); it != nodes.end()) return it->second;
        return from_level != 0 && level >= from_level ? level_radius : 0.0f;
    }
};

class NodeLevels {
public:
    // `catalog` must outlive this object (it is the server's own
    // DesignLibrary-owned catalog, loaded once and kept for the process'
    // life -- see NodeLevelService::levels()). `levels` is what
    // NodeLevelStore::load_all() returned; a node with no entry there
    // defaults to Wilderness (0). `mayors` is what
    // CharacterPersistence::mayors() (NodeRoleStore::mayors()) returned,
    // loaded on the same retry path as `levels` so a node's level and its
    // mayor start together or neither does; it defaults empty for every
    // caller that never needs one -- the all-Wilderness fallback
    // (game_server_world_entry.inl) and every existing test.
    // `radii` fills every item's VehicleDeployRadius (VehicleDeployRadii,
    // above); empty leaves it 0, as every caller before the boats had it.
    // `vassals` is what NodeVassalStore::load_all() returned: every item's
    // ParentNodeGuid (protocol notes "Vassalship"); empty leaves every
    // node free, ParentNodeGuid 0, as before the vassals.
    NodeLevels(const aoc::world::CityNodeCatalog& catalog, const std::string& map_name,
               std::map<int64_t, uint8_t> levels, std::map<int64_t, aoc::world::NodeMayor> mayors = {},
               std::map<int64_t, uint32_t> citizens = {}, std::map<int64_t, int64_t> experience = {},
               VehicleDeployRadii radii = {}, std::map<int64_t, aoc::world::VassalLink> vassals = {});

    uint8_t level(int64_t guid) const;

    // A node's experience as cached (0 for a node that never earned any). Set by the load and by every committed
    // addition (NodeLevelService::add_experience) -- never a query.
    int64_t experience(int64_t guid) const;
    // Returns the percent idx 28 showed before, from the experience held before this call.
    uint8_t set_experience(int64_t guid, int64_t xp);
    // idx 28's byte for the node as it is now (NodeExperience::percent of its level and experience).
    uint8_t percent(int64_t guid) const;
    // How many nodes stand at `level` or above, every stored row counted.
    int nodes_at_or_above(uint8_t level) const;
    // How many settlements of this map (the four typed kinds, CityNodeRecord::settlement) stand at `level` or above: what
    // the Town cap counts. A Default node, or a row of another map, a game master raised does not take a Town's place.
    int settlements_at_or_above(uint8_t level) const;
    // The map's own nodes, in the catalog's order.
    const std::vector<int64_t>& keys() const { return keys_; }

    // Who stands under whom (node_vassalship.h): every item's ParentNodeGuid. Changed only by NodeLevelService, after
    // the store has taken the change; a node whose parent changes is sent again with item_records.
    const aoc::world::VassalLinks& vassals() const { return vassals_; }
    aoc::world::VassalLinks& vassals() { return vassals_; }

    // The experience of `guid` changed and its level did not: idx 28's one item, the same key/base chain
    // change_records' threshold change uses. Empty below Crossroads (level 1), where the node has no idx-28 entry.
    std::vector<NodeFieldRecord> percent_records(int64_t guid, NodeFieldKeys& keys) const;

    // A node's citizen count as cached (idx 29's value; 0 for a node with
    // none). Set by the load and by every committed join or renounce
    // (NodeLevelService::citizens_changed) -- never a query.
    uint32_t citizens(int64_t guid) const;
    void set_citizens(int64_t guid, uint32_t count);

    // The count of `guid` changed and its level did not: idx 29's one item,
    // the same key/base chain change_records' threshold change uses. Empty
    // below Village (level 3), where the node has no idx-29 entry
    // (protocol notes, "Presence follows CurrentLevel").
    std::vector<NodeFieldRecord> citizens_records(int64_t guid, NodeFieldKeys& keys) const;

    // Sets the in-memory level and returns what it was before.
    uint8_t set(int64_t guid, uint8_t new_level);

    // `!mayor`'s and `!setmayor`'s own write (NodeMayorService), applied once
    // CharacterPersistence::save_node_roles has committed: nullopt clears
    // the node's mayor (an `off`, or this node losing it to whoever
    // set_mayor is next called for), a value replaces whoever it held --
    // including a mayor NodeRoleStore::save just displaced at the database
    // layer, whom NodeMayorService has already read again and told.
    void set_mayor(int64_t guid, std::optional<aoc::world::NodeMayor> mayor);
    // The node's mayor as loaded or last set; null for a node without one.
    const aoc::world::NodeMayor* mayor(int64_t guid) const {
        const auto it = mayors_.find(guid);
        return it == mayors_.end() ? nullptr : &it->second;
    }

    // The reply body for ServerRequestNodeSummary/ClientReceiveNodeSummary
    // (protocol notes, "The node summary round trip", fields
    // 806/232). A node on this map's own 46-key table answers with its
    // stored level and its catalog layout guid; maint is 0 here and stays 0
    // without a maintenance schedule (replay, relay) -- every one of the 12
    // non-fragmented, all-empty-array replies retail sent for a table node
    // (pkt 659 included) carries its own real epoch, 1771484649, never 0.
    // NodeLevelService::summary_of fills it from the schedule's next due
    // instant (the sink's next_maintenance, node_maintenance.h) for a table
    // node. Any other node
    // -- the map can ask about one this server's table does not carry, e.g.
    // a node outside Verra_World_Master entirely -- gets retail's own shape
    // for exactly that case, Layout included: 15 such replies were seen
    // (e.g. pkt 625, and pkt 652/1397/1467/7918/7991 for
    // Verra_Lawless_Jungle, `0x5429e7fd47430c94`, whose own design record
    // *does* carry a nonzero `layout_id`), and every one reports Layout 0,
    // Culture 9 (`ECharacterRace::cCount`), maint 0, edit window INT64_MAX
    // regardless of what the design record itself holds -- so Layout below
    // is only ever read from the catalog for a known node, never for an
    // unknown one.
    // `overview`, when given, answers a known node's own PlotOverview
    // (NodePlots::overview, protocol notes "Plot model") --
    // never called for an unknown node, whose own 429-bit shape never
    // carries one (protocol notes).
    aoc::protocol::emit::NodeSummary summary(
            int64_t node,
            const std::function<std::vector<aoc::protocol::emit::NodeSummaryPlot>(int64_t, uint8_t)>& overview = {}) const;

    // ENodeLevel's own names (src/features/nodes/data/node_level_names.h).
    static std::string level_name(uint8_t level) { return aoc::world::node_level_name(level); }

    // One of the names above, case-insensitive; nullopt on no match. A level
    // typed as a number is the command's to read (ChatCommandInvocation::number).
    static std::optional<uint8_t> level_named(const std::string& text);

    // The full table this connection has not seen yet: idx 26 with every
    // node's stored level applied (key 1 / base 0), plus idx 28 for every
    // node at level >= 1 and idx 29 for every node at level >= 3 -- each
    // only when it has at least one entry (protocol notes, idx
    // 28/29's "Presence follows CurrentLevel exactly"). idx 28/29 items
    // reuse the node's own idx-26 ReplicationID: it is already unique and
    // stable across every later change_records, so there is no second id
    // scheme to keep in step with it.
    std::vector<NodeFieldRecord> initial_records(NodeFieldKeys& keys) const;

    // One node's level just changed. idx 26 goes out every time: the node's
    // one item, same ReplicationID, key `base+1` on the base this connection
    // last held for it (0 -> 1/0, the same key/base a first send would use --
    // node_commands.inl only ever calls this once a connection's
    // `node_keys.table` is already nonzero, but the formula does not need a
    // separate case for 0). The item carries the node's current mayor too
    // (apply_mayor): this item replaces the client's whole FClientNodeData
    // for the node, every leaf not set here included, so leaving mayor_* at
    // their zero/empty default would wipe an existing mayor's name on every
    // level change. idx 28/29 only go out when the node crosses their
    // threshold (level 1, level 3): an add when rising to or above it, a
    // delete when falling back below it -- see `append_threshold_change` -- and idx 28 also when a node that
    // stays at level 1 or above changes level: its percent is the new level's, not the old one's.
    std::vector<NodeFieldRecord> change_records(int64_t guid, uint8_t old_level, uint8_t new_level,
                                                NodeFieldKeys& keys) const;

    // A node's mayor just changed; its level did not. idx 26 goes out again,
    // the same key-`base+1` formula change_records' own idx-26 item uses for
    // a level change -- the node's one item, current level unchanged, new
    // mayor (or none) from apply_mayor. Never idx 28/29, which are keyed off
    // level thresholds a mayor change never crosses. No capture shows a
    // field-26 delta for a mayor change on its own -- every node item seen
    // so far sits inside a full snapshot -- so this reuses change_records'
    // own wire shape rather than one derived from a mayor-change capture
    // that does not exist (protocol notes, "The node
    // table's Mayor field").
    std::vector<NodeFieldRecord> mayor_records(int64_t guid, NodeFieldKeys& keys) const;
    // The node's idx-26 item again, as it is now -- the shape mayor_records sends: what a change of its parent (a node
    // taken as a vassal, or freed) sends, the level and the mayor unchanged.
    std::vector<NodeFieldRecord> item_records(int64_t guid, NodeFieldKeys& keys) const;

private:
    // Fills item.mayor_guid_*/mayor_name from mayors_, or leaves them at
    // ClientNodeData's own no-mayor default (0,0,0,0 + empty FString) for a
    // node with none. CharacterGuidCodec::parse failing
    // (character_guid_codec.h:13-23) is never expected for a real character
    // id -- always a 32-hex FGuid -- but is treated the same as no mayor
    // rather than writing a fabricated guid, the same choice
    // CharacterGuidCodec::append_properties already makes for OwnerInfo.
    void apply_mayor(aoc::protocol::emit::ClientNodeData& item) const;

    // item.vehicle_deploy_radius from radii_ at item.current_level -- so the
    // level is set first. Every item replaces the client's whole
    // FClientNodeData, so all three build sites call it, as apply_mayor.
    void apply_deploy_radius(aoc::protocol::emit::ClientNodeData& item) const {
        item.vehicle_deploy_radius = radii_.radius(item.key, item.current_level);
    }
    // item.parent_node_guid from vassals_: FClientNodeData.ParentNodeGuid, the one field the client's sovereign, parent
    // and vassal panels and the map's regions can read it from (protocol notes "Vassalship"). Every build site.
    void apply_parent(aoc::protocol::emit::ClientNodeData& item) const { item.parent_node_guid = vassals_.parent(item.key); }

    // Shared add/delete shape for idx 28/29: a crossing of `threshold` either
    // adds one entry (rising through it) or deletes the one the node already
    // has (falling back below it); no crossing means the field is unchanged
    // and nothing is sent for it at all.
    template <typename Entry, typename Build>
    static void append_threshold_change(std::vector<NodeFieldRecord>& records, uint32_t& field_key,
                                        uint32_t field_index, uint32_t rep_id, int64_t guid,
                                        uint8_t old_level, uint8_t new_level, uint8_t threshold, Build build) {
        namespace emit = aoc::protocol::emit;
        const bool was_above = old_level >= threshold;
        const bool now_above = new_level >= threshold;
        if (was_above == now_above) return;
        std::vector<Entry> items;
        std::vector<uint32_t> deletes;
        if (now_above) items.push_back(build(guid, rep_id));
        else deletes.push_back(rep_id);
        // 0 -> 1/0 falls out of the same formula (base+1, base) that any
        // later change uses: no separate "never sent" case needed.
        const uint32_t base = field_key;
        if constexpr (std::is_same_v<Entry, emit::NodePercentEntry>)
            records.push_back({field_index,
                emit::NodeTableCodec::percent_delta(items, base + 1, static_cast<int32_t>(base), deletes)});
        else
            records.push_back({field_index,
                emit::NodeTableCodec::citizens_delta(items, base + 1, static_cast<int32_t>(base), deletes)});
        field_key = base + 1;
    }

    // A node's idx-28/29 alias and its idx-26 ReplicationID. Every node here
    // came out of the same catalog, so a guid missing either is the
    // caller's mistake: sent as 0 it would name alias 0, which is a real
    // node, or an ID the client never held. Both throw
    // std::invalid_argument instead.
    uint32_t alias_of(int64_t guid) const;
    // idx 29's value: the u8 NodeNumberOfCitizensFastMap carries, so a count
    // past 255 saturates (the capture's highest is 193, protocol notes).
    uint8_t citizens_on_wire(int64_t guid) const;
    uint32_t replication_id_of(int64_t guid) const;

    const aoc::world::CityNodeCatalog& catalog_;
    std::vector<int64_t> keys_;
    std::map<int64_t, uint8_t> levels_;
    std::map<int64_t, aoc::world::NodeMayor> mayors_;
    std::map<int64_t, uint32_t> citizens_;
    std::map<int64_t, int64_t> experience_;
    std::map<int64_t, uint32_t> replication_id_;
    VehicleDeployRadii radii_;
    aoc::world::VassalLinks vassals_;
};
}
