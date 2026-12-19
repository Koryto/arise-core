#pragma once
// ServerRequestNodeSummary / ClientReceiveNodeSummary: the map's "open a
// node's info panel" round trip (protocol notes, "The node summary
// round trip"). The map sends the clicked node's guid; the reply is
// `FAoCNodeSummary` (client type layout), including
// the node's relic state. Captured replies cover empty RelicInstances;
// populated entries follow the native registrations and serializers
// documented in docs/node-relic-wire.md.
#include "features/nodes/wire/node_relic_rpc_fields.h"
#include "protocol/emit/rpc_parameters.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

// FAoCNodeResourceContribution (client type layout):
// one resource and how much of it a plot's build or expansion phase has
// been given so far -- BuildingContribution/ExpansionContribution below.
struct NodeSummaryContribution {
    int64_t resource = 0;
    uint32_t quantity = 0;
};

// One entry of PurchasedExpansions: an FSkillRankId, i.e. an
// FDesignDataObjectId (structs.hpp:11798, :11803-11810) whose Type and Name
// leaves are never anything but the skill-tree rank type and NAME_None on
// every purchased rank captured so far (protocol notes,
// "232 layout"; live-verified against all nine purchases in
// aoc_cleric_mayor_woodshop_build f1008's 36-plot reply) -- only the Guid
// varies, so that is the only leaf this struct carries.
struct NodeSummaryPurchasedRank {
    int64_t rank = 0;
};

// FAoCNodeSummaryPlot (client type layout), one
// element of FAoCNodeSummary::PlotOverview -- see
// `NodeSummaryCodec::plot_overview()`.
struct NodeSummaryPlot {
    int64_t plot = 0;
    int64_t building = 0;
    // EBuildingState (structs.hpp:627-638, _MAX 8), 4 bits by the enum-width
    // rule (owner_info_codec.h:31-37: CeilLogTwo(MaxEnumValue + 1) ->
    // CeilLogTwo(9) = 4).
    uint8_t state = 0;
    int64_t building_time_end = 0;
    std::vector<NodeSummaryContribution> building_contribution;
    std::vector<NodeSummaryContribution> expansion_contribution;
    // EAoCExpansionState (structs.hpp:609-623, _MAX 11), 4 bits by the same
    // rule (CeilLogTwo(12) = 4).
    uint8_t expansion_state = 0;
    int64_t in_progress_expansion_id = 0;
    int64_t expansion_project_time_end = 0;
    std::vector<NodeSummaryPurchasedRank> purchased_expansions;
    uint32_t project_yes_votes = 0;
    uint32_t project_total_votes = 0;
    bool has_requester_voted = false;
};

// FRelicInstance (client type layout), one element
// of FAoCNodeSummary::RelicInstances. Native UHT registration protocol-ref
// is plain; SpawnInstance protocol-ref expands too (docs/node-relic-wire.md).
struct NodeSummaryRelicInstance {
    int64_t relic_record_id = 0;
    uint32_t relic_guid_a = 0;
    uint32_t relic_guid_b = 0;
    uint32_t relic_guid_c = 0;
    uint32_t relic_guid_d = 0;
    double relic_expiration_in_sync_time = 0.0;
    int64_t relic_expiration_time_ticks = 0;
    int64_t node_id = 0;
    bool is_relic_active = false;
    uint8_t slot_occupied = 0xFF;
    int64_t activation_cooldown_timestamp = 0;
    uint32_t spawn_actor_guid_a = 0;
    uint32_t spawn_actor_guid_b = 0;
    uint32_t spawn_actor_guid_c = 0;
    uint32_t spawn_actor_guid_d = 0;
    uint32_t spawn_relic_guid_a = 0;
    uint32_t spawn_relic_guid_b = 0;
    uint32_t spawn_relic_guid_c = 0;
    uint32_t spawn_relic_guid_d = 0;
    int64_t spawn_relic_item_record_guid = 0;
    double spawn_location_x = 0.0;
    double spawn_location_y = 0.0;
    double spawn_location_z = 0.0;
    double spawn_rotation_pitch = 0.0;
    double spawn_rotation_yaw = 0.0;
    double spawn_rotation_roll = 0.0;
    std::string context_information;
};

struct TakeNodeRelicActionRequest {
    int64_t node_id = 0;
    uint32_t relic_guid_a = 0;
    uint32_t relic_guid_b = 0;
    uint32_t relic_guid_c = 0;
    uint32_t relic_guid_d = 0;
    // The native exec thunk initializes an omitted byte to zero
    // (protocol-ref); explicit 255 deactivates (docs/node-relic-wire.md).
    uint8_t slot = 0;
};

struct GMAddActiveRelicSlotsRequest {
    int64_t node_id = 0;
    int32_t amount = 0;
};

