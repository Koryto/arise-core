#pragma once
// The parameters of an RPC, in the one shape the client reads and writes.
//
// Every RPC on this wire carries its parameters the same way, so the rule
// belongs in one place rather than in every codec. It was read out of the
// client itself (`FRepLayout::ReceivePropertiesForRPC`, protocol-ref):
//
//   * the sender omits a parameter that still holds its default value, so
//     every parameter is preceded by one bit that says whether its value
//     follows. The client tests the property's cast flag at protocol-ref --
//     `CASTCLASS_FBoolProperty`, bit 17 -- and jumps past that bit read for
//     a bool, so a **bool parameter carries only its single value bit**.
//   * a dynamic array is a raw `uint16` count (protocol-ref) followed by the
//     leaves of every element in turn, with no handles and no bit per
//     element.
//   * a struct is flattened into its own leaves unless it brings a native
//     net serialiser of its own.
//
// Four captured action bar drags and the working chat and storage codecs
// agree with it (docs/abilities.md, docs/inventory-wire.md).
#include "protocol/emit/bunch_writer.h"
#include "protocol/wire/ue5_primitives.h"
#include <cstdint>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

// Writes one RPC's parameters in declaration order. Every call is one
// parameter, so a function's signature can be read off the call chain.
class RpcParameterWriter {
public:
    explicit RpcParameterWriter(BunchWriter& out) : out_(out) {}

    // A parameter the receiver should leave at its default.
    RpcParameterWriter& skipped() { out_.write_bit(0); return *this; }

    RpcParameterWriter& int32(int32_t value) { written(); out_.write_int32(value); return *this; }
    RpcParameterWriter& int64(uint64_t value) { written(); out_.write_uint64(value); return *this; }
    RpcParameterWriter& float32(float value);
    RpcParameterWriter& float64(double value);
    // A bool: no bit that says it was written, only the value itself.
    RpcParameterWriter& boolean(bool value) { out_.write_bit(value); return *this; }

    // An array parameter. `write_element` writes one element's leaves; the
    // count in front of them is a raw 16-bit number.
    template <typename Item, typename Write>
    RpcParameterWriter& array(const std::vector<Item>& items, Write&& write_element) {
        if (items.size() > 0xFFFF) throw std::invalid_argument("RPC array too long");
        written();
        out_.write_uint16(static_cast<uint16_t>(items.size()));
        for (const auto& item : items) write_element(out_, item);
        return *this;
    }

    // A struct parameter: `write_leaves` writes its flattened leaves.
    template <typename Write>
    RpcParameterWriter& structure(Write&& write_leaves) {
        written();
        write_leaves(out_);
        return *this;
    }

    const BunchWriter& bunch() const { return out_; }

private:
    void written() { out_.write_bit(1); }
    BunchWriter& out_;
};

// An FName as `UPackageMap::StaticSerializeName` reads one: a hardcoded EName
// packed index, or an FString plus its number. No present bit of its own --
// a caller reads one first when the FName is a whole RPC parameter (rather
// than a struct leaf flattened straight after other leaves, the way
// SkillPurchaseCodec's DesignObjectId::name follows its two guid leaves).
struct FNameValue {
    bool hardcoded = false;
    uint64_t hardcoded_index = 0; // valid when hardcoded (0 is NAME_None)
    std::string text;             // valid when !hardcoded
    int32_t number = 0;           // valid when !hardcoded
};

// Reads the same shape back. A parameter that was not written comes back
// empty, which is how the caller learns to keep its default.
class RpcParameterReader {
public:
    RpcParameterReader(const uint8_t* data, size_t bit_count, size_t position)
        : data_(data), data_len_((bit_count + 7) / 8), bit_count_(bit_count), position_(position) {}

    // Whether the next parameter was written. Read it once per parameter:
    // the value follows only when it is true.
    bool present() { return bits(1) != 0; }

    std::optional<int32_t> int32() {
        if (!present()) return std::nullopt;
        return static_cast<int32_t>(bits(32));
    }
    std::optional<uint64_t> int64() {
        if (!present()) return std::nullopt;
        return bits(64);
    }
    std::optional<float> float32();
    // A bool parameter: always written, one bit.
    bool boolean() { return bits(1) != 0; }

    // The element count of an array parameter; empty when the parameter was
    // not written at all.
    std::optional<uint16_t> array_count() {
        if (!present()) return std::nullopt;
        return static_cast<uint16_t>(bits(16));
    }

    // The leaves of a struct or of an array element, for the codec that
    // knows the layout.
    uint64_t leaf(int bit_width) { return bits(bit_width); }

    // An FName leaf: moved out of SkillPurchaseCodec, which used to keep a
    // private copy for FDesignDataObjectId::Name (docs/abilities.md). No
    // present bit is consumed here -- see FNameValue.
    static constexpr size_t kMaxNameChars = 128;
    FNameValue fname();
    // An FString parameter: its "written" bit, then the int32 length that counts the NUL, the ANSI characters and
    // the NUL (ServerPlayEmote's "sit": 1, 4, "sit\0", 65 bits, docs/emotes.md). Empty when not written; a negative
    // (UTF-16) or longer length throws, as fname does.
    std::optional<std::string> fstring(size_t max_chars = kMaxNameChars);

    size_t position() const { return position_; }

private:
    uint64_t bits(int width);
    // UE5 SerializeIntPacked: 7 value bits per byte, low bit says "more".
    uint64_t sip();
    const uint8_t* data_;
    size_t data_len_;
    size_t bit_count_;
    size_t position_;
};
}
