// The bodies of caravan_collect_codec.h; the header's own comment says what is held against retail and what is not.
#include "features/caravans/wire/caravan_collect_codec.h"

#include "protocol/wire/ue5_primitives.h"

#include <stdexcept>

namespace aoc::protocol::emit {

BunchWriter CaravanCollectCodec::loot_crates(const BunchWriter& vehicle, const std::vector<PlainItemWireState>& crates) {
    if (crates.size() > 0xFFFF) throw std::invalid_argument("Too many crates for one list");
    BunchWriter out;
    out.write_bit(1);   // StabledVehicleClientData is written
    out.write_bit_range(vehicle.data(), 0, vehicle.bit_pos());
    if (crates.empty()) {
        out.write_bit(0);   // an empty TArray is the parameter's default: not written
        return out;
    }
    out.write_bit(1);
    out.write_uint16(static_cast<uint16_t>(crates.size()));
    for (const auto& crate : crates) {
        const auto item = ItemInstanceCodec::encode_plain(crate);
        out.write_bit_range(item.data(), 0, item.bit_pos());
    }
    return out;
}

std::optional<std::array<uint32_t, 4>> CaravanCollectCodec::read_nearby_crate(const uint8_t* data, size_t data_len, size_t pos, uint64_t parameter_bits) {
    constexpr size_t kBits = 1 + 128;   // the written bit and the FGuid
    const std::array<uint32_t, 4> none{};
    if (parameter_bits == 0) return none;
    // What the buffer holds from `pos` on, by subtraction: a position past its end holds nothing.
    const size_t available = data && pos <= data_len * 8 ? data_len * 8 - pos : 0;
    if (available < 1) return std::nullopt;
    size_t at = pos;
    if (ue5::read_bits(data, data_len, at, 1) == 0) return none;   // left at its default
    if (parameter_bits < kBits || available < kBits) return std::nullopt;
    std::array<uint32_t, 4> words{};
    for (auto& word : words) word = static_cast<uint32_t>(ue5::read_bits(data, data_len, at, 32));
    return words;
}

}  // namespace aoc::protocol::emit
