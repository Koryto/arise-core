// Every branch of the client RPC block length guard: each of its five early
// rejections, the exact bit boundaries it does accept, and the two size_t
// wraps it exists to stop.
#include "net/rpc/rpc_block_bounds.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <vector>

using aoc::net::rpc::read_rpc_block_bounds;

namespace {

// A zeroed buffer plus a writer cursor, so each case lays the wire out the way
// the producer does. The writers (`ue5::write_sip`, `ue5::write_serialize_int`)
// are separate implementations from the readers the guard runs, so a round trip
// through them is a real check, not a tautology.
struct Wire {
    std::vector<uint8_t> bytes;
    size_t bit = 0;
    explicit Wire(size_t nbytes) : bytes(nbytes, 0) {}
    void sip(uint64_t v) { ue5::write_sip(bytes.data(), bytes.size(), bit, v); }
    void sint(uint32_t v, uint32_t max_val) {
        ue5::write_serialize_int(bytes.data(), bytes.size(), bit, v, max_val);
    }
    void bits(uint64_t v, int n) { ue5::write_bits(bytes.data(), bytes.size(), bit, v, n); }
};

struct Outcome {
    bool ok;
    size_t pos;
    size_t block_end;
    uint32_t field;
    uint64_t payload_bits;
};

// Sentinels: a guard that rejects before writing an out-param must leave that
// param exactly as the caller initialised it. `dispatch_client_rpcs`
// (game_server.h:3953-3955) zeroes them instead, but the guard must not read
// them back on a rejection path.
constexpr size_t kSentinelEnd = static_cast<size_t>(0x5A5A5A5A5A5A5A5Aull);
constexpr uint32_t kSentinelField = 0xC0FFEE01u;
constexpr uint64_t kSentinelPayload = 0x0123456789ABCDEFull;

Outcome run(const Wire& w, size_t data_len, size_t pos, size_t end, uint32_t field_max) {
    size_t block_end = kSentinelEnd;
    uint32_t field = kSentinelField;
    uint64_t payload_bits = kSentinelPayload;
    const bool ok = read_rpc_block_bounds(w.bytes.data(), data_len, pos, end, field_max,
                                          block_end, field, payload_bits);
    return Outcome{ok, pos, block_end, field, payload_bits};
}

// A guard that accepted would have to leave the caller's cursor at the start
// of the payload, inside the block it just measured.
void assert_consistent(const Outcome& r, size_t end) {
    assert(r.ok);
    assert(r.pos <= r.block_end);
    assert(r.block_end <= end);
}

} // namespace

