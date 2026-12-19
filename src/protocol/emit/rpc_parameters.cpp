// Holds the bodies moved out of rpc_parameters.h.
// The header's own file comment explains the thing.
#include "protocol/emit/rpc_parameters.h"

#include <cstring>

namespace aoc::protocol::emit {

RpcParameterWriter& RpcParameterWriter::float32(float value) {
        written();
        out_.write_float(value);
        return *this;
}

RpcParameterWriter& RpcParameterWriter::float64(double value) {
        written();
        out_.write_double(value);
        return *this;
}

std::optional<float> RpcParameterReader::float32() {
        if (!present()) return std::nullopt;
        const auto raw = static_cast<uint32_t>(bits(32));
        float value = 0.0f;
        std::memcpy(&value, &raw, sizeof(value));
        return value;
}

FNameValue RpcParameterReader::fname() {
        FNameValue value;
        value.hardcoded = bits(1) != 0;
        if (value.hardcoded) { value.hardcoded_index = sip(); return value; }
        const auto length = static_cast<int32_t>(bits(32));
        if (length < 0 || static_cast<size_t>(length) > kMaxNameChars)
            throw std::invalid_argument("Unsupported FName in RPC parameters");
        for (int32_t i = 0; i + 1 < length; ++i) value.text.push_back(static_cast<char>(bits(8)));
        if (length > 0 && bits(8) != 0) throw std::invalid_argument("FName without terminator");
        value.number = static_cast<int32_t>(bits(32));
        return value;
}

std::optional<std::string> RpcParameterReader::fstring(size_t max_chars) {
        if (!present()) return std::nullopt;
        const auto length = static_cast<int32_t>(bits(32));
        if (length < 0 || static_cast<size_t>(length) > max_chars + 1)
            throw std::invalid_argument("Unsupported FString in RPC parameters");
        std::string text;
        for (int32_t i = 0; i + 1 < length; ++i) text.push_back(static_cast<char>(bits(8)));
        if (length > 0 && bits(8) != 0) throw std::invalid_argument("FString without terminator");
        return text;
}

uint64_t RpcParameterReader::bits(int width) {
        if (position_ + static_cast<size_t>(width) > bit_count_)
            throw std::invalid_argument("RPC parameters truncated");
        return ue5::read_bits(data_, data_len_, position_, width);
}

uint64_t RpcParameterReader::sip() {
        uint64_t value = 0;
        for (int shift = 0; shift < 70; shift += 7) {
            const auto byte = bits(8);
            value |= (byte >> 1) << shift;
            if (!(byte & 1)) return value;
        }
        throw std::invalid_argument("Bad packed index in RPC parameters");
}

}  // namespace aoc::protocol::emit
