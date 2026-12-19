#pragma once
// What the client sends when a player uses an ability (docs/abilities.md).
//
//   UAoCAbilityComponent::ServerTriggerAbility(
//       int64 AbilityGuid, int32 ClientInstanceId, int32 AnimationIndex,
//       FVector2D InputVector, bool bPvPForceFlag,
//       TArray<UPrimitiveComponent*> Targets, TArray<FTransform> TargetTransforms,
//       FItemAbilityData ItemData)
//
// The call arrives in a content block addressed to the ability component,
// and the field header of such a block is not the one an actor block uses:
// its 20 bits do not split into an index and a length that match the rest of
// the payload (docs/rpc-parameter-wire.md). Guessing it would mean guessing
// where the parameters start.
//
// So the record id is looked up instead of computed. It is an `int64`
// parameter, the first one the client writes, and the server already knows
// every record id the character may use -- a 64-bit window that resolves to
// one of them is the ability, and nothing else in the payload can be
// mistaken for it. Three captures put it at payload bit 21, which is tried
// first so the usual case costs one comparison; the scan is what keeps the
// decode working when the header turns out to be one bit longer.
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/wire/ue5_primitives.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {

struct AbilityTrigger {
    uint64_t ability_id = 0; // the design record the client wants to use
    size_t guid_offset = 0;  // where in the payload it was found, for the log
    // `ClientInstanceId`, the next parameter after the record id and the
    // name the client gave its own prediction. Refusing a trigger without
    // sending this back leaves the client predicting: it is what
    // `ClientEndAbility` cancels.
    int32_t client_instance_id = 0;
    // `AnimationIndex`, the parameter after it. The confirmation sends it
    // back as `AnimationCounter`, which is how the client tells one use of an
    // ability from the next.
    int32_t animation_index = 0;
    // Where the player aimed, from `TargetTransforms`. Centimetres in world
    // space, and the ground rather than the target: a cast aimed at a goblin
    // standing at z 15957.9 carries z 15810.5, a metre and a half lower.
    //
    // Absent for an ability that sends no transform, which is most of them --
    // Sprint and Blink put 291 bits on the wire where Magma Field puts 883.
    bool has_location = false;
    double x = 0, y = 0, z = 0;
    // `bPvPForceFlag` (`GameSystemsPlugin_parameters.hpp:51203`, 1-bit bool with no written bit):
    // true when the client triggered this ability with PvP force-flag active, avoiding ch14/ch3 races.
    bool pvp_force_flag = false;
    // `Targets` (`TArray<UPrimitiveComponent*>`): mouseover / raid-frame / UI
    // target primitives carried directly by `ServerTriggerAbility`
    // (GameSystemsPlugin_parameters.hpp:51204).
    std::vector<FIntrepidNetworkGUID> targets;
};

class AbilityTriggerCodec {
public:
    // Where the three captured triggers carry the record id, counted from
    // the first bit of the block payload.
    static constexpr size_t kMeasuredGuidOffset = 21;

    // `known` decides whether a record id is one this character may use.
    template <typename Known>
    static std::optional<AbilityTrigger> decode(const uint8_t* data, size_t data_len, size_t payload_start,
                                                size_t payload_bits, Known&& known) {
        if (payload_bits < 64) return std::nullopt;
        const size_t last = payload_bits - 64;
        if (kMeasuredGuidOffset <= last)
            if (auto found = at(data, data_len, payload_start, kMeasuredGuidOffset,
                                payload_bits, known)) return found;
        for (size_t offset = 0; offset <= last; ++offset) {
            if (offset == kMeasuredGuidOffset) continue;
            if (auto found = at(data, data_len, payload_start, offset, payload_bits, known))
                return found;
        }
        return std::nullopt;
    }

private:
    template <typename Known>
    static std::optional<AbilityTrigger> at(const uint8_t* data, size_t data_len, size_t payload_start,
                                            size_t offset, size_t payload_bits, Known& known) {
        size_t position = payload_start + offset;
        const uint64_t candidate = ue5::read_bits(data, data_len, position, 64);
        if (!candidate || !known(candidate)) return std::nullopt;
        // `ClientInstanceId` and `AnimationIndex` are the two parameters
        // after the record id, and each sits behind the bit that says it was
        // written (docs/rpc-parameter-wire.md). Reading them without that bit
        // was off by one and produced only odd numbers: three captured
        // triggers read 3, 5 and 7 where the client had sent 1, 2 and 3, and
        // `AnimationIndex` -- which the client had left at its default --
        // came out as 4. The rule could not be applied while the block header
        // was unsolved, because the scan that found the record id could not
        // say whether the bit before it was a written-bit or a stray
        // (docs/subobject-block-header.md).
        //
        // Only what the payload actually contains is read: a trigger that
        // stops short is still a trigger, and reading past its end returns
        // whatever follows in the packet -- which was echoed straight back to
        // the client as an `AnimationCounter` of 0xFF800000.
        const auto tail = payload_start + payload_bits;
        const auto parameter = [&](int32_t& into) {
            if (position >= tail) return;
            const bool written = ue5::read_bits(data, data_len, position, 1) != 0;
            if (!written) return;                 // left at its default
            if (position + 32 > tail) return;
            into = static_cast<int32_t>(ue5::read_bits(data, data_len, position, 32));
        };
        AbilityTrigger found{candidate, offset, 0, 0};
        parameter(found.client_instance_id);
        parameter(found.animation_index);
        read_targets(data, data_len, position, tail, found);
        aim_at(data, data_len, payload_start, payload_bits, found);
        return found;
    }

    static void read_targets(const uint8_t* data, size_t data_len,
                             size_t position, size_t tail, AbilityTrigger& into);

    // Where the player aimed, out of `TargetTransforms`.
    //
    // An `FTransform` in UE5 is ten doubles -- a rotation quaternion, a
    // translation and a scale -- and the client writes them whole rather than
    // quantized. Which bit they start at depends on every parameter in front
    // of them, and two of those are arrays, so the offset is not a constant
    // to be measured once.
    //
    // The scale is. Every trigger measured carries (1.0, 1.0, 1.0), and three
    // doubles of exactly one are a 192-bit pattern that nothing else in a
    // payload this size matches. So the transform is found by its own tail
    // and the translation read from the 192 bits in front of it -- the same
    // move the record id above makes, for the same reason.
    //
    // Two casts of Magma Field, seconds apart, came out at (-782483.8,
    // 619096.8, 15812.3) and (-782335.5, 619095.8, 15810.5); the second was
    // aimed at a goblin standing at (-782303.9, 619104.5, 15957.9). Ground,
    // under where the player pointed, whether or not anything was targeted.
    static void aim_at(const uint8_t* data, size_t data_len, size_t payload_start,
                       size_t payload_bits, AbilityTrigger& into);

    static double as_double(const uint8_t* data, size_t data_len, size_t& position);
};
}
