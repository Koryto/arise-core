#pragma once
// AAoCGameStateBase's node fields, custom-delta FastArrays sent as field
// records on the GameState channel: `NodeIDToClientNodeData` (idx 26, which
// character owns which node, at what level), `NodePercentLevelCompleteFastMap`
// (idx 28, a node's construction percent) and `NodeNumberOfCitizensFastMap`
// (idx 29, a node's citizen count). Wire evidence: protocol notes.
#include "protocol/emit/bunch_writer.h"
#include <cstdint>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

// One idx-26 entry: `Fint64FClientNodeDataMapElement`'s `Key` plus
// `FClientNodeData` flattened leaf by leaf
// (client type layout; `FGuidNamePair`
// :12346-12353). Every replay entry carries the same single gameplay tag
// ("War.Siege.States.SiegeInactive" number 0), so the struct does not carry
// a tag list -- `write_item` below hardcodes it.
struct ClientNodeData {
    uint32_t replication_id = 0;
    int64_t key = 0;
    // ENodeLevel (client type layout), 4 bits by the
    // enum-width rule owner_info_codec.h:31-37 documents.
    uint8_t current_level = 0;
    // ECharacterRace (client type layout), 4 bits, same rule.
    uint8_t current_culture = 0;
    uint32_t mayor_guid_a = 0, mayor_guid_b = 0, mayor_guid_c = 0, mayor_guid_d = 0; // FGuid, four leaves
    std::string mayor_name; // empty when the node has no mayor
    int64_t parent_node_guid = 0;
    int64_t player_commodity_on_bounty = 0;
    float vehicle_deploy_radius = 0.0f;
};

// One idx-28 item: `[u32 RepID][u8 percent][u8 alias]`. The SDK's own
// element struct (`Fuint8uint8MapElement`, `client type layout`)
// is not trusted for this field order (protocol notes's "Risk"
// paragraph -- the sibling idx-29 struct's declared `Key` type disagrees
// with its own `LookUp` map); the order and which subfield is which is
// pinned by cross-referencing the capture against idx 26/28/29 together, not
// by reading a struct layout (protocol notes,
// "AAoCGameStateBase.NodePercentLevelCompleteFastMap / ...").
struct NodePercentEntry {
    uint32_t replication_id = 0;
    uint8_t percent = 0;
    // CityNodeCatalog::alias(guid) -- 0-based index in the ascending sort of
    // all 81 design/city-nodes.json records; an empirical fit, no source.
    uint8_t alias = 0;
};

// One idx-29 item: `[u32 RepID][u8 citizens][u32 alias]`. The `u32` width
// for `alias` comes from idx 29's own SIP length, not from a struct read --
// the SDK's signals for this key's type disagree with each other (`uint8`
// handler parameter, `TMap<uint8, uint32> LookUp`, `uint32 Key` on the
// per-element struct); see protocol notes's "Risk" paragraph.
struct NodeCitizensEntry {
    uint32_t replication_id = 0;
    uint8_t citizens = 0;
    uint32_t alias = 0;
};

class NodeTableCodec {
public:
    // ClassNetCache field index: base 18 (13 AActor + 5 AGameStateBase `Net`
    // properties, no net function precedes this property in the chain) +
    // 8 (NodeIDToClientNodeData's own 0-indexed declaration position in
    // AAoCGameStateBase). protocol notes, "Field index 26, derived
    // and self-consistent against all five rows" -- verified against the
    // replay's own field chain (idx 25/26/28/29/32), not assumed.
    static constexpr uint32_t kFieldIndex = 26;

    // PlayerCommodityOnBounty: retail sends 0x5429e4d26ac20000 on every node
    // but Open Ocean (0x5429e80a4d700000), whose is 0, in all five GameState
    // opens captured (captured_trade_node_table_tankcaravans_pkt8860.meta.txt).
    // The client prices a crate only at a node whose entry carries it
    // (UUILibrary::GetCommodityPriceData; docs/trading.md "Prices and the
    // store"): without it a crate's tooltip shows no price. Every entry this
    // server sends carries retail's value (wilderness_defaults, and
    // NodeLevels' change and mayor items, which replace a whole entry).
    static constexpr int64_t kPlayerCommodityOnBounty = 0x5429e4d26ac20000LL;
    static constexpr int64_t kOpenOcean = 0x5429e80a4d700000LL;
    static constexpr int64_t retail_bounty(int64_t key) { return key == kOpenOcean ? 0 : kPlayerCommodityOnBounty; }
    // idx 28 (`NodePercentLevelCompleteFastMap`) and idx 29
    // (`NodeNumberOfCitizensFastMap`), read off the same field chain as
    // kFieldIndex. protocol notes,
    // "AAoCGameStateBase.NodePercentLevelCompleteFastMap / ...".
    static constexpr uint32_t kPercentFieldIndex = 28;
    static constexpr uint32_t kCitizensFieldIndex = 29;
    // The capture cannot uniquely pin this bound, but it brackets it tightly:
    // every value from 33 to 57 reproduces all five observed field indices at
    // once (protocol notes, "SerializeInt bound is not something the
    // capture can pin, but it is bracketed"). 36 follows the convention
    // active_ability_codec.h:17-30 and held_items_replication_codec.h:12-17
    // already use (properties + net functions + 1): 13 AActor + 5
    // AGameStateBase + 16 AAoCGameStateBase own `Net` properties (34), plus
    // the one `Net` function in the whole chain,
    // AAoCGameStateBase.SetGlobalPvpState
    // (client type layout; AActor, AGameStateBase and
    // AAoCGameStateBP_C contribute none), plus 1 = 36 -- inside the 33..57
    // window this codec's own wire bits stay identical across. idx 28/29
    // decode against the same bound (design generator).
    static constexpr uint32_t kFieldMax = 36;
    // Every one of the replay's 46 entries carries exactly this tag.
    static constexpr const char* kTag = "War.Siege.States.SiegeInactive";