struct GMGiveNodeARelicRequest {
    int64_t node_id = 0;
    int64_t item_record_id = 0;
    bool force = false;
};

struct GMRemoveRelicTypeRequest {
    int64_t node_id = 0;
    int64_t relic_id = 0;
};

// One FSkillPointContainer of NodeSkillPoints (client type layout): a node point type
// (FSkillPointTypeId, design/leveling-types.json Node_Civic .. Node_Vocational) and how many the node's standing buildings
// give (world::settlement_skill_points, docs/settlement-building-boons.md).
struct NodeSummarySkillPoints {
    int64_t type = 0;
    int32_t quantity = 0;
};

// NodeLevels::summary() fills the node/plot leaves; NodeRelics::fill_summary()
// adds the relic state; NodeLevelService::summary_of the node's war tokens
// (AvailableWars) and its skill points (NodeSkillPoints).
// WarDeclarationChargesOnCooldown still uses its captured empty default.
struct NodeSummary {
    int64_t node = 0;
    int64_t layout = 0;
    int32_t node_level = 0;
    // ECharacterRace (client type layout), 4 bits by
    // the enum-width rule (owner_info_codec.h:31-37: CeilLogTwo(MaxEnumValue
    // + 1); ECharacterRace_MAX = 10 at structs.hpp:1307 -> CeilLogTwo(11) = 4).
    uint8_t culture = 0;
    std::vector<NodeSummaryPlot> plots;
    // AvailableWars (TArray<int64>): one entry per war token the node holds (FNodeData.WarTokens), the war record (t355
    // FWarRecordV2) each lets its mayor declare -- retail's Joeva summary lists GLB_WAR_EVT_TerritoryControl 11 times
    // (docs/mayor-commissions.md "War tokens").
    std::vector<int64_t> available_wars;
    // NodeSkillPoints: retail's Joeva reply carries four (Fabrication 6, Civic 4, Scholarly 2, Vocational 2).
    std::vector<NodeSummarySkillPoints> node_skill_points;
    int64_t time_until_next_maintenance = 0;
    // MayorMessage (an FString: empty is SaveNum 0 alone, 32 bits; the capture's 127-character one 32 + 8 * 128,
    // aoc_cleric_changing_mayors_mess frame 3941) and the unix second the next edit is allowed from.
    std::string mayor_message;
    int64_t next_mayor_message_edit_time = 0;
    uint8_t current_node_essence = 0;
    uint8_t max_node_essence = 0;
    uint8_t active_relic_slots = 0;
    std::vector<NodeSummaryRelicInstance> relic_instances;
    // WarDeclarationChargesOnCooldown (TArray<int64>): unix expiration timestamp (`spent_at + 86400`) of each recovering
    // declaration charge, read by UWarChargeTooltip (`protocol-ref`: `entry - UtcNowUnixSeconds`).
    std::vector<int64_t> war_declaration_charges_on_cooldown;
};

class NodeSummaryCodec {
public:
    // AoCPlayerController.ServerRequestNodeSummary / .ClientReceiveNodeSummary,
    // both in kAoCPlayerControllerFunctions (base 117,
    // net_function_table.inc:88): :779 is that array's 690th entry (0-indexed
    // position 689, 117 + 689 = 806); :205 is its 116th (0-indexed position
    // 115, 117 + 115 = 232). Both are net_reliable.
    static constexpr uint32_t kRequestField = 806;
    static constexpr uint32_t kReplyField = 232;
    // Reliable controller RPCs resolved by their names in the generated
    // ClassNetCache table (node_relic_rpc_fields.h), never its source line numbers.
    static constexpr uint32_t kTakeNodeRelicActionField = NodeRelicRpcFields::kTakeNodeRelicActionField;
    static constexpr uint32_t kGMAddActiveRelicSlotsField = NodeRelicRpcFields::kGMAddActiveRelicSlotsField;
    static constexpr uint32_t kGMGiveNodeARelicField = NodeRelicRpcFields::kGMGiveNodeARelicField;
    static constexpr uint32_t kGMRemoveAllRelicsField = NodeRelicRpcFields::kGMRemoveAllRelicsField;
    static constexpr uint32_t kGMRemoveRelicTypeField = NodeRelicRpcFields::kGMRemoveRelicTypeField;
    static constexpr uint32_t kGMRequestSpawnRelicOrCrateField = NodeRelicRpcFields::kGMRequestSpawnRelicOrCrateField;

    static constexpr bool handles_relic_rpc(uint32_t field) {
        return NodeRelicRpcFields::handles(field);
    }

