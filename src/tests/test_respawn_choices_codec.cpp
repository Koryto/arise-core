// The respawn window on the wire, held against retail
// (protocol/emit/respawn_choices_codec.h, docs/moving-a-player.md
// "Respawning at an Emberspring").
//
//   * 147 `SendClientRespawnChoices`: the tank capture's 2503 and "Unstuck to
//     Home"'s 3043, each 235 bits from the field index on, read into
//     `FResapwnChoices` and rebuilt from what was read, bit for bit;
//   * 148 `SendServerRespawnChoice`: the tank's 2873, Unstuck's 3364 and
//     Revive Home's 235, whole bunches from the header on, read as the
//     inbound path reads one, and each parameter rebuilt from its choice;
//   * the shapes no capture has: an empty set of choices, a choice of 0, two
//     closest shrines, the two flags, a parameter cut short.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "protocol/emit/respawn_choices_codec.h"
#include "protocol/emit/pawn_rpc_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include "net/rpc/net_function_table.h"

#include <cassert>
#include <cstring>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

using namespace aoc::protocol::emit;
using aoc::net::rpc::NetFunctionTable;
using Choices = RespawnChoicesCodec::Choices;

namespace {

std::vector<uint8_t> bytes(const std::string& hex) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2) out.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    return out;
}

bool bit_at(const uint8_t* data, size_t position) { return (data[position >> 3] >> (position & 7)) & 1; }

bool same_bits(const uint8_t* a, const uint8_t* b, size_t count, size_t a_offset = 0, size_t b_offset = 0) {
    for (size_t i = 0; i < count; ++i)
        if (bit_at(a, a_offset + i) != bit_at(b, b_offset + i)) return false;
    return true;
}

// Retail ids: CacheDB table 253, the respawn records.
constexpr uint64_t kHalcyon = 0x5429e70560b70009ULL;     // NODE_RVR_Halcyon
constexpr uint64_t kWildport = 0x5429e824b2200001ULL;    // NODE_JUN_Wildport
constexpr uint64_t kKalTorhum = 0x5429e8654d290005ULL;   // NODE_ANV_Kal_Torhum

}  // namespace

