#pragma once
// Where a dead player may get up, and where it chose to: the two RPCs of
// retail's respawn window (docs/moving-a-player.md, "Respawning at an
// Emberspring").
//
// The conversation, as the tank capture has it (`captures.zip`,
// `unstuck_death_dying/aoc_tank_dying_20260203_172417.pcap`, pawn channel 9):
//
//   2499  C>S  141 RequestServerRespawnChoices, no parameters, 6.03 s after the death
//   2503  S>C  147 SendClientRespawnChoices(FResapwnChoices)          reliable, seq 160
//   2873  C>S  148 SendServerRespawnChoice(int64)                     reliable, seq 986
//   2883  S>C  76  the dead character placed at the chosen shrine      (move_response_codec.h)
//
// "Unstuck to Home" (`pcap_zip_all.zip`, capture 241, pawn channel 14) has
// the same four at 3036, 3043, 3364 and 3372, and "EmberSpring Revive Home"
// (capture 238) the last two at 235 and 251 -- that capture begins 2.5 s
// before its 148, after its 147 had gone out.
//
// 147's one parameter is the SDK's `FResapwnChoices` (sic; SDK
// client type layout), which has no NetSerialize of its own, so
// `FRepLayout` writes it as it writes any RPC parameter
// (protocol/emit/rpc_parameters.h): one bit that the struct differs from its
// default, then its leaves in declaration order, a dynamic array as a raw
// 16-bit count and then its elements:
//
//   bits   what                                   tank 2503              Unstuck 3043
//   1      written                                1                      1
//   16     ClosestLegalRespawns.Num()             1                      1
//   64 n   ClosestLegalRespawns[]                 0x5429e70560b70009     0x5429e8654d290005
//   64     HomeRespawn                            0x5429e824b2200001     0x5429e8654d290005
//   64     Selection                              0                      0
//   1      bPreviousChoiceInvalid                 0                      0
//   1      bHomeAttuneOnCooldown                  0                      0
//
// 211 bits with one closest shrine, and the whole field block 235: 147 in
// eight bits against the pawn cache's 198, a 16-bit SIP of 211, the
// parameter. Every id is a *respawn record*, CacheDB table 253 (type
// 0x7815420a296cc013, 122 rows, `FRespawnRecord`): 0x5429e70560b70009 is
// NODE_RVR_Halcyon, 0x5429e824b2200001 NODE_JUN_Wildport and
// 0x5429e8654d290005 NODE_ANV_Kal_Torhum. Each such record names its shrine's
// attune record (table 19) in `PlayerSpawn.AttuneRecordId`, which is how
// config/world/embersprings.json carries one per shrine (docs/embersprings.md).
//
// 148's is one int64, written the same way: 65 bits, the written bit and the
// id -- 0x5429e824b2200001 at tank 2873 (the home it was offered),
// 0x5429e8654d290005 at Unstuck 3364 and Revive Home 235. An id of 0 is the
// parameter's default, so a client choosing nothing sends a single 0 bit.
//
// What the fields mean is read out of the client binary, which carries
// retail's server code as well (docs/moving-a-player.md has the addresses):
// ClosestLegalRespawns is the one nearest Emberspring the player is attuned
// to, plus a forward base in range where there is one; HomeRespawn is the
// home attunement's respawn record, or 0 with no home; Selection is the
// server's own bookkeeping and goes out 0; bPreviousChoiceInvalid is set when
// a choice came back that is no longer valid and the choices are sent again;
// bHomeAttuneOnCooldown when the home was chosen within 7200 s of the last
// time. `test_respawn_choices_codec` rebuilds 2503 and 3043 bit for bit and
// reads all three 148s.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/pawn_rpc_codec.h"
#include "protocol/emit/rpc_parameters.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {

class RespawnChoicesCodec {
public:
    /// `APlayerCharacter::SendClientRespawnChoices`, server to client.
    static constexpr uint32_t kSendClientRespawnChoices = 147;
    /// `APlayerCharacter::SendServerRespawnChoice`, client to server.
    static constexpr uint32_t kSendServerRespawnChoice = 148;

    /// `FResapwnChoices`. Every id is a CacheDB table-253 respawn record.
    struct Choices {
        std::vector<uint64_t> closest;
        /// 0: no home, which is what retail's own server sends a player who
        /// has none (its home lookup returns 0 for an unset attunement).
        uint64_t home = 0;
        uint64_t selection = 0;
        bool previous_choice_invalid = false;
        bool home_attune_on_cooldown = false;

        bool operator==(const Choices&) const = default;
        /// Every leaf at its default: what `FRepLayout` does not write.
        bool empty() const {
            return closest.empty() && !home && !selection && !previous_choice_invalid && !home_attune_on_cooldown;
        }
        /// Whether `choice` is one of these, closest or home. 0 never is.
        bool offers(uint64_t choice) const {
            return choice && (choice == home || std::find(closest.begin(), closest.end(), choice) != closest.end());
        }
    };

    /// 147's parameter.
    static BunchWriter parameters(const Choices& choices);

    /// The content block for the player's own pawn channel.
    static BunchWriter block(const Choices& choices) {
        return PawnRpcCodec::block(kSendClientRespawnChoices, parameters(choices));
    }

    /// 147's parameter read back, from `position` for `bits` bits; nothing
    /// when it is cut short.
    static std::optional<Choices> read(const uint8_t* data, size_t position, uint64_t bits);

    /// 148's parameter: the chosen respawn record, or 0 -- which is how a
    /// parameter left at its default arrives, one bit and no value.
    static BunchWriter choice_parameters(uint64_t choice);

    /// 148's parameter read back: the choice, or nothing -- when none was
    /// written as well as when the parameter is cut short. Every captured 148
    /// carries a choice (the tank's 2873, Unstuck's 3364, test_respawn_choices_codec);
    /// none shows one left at its default, so a lone 0 bit is not read as a
    /// choice of 0 (review of MR !33) -- 0 is never offered anyway.
    static std::optional<uint64_t> read_choice(const uint8_t* data, size_t position, uint64_t bits);
};
}
