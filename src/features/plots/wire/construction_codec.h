#pragma once
// The crate delivery's RPCs (protocol notes, "Construction contributions"),
// from two protocol observations of a player carrying crates to a scaffold:
//   pcaps/wire fixture-main/transport_crates/deliver_mining_crates_to_building.pcap (Woodshop, Plot_52)
//   pcaps/wire fixture-main/artisan/world_processing/metalworking/metalworking_construction_crates.pcap
//     (Smithy expansion EXP_2B, Plot_18)
// Fixtures: src/protocol/tools/captured_construction_*.{bin,json}, written by
// design generator, held bit for bit in test_construction_codec.
//
// Every parameter follows RpcParameterWriter's rule (rpc_parameters.h): a written bit before each
// non-bool parameter, omitted (bit 0) while it still holds its default -- which is why 216's
// BuildingState is the single bit 0 in deliver_mining f800 (UnderConstruction is sent as 0) and
// ProjectTimeEnd / ExpansionSlot / Expansion / ExpansionState are single 0 bits there.
#include "features/nodes/wire/node_summary_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/callout_codec.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/npc_interactable_codec.h"
#include "protocol/emit/rpc_parameters.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace aoc::protocol::emit {

// ClientReceiveBuildingConstructionProgress's nine parameters, declaration order
// (client type layout): deliver_mining f800 (313 bits) and f1545, metalworking f24691 (705 bits).
struct BuildingConstructionProgress {
    int64_t node = 0;
    int64_t plot = 0;
    uint8_t building_state = 0;  // EBuildingState, 4 bits (EBuildingState_MAX 8); 0 while UnderConstruction
    int64_t building_state_time_end = 0;
    int64_t project_time_end = 0;
    int64_t expansion_slot = 0;  // equals `expansion` in metal f24691
    int64_t expansion = 0;
    uint8_t expansion_state = 0;  // EAoCExpansionState, 4 bits (EAoCExpansionState_MAX 11)
    std::vector<NodeSummaryContribution> progress;  // (crate item, crates so far), in delivery order
};

// ServerGetBuildingConstructionProgress's two parameters (client type layout).
struct BuildingProgressRequest {
    int64_t node = 0;
    int64_t plot = 0;
};

class ConstructionCodec {
public:
    // AoCPlayerController functions, base 117 (net_function_table.inc:88): the field indices the two
    // captures carry -- 527 on deliver_mining f793 / metal f24682 (C>S), 216 on f800 / f1545 / f24691,
    // 123 on f792 (S>C). All three are net_reliable.
    static constexpr uint32_t kProgressRequestField = 527;
    static constexpr uint32_t kProgressField = 216;
    static constexpr uint32_t kItemFeedField = 123;
    // APlayerCharacter::ClientOnDoInteract, on the pawn channel (bound 198, PawnRpcCodec::kFieldMax):
    // deliver_mining f781, `96:259` in the pawn-channel scan; net_function_table.inc:1014, unreliable.
    static constexpr uint32_t kDoInteractField = 96;

    // A scaffold IC's `InputEffectStatuses[0]` update while a player channels the delivery: one
    // content block for the IC, stably named (the IC is a default subobject, actor + 2). The first
    // update of a channel also clears `InteractingPlayer` (deliver_mining f588, 217 payload bits,
    // status 0x20000001); every later one is the status word alone (f592, 81 payload bits) and the
    // word steps by kIcStatusStep each time: 0x20000001, 0x38000001, 0x50000001, 0x68000001
    // (f588, f592, f598, f604).
    static constexpr uint32_t kIcStatusFirst = 0x20000001u;
    static constexpr uint32_t kIcStatusStep = 0x18000000u;
    static uint32_t ic_status(uint32_t update_number) { return kIcStatusFirst + update_number * kIcStatusStep; }
    static BunchWriter ic_update(const FIntrepidNetworkGUID& ic, uint32_t status, bool clear_interacting_player);

    // The status word of the wake reopen that starts a channel (deliver_mining f581, h3 InputEffectStatuses[0]
    // = 0x08000001): one step below kIcStatusFirst, so ic_status(n - 1) is the word before update n, the reopen's
    // for n = 0 (unsigned wrap).
    static constexpr uint32_t kIcStatusReopen = 0x08000001u;
    // The update that ends the channel (f786 / f1533): the next step after the last tick, status field 4
    // (f1533: last tick 0x60000001 -> 0x78000004; f786 reads 0x38000004 after 0x28000001, one step short of that
    // rule, the one capture that deviates). `visible` is field 9's delta (f786: ArrayKey 18, Base 17, one item
    // {ReplicationID 5, key 0, {viewer: false}}: the crate input goes off), `pawn` the InteractingPlayer.
    static uint32_t ic_end_status(uint32_t last_status) { return last_status + kIcStatusStep + 3; }
    static BunchWriter ic_end(const FIntrepidNetworkGUID& ic, uint32_t status, const FIntrepidNetworkGUID& pawn,
                              const StateMap& visible);