    // The custom-delta field record's payload, `[flag][FastArray delta
    // (header + items)]`: what follows `[SerializeInt(kFieldIndex,
    // kFieldMax)][SIP NumPayloadBits]`, the field header GameServer's
    // `controller_rpc_block` (game_server.h) writes around it together with
    // the actor-channel envelope. Flag = 1: every GameState field record in
    // the replay carries 1 there (`protocol notes` is
    // the client reader that consumes it before the array header). The other
    // custom-delta codecs in this codebase write 0 there deliberately for
    // their own components and are untouched by this. idx 26 never deletes in
    // anything this codebase has captured or sent, so this never takes a
    // deleted-ID list (unlike `percent_delta`/`citizens_delta` below, which a
    // node falling back below their level threshold needs).
    static BunchWriter delta(const std::vector<ClientNodeData>& items, uint32_t array_key, int32_t base_key);

    // Same shape as `delta()`, flag first, for idx 28's
    // `NodePercentLevelCompleteFastMap` (kPercentFieldIndex in the field
    // header): the replay's idx-28 record carries flag 1 too, its SIP length
    // 1377 = 1 + 128 + 26*48 (protocol notes).
    static BunchWriter percent_delta(const std::vector<NodePercentEntry>& items, uint32_t array_key, int32_t base_key,
                                     const std::vector<uint32_t>& deleted_ids = {});

    // Same shape as `delta()`, flag first, for idx 29's
    // `NodeNumberOfCitizensFastMap` (kCitizensFieldIndex in the field
    // header): flag 1 in the replay too, SIP length 1137 = 1 + 128 + 14*72.
    static BunchWriter citizens_delta(const std::vector<NodeCitizensEntry>& items, uint32_t array_key, int32_t base_key,
                                      const std::vector<uint32_t>& deleted_ids = {});

    // The Wilderness's own view of the table this server can build so far:
    // one entry per node key, `ReplicationID`s 1..n in the order given, every
    // other field left at its zero/empty default (level Wilderness, culture
    // 0, no mayor, no parent, no deploy radius) but retail's
    // PlayerCommodityOnBounty (`retail_bounty`), and the fixed
    // SiegeInactive tag `write_item` already hardcodes. Not a claim that a
    // node truly carries no mayor -- ownership is not modeled yet -- only
    // the shape a first table can take without inventing one.
    static std::vector<ClientNodeData> wilderness_defaults(const std::vector<int64_t>& keys);

    // `[ArrayReplicationKey][BaseReplicationKey][NumDeletes][NumChanged]
    // [NumDeletes * u32 DeletedID]` -- the header every NodeTableCodec-shaped
    // delta shares (protocol notes: "[u32 ArrayReplicationKey][i32
    // BaseReplicationKey][u32 NumDeletes][u32 NumChanged]"), extended with
    // the deleted-ID list the capture never had occasion to carry (every
    // observed NumDeletes was 0). A delete-only or change-only delta's list
    // placement -- right after NumChanged, before any item bodies -- follows
    // the single-item deletes `active_ability_codec.h:256-258` and
    // `effect_instance_codec.h:141-143` already write there
    // (`[NumDeletes][NumChanged][item_id]`, only one of NumDeletes/NumChanged
    // ever 1 in either citation). A delta carrying *both* deletes and changes
    // at once -- NumDeletes-many IDs followed by NumChanged-many item bodies,
    // as written here -- is the stock UE5 `FFastArraySerializer` field order
    // by convention; no capture or protocol notes in this repo shows idx 26/28/29
    // with a nonzero NumDeletes, so that combined shape is unverified. Public
    // so a different FastArray-shaped codec can build the same header without
    // duplicating it.
    static void write_array_header(BunchWriter& out, uint32_t array_key, int32_t base_key,
                                   const std::vector<uint32_t>& deleted_ids, uint32_t num_changed);

    // `FGameplayTagContainer`: `[1b IsEmpty][6b count LSB-first][count *
    // FName]`, hardcoded to this class's own single tag, `kTag`. Pinned by
    // the capture, not a reader dump: every one of the 46 items in
    // `reference wire vector` reads the 8-bit prefix `0 100000 0`
    // at this position -- IsEmpty=0, count=1 (LSB-first), then FName's own
    // not-hardcoded bit=0. Tags travel by name (GameplayTagsSettings.
    // FastReplication is off, docs/resource-bag-wire.md:167-168). 320 bits for
    // `kTag` ("War.Siege.States.SiegeInactive", 30 characters): `1 + 6 + (1 +
    // 32 + 31*8 + 32)` -- the same container and the same tag
    // `docs/node-layout-wire.md` finds on `ANodeLayoutReplicator`. Public so
    // that codec's own NetSerialize-shaped record can reuse this rather than
    // duplicate it.
    static void write_tag_container(BunchWriter& out);

private:
    static void write_item(BunchWriter& out, const ClientNodeData& item);

    static void write_percent_item(BunchWriter& out, const NodePercentEntry& item);

    static void write_citizens_item(BunchWriter& out, const NodeCitizensEntry& item);
};
}