int main() {
    // ---- The two fields ----------------------------------------------------
    assert(NetFunctionTable::index_of("SendClientRespawnChoices", NetFunctionTable::Cache::Pawn)
           == RespawnChoicesCodec::kSendClientRespawnChoices);
    assert(NetFunctionTable::index_of("SendServerRespawnChoice", NetFunctionTable::Cache::Pawn)
           == RespawnChoicesCodec::kSendServerRespawnChoice);
    assert(RespawnChoicesCodec::kSendClientRespawnChoices == 147 && RespawnChoicesCodec::kSendServerRespawnChoice == 148);

    // ---- 147, as retail sent it ---------------------------------------------
    //
    // The content block's payload, from the field index on: tank 2503 (pawn
    // channel 9, reliable seq 160) and Unstuck 3043 (channel 14, seq 544).
    struct Offer { const char* where; const char* hex; Choices expected; };
    const Offer offers[] = {
        {"tank 2503", "93a702030012006ec10ace53a80200406449d053a8000000000000000000",
         Choices{{kHalcyon}, kWildport, 0, false, false}},
        {"Unstuck 3043", "93a70203000a00529acad053a80a00529acad053a8000000000000000000",
         Choices{{kKalTorhum}, kKalTorhum, 0, false, false}},
    };
    for (const auto& offer : offers) {
        const auto block = bytes(offer.hex);
        size_t at = 0;
        // 147 in eight bits against the pawn cache, then a 16-bit SIP of 211.
        assert(ue5::read_serialize_int(block.data(), block.size(), at, PawnRpcCodec::kFieldMax) == 147 && at == 8);
        assert(ue5::read_sip(block.data(), block.size(), at) == 211 && at == 24);
        // The written bit, a count of one, the three ids, the two flags: 211.
        assert(bit_at(block.data(), 24));
        const auto read = RespawnChoicesCodec::read(block.data(), at, 211);
        assert(read && *read == offer.expected);
        // Rebuilt from what was read: the same 235 bits.
        const auto rebuilt = PawnRpcCodec::fields(147, RespawnChoicesCodec::parameters(*read));
        assert(rebuilt.bit_pos() == 235);
        assert(same_bits(rebuilt.data(), block.data(), 235));
        // And in its content block: [0 no rep layout][1 actor][SIP 235].
        const auto wrapped = RespawnChoicesCodec::block(*read);
        size_t w = 0;
        assert(ue5::read_bits(wrapped.data(), wrapped.byte_size(), w, 1) == 0);
        assert(ue5::read_bits(wrapped.data(), wrapped.byte_size(), w, 1) == 1);
        assert(ue5::read_sip(wrapped.data(), wrapped.byte_size(), w) == 235);
        assert(same_bits(wrapped.data(), block.data(), 235, w, 0) && w + 235 == wrapped.bit_pos());
    }
    // Where each leaf sits in the tank's parameter: the id offered as the
    // nearest at bits 17-80, the home at 81-144, then 64 zero bits of
    // Selection and the two flags.
    {
        const auto parameter = RespawnChoicesCodec::parameters(offers[0].expected);
        assert(parameter.bit_pos() == 1 + 16 + 64 + 64 + 64 + 1 + 1);
        size_t at = 1;
        assert(ue5::read_bits(parameter.data(), parameter.byte_size(), at, 16) == 1);
        assert(ue5::read_bits(parameter.data(), parameter.byte_size(), at, 64) == kHalcyon && at == 81);
        assert(ue5::read_bits(parameter.data(), parameter.byte_size(), at, 64) == kWildport && at == 145);
    }
    // What the server offers: both retail offers are a choice between the
    // two they name, and nothing else.
    assert(offers[0].expected.offers(kHalcyon) && offers[0].expected.offers(kWildport));
    assert(!offers[0].expected.offers(kKalTorhum) && !offers[0].expected.offers(0));

    // ---- The shapes no capture shows ----------------------------------------
    //
    // No home: HomeRespawn 0, what retail's server sends a player who has
    // none. One nearest shrine, 211 bits, the home all zero.
    {
        const Choices homeless{{kKalTorhum}, 0, 0, false, false};
        const auto parameter = RespawnChoicesCodec::parameters(homeless);
        assert(parameter.bit_pos() == 211);
        size_t at = 81;
        assert(ue5::read_bits(parameter.data(), parameter.byte_size(), at, 64) == 0);
        const auto back = RespawnChoicesCodec::read(parameter.data(), 0, parameter.bit_pos());
        assert(back && *back == homeless && back->offers(kKalTorhum) && !back->offers(0));
        // 148 cannot choose "no home": 0 is never one of the choices.
    }
    // Nothing at all: the struct equals its default, and `FRepLayout` writes
    // the one bit that says so.
    {
        const auto parameter = RespawnChoicesCodec::parameters(Choices{});
        assert(parameter.bit_pos() == 1 && !bit_at(parameter.data(), 0));
        const auto back = RespawnChoicesCodec::read(parameter.data(), 0, 1);
        assert(back && back->empty());
    }
    // Two shrines, and the flag retail sets when a choice came back invalid.
    {
        const Choices two{{kHalcyon, kKalTorhum}, 0, 0, true, false};
        const auto parameter = RespawnChoicesCodec::parameters(two);
        assert(parameter.bit_pos() == 1 + 16 + 128 + 64 + 64 + 1 + 1);
        assert(bit_at(parameter.data(), 273) && !bit_at(parameter.data(), 274));   // bPreviousChoiceInvalid
        const auto back = RespawnChoicesCodec::read(parameter.data(), 0, parameter.bit_pos());
        assert(back && *back == two);
        const Choices cooldown{{kHalcyon}, kWildport, 0, false, true};
        const auto cooled = RespawnChoicesCodec::parameters(cooldown);
        assert(!bit_at(cooled.data(), 209) && bit_at(cooled.data(), 210));      // bHomeAttuneOnCooldown
        assert(*RespawnChoicesCodec::read(cooled.data(), 0, cooled.bit_pos()) == cooldown);
    }
    // Cut short: no choices, not a crash.
    {
        const auto block = bytes(offers[0].hex);
        assert(!RespawnChoicesCodec::read(block.data(), 24, 150));
    }

    // ---- 148, as retail's clients sent it -----------------------------------
    //
    // Whole reliable bunches from the bunch header on, read as
    // `game_server_inbound.inl` reads one.
    struct Choice { const char* where; const char* hex; uint32_t channel; uint64_t choice; };
    const Choice choices[] = {
        {"tank 2873", "9480f699b780a294820300406449d053a800", 9, kWildport},          // the home it was offered
        {"Unstuck 3364", "e4401799b780a294820b00529acad053a800", 14, kKalTorhum},     // nearest and home at once
        {"Revive Home 235", "e4c0dd99b780a294820b00529acad053a800", 14, kKalTorhum},  // the same, another day
    };
    for (const auto& captured : choices) {
        const auto bunch = bytes(captured.hex);
        size_t at = 0;
        assert(ue5::read_bits(bunch.data(), bunch.size(), at, 3) == 0b100);   // not control, not paused, reliable
        assert(ue5::read_sip(bunch.data(), bunch.size(), at) == captured.channel);
        assert(ue5::read_bits(bunch.data(), bunch.size(), at, 3) == 0);       // exports, guids, partial
        ue5::read_bits(bunch.data(), bunch.size(), at, 10);                   // ChSequence
        assert(ue5::read_bits(bunch.data(), bunch.size(), at, 1) == 1 &&
               ue5::read_sip(bunch.data(), bunch.size(), at) == 102);         // NAME_Actor
        assert(ue5::read_bunch_data_bits(bunch.data(), bunch.size(), at) == 91);
        const size_t end = at + 91;
        assert(ue5::read_bits(bunch.data(), bunch.size(), at, 1) == 0);
        assert(ue5::read_bits(bunch.data(), bunch.size(), at, 1) == 1);
        const auto block_bits = ue5::read_sip(bunch.data(), bunch.size(), at);
        assert(block_bits == 81 && at + block_bits == end);
        const size_t fields_at = at;
        assert(ue5::read_serialize_int(bunch.data(), bunch.size(), at, PawnRpcCodec::kFieldMax + 1) == 148);
        assert(ue5::read_sip(bunch.data(), bunch.size(), at) == 65);
        const auto choice = RespawnChoicesCodec::read_choice(bunch.data(), at, 65);
        assert(choice && *choice == captured.choice);
        assert(at + 65 == end);
        // The parameter rebuilt from the choice: the written bit and the id.
        const auto rebuilt = PawnRpcCodec::fields(148, RespawnChoicesCodec::choice_parameters(captured.choice));
        assert(rebuilt.bit_pos() == 81 && same_bits(rebuilt.data(), bunch.data(), 81, 0, fields_at));
    }
    // A choice of 0 is the parameter's default: one bit, no value. Read
    // back it is no choice at all -- no capture shows a 148 arriving that way.
    {
        const auto none = RespawnChoicesCodec::choice_parameters(0);
        assert(none.bit_pos() == 1 && !bit_at(none.data(), 0));
        assert(!RespawnChoicesCodec::read_choice(none.data(), 0, 1));
        // Cut short is no choice at all.
        const auto bunch = bytes(choices[0].hex);
        assert(!RespawnChoicesCodec::read_choice(bunch.data(), 72, 30));
        assert(!RespawnChoicesCodec::read_choice(none.data(), 0, 0));
    }

    std::cout << "SendClientRespawnChoices and SendServerRespawnChoice match the reference wire vectors\n";
}
