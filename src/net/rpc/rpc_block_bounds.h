#pragma once
// The length guard `GameServer::dispatch_client_rpcs` applies to a client
// RPC content block header: [SIP block_bits][WriteIntWrapped field][SIP
// payload_bits]. Both `block_bits` and `payload_bits` are SIP-decoded
// straight off the wire, so a crafted client can put any value up to ~2^64
// in either one. Adding either to `pos` before comparing against `end` (or
// `block_end`) lets the sum wrap `size_t` back to a position at or before
// the block itself; the caller's `pos = block_end` then reruns the same
// bits forever while the receive thread holds `client_mu_`, and the server
// hangs for everyone (docs/open-defects.md, "A crafted RPC block length
// wrapped size_t and hung the server"). Both lengths are checked here by
// subtraction instead of addition, so neither comparison can wrap.
//
// This lives in its own header, rather than inline in
// `dispatch_client_rpcs`, so `test_dispatch_rpc_bounds.cpp` can call the
// exact guard the production code runs instead of a hand copy of it.
#include "protocol/wire/ue5_primitives.h"
#include <cstddef>
#include <cstdint>

namespace aoc::net::rpc {

// Reads and validates one RPC content block's header, starting at `pos`
// (already past the [bHasRepLayout][bIsActor] flag bits). `field_max` is the
// bound `SerializeInt` reads the field index against (the caller's channel
// decides which class net cache that is).
//
// On success: returns true, `pos` is left at the start of the block's
// payload, and `block_end`/`field`/`payload_bits` are filled in. The caller
// dispatches on `field` and then resumes its loop at `block_end`.
// On failure: returns false and the whole bunch must be rejected -- `pos`
// may be left anywhere inside a block that cannot be trusted.
inline bool read_rpc_block_bounds(const uint8_t* data, size_t data_len, size_t& pos, size_t end,
                                  uint32_t field_max, size_t& block_end, uint32_t& field,
                                  uint64_t& payload_bits) {
    const auto block_bits = ue5::read_sip(data, data_len, pos);
    if (block_bits == 0 || pos > end || block_bits > end - pos) return false;
    block_end = pos + static_cast<size_t>(block_bits);
    field = ue5::read_serialize_int(data, data_len, pos, field_max + 1);
    payload_bits = ue5::read_sip(data, data_len, pos);
    if (pos > block_end || payload_bits > block_end - pos) return false;
    return true;
}

// The same header on a channel whose class net cache bound is not known: a
// Summoner pet's, whose Blueprint class adds fields of its own to
// ABaseCharacter's. The pet bar's press arrives there
// (`ServerSendPetCommand` called on the pet, client protocol-ref ->
// protocol-ref), so the bound is found from the block itself: a power-of-two
// bound reads the index in exactly that many bits, and only the right width
// leaves the parameters ending on the block's last bit. `field_bits` says
// which width that was (7 to 10). False, with `pos` restored, when none fits.
inline bool read_rpc_block_bounds_unknown_max(const uint8_t* data, size_t data_len, size_t& pos, size_t end,
                                              size_t& block_end, uint32_t& field, uint64_t& payload_bits,
                                              unsigned& field_bits) {
    const size_t start = pos;
    for (unsigned bits = 7; bits <= 10; ++bits) {
        pos = start;
        if (read_rpc_block_bounds(data, data_len, pos, end, (1u << bits) - 1, block_end, field, payload_bits) &&
            pos + payload_bits == block_end) {
            field_bits = bits;
            return true;
        }
    }
    pos = start;
    return false;
}

} // namespace aoc::net::rpc
