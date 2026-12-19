#include "features/nodes/wire/siege_summary_codec.h"

namespace aoc::protocol::emit {
namespace {

// A UE FString: SaveNum, then the characters and the NUL; the empty one is SaveNum 0 alone (32 bits), not the 40 bits
// write_fstring_ansi gives it (node_summary_codec.cpp's MayorMessage, item_storage_codec.h:70-71).
void write_fstring(BunchWriter& w, const std::string& text) {
    if (text.empty()) w.write_uint32(0);
    else w.write_fstring_ansi(text);
}

// FSiegeParticipantDisplayData (client type layout) with no participant: CharacterLevel is
// the struct's constructor default 1, the rest zero. 128 + 32 + 32 + 5 + 32 + 64 + 1 = 294 bits (both leaders of every
// retail reply read exactly so; the 908 bits after TargetOrgName are 2 * 294 + 8 * 16 + 192).
void no_participant(BunchWriter& w) {
    for (int word = 0; word < 4; ++word) w.write_uint32(0);  // CharacterGuid
    write_fstring(w, "");                                    // CharacterName
    w.write_int32(1);                                        // CharacterLevel
    w.write_bits(0, 5);                                      // CharacterArchetype: ECharacterClass, 21 values + None -> 5 bits
    write_fstring(w, "");                                    // CharacterGuildName
    w.write_uint64(0);                                       // CharacterCitizenNodeId
    w.write_bit(0);                                          // bIsOfficer
}

}  // namespace

BunchWriter SiegeSummaryCodec::no_cooldowns() {
    BunchWriter out;
    RpcParameterWriter(out).skipped();
    return out;
}

BunchWriter SiegeSummaryCodec::no_siege(int64_t node, const std::string& name) {
    BunchWriter out;
    RpcParameterWriter(out).structure([&](BunchWriter& w) {
        // FWarDisplayData
        w.write_uint64(0);                  // WarRecordID
        w.write_bits(0xFF, 8);              // CurrentPhaseIndex: 255 in every retail reply
        w.write_uint64(UINT64_MAX);         // DateStarted
        w.write_uint64(UINT64_MAX);         // DateEnded
        w.write_uint64(UINT64_MAX);         // DatePhaseStarted
        write_fstring(w, "");               // DeclaringOrgName
        write_fstring(w, name);             // TargetOrgName
        w.write_uint16(0);                  // DeclaringOrgScore
        w.write_uint16(0);                  // TargetOrgScore
        for (int word = 0; word < 4; ++word) w.write_uint32(0);  // WarGuid
        // FActiveSiegeParticipants
        no_participant(w);                  // AttackingTeamLeader
        no_participant(w);                  // DefendingTeamLeader
        for (int array = 0; array < 8; ++array) w.write_uint16(0);  // the eight empty TArrays, in declaration order
        // FSiegeDisplayData
        w.write_uint32(0);                                                    // TargetOrgGuid A
        w.write_uint32(0);                                                    //                B
        w.write_uint32(static_cast<uint32_t>(static_cast<uint64_t>(node) >> 32));  //          C: the node guid's high word
        w.write_uint32(static_cast<uint32_t>(static_cast<uint64_t>(node)));        //          D: and its low word
        w.write_uint64(UINT64_MAX);         // DateEventStarts
    });
    return out;
}

}  // namespace aoc::protocol::emit
