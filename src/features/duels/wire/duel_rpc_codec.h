#pragma once
// The four duel RPCs the client sends, all on APlayerCharacter, so on the pawn channel (docs/duels.md "No client RPC"). The other three duel
// functions (Interserver*) have neither NetClient nor NetServer: server to server, never on this wire.
//
// Field indices: the pawn's own functions start at 84 (net_function_table.inc kPlayerCharacterBase) and follow the roster in order, so
// field = 84 + (inc line - 1002), which is inc line - 918 (the first entry, AddCheaterHeat, is inc line 1002); SerializeInt(field, 198)
// (PawnRpcCodec::kFieldMax, docs/game/re/other-player-layout.md:257-260). The signatures are
// client type layout
//
// Parameters follow docs/rpc-parameter-wire.md:10-20 (protocol/emit/rpc_parameters.h): per parameter a "written" bit, then the value.
//
//   C>S  176  ServerRequestDuel(FString InCharacterName)   [1][i32 length incl. NUL]["Diaco\0"] = 81 bits
//             captured, frame 162 (src/protocol/tools/captured_duel_rpc_176_request_f162).
//        160  ServerForfeitDuel(FGuid DuelGuid)            [1][four u32]
//             captured, frame 162, with the zero guid, 129 bits (captured_duel_rpc_160_forfeit_f162): the client sent it before any duel stood
//             and nothing reacted (why is UNKNOWN), so the zero guid is read as "no duel".
//        149  ServerAcceptDuel(FGuid DuelGuid)            [1][four u32] DERIVED from the signature, never captured
//        154  ServerDeclineDuel(FGuid DuelGuid)           [1][four u32] DERIVED from the signature, never captured
//
// Every reader takes the parameters from bit `pos` to bit `end` (the end position of the block, not a count) and returns nullopt for a short read or
// for bits left over after the last parameter. None throws. A guid parameter that was not written reads as the zero guid (its default).
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace aoc::duels {

/// An FGuid: four u32 words, A to D, the words CharacterGuidCodec::parse gives (the player trade's Guid is the same type).
using Guid = std::array<uint32_t, 4>;

class DuelRpcCodec {
public:
    static constexpr uint32_t kServerAcceptDuel = 149;   // inc:1067; sdk:27668 (FGuid DuelGuid)
    static constexpr uint32_t kServerDeclineDuel = 154;  // inc:1072; sdk:27673 (FGuid DuelGuid)
    static constexpr uint32_t kServerForfeitDuel = 160;  // inc:1078; sdk:27679 (FGuid DuelGuid); captured
    static constexpr uint32_t kServerRequestDuel = 176;  // inc:1094; sdk:27695 (FString InCharacterName); captured

    /// Whether `field` is one of the four the client sends.
    static constexpr bool handles(uint32_t field) {
        return field == kServerAcceptDuel || field == kServerDeclineDuel || field == kServerForfeitDuel || field == kServerRequestDuel;
    }

    /// 176: the name of the player asked. nullopt for a block that does not decode; "" when the name was not written.
    static std::optional<std::string> request_name(const uint8_t* data, size_t end, size_t pos);
    /// 149, 154 and 160: the duel's guid; the zero guid when not written.
    static std::optional<Guid> guid(const uint8_t* data, size_t end, size_t pos);
};

}  // namespace aoc::duels