int main() {
    // A runtime assert, not a static one: on a 32-bit target the wrap cases
    // below cannot hold and the test should fail loudly rather than the file
    // failing to compile.
    assert(sizeof(size_t) == 8 && "the wrap cases below need a 64-bit size_t");
    assert(sizeof(uint64_t) == 8 && "SIP carries 64-bit lengths");

    // SerializeInt widths the cases below rely on, counted from the stop
    // condition in ue5_primitives.h: the loop keeps going while
    // `new_val + mask < max_val`, and `new_val` accumulates the bits it has
    // already read.
    //   value 3,   max 199: new_val reaches 3 at mask 2, then 3+mask stays
    //               under 199 through mask 128 -> 8 bits
    //   value 134, max 199: 198+256 >= 199 stops after mask 128         -> 8
    //   value 0,   max 199: new_val stays 0, so mask < 199: masks to 128 -> 8
    //   value 1,   max 2:   new_val 1, 1+2 >= 2 stops after the first bit -> 1
    //   value 808, max 1033: new_val 808 at mask 512, 808+1024 >= 1033  -> 10
    //     (808 = 512+256+32+8, so masks 8/32/256/512 are the ones set)
    assert(ue5::serialize_int_bit_count(3, 199) == 8);
    assert(ue5::serialize_int_bit_count(134, 199) == 8);
    assert(ue5::serialize_int_bit_count(0, 199) == 8);
    assert(ue5::serialize_int_bit_count(1, 2) == 1);
    assert(ue5::serialize_int_bit_count(808, 1033) == 10);

    // ---- Accepted, with both length checks landing exactly on the limit ---
    //
    // The caller has already read [bHasRepLayout=0][bIsActor=1], so the guard
    // starts at bit 2. Then SIP(block_bits=24) [8 bits], SerializeInt(3, 199)
    // [8 bits], SIP(payload_bits=8) [8 bits], 8 payload bits, then padding.
    //   pos 2 -> 10 after the length; block_end = 10 + 24 = 34 = end
    //   check 1: 24 > end - pos = 34 - 10 = 24 is false -> accepted
    //   pos 10 -> 18 across the field; 18 -> 26 across the payload length
    //   check 2: 26 > 34 false, and 8 > 34 - 26 = 8 false -> accepted
    // The payload then runs 26 -> 34 and stops exactly on block_end.
    {
        Wire w(5);
        w.bits(0, 1);       // bHasRepLayout
        w.bits(1, 1);       // bIsActor
        w.sip(24);          // block_bits
        w.sint(3, 199);     // field index
        w.sip(8);           // payload_bits
        w.bits(0xA5, 8);    // the payload itself
        const size_t end = 34;                 // a bit count, not a byte count
        assert(w.bit == 34);                   // the block is exactly `end` bits long
        assert(w.bytes.size() * 8 >= end);      // and it fits in the buffer

        const Outcome r = run(w, w.bytes.size(), 2, end, 198);
        assert_consistent(r, end);
        assert(r.ok);
        assert(r.block_end == 34);
        assert(r.pos == 26);                   // start of the payload, as documented
        assert(r.field == 3);
        assert(r.payload_bits == 8);
        // The whole block is the sum of its parts: header bits plus payload.
        assert(24 == (r.pos - 10) + r.payload_bits);

        // The caller dispatches on `field`, then reads `payload_bits` bits.
        size_t at = r.pos;
        assert(ue5::read_bits(w.bytes.data(), w.bytes.size(), at, r.payload_bits) == 0xA5);
        assert(at == r.block_end);
        assert(at == end);
    }

    // ---- block_bits one bit past what the bunch has room for -------------
    // block_bits 25 against 32 - 8 = 24 available: `25 > 24` fires and the
    // block ends are never written.
    {
        Wire w(4);
        w.sip(25);
        assert(w.bit == 8);
        const Outcome r = run(w, w.bytes.size(), 0, 32, 198);
        assert(!r.ok);
        assert(r.pos == 8);                    // the SIP was consumed before the check
        assert(r.block_end == kSentinelEnd);
        assert(r.field == kSentinelField);
        assert(r.payload_bits == kSentinelPayload);
    }

    // ---- A zero-length block ---------------------------------------------
    // A SIP of 0 is one byte; `block_bits == 0` rejects it before anything else.
    {
        Wire w(4);
        w.sip(0);
        assert(w.bit == 8);
        const Outcome r = run(w, w.bytes.size(), 0, 32, 198);
        assert(!r.ok);
        assert(r.pos == 8);
        assert(r.block_end == kSentinelEnd);
        assert(r.field == kSentinelField);
        assert(r.payload_bits == kSentinelPayload);
    }

    // ---- A zero-length block read off the end of the data ----------------
    // data_len = 1 and the byte sets the continuation bit, so `read_sip` reads
    // a second byte past the data (read_bits yields 0 there and still advances
    // `pos` by 8). The value stays 0, so the `block_bits == 0` check rejects.
    {
        Wire w(1);
        w.bits(0x01, 8);                        // 0 payload bits, continuation set
        const Outcome r = run(w, 1, 0, 16, 198);
        assert(!r.ok);
        assert(r.pos == 16);                    // the missing byte still advanced `pos`
        assert(r.block_end == kSentinelEnd);
    }

    // ---- `pos > end`: the check that keeps `end - pos` from underflowing --
    // One SIP byte puts `pos` at 8 while `end` is 4. Without this check,
    // `end - pos` would be 4 - 8 = SIZE_MAX - 3 and the following comparison
    // would wave the block through.
    {
        Wire w(1);
        w.sip(1);
        const Outcome r = run(w, w.bytes.size(), 0, 4, 198);
        assert(!r.ok);
        assert(r.pos == 8);
        assert(r.block_end == kSentinelEnd);
    }

    // ---- `pos == end`: nothing at all is left for the block --------------
    // `pos > end` is false, so this one is caught by `block_bits > end - pos`,
    // which is 1 > 0.
    {
        Wire w(1);
        w.sip(1);
        const Outcome r = run(w, w.bytes.size(), 0, 8, 198);
        assert(!r.ok);
        assert(r.pos == 8);
        assert(r.block_end == kSentinelEnd);
    }

    // ---- The smallest block there is: header only, no payload ------------
    // block_bits 8 pays for one SIP byte and nothing else. field_max = 0 makes
    // the SerializeInt read `max_val = 1`, which consumes no bits and yields 0.
    {
        Wire w(2);
        w.sip(8);
        w.sip(0);                               // payload_bits = 0, 8 bits
        const size_t end = 16;
        const Outcome r = run(w, w.bytes.size(), 0, end, 0);
        assert_consistent(r, end);
        assert(r.ok);
        assert(r.block_end == 16);
        assert(r.pos == 16);                    // == block_end == end
        assert(r.field == 0);
        assert(r.payload_bits == 0);
    }

    // ---- A field index needing a 10-bit SerializeInt ---------------------
    // field_max = GameServer::kControllerFieldMax (1032, game_server.h:3573),
    // so the guard reads the index against 1033 and field 808
    // (kServerRequestStorageEvent, game_server.h:3575) costs 10 bits -- the
    // widest this guard sees. block_bits 40 covers the 8-bit length, the 10-bit
    // index and the 8-bit payload length; the payload is 20 bits, which leaves
    // 2 bits of slack inside the block.
    {
        Wire w(6);
        w.sip(40);
        w.sint(808, 1033);                      // kServerRequestStorageEvent, game_server.h:3575
        w.sip(20);
        w.bits(0xABCDE, 20);
        const size_t end = 48;
        const Outcome r = run(w, w.bytes.size(), 0, end, 1032); // kControllerFieldMax
        assert_consistent(r, end);
        assert(r.ok);
        assert(r.field == 808);
        assert(r.payload_bits == 20);
        assert(r.block_end == 48);
        assert(r.pos == 26);                    // 8 (length) + 10 (index) + 8
        assert(r.block_end - r.pos == 22);      // 20 bits of payload + 2 spare

        size_t at = r.pos;
        assert(ue5::read_bits(w.bytes.data(), w.bytes.size(), at, r.payload_bits) == 0xABCDE);
        assert(at == 46);
        assert(at < r.block_end);               // the 2 spare bits are the block's padding
    }

    // ---- payload_bits one bit past the rest of the block -----------------
    // block_bits 24 leaves 32 - 8 = 24 bits, of which the payload length
    // spends 8, so 16 remain; claiming 17 fails `17 > 16`.
    {
        Wire w(4);
        w.sip(24);
        w.sip(17);                              // field_max 0 -> no index bits
        assert(w.bit == 16);                    // two 1-byte SIPs, no index
        const size_t end = 32;
        const Outcome r = run(w, w.bytes.size(), 0, end, 0);
        assert(!r.ok);
        assert(r.block_end == 32);              // both lengths were measured first
        assert(r.field == 0);
        assert(r.payload_bits == 17);
        assert(r.pos == 16);
    }

    // ---- payload_bits exactly filling the rest of the block -------------
    // The same layout claiming 16 passes, and the payload lands on block_end.
    {
        Wire w(4);
        w.sip(24);
        w.sip(16);
        w.bits(0xBEEF, 16);
        const size_t end = 32;
        const Outcome r = run(w, w.bytes.size(), 0, end, 0);
        assert_consistent(r, end);
        assert(r.ok);
        assert(r.block_end == 32);
        assert(r.pos == 16);
        assert(r.payload_bits == 16);
        size_t at = r.pos;
        assert(ue5::read_bits(w.bytes.data(), w.bytes.size(), at, r.payload_bits) == 0xBEEF);
        assert(at == r.block_end);
        assert(at == end);
    }

    // ---- The header itself overruns block_end ----------------------------
    // block_bits 10 pays for the 8-bit length and 2 spare bits. The payload
    // length then needs two SIP bytes (128 = 0x01 0x02), so `pos` reaches 24
    // while block_end is 18: `pos > block_end` rejects before the payload
    // length is even compared against what is left.
    {
        Wire w(8);
        w.sip(10);
        w.sip(128);
        assert(w.bit == 24);
        const size_t end = 18;                  // exactly 10 bits past `pos` = 8
        const Outcome r = run(w, w.bytes.size(), 0, end, 0);
        assert(!r.ok);
        assert(r.block_end == 18);
        assert(r.field == 0);
        assert(r.payload_bits == 128);
        assert(r.pos == 24);                    // past the block it was measuring
        assert(r.pos > r.block_end);            // `block_end - pos` would wrap,
                                                // which is why check 2 tests pos first
    }

    // ---- A one-bit field bound reads exactly one bit ---------------------
    // field_max = 1 -> max_val = 2, one bit. That bit is the whole index, so
    // the payload length starts one bit later than in every other case here.
    {
        Wire w(4);
        w.sip(24);
        w.sint(1, 2);
        w.sip(4);
        w.bits(0xA, 4);
        const size_t end = 32;
        const Outcome r = run(w, w.bytes.size(), 0, end, 1);
        assert_consistent(r, end);
        assert(r.ok);
        assert(r.field == 1);
        assert(r.payload_bits == 4);
        assert(r.block_end == 32);
        assert(r.pos == 17);                    // 8 + 1 + 8
        size_t at = r.pos;
        assert(ue5::read_bits(w.bytes.data(), w.bytes.size(), at, r.payload_bits) == 0xA);
        assert(at == 21);
    }

    // ---- field_max + 1 wraps to 0, which reads no bits at all ------------
    // `read_serialize_int` returns 0 for `max_val <= 1`, so the index costs
    // nothing and the payload length starts right after the block length.
    {
        Wire w(4);
        w.sip(24);
        w.sip(8);
        const size_t end = 32;
        const Outcome r = run(w, w.bytes.size(), 0, end, 0xFFFFFFFFu);
        assert_consistent(r, end);
        assert(r.ok);
        assert(r.field == 0);
        assert(r.payload_bits == 8);
        assert(r.block_end == 32);
        assert(r.pos == 16);                    // 8 + 0 index bits + 8
    }

    // ---- `end` is the only bound the guard knows, not `data_len` ---------
    // A block whose payload runs off the end of the buffer is still accepted
    // when it fits inside `end`: the missing bytes decode as 0 and the guard
    // never compares against `data_len`.
    {
        Wire w(3);
        w.sip(24);
        w.sint(134, 199);
        w.sip(0);
        assert(w.bit == 24);
        const size_t end = 64;                  // 8 bytes claimed, 3 present
        const Outcome r = run(w, 2, 0, end, 198);
        assert_consistent(r, end);
        assert(r.ok);
        assert(r.field == 134);                 // read back out of the 2 bytes present
        assert(r.payload_bits == 0);            // decoded from past the data
        assert(r.block_end == 32);
        assert(r.pos == 24);
        size_t at = r.pos;
        assert(ue5::read_bits(w.bytes.data(), 2, at, 8) == 0);
        assert(at == 32);
    }

    // ---- A block_bits that wraps `pos` backwards -------------------------
    // 10 SIP bytes put `pos` at 80, and block_bits = 2^64 - 78 adds up to 2
    // mod 2^64 -- a position *before* the block, which is what turns
    // `pos = block_end` in the caller (game_server.h:3939) into a loop that
    // never reaches `end`. The subtraction check rejects it instead.
    {
        Wire w(12);
        w.sip(0xFFFFFFFFFFFFFFB2ull);           // 2^64 - 78
        assert(w.bit == 80);
        size_t probe = 0;
        assert(ue5::read_sip(w.bytes.data(), w.bytes.size(), probe) == 0xFFFFFFFFFFFFFFB2ull);
        assert(probe == 80);

        const size_t end = 96;
        const Outcome r = run(w, w.bytes.size(), 0, end, 198);
        assert(!r.ok);
        assert(r.pos == 80);
        assert(r.block_end == kSentinelEnd);    // no wrapped length was ever stored
        assert(r.field == kSentinelField);
        assert(r.payload_bits == kSentinelPayload);
        // What the additive check it replaced would have computed, and why it
        // was not enough: 2 is below `end`, so `block_end > end` never fires.
        assert(80 + static_cast<size_t>(0xFFFFFFFFFFFFFFB2ull) == 2);
        assert(2 <= 80);
        assert(!(2 > end));
    }

    // ---- A payload_bits that wraps `pos` backwards too -------------------
    // block_bits 168 is the biggest value a 2-byte SIP can name, and it is
    // exactly `end - pos` (184 - 16), so check 1 accepts it. The index is 8
    // bits and the payload length is 10 bytes, so `pos` reaches 104 with
    // payload_bits = 2^64 - 84: the additive check wraps that to 20, which is
    // below block_end, and the subtraction check compares 2^64-84 > 80.
    {
        Wire w(23);
        w.sip(168);                             // 2 SIP bytes
        w.sint(3, 199);
        w.sip(0xFFFFFFFFFFFFFFACull);           // 2^64 - 84
        assert(w.bit == 104);
        const size_t end = 184;
        const Outcome r = run(w, w.bytes.size(), 0, end, 198);
        assert(!r.ok);
        assert(r.block_end == 184);
        assert(r.field == 3);
        assert(r.payload_bits == 0xFFFFFFFFFFFFFFACull);
        assert(r.pos == 104);
        assert(r.payload_bits > r.block_end - r.pos);   // 2^64-84 > 80
        assert(104 + static_cast<size_t>(0xFFFFFFFFFFFFFFACull) == 20);
        assert(!(20 > r.block_end));            // the wrapped sum passes the old check
    }

    // ---- A pet's channel: the bound is not known, the block's length finds it
    // ServerSendPetCommand (field 81) with its 452 parameter bits, the index
    // written 7, 8 and 9 bits wide: only the width it was written in ends the
    // parameters on the block's last bit. A block that ends one bit short of
    // that fits no width and is refused with the cursor where it was.
    for (unsigned width = 7; width <= 9; ++width) {
        Wire w(80);
        w.sip(width + 16 + 452);
        const size_t header = w.bit;
        w.sint(81, 1u << width);
        w.sip(452);
        w.bits(0x6a853d07ull, 32);
        size_t pos = 0, block_end = 0;
        uint32_t field = 0;
        uint64_t payload_bits = 0;
        unsigned field_bits = 0;
        assert(aoc::net::rpc::read_rpc_block_bounds_unknown_max(w.bytes.data(), w.bytes.size(), pos, 640,
                                                                block_end, field, payload_bits, field_bits));
        assert(field == 81 && field_bits == width && payload_bits == 452);
        assert(block_end == header + width + 16 + 452 && pos + payload_bits == block_end);

        Wire bad(80);
        bad.sip(width + 16 + 451);
        bad.sint(81, 1u << width);
        bad.sip(452);
        pos = 0;
        assert(!aoc::net::rpc::read_rpc_block_bounds_unknown_max(bad.bytes.data(), bad.bytes.size(), pos, 640,
                                                                 block_end, field, payload_bits, field_bits));
        assert(pos == 0);
    }

    std::cout << "test_rpc_block_bounds: 5 rejections, 6 accepted blocks, "
                 "2 size_t wraps, 3 pet-channel widths\n";
    return 0;
}
