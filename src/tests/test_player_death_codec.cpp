// A player's death on the wire, held against the three retail deaths
// (docs/abilities.md, "A player's death").
//
// Everything a death sends that this server writes is here, and every byte
// of it comes from a capture rather than from the codec's own idea of itself:
//
//   * `bIsDead` on the player's own `PlayerCombatInfo`: the guard capture's
//     packet 328 and the tank capture's packet 2071 carry the identical 18
//     bits `14 02 00`, and the tank's respawn chain (3080-3111) opens its
//     CombatInfo block with `bIsDead` 0 at the same handle;
//   * `ClientSetLastDeathLocation`, pawn field 112: the 216-bit block of
//     guard 328, PvP 308 and tank 2067, each rebuilt from its own doubles;
//   * the two respawn requests the tank's client sent, 2499 and 2873, read
//     from the whole bunch as the inbound path reads one -- 2499 is a 26-bit
//     bunch, so it also carries the 14-bit length field.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "protocol/emit/combat_info_codec.h"
#include "protocol/emit/npc_combat_codec.h"
#include "protocol/emit/pawn_rpc_codec.h"
#include "protocol/emit/respawn_choices_codec.h"
#include "protocol/emit/class_identity_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include "net/character/player_death.h"
#include "net/rpc/net_function_table.h"

#include <cassert>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

using namespace aoc::protocol::emit;
using aoc::net::rpc::NetFunctionTable;

namespace {

std::vector<uint8_t> bytes(const std::string& hex) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2) out.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    return out;
}

uint64_t bits_at(const uint8_t* data, size_t offset, size_t width) {
    uint64_t value = 0;
    for (size_t index = 0; index < width; ++index) {
        const size_t position = offset + index;
        if ((data[position >> 3] >> (position & 7)) & 1) value |= uint64_t(1) << index;
    }
    return value;
}

double double_at(const uint8_t* data, size_t offset) {
    const uint64_t raw = bits_at(data, offset, 64);
    double value = 0;
    std::memcpy(&value, &raw, sizeof value);
    return value;
}

// The first `count` bits of two buffers, compared one by one.
bool same_bits(const uint8_t* a, const uint8_t* b, size_t count, size_t a_offset = 0, size_t b_offset = 0) {
    for (size_t i = 0; i < count; ++i)
        if (bits_at(a, a_offset + i, 1) != bits_at(b, b_offset + i, 1)) return false;
    return true;
}

}  // namespace

