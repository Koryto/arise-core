// ============================================================================
//  protocol/emit/replayout/encoders/fstring_codec.h
//
//  FString wire format: signed int32 SaveNum followed by the characters
//  and a NUL terminator. Positive SaveNum counts 8-bit ASCII bytes;
//  negative SaveNum counts 16-bit UTF-16 units. Zero is an empty string.
//
//  A UTF-8 string is written on the ASCII path when every byte is <= 0x7f,
//  as UTF-16 otherwise. A string decodes to its UTF-8 text whichever width
//  it arrived in; no capture shows ASCII sent as UTF-16, so that width is
//  not kept.
//
//  LAYER: Protocol / emit / replayout / encoders
// ============================================================================
#pragma once

#include "protocol/emit/replayout/catalog.h"
#include "protocol/emit/replayout/property_value.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/wire/packet_reader.h"

namespace aoc { namespace protocol { namespace emit { namespace replayout {

/// Decode a well-formed FString as UTF-8 text.
/// On failure, returns an empty PropertyValue (type == Unknown) and leaves
/// the reader overflowed. The read is ChatMessageCodec::read_fstring's, so
/// its limits apply: at most ChatMessageCodec::kMaxStringChars (1024) units
/// counting the terminator, and the last unit must be NUL. Both are stricter
/// than the reader this replaced (2048 units, a missing terminator logged
/// and accepted); neither limit is a wire fact, both are sanity bounds.
PropertyValue decode_fstring(::aoc::protocol::wire::PacketReader& reader);

/// Encode a UTF-8 String PropertyValue. Returns false for any other payload.
bool encode_fstring(const PropertyValue& value, BunchWriter& writer);

}}}} // namespace aoc::protocol::emit::replayout
