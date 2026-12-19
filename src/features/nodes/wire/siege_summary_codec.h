#pragma once
// The map's two siege requests and their replies: the mayor UI, the map and the citizenship window ask for them on
// every open, and retail answers each one (protocol notes, "790/792 -> 214/233"). This server has no
// sieges, so both replies are retail's own "nothing is going on" shape:
//
//   * ServerRequestAllNodeSiegeCooldowns (790, no parameter) -> ClientReceiveAllCurrentNodeSiegeCooldowns (214):
//     an empty TArray<FWarCooldown>, which the sender leaves out like any default parameter, one bit 0.
//   * ServerRequestCurrentSiegeSummary(int64 NodeId) (792) -> ClientReceiveSiegeSummary(FSiegeDisplayData) (233): the
//     struct as a node with no siege holds it -- no war (WarRecordID 0, phase 255, every date UINT64_MAX), the node's
//     own name as TargetOrgName and its guid as TargetOrgGuid, everything else at its default.
//
// Bit-exact against the retail replies of aoc_cleric_changing_mayors_mess (Kal Torhum, 1485 bits) and
// aoc_tank_open_map (Joeva, 1445 bits); see src/tests/test_siege_summary_codec.cpp. Four siege-less captures differ
// only in TargetOrgName and TargetOrgGuid; the 214s with cooldowns (212 bits, after a siege waitlist join) are a
// siege this server does not model.
#include "protocol/emit/rpc_parameters.h"
#include <cstdint>
#include <string>

namespace aoc::protocol::emit {

class SiegeSummaryCodec {
public:
    // net_function_table.inc kAoCPlayerControllerFunctions (base 117, :90 is field 117): :763 -> 790, :765 -> 792,
    // :187 -> 214, :206 -> 233. The two requests are net_reliable server RPCs, the replies reliable client RPCs.
    static constexpr uint32_t kCooldownsRequestField = 790;
    static constexpr uint32_t kSummaryRequestField = 792;
    static constexpr uint32_t kCooldownsReplyField = 214;
    static constexpr uint32_t kSummaryReplyField = 233;

    // 214 with no cooldown: the parameter is its default, one bit 0 (every retail reply of the siege-less captures,
    // e.g. aoc_tank_open_map_20260203_204023.pcap frame 174, len 1).
    static BunchWriter no_cooldowns();

    // 233 for `node` named `name` (design/city-nodes.json's node_name, which every one of the 46 retail replies of
    // aoc_tank_open_map carries as TargetOrgName), FSiegeDisplayData flattened leaf by leaf behind the struct's one
    // "written" bit: FWarDisplayData (client type layout), FActiveSiegeParticipants
    // (:19546-19559) with FSiegeParticipantDisplayData (:19519-19531) leaders, TargetOrgGuid and DateEventStarts
    // (:22664-22670). 1397 + 8 * (name length + 1) bits: Joeva 1445, Kal Torhum 1485.
    static BunchWriter no_siege(int64_t node, const std::string& name);
};

}
