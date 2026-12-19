// Pins the per-block length guard `dispatch_client_rpcs` applies to a
// client RPC content block (src/net/rpc/rpc_block_bounds.h,
// `read_rpc_block_bounds`, called from game_server.h's
// `dispatch_client_rpcs`).
//
// Both `block_bits` and `payload_bits` are SIP-decoded straight off the
// wire, so a crafted client can put any 64-bit value there. Adding either
// one to `pos` before comparing against `end` lets the sum wrap `size_t`
// back to a position at or before the block itself; `pos = block_end` then
// reruns the same bits forever while the receive thread holds `client_mu_`.
// The fix checks both lengths by subtraction instead, which cannot wrap.
//
// This test calls `read_rpc_block_bounds` directly -- the exact function
// `dispatch_client_rpcs` runs, not a copy of it -- so a change to the
// production guard cannot drift from what this test exercises. Only the two
// flag bits ([bHasRepLayout][bIsActor]) that precede a block, which the
// caller reads itself before calling the guard, are read by hand here.
#include "net/rpc/rpc_block_bounds.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/pawn_rpc_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::PawnRpcCodec;

namespace {
std::vector<uint8_t> bytes(const std::string& hex) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2)
        out.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    return out;
}
}

int main() {
    // Every case below is on the pawn channel (19), whose field bound is
    // `PawnRpcCodec::kFieldMax` (198, pawn_rpc_codec.h:38) -- the same bound
    // `dispatch_client_rpcs` passes for channel 19. Channel 3 uses
    // `GameServer::kControllerFieldMax` (1032, game_server.h:2925) instead,
    // which is not exercised here: pulling in game_server.h to get at it
    // costs ~2.6 GB per TU (CLAUDE.md), for a guard that does not depend on
    // which bound its caller passes.
    constexpr uint32_t kFieldMax = PawnRpcCodec::kFieldMax;

    // ---- A crafted block_bits that wraps size_t back before the block ----
    //
    // Content block [0][1] (RPC on the channel's own actor), then a SIP
    // length of 2^64-80. After the two flag bits and the 10-byte SIP, `pos`
    // is 82; the pre-fix `block_end = pos + block_bits` wraps to
    // (82 + 2^64-80) mod 2^64 = 2 -- the bit right after the two flags,
    // before the length field itself. `block_end > end` never fires for
    // that, because 2 is smaller than any real bunch: the first of the old
    // code's two checks misses this wrap on its own. With the 32 zero bits
    // of trailing padding below, the old *second* check still happens to
    // reject this particular input (`field` and `payload_bits` both decode
    // to 0 from the padding, and 98 + 0 = 98 is greater than the wrapped
    // `block_end` of 2) -- so this case alone does not reproduce the old
    // code's hang, only the first check's blind spot. The case below it
    // wraps `payload_bits` as well, which is what it takes for the old
    // code's second check to miss it too.
    BunchWriter w;
    w.write_bit(0);
    w.write_bit(1);
    constexpr uint64_t kWrappingLength = 0ULL - 80ULL; // 2^64 - 80
    w.write_sip(kWrappingLength);
    w.write_bits(0, 32); // trailing padding; never reached once the guard fires
    const std::vector<uint8_t> crafted(w.data(), w.data() + w.byte_size());
    const size_t end = crafted.size() * 8;

    size_t probe = 0;
    assert(ue5::read_bits(crafted.data(), crafted.size(), probe, 1) == 0); // has_rep_layout
    assert(ue5::read_bits(crafted.data(), crafted.size(), probe, 1) == 1); // is_actor
    size_t length_probe = probe;
    const auto raw_block_bits = ue5::read_sip(crafted.data(), crafted.size(), length_probe);
    assert(raw_block_bits == kWrappingLength);
    assert(length_probe == 82); // two flag bits + a 10-byte (80-bit) SIP
    const size_t old_block_end = length_probe + static_cast<size_t>(raw_block_bits); // wraps
    assert(old_block_end == 2); // back to the block's first bit
    assert(!(old_block_end > end)); // the pre-fix guard (`block_end > end`) misses it

    // The fixed guard rejects it instead of wrapping `pos` backwards.
    {
        size_t checked_pos = probe;
        size_t block_end = 0;
        uint32_t field = 0;
        uint64_t payload_bits = 0;
        assert(!aoc::net::rpc::read_rpc_block_bounds(crafted.data(), crafted.size(), checked_pos, end,
                                                      kFieldMax, block_end, field, payload_bits));
    }

    // ---- A valid block_bits, but a payload_bits that wraps -------------
    //
    // The old code had two checks, one per length; the case above only
    // shows the first (`block_end > end`) missing a wrap. This shows the
    // second (`pos + payload_bits > block_end`) missing one too, with a
    // `block_bits` the first check accepts either way.
    //
    // Layout, after the two flag bits: SIP(block_bits=100) [8 bits], then
    // SerializeInt(field=0, 199) [8 bits], then SIP(payload_bits) [80 bits,
    // for a value this close to 2^64]. `pos` reaches the payload_bits field
    // at bit 18 and finishes reading it at bit 98; `block_end` is
    // 10 + 100 = 110.
    //
    // Picking payload_bits = 2^64 - 86 makes the *old* check pass: (98 +
    // (2^64-86)) mod 2^64 = 12, and 12 > 110 is false, so the pre-fix guard
    // would accept a payload claim of about 2^64 bits as if it were 12. The
    // fixed check compares by subtraction instead: 2^64-86 > (110-98)=12 is
    // true, so it is rejected.
    //
    // `end` has to reach past `block_end` (110) for `block_bits` itself to
    // pass the first check -- a real bunch has more in it than one block's
    // header -- so 32 bits of trailing padding follow the crafted length,
    // as in the case above.
    BunchWriter w2;
    w2.write_bit(0);
    w2.write_bit(1);
    w2.write_sip(100);                                 // block_bits
    w2.write_serialize_int(0, kFieldMax + 1);          // field
    constexpr uint64_t kWrappingPayload = 0ULL - 86ULL; // 2^64 - 86
    w2.write_sip(kWrappingPayload);
    w2.write_bits(0, 32); // trailing padding, past block_end; never reached once the guard fires
    const std::vector<uint8_t> crafted2(w2.data(), w2.data() + w2.byte_size());
    const size_t end2 = crafted2.size() * 8;
    assert(end2 >= 110); // past block_end, so `block_bits` alone passes the first check

    size_t probe2 = 0;
    assert(ue5::read_bits(crafted2.data(), crafted2.size(), probe2, 1) == 0); // has_rep_layout
    assert(ue5::read_bits(crafted2.data(), crafted2.size(), probe2, 1) == 1); // is_actor
    assert(probe2 == 2);

    // The math the comment above asserts, read straight off the wire.
    size_t manual_pos = probe2;
    const auto manual_block_bits = ue5::read_sip(crafted2.data(), crafted2.size(), manual_pos);
    assert(manual_block_bits == 100);
    assert(manual_pos == 10);
    const size_t manual_block_end = manual_pos + static_cast<size_t>(manual_block_bits);
    assert(manual_block_end == 110);
    ue5::read_serialize_int(crafted2.data(), crafted2.size(), manual_pos, kFieldMax + 1);
    assert(manual_pos == 18);
    const auto manual_payload_bits = ue5::read_sip(crafted2.data(), crafted2.size(), manual_pos);
    assert(manual_payload_bits == kWrappingPayload);
    assert(manual_pos == 98);
    const size_t old_payload_check = manual_pos + static_cast<size_t>(manual_payload_bits); // wraps
    assert(old_payload_check == 12);
    assert(!(old_payload_check > manual_block_end)); // the pre-fix guard misses this wrap too

    // The fixed guard rejects it.
    {
        size_t checked_pos = probe2;
        size_t block_end = 0;
        uint32_t field = 0;
        uint64_t payload_bits = 0;
        assert(!aoc::net::rpc::read_rpc_block_bounds(crafted2.data(), crafted2.size(), checked_pos, end2,
                                                      kFieldMax, block_end, field, payload_bits));
    }

    // ---- The same guard, applied to a captured legitimate block ---------
    //
    // The Q weapon-set swap bunch (docs/bunch-header-data-bits.md,
    // test_item_storage_event_codec.cpp): a 27-bit bunch whose content
    // block is [0][1][SIP 17][field 184][SIP 1][bit 1]. The fixed guard
    // must still accept it, unchanged from before.
    const auto swap = bytes("34011d99370045700506");
    size_t sp = 0;
    ue5::read_bits(swap.data(), swap.size(), sp, 3);   // bControl/paused/reliable
    ue5::read_sip(swap.data(), swap.size(), sp);       // ChIndex
    ue5::read_bits(swap.data(), swap.size(), sp, 3);   // exports/must-be-mapped/partial
    ue5::read_bits(swap.data(), swap.size(), sp, 10);  // ChSequence
    ue5::read_bits(swap.data(), swap.size(), sp, 1);
    ue5::read_sip(swap.data(), swap.size(), sp);       // NAME_Actor
    const size_t data_bits = ue5::read_bunch_data_bits(swap.data(), swap.size(), sp);
    assert(data_bits == 27);
    const size_t swap_end = sp + data_bits;
    assert(ue5::read_bits(swap.data(), swap.size(), sp, 1) == 0); // has_rep_layout
    assert(ue5::read_bits(swap.data(), swap.size(), sp, 1) == 1); // is_actor
    // `read_rpc_block_bounds` mirrors the guard only, not the handler
    // dispatch that follows it: it leaves `sp` at the start of the payload,
    // exactly where `dispatch_client_rpcs` hands off to a field handler.
    size_t block_end = 0;
    uint32_t field = 0;
    uint64_t payload_bits = 0;
    assert(aoc::net::rpc::read_rpc_block_bounds(swap.data(), swap.size(), sp, swap_end,
                                                kFieldMax, block_end, field, payload_bits));
    assert(field == 184); // ServerSetUseRangedWeapon (docs/weapon-swap-wire.md:29)
    assert(payload_bits == 1);
    assert(ue5::read_bits(swap.data(), swap.size(), sp, 1) == 1); // bUseRangedWeapon = true, the block's whole payload
    assert(sp == swap_end); // the block consumes exactly the bunch
    assert(sp == block_end);

    std::cout << "test_dispatch_rpc_bounds: ok\n";
    return 0;
}
