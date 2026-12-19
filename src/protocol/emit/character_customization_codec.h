#pragma once
#include "protocol/emit/bunch_writer.h"
#include "world/appearance.h"
#include "world/race_gender.h"
#include <cstdint>
#include <optional>

namespace aoc::protocol::emit {
// FCharacterCustomizationSaveData::NetSerialize (CL439850, protocol-ref), the
// single RepLayout command at handle 7 of the Pawn's Character Appearance
// component. Wire evidence and how it was read: docs/character-customization-wire.md.
//
// The shape is one leading bit saying whether a base preset is present,
// followed by every field in the serializer's own order. Each field is a bit
// saying whether it differs from the base, and the raw value only when it
// does. Race and Gender are the exception: two raw bytes with no bit, written
// only on the branch this server always takes, the one where the PresetGuid
// resolves to no record.
//
// Every scalar is written as differing, whatever its value. The base is not
// zero when no preset applies — the client derives it from RandomSeed — so
// claiming a difference for each field is what makes the receiver take the
// values sent rather than the ones it would generate. The two arrays and the
// two maps are the deliberate exception (see the note below).

class CharacterCustomizationCodec {
public:
    static constexpr uint32_t kHandle = 7;

    static BunchWriter properties(const world::CharacterCustomization& values);

    // The struct payload, as the native serializer writes it.
    static void write_struct(BunchWriter& out, const world::CharacterCustomization& v);

    // The RandomSeed of a customization blob as retail sent it (an NpcLook's `customization`: this struct's own
    // bits, kept raw). With the base-preset bit (bit 0) clear, bit 1 is the seed's changed bit and [2,34) its value,
    // LSB first -- the first field `write_struct` writes, laid out the same way. Race [34,42) and Gender [42,50)
    // follow with no bit, so a blob shorter than 50 bits is not one. Pinned on retail's own blobs
    // (test_character_customization_codec, test_npc_appearance).
    // Nothing for a blob this layout does not describe, and never a guess: the base-preset bit set (a PresetGuid
    // follows, and where the seed sits then is in no source), the seed left unchanged (bit 1 clear), fewer than 50
    // bits, or more bits than bytes.
    static std::optional<int32_t> random_seed(const world::NpcLook& look);
    // The same blob with only the seed's 32 bits replaced: every other bit, the bit count and the shared appearance
    // guid stay as captured. Nothing where `random_seed` has nothing.
    static std::optional<world::NpcLook> with_random_seed(const world::NpcLook& look, int32_t seed);
    // The Race and Gender of a customization blob as retail sent it: the two raw bytes `write_struct` writes right behind
    // the seed (bit 0 clear, no base preset). They are at [34,42) and [42,50) when the seed is written (bit 1 set) and
    // at [2,10) and [10,18) when it is not -- the scalar is its changed bit and then its value only when it changed, so an
    // unchanged seed is one bit and not 33. Retail's Node_Guard_F is laid out the second way and decodes as the Kaelar
    // woman its record is (test_npc_appearance). Nothing for a blob this layout does not describe, and never a guess:
    // the base-preset bit set, too few bits for the pair (50, or 18 with the seed unchanged), more bits than bytes, or a
    // byte no enum value has (ECharacterRace stops at 8, ECharacterGender at 1).
    static std::optional<world::RaceGender> race_gender(const world::NpcLook& look);

private:
    static void changed_int32(BunchWriter& out, int32_t value) {
        out.write_bit(1); out.write_int32(value);
    }
    static void changed_int64(BunchWriter& out, int64_t value) {
        out.write_bit(1); out.write_uint64(static_cast<uint64_t>(value));
    }
    static void changed_float(BunchWriter& out, float value) {
        out.write_bit(1); out.write_float(value);
    }
    // A bool is four bytes on the wire, not a bit: the encoder at protocol-ref
    // advances the archive by four and reads the field back as value != 0.
    static void changed_bool(BunchWriter& out, bool value) {
        out.write_bit(1); out.write_uint32(value ? 1u : 0u);
    }
};
}
