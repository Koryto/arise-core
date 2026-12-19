// The parameter shape every RPC on this wire uses (protocol/emit/rpc_parameters.h).
#include "protocol/emit/rpc_parameters.h"
#undef NDEBUG
#include <cassert>
#include <iostream>
#include <vector>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::RpcParameterReader;
using aoc::protocol::emit::RpcParameterWriter;

int main() {
    // A function of (int32, int64, bool, TArray<int32>): the bool is the one
    // parameter without a bit in front of it.
    BunchWriter out;
    RpcParameterWriter parameters(out);
    parameters.int32(-7)
              .skipped()
              .boolean(true)
              .array(std::vector<int32_t>{4, 5, 6}, [](BunchWriter& element, int32_t value) { element.write_int32(value); })
              .int64(0x5429e5d3ff670000ULL);
    const size_t expected = (1 + 32) + 1 + 1 + (1 + 16 + 3 * 32) + (1 + 64);
    assert(out.bit_pos() == expected);

    RpcParameterReader in(out.data(), out.bit_pos(), 0);
    const auto first = in.int32();
    assert(first && *first == -7);
    assert(!in.int32());          // the skipped parameter keeps its default
    assert(in.boolean());
    const auto count = in.array_count();
    assert(count && *count == 3);
    for (int32_t expected_value : {4, 5, 6})
        assert(static_cast<int32_t>(in.leaf(32)) == expected_value);
    const auto last = in.int64();
    assert(last && *last == 0x5429e5d3ff670000ULL);
    assert(in.position() == out.bit_pos());

    // A float parameter survives the round trip, and a truncated stream is
    // refused rather than guessed.
    BunchWriter floats;
    RpcParameterWriter(floats).float32(1.5f);
    RpcParameterReader back(floats.data(), floats.bit_pos(), 0);
    const auto value = back.float32();
    assert(value && *value == 1.5f);

    bool refused = false;
    try {
        RpcParameterReader short_stream(floats.data(), 4, 0);
        (void)short_stream.float32();
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    assert(refused);
    std::cout << "test_rpc_parameters: ok\n";
    return 0;
}
