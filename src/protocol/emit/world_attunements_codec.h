#pragma once
// What a character is attuned to, as its client learns it
// (docs/embersprings.md, "Discovery and attunement").
//
// The attunements are not on the player character but on its PlayerInfo, the
// `UPlayerInfo` the pawn carries as `BaseCharacterInfo` (SDK
// client type layout 33056-33059): `HomeAttunement`,
// `WorldAttunements` and `HomeAttunementLastUsed`, all three RepNotify. On
// the wire they are PlayerInfo rep layout handles 57, 58 and 59, read out of
// four protocol observations of 2026-02-03, the first three most likely of one
// player:
//
//   237 "Emberspring Discover" frame 141, 89 bits on PlayerInfo
//       79900/39/3593728096, channel 19, in the packet that carries the
//       discovery's on-screen text:
//         [0 no checksum][SIP 58][u16 1 block][SIP 1 block 0][u16 27 numbers]
//         [SIP 27 the 27th][u8 19][SIP 0][SIP 0][SIP 0]
//       -- the player had 26 attunements, and Flame and Formula (19) became
//       the 27th;
//   238 "EmberSpring Revive Home" frame 418, the whole PlayerInfo again in
//       the reliable chain after the respawn (375692/67/435123149, payload
//       bits 11081-14954 of the chain): [SIP 57][i32 55] Kal Torhum as the
//       home, [SIP 58][u16 1][SIP 1][u16 28] and all 28 numbers, each
//       [SIP j][u8], then [SIP 0][SIP 0], then [SIP 59] and a double;
//   239 "Emberspring SetHome TheThrumchurn" frame 231, 49 bits:
//       [0][SIP 57][i32 67][SIP 0] -- The Thrumchurn is 67;
//   15  the tank's respawn at its home, frame 2878: [SIP 59] and the double
//       13782542.07, the server clock of that home respawn.
//
// `design generator handles` used to count 77, 78 and 80 for
// these three: `class_registration.py:37`'s `CPF_REP_SKIP` tested
// `CPF_Protected` (bit 43) rather than `CPF_RepSkip` (bit 31,
// client type layout vs 1070). Fixed, it counted 69, 70
// and 72 -- the custom-delta `HeldItems`'s own FastMap bookkeeping and
// internal lookup caches are really `RepSkip` and were no longer wrongly
// counted, which took `HeldItems` from fifteen commands to seven. It still
// ran ahead of the client from `FastTravelData` on for a second bug:
// `HeldItems`'s `Items` array was counted once as the array and once again
// as its element struct's own leaves, because `struct_leaf_count` walked
// the element-type descriptor UHT emits ahead of a container as an
// ordinary member whenever the descriptor's own `gen_flags` was not
// exactly 0. Fixed again (2026-09-27, `design generator`,
// `outer_members`), it counts 57, 58 and 59, matching the captures.
//
// A number is not a record id. `FWorldAttunements` is
// `TArray<FAttunementIndices> AttunedBlocks`, and each `FAttunementIndices`
// a `TArray<uint8> AttunedIndices`. The client's check (protocol-ref) takes a
// shrine's number n, looks in block floor(n / 256) -- the float 1/256 at
// protocol-ref -- for the byte n & 0xFF, and finds the number through the one
// master attunement record (CacheDB table 192, protocol-ref), which is where
// config/world/embersprings.json has each `attune_index` from. The order is
// the order the player attuned in; the check does not care.
//
// A nested dynamic array goes out the way FRepLayout writes any array: the
// handle, the element count as 16 bits, then only the elements that differ
// from what the client holds, each under its handle within the array (one
// more than its index, since an `FAttunementIndices` has one command), and
// a 0 that closes the array. The first send after the pawn opens holds every
// element (Revive Home 418); a discovery holds the one new number
// (Discover 141).
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <array>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace aoc::protocol::emit {

class WorldAttunementsCodec {
public:
    static constexpr uint32_t kHomeAttunementHandle = 57;
    static constexpr uint32_t kWorldAttunementsHandle = 58;
    static constexpr uint32_t kHomeAttunementLastUsedHandle = 59;
    /// How many numbers a block holds: the client divides by 256.
    static constexpr int32_t kBlockSize = 256;

    /// `AttunedBlocks`: per block, the low bytes of its numbers.
    using Blocks = std::vector<std::vector<uint8_t>>;

    /// The blocks a character's numbers make, in the order it attuned.
    static Blocks blocks_of(const std::vector<int32_t>& numbers) {
        Blocks out;
        for (const auto number : numbers) {
            if (number < 0) throw std::invalid_argument("An attune number is never negative");
            const auto block = static_cast<size_t>(number / kBlockSize);
            if (block >= 0xffff) throw std::invalid_argument("An attune number past the 16-bit block count");
            if (out.size() <= block) out.resize(block + 1);
            out[block].push_back(static_cast<uint8_t>(number & 0xff));
        }
        for (const auto& block : out)
            if (block.size() > 0xffff) throw std::invalid_argument("An attune block past the 16-bit count");
        return out;
    }

    /// `WorldAttunements` for a client that holds `held`, to hold `now`:
    /// the array count, every block that differs, and in it every number
    /// that differs. Nothing at all when the two are the same, which is not
    /// a property to send.
    static bool write_world_attunements(BunchWriter& out, const Blocks& held, const Blocks& now) {
        if (held == now) return false;
        out.write_sip(kWorldAttunementsHandle);
        out.write_uint16(static_cast<uint16_t>(now.size()));
        for (size_t i = 0; i < now.size(); ++i) {
            const std::vector<uint8_t> none;
            const auto& before = i < held.size() ? held[i] : none;
            if (i < held.size() && before == now[i]) continue;
            out.write_sip(i + 1);
            out.write_uint16(static_cast<uint16_t>(now[i].size()));
            for (size_t j = 0; j < now[i].size(); ++j) {
                if (j < before.size() && before[j] == now[i][j]) continue;
                out.write_sip(j + 1);
                out.write_uint8(now[i][j]);
            }
            out.write_sip(0);      // the end of this block's AttunedIndices
        }
        out.write_sip(0);          // the end of AttunedBlocks
        return true;
    }

    /// `HomeAttunement.AttunedIndex`: the home's number (capture 239 frame 231).
    static void write_home_attunement(BunchWriter& out, int32_t number) {
        out.write_sip(kHomeAttunementHandle);
        out.write_int32(number);
    }

    /// `HomeAttunementLastUsed`: when a respawn at the home was last taken, a
    /// double on the game clock (capture 15 frame 2878: 13782542.07; capture 238
    /// frame 418 carries it after WorldAttunements). The client counts the home's
    /// 7200 s cooldown from it.
    static void write_home_attunement_last_used(BunchWriter& out, double game_seconds) {
        out.write_sip(kHomeAttunementLastUsedHandle);
        out.write_double(game_seconds);
    }

    /// A PlayerInfo rep layout stream around `properties`: no checksum, the
    /// properties in handle order, the closing 0.
    static BunchWriter properties(const BunchWriter& handles) {
        BunchWriter out;
        out.write_bit(0);
        out.write_bit_range(handles.data(), 0, handles.bit_pos());
        out.write_sip(0);
        return out;
    }

    /// That stream as the content block on the pawn channel: PlayerInfo is
    /// stably named and exported at bootstrap, `guid` its object id
    /// (CharacterReplicationCodec's player block base + 21).
    static BunchWriter player_info_block(uint64_t guid, const BunchWriter& stream) {
        return write_subobject_rep_layout_block({guid, 0, 0}, stream);
    }

    /// `UPlayerInfo.bTradeInProgress`, a PlayerInfo rep layout handle like the three
    /// at the top of the class: `bool:1`, not a RepNotify, declared in UPlayerInfo at
    /// offset 465 (docs/game/re/other-player-layout.json:2224-2233). A handle is the
    /// property's position in one client build's export, so this is the one place
    /// the number is written: `trade_in_progress` makes the stream of the player's
    /// own flag and of its partner flag alike.
    static constexpr uint32_t kTradeInProgressHandle = 24;

    /// `bTradeInProgress` set or cleared, as a PlayerInfo stream (docs/player-trade.md
    /// section 10): [0 no checksum][SIP 24][the flag][SIP 0], 18 bits, bit for bit the
    /// payload of captured_player_trade_flag_partner_set_s1au_pkt171 and
    /// captured_player_trade_flag_own_set_s1au_pkt363 (on, 60 02 00) and of
    /// captured_player_trade_flag_own_clear_s1au_pkt1194 (off, 60 00 00), in
    /// src/protocol/tools/. The caller wraps it for where it goes: the player's own
    /// flag in `player_info_block` on its pawn channel (GameServer::TradeRelay::
    /// set_trade_flag), the partner flag in a sub-object block on the body's
    /// CharacterInfo component (RemotePlayers::trade_flag_changed).
    static BunchWriter trade_in_progress(bool on) {
        BunchWriter handles;
        handles.write_sip(kTradeInProgressHandle);
        handles.write_bit(on);
        return properties(handles);
    }

    /// `UPlayerInfo.DuelGuid` (an FGuid the layout flattens into four int32s, A to D, not RepNotify; docs/game/re/other-player-layout.json:2604-2650,
    /// client type layout): the GUID of the duel the character is in, 0 when in none (docs/duels.md "DuelGuid on the character").
    static constexpr uint32_t kDuelGuidHandle = 62;  // .A; B, C and D are 63, 64 and 65

    /// `DuelGuid` set to `guid` (or all zero, as a duel's end sends it), as a PlayerInfo stream: [0 no checksum] then four [SIP handle][u32] and
    /// [SIP 0], 169 bits: bit for bit the payload of captured_duel_guid_own_set_f168 and captured_duel_guid_view_set_f264 (set) and of
    /// captured_duel_guid_own_end_f1695 (zero), in src/protocol/tools/. Handles 62-65 are always all four, a zero too (the end's block is
    /// the same 169 bits). The caller wraps it: `player_info_block` for the player's own PlayerInfo, a sub-object block on the body's
    /// CharacterInfo component for another player's view (RemotePlayers::duel_guid_changed).
    static BunchWriter duel_guid(const std::array<uint32_t, 4>& guid) {
        BunchWriter handles;
        for (uint32_t part = 0; part < 4; ++part) {
            handles.write_sip(kDuelGuidHandle + part);
            handles.write_uint32(guid[part]);
        }
        return properties(handles);
    }

    /// `UPlayerInfo.bIsBreathing` (docs/game/re/other-player-layout.json:2584-2593): `bool:1`, a RepNotify, true while
    /// the character breathes air. The client's bar opens when it turns false (docs/breath.md).
    static constexpr uint32_t kIsBreathingHandle = 60;
    /// `UPlayerInfo.CurrentBreathingTime` (docs/game/re/other-player-layout.json:2594-2603): `float`, not a RepNotify,
    /// the reserve in seconds (30.0 when full). In 2 of 405 captures, both 30.0 (docs/breath.md, "Not answered").
    static constexpr uint32_t kCurrentBreathingTimeHandle = 61;

    /// The breath snapshot, both handles together, as a PlayerInfo stream: [0 no checksum][SIP 60][is_breathing]
    /// [SIP 61][current_seconds as 32 IEEE bits][SIP 0]. Together because a false 60 with no 61 behind it shows 0/30
    /// forever (docs/breath.md). Handle 61, the float and the closing SIP 0 are bit for bit the captured stream
    /// src/protocol/tools/captured_player_info_breath_time_revive_home_pkt632 (30.0f, 49 bits); handle 60 is in no
    /// capture, its position is the export's. The caller wraps it with `player_info_block` for the pawn channel
    /// (GameServer::BreathRelay::send_breath).
    static BunchWriter breathing(bool is_breathing, float current_seconds) {
        BunchWriter handles;
        handles.write_sip(kIsBreathingHandle);
        handles.write_bit(is_breathing);
        handles.write_sip(kCurrentBreathingTimeHandle);
        handles.write_float(current_seconds);
        return properties(handles);
    }
};

}  // namespace aoc::protocol::emit
