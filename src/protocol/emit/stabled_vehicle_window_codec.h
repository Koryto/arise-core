#pragma once
// ============================================================================
//  protocol/emit/stabled_vehicle_window_codec.h
//
//  The Harbormaster's and the Caravan Master's window (docs/harbours.md 5.4):
//
//    S>C controller 283 ClientShowStabledVehicleWindow(int64 NodeId,
//        EAoCStabledVehicleType Type), reliable. The Harbor Master's "I'd like
//        to purchase a ship or manage my ships." (AR_HarborMaster_Window) sends
//        it with Boat, in the same packet as the dialogue's close and before it
//        (Summoning corsair ship in dock pkt271); the Caravan Master's "I'd
//        like to manage my caravans." (FTE_Caravan_Management) with Caravan
//        (the tank caravan session pkt26261).
//
//    C>S controller 510 ServerFetchStabledVehiclesAtNode(int64 NodeId,
//        EAoCStabledVehicleType Type), reliable: what the window asks once it
//        opens (Summoning pkt273, tank pkt26263); the boats lane answers it with
//        235 ClientReceiveStabledVehiclesFromFetch.
//
//    C>S controller 438 ServerCloseCaravansary, no parameters: the window
//        closed (Summoning pkt404, tank pkt26441); nothing answers it.
//
//  Both 283 and 510 are, bit for bit against the four captures:
//
//    [1] NodeId written   [64] int64 NodeId
//    [1] Type written     [2]  EAoCStabledVehicleType, CeilLogTwo(3) = 2 bits:
//                              Unknown 0, Caravan 1, Boat 2
//
//  68 bits. A parameter at its default is not written (its bit alone, clear);
//  neither capture leaves one out, and `read_fetch` takes only the 68 bits.
// ============================================================================
#include "protocol/emit/bunch_writer.h"
#include "protocol/wire/ue5_primitives.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace aoc::protocol::emit {

struct StabledVehicleWindowCodec {
    // AAoCPlayerController's own field indices (net/rpc/net_function_table.inc).
    static constexpr uint32_t kClientShowStabledVehicleWindow = 283;
    static constexpr uint32_t kServerFetchStabledVehiclesAtNode = 510;
    static constexpr uint32_t kServerCloseCaravansary = 438;  // no parameters

    enum Type : uint8_t { kUnknown = 0, kCaravan = 1, kBoat = 2 };
    static constexpr int kTypeBits = 2;  // CeilLogTwo(EAoCStabledVehicleType's 3 values)
    static constexpr size_t kBits = 68;

    static std::string_view type_name(uint8_t type) {
        switch (type) {
        case kCaravan: return "Caravan";
        case kBoat: return "Boat";
        default: break;
        }
        return "Unknown";
    }

    /// 283's (and 510's) parameters: the node and the vehicle type.
    static BunchWriter window_parameters(uint64_t node, uint8_t type) {
        BunchWriter out;
        out.write_bit(1);
        out.write_uint64(node);
        out.write_bit(1);
        out.write_bits(type & 3u, kTypeBits);
        return out;
    }

    struct Fetch {
        uint64_t node = 0;
        uint8_t type = kUnknown;
        bool operator==(const Fetch&) const = default;
    };
    /// 510 read: exactly 68 bits, [1][i64][1][2]; nothing otherwise (a
    /// parameter left at its default is not what any client sent).
    static std::optional<Fetch> read_fetch(const uint8_t* data, size_t data_len, size_t position, uint64_t bits) {
        if (bits != kBits || (position + kBits + 7) / 8 > data_len) return std::nullopt;
        size_t pos = position;
        Fetch out;
        if (ue5::read_bits(data, data_len, pos, 1) != 1) return std::nullopt;
        out.node = ue5::read_bits(data, data_len, pos, 64);
        if (ue5::read_bits(data, data_len, pos, 1) != 1) return std::nullopt;
        out.type = static_cast<uint8_t>(ue5::read_bits(data, data_len, pos, kTypeBits));
        if (out.type > kBoat) return std::nullopt;
        return out;
    }
    /// 283 read back, for the test and a log: the same layout.
    static std::optional<Fetch> read_window(const uint8_t* data, size_t data_len, size_t position, uint64_t bits) {
        return read_fetch(data, data_len, position, bits);
    }
};

}  // namespace aoc::protocol::emit