    static BunchWriter progress(const BuildingConstructionProgress& reply);

    // What a delivered crate pays the player, one set for every delivery: all five captured ones carry the same --
    // deliver_mining_crates_to_building.pcap f792 and f1537 (mining crates, a building) and
    // metalworking_construction_crates.pcap f24681, f25454 and f26041 (metalworking crates, an expansion) -- in the
    // same frame as the 236 Remove and the 123 feed (protocol notes, "Construction contributions"):
    //   * a 266 ClientShowCurrencyCallout of +11 in Node_Currency_Tier (0x5429e4be552e0002), which is the tier of
    //     Node_Currency_Def (0x5429e4be54e80001, design/reward-tables.json:15610; the wallet's CurrencyTierDef
    //     [Node_Currency_Def], exports/2026-09-30-wallet/NOTES.md), so the wallet gains 11 of the def;
    //   * a 115 callout Node/ReputationGained, ReputationAmount 666, NodeName the plot's node
    //     (reputation_gained_callout), and the OwnerInfo block of the same frame: NodeToPlayerReputation's entry of
    //     that node 666 higher (field 13 ahead of the wallet's 27; 73980 -> 74646 in f792 and f1537, 73286 -> 73952 ->
    //     74618 in the metalworking ones, test_node_reputation_codec). The grant is kReputationAmount.
    static constexpr uint64_t kRewardTier = 0x5429e4be552e0002ULL;
    static constexpr uint64_t kRewardCurrency = 0x5429e4be54e80001ULL;
    static constexpr int64_t kRewardAmount = 11;
    static constexpr int kReputationAmount = 666;
    // The callout of the captured ones: type 3, chat category 48, LocalizedMessage Node/ReputationGained with
    // FormatArgs [ReputationAmount, NodeName], no TextMessage (deliver_callouts.txt, deliver_mining f792). `amount` is what the
    // source paid: kReputationAmount for a crate, 25 per reward for a buy order (data/buy_order.h).
    static Callout reputation_gained_callout(std::string_view node_name, int64_t amount, uint64_t creation_ticks,
                                             const std::array<uint32_t, 4>& key);

    // 123 Client_SendConstructionContributionItemFeed(NodeId, PlotId, BuildingRecordId,
    // ContributedItemRecordGuid): four int64, 260 bits (deliver_mining f792).
    static BunchWriter item_feed(int64_t node, int64_t plot, int64_t building, int64_t item);

    // 262 ClientShowBuildingContributionWindow(NPC, NodeId, PlotId, BuildingId, EndTime,
    // PlayerConstructionResourceCostIds): AActor*, four int64, TArray<int64>
    // (GameSystemsPlugin_parameters.hpp:10692-10703). Built from the SDK struct with RpcParameterWriter's rule;
    // no capture holds a 262 (~/.local/share/aoc-re-exports/2026-09-30-building-contribution/NOTES.txt:3-4).
    static constexpr uint32_t kContributionWindowField = 262;  // net_function_table.inc:235 (+27)
    struct ContributionWindow {
        FIntrepidNetworkGUID npc;  // the scaffold actor
        int64_t node = 0, plot = 0, building = 0, end_time = 0;
        std::vector<int64_t> cost_ids;  // RC_ record guids of the running project
    };
    static BunchWriter contribution_window(const ContributionWindow& window);
    static std::optional<ContributionWindow> read_contribution_window(const uint8_t* data, size_t bit_count,
                                                                      size_t pos);

    // ClientOnDoInteract(Source, InInteractable, ZoneID): two object references and a ZoneID left at its
    // default, 259 bits (deliver_mining f781): the channel ends and the player's interaction is over.
    static BunchWriter do_interact(const FIntrepidNetworkGUID& source, const FIntrepidNetworkGUID& interactable);

    // Must never throw (the receive parser's contract); a truncated payload is nullopt, an omitted
    // parameter a zero.
    static std::optional<BuildingProgressRequest> read_progress_request(const uint8_t* data, size_t bit_count,
                                                                        size_t pos);
};

}  // namespace aoc::protocol::emit