int main() {
    // Native UCharacterCombatInfo registration protocol-ref anchors the
    // force flag at handle14, and the controller thunk protocol-ref reads
    // one bool. Pin both directions, including clearing the held flag.
    assert(NetFunctionTable::index_of("ServerSetPvpFlag", NetFunctionTable::Cache::Controller) == 900u);
    for (const bool forced : {false, true}) {
        const auto body = CombatInfoCodec::pvp_force_properties(forced);
        size_t at = 0;
        assert(ue5::read_bits(body.data(), body.byte_size(), at, 1) == 0);
        assert(ue5::read_sip(body.data(), body.byte_size(), at) == 14);
        assert(bool(ue5::read_bits(body.data(), body.byte_size(), at, 1)) == forced);
        assert(ue5::read_sip(body.data(), body.byte_size(), at) == 0);
        assert(at == 18 && at == body.bit_pos());
    }
    // ---- bIsDead ---------------------------------------------------------
    //
    // Guard 328, ch 14 unreliable, subobject (944628, 36, 2048669115) at
    // @1348: 18 bits, `14 02 00`. Tank 2071, subobject 1888678: the same.
    const auto captured_death = bytes("140200");
    const auto dead = CombatInfoCodec::is_dead_properties(true);
    assert(dead.bit_pos() == 18);
    assert(same_bits(dead.data(), captured_death.data(), 18));
    // Read the way the client reads it: checksum, handle 5, the bit, the end.
    {
        size_t at = 0;
        assert(ue5::read_bits(dead.data(), dead.byte_size(), at, 1) == 0);
        assert(ue5::read_sip(dead.data(), dead.byte_size(), at) == 5);
        assert(ue5::read_bits(dead.data(), dead.byte_size(), at, 1) == 1);
        assert(ue5::read_sip(dead.data(), dead.byte_size(), at) == 0 && at == 18);
    }
    // Alive again: `14 00 00`. The tank's respawn chain sends its CombatInfo
    // as 99 bits -- bIsDead 0, PrimaryClassId.Guid at 23 (0x62cec4a1567e,
    // Tank), bIsUsingRangedWeapon 1 -- and its first ten bits are this
    // stream's: checksum, handle 5, value 0.
    const auto alive = CombatInfoCodec::is_dead_properties(false);
    // An ambient critter's open adds bNotTargetable: handle 18 = 1 after bIsDead, the handle and value retail's
    // escaping fish carries (design generator:
    // 0 | SIP 18 | 1 | SIP 0), 27 bits in all.
    {
        const auto critter = CombatInfoCodec::is_dead_properties(false, true);
        assert(critter.bit_pos() == 27 && same_bits(critter.data(), alive.data(), 10));
        size_t at = 10;
        assert(ue5::read_sip(critter.data(), critter.byte_size(), at) == CombatInfoCodec::kNotTargetable && at == 18);
        assert(ue5::read_bits(critter.data(), critter.byte_size(), at, 1) == 1);
        assert(ue5::read_sip(critter.data(), critter.byte_size(), at) == 0 && at == 27);
        assert(CombatInfoCodec::kNotTargetable == 18);
        // A huntable's open clears it: the same 27 bits with the value 0 (#1166).
        const auto huntable = CombatInfoCodec::is_dead_properties(false, false);
        assert(huntable.bit_pos() == 27 && same_bits(huntable.data(), critter.data(), 18));
        at = 18;
        assert(ue5::read_bits(huntable.data(), huntable.byte_size(), at, 1) == 0);
        assert(ue5::read_sip(huntable.data(), huntable.byte_size(), at) == 0 && at == 27);
    }
    const auto captured_revive = bytes("14b8f85985123b8b0100e80400");
    assert(alive.bit_pos() == 18 && alive.data()[0] == 0x14 && alive.data()[1] == 0x00 && (alive.data()[2] & 0x03) == 0);
    assert(same_bits(alive.data(), captured_revive.data(), 10));
    {
        size_t at = 10;
        assert(ue5::read_sip(captured_revive.data(), captured_revive.size(), at) == 23);
        assert(ue5::read_bits(captured_revive.data(), captured_revive.size(), at, 64) == 0x62cec4a1567eULL);
        assert(*ClassIdentityCodec::record_guid("Tank") == 0x62cec4a1567eULL);
    }
    // PvP 310/311: 27 bits, `bIsDead` 1 then `bInCombat` (16) 0. The same
    // handle and the same value in front.
    const auto captured_pvp = bytes("14820000");
    assert(same_bits(dead.data(), captured_pvp.data(), 10));
    {
        size_t at = 10;
        assert(ue5::read_sip(captured_pvp.data(), captured_pvp.size(), at) == 16);
    }
    // `bInCombat` alone (the guards' `guards.combat_info`; docs/creature-ai.md,
    // "Guards"): checksum, handle 16, the bit, the end -- what follows the
    // death in that capture, bit for bit.
    {
        const auto cleared = CombatInfoCodec::in_combat_properties(false);
        assert(cleared.bit_pos() == 18);
        assert(same_bits(cleared.data(), captured_pvp.data(), 17, 1, 10));
        const auto set = CombatInfoCodec::in_combat_properties(true);
        size_t at = 0;
        assert(ue5::read_bits(set.data(), set.byte_size(), at, 1) == 0);
        assert(ue5::read_sip(set.data(), set.byte_size(), at) == 16);
        assert(ue5::read_bits(set.data(), set.byte_size(), at, 1) == 1);
        assert(ue5::read_sip(set.data(), set.byte_size(), at) == 0 && at == set.bit_pos());
        const auto npc = NpcCombatCodec::in_combat(5434, 36, 2048669115u, true);
        assert(npc.bit_pos() == NpcCombatCodec::is_dead(5434, 36, 2048669115u, true).bit_pos());
    }

    // The player's block reaches the component `ClassIdentityCodec` reaches:
    // the same header bits for the same base+22 guid, server id 0 and
    // randomizer 0, stably named -- and after it only the death, never
    // handles 23 and 24.
    constexpr uint64_t kCombatInfo = 0x1000000 + 22;
    const auto player = CombatInfoCodec::player_is_dead(kCombatInfo, true);
    const auto identity = ClassIdentityCodec::component({"id", "world", "name", "Bard", 0, 1}, kCombatInfo);
    constexpr size_t kHeaderBits = 1 + 1 + 64 + 32 + 32 + 1;
    assert(same_bits(player.data(), identity.data(), kHeaderBits));
    {
        size_t at = kHeaderBits;
        assert(ue5::read_sip(player.data(), player.byte_size(), at) == 18);
        assert(same_bits(player.data(), captured_death.data(), 18, at, 0));
        assert(at + 18 == player.bit_pos());
    }
    // An unknown class makes `ClassIdentityCodec` write nothing at all; the
    // death does not care what class the character is.
    assert(ClassIdentityCodec::component({"id", "world", "name", "Nobody", 0, 1}, kCombatInfo).bit_pos() == 0);
    assert(CombatInfoCodec::player_is_dead(kCombatInfo, false).bit_pos() == player.bit_pos());

    // A mob's death is what it was before the stream was shared: the whole
    // triple, stably named, the same 18 bits.
    {
        BunchWriter expected;
        expected.write_bit(1); expected.write_bit(0);
        expected.write_uint64(5434); expected.write_uint32(36); expected.write_uint32(2048669115u);
        expected.write_bit(1);
        expected.write_sip(18);
        expected.write_bit(0); expected.write_sip(5); expected.write_bit(1); expected.write_sip(0);
        const auto npc = NpcCombatCodec::is_dead(5434, 36, 2048669115u, true);
        assert(npc.bit_pos() == expected.bit_pos());
        assert(same_bits(npc.data(), expected.data(), npc.bit_pos()));
        assert(NpcCombatCodec::kIsDead == 5);
    }

    // ---- ClientSetLastDeathLocation ---------------------------------------
    //
    // Pawn field 112, in the table the pawn block of which is anchored live.
    assert(NetFunctionTable::index_of("ClientSetLastDeathLocation", NetFunctionTable::Cache::Pawn) == 112u);
    struct Captured { const char* where; const char* hex; };
    const Captured locations[] = {
        {"guard 328", "f04181b81e85ab017630c1ae47e17a02081f4185eb51b87ec6c840"},
        {"pvp 308",   "f04181ae47e17ad64522c133333333e9ef1541c3f5285cefd0c840"},
        {"tank 2067", "f04181f088a27d76272bc1189627e1e7251341f3f06d32bd47c740"},
    };
    for (const auto& capture : locations) {
        const auto block = bytes(capture.hex);
        size_t at = 0;
        assert(ue5::read_serialize_int(block.data(), block.size(), at, PawnRpcCodec::kFieldMax) == 112 && at == 7);
        assert(ue5::read_sip(block.data(), block.size(), at) == 193 && at == 23);
        assert(bits_at(block.data(), at, 1) == 1);
        const double x = double_at(block.data(), at + 1);
        const double y = double_at(block.data(), at + 65);
        const double z = double_at(block.data(), at + 129);
        const auto rebuilt = PawnRpcCodec::fields(112, LastDeathLocationCodec::parameters(x, y, z));
        assert(rebuilt.bit_pos() == 216);
        assert(same_bits(rebuilt.data(), block.data(), 216));
        // And the content block around it: [0 no rep layout][1 actor][SIP 216].
        const auto wrapped = PawnRpcCodec::block(112, LastDeathLocationCodec::parameters(x, y, z));
        size_t w = 0;
        assert(ue5::read_bits(wrapped.data(), wrapped.byte_size(), w, 1) == 0);
        assert(ue5::read_bits(wrapped.data(), wrapped.byte_size(), w, 1) == 1);
        assert(ue5::read_sip(wrapped.data(), wrapped.byte_size(), w) == 216);
        assert(same_bits(wrapped.data(), block.data(), 216, w, 0) && w + 216 == wrapped.bit_pos());
    }
    // The guard's is the killing blow's own impact point, as the doc reads it.
    {
        const auto guard = bytes(locations[0].hex);
        assert(static_cast<long long>(double_at(guard.data(), 24)) == -1078785);
        assert(static_cast<long long>(double_at(guard.data(), 88)) == 508416);
        assert(static_cast<long long>(double_at(guard.data(), 152)) == 12684);
    }

    // Distinct death positions produce distinct map-marker payloads, retaining all three coordinates.
    // Synthetic coordinates exercise the codec; the capture comparisons above are the retail proof.
    for (const auto& position : {std::vector<double>{-1078785.25, 508416.5, 12684.75},
                                 std::vector<double>{-2041210.83, 14767.27, 3740.0}}) {
        const auto marker = PawnRpcCodec::fields(112,
            LastDeathLocationCodec::parameters(position[0], position[1], position[2]));
        size_t at = 0;
        assert(ue5::read_serialize_int(marker.data(), marker.byte_size(), at, PawnRpcCodec::kFieldMax) == 112);
        assert(ue5::read_sip(marker.data(), marker.byte_size(), at) == 193);
        assert(ue5::read_bits(marker.data(), marker.byte_size(), at, 1) == 1);
        for (const double coordinate : position) {
            assert(double_at(marker.data(), at) == coordinate);
            at += 64;
        }
        assert(at == marker.bit_pos());
    }

    // ---- The client asking to get up --------------------------------------
    //
    // Whole reliable bunches on the tank's pawn channel (9 in that session),
    // from the bunch header on, read as `game_server_inbound.inl` reads one.
    assert(NetFunctionTable::index_of("RequestServerRespawnChoices", NetFunctionTable::Cache::Pawn) == 141u);
    assert(NetFunctionTable::index_of("Respawn", NetFunctionTable::Cache::Pawn) == 143u);
    assert(NetFunctionTable::index_of("SendServerRespawnChoice", NetFunctionTable::Cache::Pawn) == 148u);
    assert(NetFunctionTable::index_of("ServerTeleportToNearestSpawn", NetFunctionTable::Cache::Pawn) == 187u);
    struct Request { const char* hex; uint32_t data_bits; size_t width; uint32_t field; uint64_t parameter_bits; };
    const Request requests[] = {
        {"9440f6993500411a0100", 26, 14, 141, 0},                      // 2499, +6.03 s after the death
        {"9480f699b780a294820300406449d053a800", 91, 13, 148, 65},     // 2873, the choice
    };
    for (const auto& request : requests) {
        const auto bunch = bytes(request.hex);
        size_t at = 0;
        assert(ue5::read_bits(bunch.data(), bunch.size(), at, 3) == 0b100);   // not control, not paused, reliable
        assert(ue5::read_sip(bunch.data(), bunch.size(), at) == 9);           // the pawn's channel there
        assert(ue5::read_bits(bunch.data(), bunch.size(), at, 3) == 0);       // exports, guids, partial
        ue5::read_bits(bunch.data(), bunch.size(), at, 10);                   // ChSequence
        assert(ue5::read_bits(bunch.data(), bunch.size(), at, 1) == 1 &&
               ue5::read_sip(bunch.data(), bunch.size(), at) == 102);         // NAME_Actor
        const size_t length_at = at;
        assert(ue5::read_bunch_data_bits(bunch.data(), bunch.size(), at) == request.data_bits);
        assert(at - length_at == request.width);
        const size_t end = at + request.data_bits;
        // The content block, as `dispatch_client_rpcs` walks it.
        assert(ue5::read_bits(bunch.data(), bunch.size(), at, 1) == 0);
        assert(ue5::read_bits(bunch.data(), bunch.size(), at, 1) == 1);
        const auto block_bits = ue5::read_sip(bunch.data(), bunch.size(), at);
        assert(at + block_bits == end);
        assert(ue5::read_serialize_int(bunch.data(), bunch.size(), at, 198 + 1) == request.field);
        assert(ue5::read_sip(bunch.data(), bunch.size(), at) == request.parameter_bits);
        if (request.field == 148) {
            const auto choice = RespawnChoicesCodec::read_choice(bunch.data(), at, request.parameter_bits);
            assert(choice && *choice == 0x5429e824b2200001ULL);                  // the HomeRespawn offered at 2503
        }
        assert(at + request.parameter_bits == end);
    }
    // A choice cut short is no choice, not a crash. (The choices themselves,
    // 147, and the other 148s are test_respawn_choices_codec's.)
    {
        const auto bunch = bytes(requests[1].hex);
        assert(!RespawnChoicesCodec::read_choice(bunch.data(), 70, 30));
    }

    std::cout << "A player's death, its location and the requests to get up match the reference wire vectors\n";
}
