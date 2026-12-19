// Holds the bodies moved out of floating_text_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/floating_text_codec.h"

#include <cmath>
#include <cstring>
#include <stdexcept>

namespace aoc::protocol::emit {

BunchWriter FloatingTextCodec::display(const FloatingText& text, Shape shape) {
        if (!text.component.ObjectId && shape != Shape::Empty)
            throw std::invalid_argument("A floating number needs a FloatingText component");
        if (text.text.size() > kMaxTextChars)
            throw std::invalid_argument("Floating text too long");
        BunchWriter out;
        if (shape == Shape::Empty) {
            for (int i = 0; i < 5; ++i) out.write_bit(0);  // the five non-bool parameters
            for (int i = 0; i < 4; ++i) out.write_bit(0);  // the four bools
            return out;
        }
        const bool floats = shape == Shape::Measured || shape == Shape::VectorFloats
                            || shape == Shape::EnumFourBitsFloats;
        const bool short_enum = shape == Shape::EnumFourBits || shape == Shape::EnumFourBitsFloats;
        const bool bools_written = shape == Shape::BoolsWritten;
        out.write_bit(1);                                   // TargetFloatingText is written
        if (shape == Shape::ShortObjectRef) out.write_uint64(text.component.ObjectId);
        else write_intrepid_guid(out, text.component);
        out.write_bit(1);                                   // DamageSource is written
        out.write_uint32(static_cast<uint32_t>(text.source_record));
        out.write_uint32(static_cast<uint32_t>(text.source_record >> 32));
        out.write_uint32(static_cast<uint32_t>(text.source_instance));
        out.write_uint32(static_cast<uint32_t>(text.source_instance >> 32));
        out.write_bit(1);                                   // TextType is written
        out.write_bits(static_cast<uint64_t>(text.type), short_enum ? 8 : kTextTypeBits);
        out.write_bit(1);                                   // OutString is written
        write_ascii(out, text.text);
        if (bools_written) out.write_bit(1);
        out.write_bit(text.damage);                         // bools carry no written bit
        if (bools_written) out.write_bit(1);
        out.write_bit(text.critical);
        if (bools_written) out.write_bit(1);
        out.write_bit(text.weapon_combo);
        // ImpactLocation as three doubles. `FVector`'s ScriptStruct carries
        // STRUCT_NetSerializeNative (0x400, read out of the client), so the
        // RepLayout's vector command calls `FVector::NetSerialize`, which is
        // `Ar << X << Y << Z` -- and under LWC those are doubles.
        //
        // It was tried first and rejected, along with floats and the
        // quantized form. All three of those attempts carried the enum at
        // eight bits, though, which is four too many on its own: every one
        // was doomed before the vector mattered. This is the first time the
        // pair is right together.
        if (shape == Shape::Measured) {
            out.write_bit(1);
            for (const double axis : {text.x_cm, text.y_cm, text.z_cm}) out.write_double(axis);
        } else {
            out.write_bit(1);
            for (const double axis : {text.x_cm, text.y_cm, text.z_cm}) {
                if (floats) out.write_float(static_cast<float>(axis));
                else out.write_double(axis);
            }
        }
        if (bools_written) out.write_bit(1);
        out.write_bit(0);                                   // bUseDamageEvent
        return out;
}

void FloatingTextCodec::write_quantized_vector(BunchWriter& out, double x, double y, double z) {
        const int64_t values[3] = {std::llround(x), std::llround(y), std::llround(z)};
        int bits = 1;
        for (const auto value : values)
            while (value < -(int64_t(1) << (bits - 1)) || value >= (int64_t(1) << (bits - 1))) ++bits;
        out.write_bits(static_cast<uint64_t>(bits) | 0x40u, 7);
        const uint64_t mask = bits >= 64 ? ~uint64_t(0) : (uint64_t(1) << bits) - 1;
        for (const auto value : values) out.write_bits(static_cast<uint64_t>(value) & mask, bits);
}

void FloatingTextCodec::write_ascii(BunchWriter& out, const std::string& text) {
        if (text.empty()) { out.write_int32(0); return; }
        for (const unsigned char c : text)
            if (c >= 0x80) throw std::invalid_argument("Floating text must be ASCII");
        out.write_fstring_ansi(text);
}

void FloatingTextCodec::write_double(BunchWriter& out, double value) {
        uint64_t bits = 0;
        std::memcpy(&bits, &value, sizeof bits);
        out.write_uint64(bits);
}

void FloatingTextCodec::write_float(BunchWriter& out, float value) {
        uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof bits);
        out.write_uint32(bits);
}

}  // namespace aoc::protocol::emit