    // FAoCNodeSummary flattened leaf by leaf
    // (client type layout), behind the one "written"
    // bit RpcParameterWriter::structure() adds for the single struct
    // parameter of ClientReceiveNodeSummary. With RelicInstances empty,
    // 429 bits plus `plot_overview()`'s own when PlotOverview is not empty, bit-exact against three retail
    // replies and one PlotOverview slice (protocol notes;
    // protocol notes; src/tests/test_node_summary_codec.cpp).
    // AvailableWars is `write_available_wars`'s, NodeSkillPoints `write_skill_points`'s;
    // WarDeclarationChargesOnCooldown remains an empty u16 count. Populated RelicInstances follow the plain
    // native registration and built-in serializers (docs/node-relic-wire.md);
    // they are covered by the original replay and a native-derived oracle.
    static BunchWriter encode(const NodeSummary& summary);

    // ServerRequestNodeSummary's one parameter. Must never throw: dispatch
    // runs under client_mu_ in the receive parser
    // (game_server_inbound.inl:280-283). A parameter the client omitted
    // because it held its default (int64 Node = 0) is a real answer, not a
    // parse failure -- only a truncated/malformed payload is, and that is
    // the only case mapped to nullopt.
    static std::optional<int64_t> requested_node(const uint8_t* data, size_t bit_count, size_t position);
    static std::optional<TakeNodeRelicActionRequest> decode_take_node_relic_action(
        const uint8_t* data, size_t bit_count, size_t position);
    static std::optional<GMAddActiveRelicSlotsRequest> decode_gm_add_active_relic_slots(
        const uint8_t* data, size_t bit_count, size_t position);
    static std::optional<GMGiveNodeARelicRequest> decode_gm_give_node_a_relic(
        const uint8_t* data, size_t bit_count, size_t position);
    static std::optional<GMRemoveRelicTypeRequest> decode_gm_remove_relic_type(
        const uint8_t* data, size_t bit_count, size_t position);

    // PlotOverview itself: a raw u16 count plus each FAoCNodeSummaryPlot's
    // leaves flattened straight after one another, with no present bit of
    // its own anywhere in here -- PlotOverview is a TArray nested inside the
    // struct `encode()` already wrapped in one "written" bit, and per
    // rpc_parameters.h a present bit only ever guards a top-level RPC
    // parameter, never one of a struct's own array fields (every other
    // TArray leaf `encode()` writes above follows the same rule). An empty
    // plot is 441 bits; every purchased rank is 137 (protocol notes,
    // "232 layout"). Bit-exact against four retail replies, including the
    // 36-plot, 17509-bit PlotOverview slice of a Kal Torhum reply
    // (src/tests/test_node_summary_codec.cpp) -- public because that slice
    // is exactly this function's own input/output boundary, with no
    // surrounding Node/Layout/Culture header to strip first.
    static void plot_overview(BunchWriter& w, const std::vector<NodeSummaryPlot>& plots);
    static void write_relic_instances(BunchWriter& w, const std::vector<NodeSummaryRelicInstance>& items);
    // AvailableWars: a raw u16 count, then each int64 (the struct's own TArray rule above). 16 + 64 bits an entry,
    // bit-exact against Joeva's 11 entries in a retail reply (src/tests/test_node_summary_codec.cpp).
    static void write_available_wars(BunchWriter& w, const std::vector<int64_t>& wars);
    // WarDeclarationChargesOnCooldown: a raw u16 count, then each int64 expiration unix timestamp (packets 657/658 in
    // fixtures/reference trace).
    static void write_charges_on_cooldown(BunchWriter& w, const std::vector<int64_t>& expirations);
    // NodeSkillPoints: a raw u16 count, then each FSkillPointContainer -- the FSkillPointTypeId as every
    // FDesignDataObjectId goes ([i64 Guid][i64 TypeId][FName: hardcoded bit 1, NAME_None 0]) and the int32 Quantity: 169 bits
    // an entry. Bit-exact against Joeva's four in a retail reply (src/tests/test_node_summary_codec.cpp).
    static void write_skill_points(BunchWriter& w, const std::vector<NodeSummarySkillPoints>& points);
    // FSkillPointTypeId's TypeId leaf: every NodeSkillPoints entry of Joeva's reply, and the guilds' (features/guilds/data/
    // guild_defaults.h kSkillPointGuild).
    static constexpr uint64_t kSkillPointTypeTypeId = 0x65d339d351033d85ULL;

private:
    // design/skill-trees.json:7, "rank_type_id" -- every PurchasedExpansions
    // entry's Type leaf, live-verified against all nine purchases across the
    // five plots that carry one in the Kal Torhum PlotOverview slice above.
    static constexpr uint64_t kSkillTreeRankTypeId = 0x434767ee0d8559ecULL;

    static void write_contributions(BunchWriter& w, const std::vector<NodeSummaryContribution>& items);
};
}
