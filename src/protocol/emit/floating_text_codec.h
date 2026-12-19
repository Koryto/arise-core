#pragma once
// The number that pops up over a target when it is hit (docs/abilities.md).
//
//   AAoCPlayerController::ClientDisplayFloatingTextWidget(...)   server -> client
//
// The client's own class net cache puts it at field 149, on the same channel
// and in the same shape as the chat lines this server already prints, so
// nothing about the transport is new. What it needs is a reference to the
// target's `FloatingText` component -- `ABaseCharacter::FloatingText`, an
// `ExportObject` sub-object every character carries -- which the NPC emitter
// now exports beside the NPC's other components.
//
// The signature, from the client's own function table:
//
//   ObjectProperty  TargetFloatingText
//   StructProperty  DamageSource     (FGuid: four raw uint32)
//   EnumProperty    TextType         (EFloatingTextType, CeilLogTwo(11) = 4 bits)
//   StrProperty     OutString        (the text that floats up)
//   BoolProperty    bDamage, bCrit, bWeaponCombo
//   StructProperty  ImpactLocation   (FVector: three doubles)
//   BoolProperty    bUseDamageEvent
//
// with the usual parameter framing: one "written" bit in front of every
// non-bool parameter, a bool being its single value bit
// (protocol/emit/rpc_parameters.h).
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <cstdint>
#include <cmath>
#include <stdexcept>
#include <string>

namespace aoc::protocol::emit {

// EFloatingTextType, the client's own enum: which pool the number belongs to
// and therefore how the widget colours it.
enum class FloatingTextType : uint8_t {
    PlainText = 0, Health = 1, Mana = 2, Focus = 3, Combo = 4,
    Stamina = 5, Armor = 6, Experience = 7, Effect = 8,
};

// One number over one target.
struct FloatingText {
    FIntrepidNetworkGUID component;      // the target's FloatingText sub-object
    // `DamageSource`, an FGuid. It was a bare zero for a long time, which is
    // the sort of value a widget keys on and drops. Derived from the damage
    // record and the hit's own number it is at least unique per hit and
    // stable per ability, which is what a source key would be for.
    uint64_t source_record = 0;          // the damage record the number came from
    uint64_t source_instance = 0;        // which hit it was
    FloatingTextType type = FloatingTextType::Health;
    std::string text;                    // what floats up, e.g. "9"
    bool damage = true;                  // a hit rather than a heal
    bool critical = false;
    bool weapon_combo = false;
    double x_cm = 0.0, y_cm = 0.0, z_cm = 0.0;  // where the hit landed
};

class FloatingTextCodec {
public:
    // The class net cache index of ClientDisplayFloatingTextWidget on
    // AAoCPlayerController, from the same generated table the chat RPCs use.
    static constexpr uint32_t kFieldIndex = 149;
    static constexpr size_t kMaxTextChars = 64;
    // An enum parameter is `CeilLogTwo(values)` bits wide, not a byte. The
    // three captured `ServerSetActiveTarget` calls prove it: 133 bits for a
    // target and 5 for a cleared one, which is
    // [1 written][128 reference][1 written][3 enum] and [0][1][3].
    // `EActiveTargetSlot` has five values, and CeilLogTwo(5) is 3. The chat
    // category is eight bits only because `EChatCategory` has 149 values.
    // `EFloatingTextType` has eleven, so it is four.
    static constexpr int kTextTypeBits = 4;

    // One encoding of the parameter list.
    //
    // The client answers a wrong width with "ReceivePropertiesForRPC -
    // Mismatch read" and nothing else, so the width is narrowed down by
    // experiment. Two things it does say, though: the error names the
    // function, which confirms field 149 is right; and "mismatch" rather
    // than an overflow means bits were left **over**, so a rejected encoding
    // is too long, never too short. The first attempt wrote the FVector as
    // three doubles (513 bits) and was rejected, which puts the answer below
    // that -- three floats is 417.
    //
    // Sweeping several shapes inside one volley does not work: the first
    // mismatch appears to take the controller channel with it, and the
    // shapes after it never arrive, so "no error" cannot be told from "never
    // read". One shape per attempt is the only honest measurement.
    //
    // The client's own FRepLayout for this function settles everything but
    // the vector (docs/abilities.md): nine parents, twelve commands, with
    // `DamageSource` flattened into four IntProperty leaves and
    // `ImpactLocation` carrying a vector command type of its own rather than
    // the generic one. Both the double and the float form were rejected,
    // and they differ by 96 bits, so the vector is neither -- what is left
    // is UE5's quantized vector, the form this client already reads for an
    // actor's location.
    enum class Shape {
        Measured = 0,      // what the sweep settled on
        Empty,             // every parameter left at its default: the framing alone
        VectorDoubles,     // FVector as three doubles
        VectorFloats,      // FVector as three floats
        EnumFourBits,      // EFloatingTextType in CeilLogTwo(11) bits, vector doubles
        EnumFourBitsFloats,
        BoolsWritten,      // a "written" bit in front of the bools as well
        ShortObjectRef,    // the component as a bare 64-bit id
    };

    static BunchWriter display(const FloatingText& text, Shape shape = Shape::Measured);

    // UE5's own `WriteQuantizedVector`, the shape the NPC emitter already
    // writes for an actor's location and this client already reads: a 7-bit
    // header whose low six bits are the component width and whose bit 6 is
    // set, then three two's-complement components. The width is in the
    // header, so the reader follows whatever is written -- only the scale is
    // fixed on the reader's side, and a wrong scale puts the number in the
    // wrong place rather than breaking the read.
    //
    // Public: `FoliageStateIfaCodec` (docs/gathering-wire.md "AIntrepidStateIFA
    // open") reuses this exact algorithm for both the NewActor location (scale
    // 10, caller pre-multiplies) and FRepMovement's location/velocity (scale
    // 1) -- the same "no forced minimum width" rule the fixture's headers (88
    // and 85/65) both measure out to, so a second quantizer was not written.
    static void write_quantized_vector(BunchWriter& out, double x, double y, double z);

private:
    // An FString the client reads as ANSI. Damage numbers are digits, so
    // anything outside ASCII is a caller's mistake rather than a language.
    static void write_ascii(BunchWriter& out, const std::string& text);
    static void write_double(BunchWriter& out, double value);
    static void write_float(BunchWriter& out, float value);
};
}
