#pragma once
// The hit itself, as the retail server sends it (docs/abilities.md).
//
//   AAoCPlayerController::ClientHitConfirmationsReliable(
//       const FSerializedClientHitConfirmations& Hits)
//
// field 171 of the controller's class net cache. Twelve protocol observations put
// 297 of these on the wire and `ClientDisplayFloatingTextWidget` at 149 zero,
// so this is not one way to send a damage number -- it is the way. The client
// draws the number itself out of the `FHitInst`, through
// `UAoCStatsComponent::ApplyHitInst`.
//
// The obvious-looking candidate is not this one.
// `UAoCAbilityComponent::ProxyMulticastHitConfirmation` takes a bare
// `FHitInst` and looks like the message -- but its flags are
//
//     ProxyMulticastHitConfirmation   Net|Native|Event|Protected
//     AbilityDebugDrawCone_Multicast  Net|NetReliable|Native|Event|NetMulticast|...
//
// no direction at all, where every `_Multicast` twin carries `NetMulticast`.
// A client accepts only `NetClient` or `NetMulticast`, so it refuses that one
// by design. Every `_ProxyMulticast` in the component is built the same way --
// the server's internal fan-out, not wire RPCs.
//
// The parameter is two nested arrays:
//
//   FSerializedClientHitConfirmations { TArray<FSerializedClientHitConfirmation> }
//   FSerializedClientHitConfirmation  { TArray<uint8> SerializedData }
//
//   [1 bit]   the parameter's written bit
//   [11 bits] how many confirmations follow
//   per confirmation: [15 bits] its length in BYTES, then that many bytes
//
// THE BLOB, WHOLE
//
// The bytes are not flattened leaves. They are an `FArchive` dump written by
// `FHitInst`'s own `NetSerialize`: full widths, little-endian, byte-aligned
// to the blob's own start until the seven-bit target count at 544 knocks
// the rest one bit out of phase. Everything up to `ImpactNormal` was settled
// first, by a round trip over 328 captured blobs
// (src/protocol/tools/roundtrip_hit_confirmation.py). The rest of the target
// was not, and for a while this codec patched a captured blob rather than
// write bits it could not name.
//
// The rest is named now, by a census rather than a guess: the layout below
// reads every single-target blob in the six capture archives -- 946 of them,
// 932 distinct -- and writing each back from what was read reproduces all
// 946 byte for byte. Offsets are for a target with one stat mod, the usual
// 168-byte blob:
//
//   1063  5 bits         StatMods.Num()       0 on a hit that moves no stat
//   1068  128 bits each  FStatModInst         int64 Guid, float Value,
//                                             float EffectiveValue
//   1196  uint32         Interrupts.Num()     then an int64 ability id each
//   1228  uint32         bAttemptedInterrupt
//   1260  uint8          Flags                EHitFlag
//   1268  5 bits         HitModInsts.Num()    then 192 bits each:
//                                             int64 HitModGuid, 128-bit Owner
//   1273  uint32         unnamed
//   1305  uint32         unnamed
//   1337  7 bits         zero, to the byte
//
// What proves the parts that are not obvious:
//
// - A stat mod is 128 bits, not the 192 the in-memory `FStatModInst` would
//   make it with its `ShieldAbsorbValue` double. The nine 200-byte blobs that
//   carry three stat mods (`0x5429e679bbb30432`, a reaction's heal; one is
//   aoc_tank_ability_rotation_20260203_165606.pcap frame 2194) add up only
//   at 128: 1068 + 3 x 128 + 64 + 8 + 5 + 71 bits is 200 bytes exactly.
// - So the 64 bits after one stat mod are not a shield. In the same tank
//   capture, frames 608 and 4864 carry a count of 1 there, then the id of
//   `Minotaur_Berserker_AxeStrike` (0x5429e74eee3a004b) -- the ability the
//   tank's hit interrupted -- then a bool that is set, and those blobs are 64
//   bits longer. The bool is set on its own on `Mage_ConeOfCold_Hit` and a
//   Slumber hit, which is the shape of `bAttemptedInterrupt`. No capture
//   carries a shield figure anywhere: tank frame 5092, a blow a TempHealth
//   shield took whole, is Value -84.698, EffectiveValue 0.0 and nothing else.
// - The byte after them is `EHitFlag` and reads as exactly that enum: 0 x752,
//   Crit x81, Block x63, Miss x25 (each with no stat mod), Block|ActiveBlock
//   x9, Lethal x8, Crit|Lethal x7, Crit|Block x1. A guard's killing blow on a
//   player (Lance Bulk Pcap Feb 5, packet 328) is Crit|Lethal -- the two bits
//   at 1260 and 1261 this codec could not reproduce while it copied them from
//   a template.
// - All ten distinct guids after the hit-mod count are hit-mod records in
//   effect-reactions.json. One is `bLock` (0x5429e669805d0000), owned by the
//   guarding player, on both hits Guard blocked in "aoc character active
//   BLOCK action mode damage taken" (wire trace frames 502 and 739, 192
//   bytes: one hit mod more than 168).
// - The seven bits at the end are the byte boundary, not a field: blobs with
//   two, four, seven and eight targets end five, one, three and one bits past
//   the same two words, which is what padding to a byte does.
//
// The two words before the padding have no name. Across the census they read
// (1, 0) 481 times, (1, 1) 258 and (0, 0) 207, never (0, 1). A reaction's hit
// is (0, 0) in all 35 -- `General_Guard_Block_Reaction_SelfHit` among them --
// an ability's own hit (1, 0) in 481 of 526 (a creature's blow on a guarding
// player among them), a projectile's (1, 1) in 183 of 185, and an effect's
// splits between (1, 1) and (0, 0). They are `bPredictedOnAutonomous` and
// `bPredictedOnSimulated`, in that order: the client logs both for every
// confirmation it receives ("Client hit confirmation", AOC.log with ability
// logging on), and ours, sent (1, 0), log true and false. A confirmation is
// handled by its Instigator's ability component (client protocol-ref), which
// skips the hit's impact when it already ran the hit itself -- its owner
// autonomous and the first word set, or simulated and the second
// (protocol-ref, protocol-ref). The fields keep their old names; written as
// retail writes them for the kind of hit this server declares: (1, 0) for
// an ability's hit -- projectiles and the Weapon_Book bolt included, though
// retail's projectile hits are (1, 1) (`send_hit_confirmation` names the
// ability, not the projectile) -- (0, 0) for Guard's reaction self-hit, and
// (0, 0) for a pet's hit no client ran (`GameServer::pet_hit_records`).
//
// The captured blob in `captured_hit_confirmation.h` stays: the codec is held
// to it byte for byte, and its `ImpactNormal` is the one a confirmation goes
// out with when the caller has none.
//
// WHAT IS NOT IN HERE, AND MUST NOT BE ADDED BACK
//
// `DelayTime`. It was the whole reason to prefer a hit confirmation over a
// plain damage number -- the field that would let the client put the impact on
// its own animation clock. It is not on the wire: bit 256 carries only 0 and 1
// across 329 blobs, which is a bool and not a float, and `Instigator` starts
// 32 bits later, where a written `DelayTime` would have pushed it to 320. The
// server has to time the impact itself, which `drain_pending_hits` already does
// off the montage's own notifies.
//
// `ShieldAbsorbValue`. It was written at 1196 as a double until the census
// above, but bit 1196 is the interrupt count: a figure such as 37.6, whose
// low word is 0xCCCCCCCD, says the hit interrupted three billion abilities
// and sends the client reading far past the blob's end (read off the
// layout, not seen live). Retail reports an absorb only through
// `EffectiveValue`.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/captured_hit_confirmation.h"
#include "protocol/emit/intrepid_netguid.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <vector>

namespace aoc::protocol::emit {

// `EHitFlag`, the target's `Flags` byte (client type layout). A
// block the target's own chance rolled is `kHitBlock`; the two hits Guard
// blocked in the damage-taken capture are `kHitBlock | kHitActiveBlock`.
inline constexpr uint8_t kHitCrit        = 0x01;
inline constexpr uint8_t kHitLethal      = 0x02;
inline constexpr uint8_t kHitBlock       = 0x04;
inline constexpr uint8_t kHitMiss        = 0x08;
inline constexpr uint8_t kHitReflect     = 0x10;
inline constexpr uint8_t kHitRedirect    = 0x20;
inline constexpr uint8_t kHitActiveBlock = 0x40;

// One stat the hit changed. Damage is negative: `GlobalMod` in the game's own
// `DamageMod` is a flat -1.0 because a hit is a stat modifier.
//
// Three fields, where the in-memory `FStatModInst` has five: `ArrayStatGuid`
// and `ShieldAbsorbValue` are not on the wire. A shield that ate the blow
// says so in `effective`, the way retail's tank frame 5092 does.
struct HitStatMod {
    uint64_t record = 0;       // the damage record's GUID
    float value = 0;           // what it did, negative for damage
    float effective = 0;       // what the target actually lost
};

// `FHitModInst`: a hit mod that applied to this target, and the actor whose
// effect carried it. Guard's `bLock` names the guarding player.
struct HitMod {
    uint64_t record = 0;              // HitModGuid, the hit-mod record
    FIntrepidNetworkGUID owner;
};

struct HitTarget {
    FIntrepidNetworkGUID component;   // the primitive that was hit, its capsule
    double x_cm = 0, y_cm = 0, z_cm = 0;   // where, in world centimetres
    // `ImpactNormal`. Unset, the template's unit vector goes out, as it
    // always has: nothing this server knows produces a better one. Retail
    // sends a zero vector on 58 of the 946 single-target hits (59 counting
    // one with a -0.0 in it), so zero is something the client takes, but
    // which hits get one is not worked out.
    std::optional<std::array<double, 3>> normal;
    // Up to 10, and none at all for a hit that moves no stat: a count of
    // zero and nothing after it, 152 bytes to the usual 168. Every
    // `Weapon_Book_Hit_N` arrives that way, its damage riding the split hit
    // in the same packet (docs/abilities.md, "The book's bolt").
    std::vector<HitStatMod> stat_mods;
    std::vector<uint64_t> interrupts; // the abilities the hit interrupted
    bool attempted_interrupt = false; // bAttemptedInterrupt
    uint8_t flags = 0;                // EHitFlag, the kHit* above
    std::vector<HitMod> hit_mods;     // up to 10
};

struct HitInstance {
    uint64_t instance = 0;            // unique per hit
    uint64_t hit_record = 0;          // the FAbilityHitRecordBase this came from
    uint64_t source_type = 0;         // the ability's design type
    uint64_t source_record = 0;       // the ability
    bool pvp_force = false;
    FIntrepidNetworkGUID instigator;  // who swung
    FIntrepidNetworkGUID source;      // what it came from, usually the same
    HitTarget target;                 // first admitted target; existing callers keep this field
    // The two unnamed words at the end of the blob (see the top of this
    // file). The defaults are the template's, and an ability's own hit's:
    // set, clear. A reaction's hit clears both.
    bool unnamed_first = true;
    bool unnamed_second = false;
    // The same FHitInst's remaining entries, in native order. Repeated
    // components remain separate (redirect shares can name the same Tank).
    // Prediction words follow the LAST entry once. RedirectOwner is runtime
    // state only: native target serializer1463E1DA0..1463E2E35 omits +B8.
    std::vector<HitTarget> additional_targets;
};

class HitConfirmationCodec {
public:
    // AAoCPlayerController::ClientHitConfirmationsReliable. The unreliable
    // twin at 170 is sent zero times in the captures of a player's own hits
    // against 297 for this one; it is what a *third party* is sent -- every
    // player within ThirdPartyHitDistance (1500 cm) of a guard's blow on a
    // creature, Lance Feb 7 "Guard soldier FRIENDLY aggro" packets 380, 956
    // and 1110 -- with the same blob (docs/creature-ai.md, "Guards").
    static constexpr uint32_t kFieldIndex = 171;
    static constexpr uint32_t kUnreliableFieldIndex = 170;
    static constexpr size_t kMaxConfirmations = 2047;   // the 11-bit count
    // Installed CL439850 serializer1463D6180 cmp28h;1463D6070 cmp0Ah;
    //1463E2D2E cmp0Ah. Counts use7/5/5 bits but native caps40/10/10.
    // docs/abilities.md, "Multiple targets and redirect confirmations".
    static constexpr size_t kMaxTargets = 40;
    static constexpr size_t kMaxStatMods = 10;
    static constexpr size_t kMaxHitMods = 10;

    // An instance id shaped the way retail shapes one. Across 319 captured
    // confirmations the top sixteen bits are 0x5429 every single time -- the
    // same id space the game's own design GUIDs live in -- and the top
    // thirty-two take only three values that creep upwards, the way a coarse
    // clock does. The bottom thirty-two are what varies: 316 distinct values
    // in 319 hits.
    //
    // A bare counter is not that. Sent as 1, 2, 3 it has a zero upper half
    // and lands outside every id the client has ever been handed.
    static constexpr uint64_t kInstanceSpace = 0x5429e98200000000ULL;
    static uint64_t instance_id(uint32_t counter) { return kInstanceSpace | counter; }

    // Existing callers supply one first target. Further FHitTargetInsts
    // follow its hit mods, with prediction words once after the final one.
    // wire fixture cb283618 Tank corpus: all32 multi-target blobs fully parsed,
    // including frame407 IncitingStrikes (two targets) pinned in the test.
    static constexpr unsigned kTargets = 1;

    // Bit offsets into the blob, where they are fixed: where the template's
    // normal is read from (`captured_normal`), and where the byte-identity
    // test finds a field without decoding the blob. `bytes_of` and `decode`
    // go field by field and need none of them; every field's offset is in
    // src/protocol/tools/decode_hit_confirmation.py. From `kStatModCount` on
    // a field's place depends on the counts before it; the two `kStatMod*`
    // after it are the first stat mod's.
    static constexpr size_t kInstGuid = 0;
    static constexpr size_t kTargetCount = 544;      // seven bits: the phase break
    static constexpr size_t kImpactLocation = 679;   // three doubles
    static constexpr size_t kImpactNormal = 871;     // three doubles
    static constexpr size_t kStatModCount = 1063;    // five bits
    static constexpr size_t kStatModGuid = 1068;
    static constexpr size_t kStatModValue = 1132;

    /// A hit that only launches a projectile -- a recursion's gate such as
    /// `Mage_Frostbolt_Shard_SpawnProj` -- as retail confirms one: no stat mod
    /// (152 bytes), the actor it leaves from as `Source` where an ability's
    /// own hit names the caster, and both unnamed words clear. Retail sends
    /// it beside the parent's damage hit, under the parent's source records
    /// (aoc_mage_ability_rotation_frostbolt_shatter_proc.pcap, packet 177,
    /// blob 1; docs/fix-patterns.md P79).
    ///
    /// `Source` is the struck creature's actor guid, the one its own attacks
    /// name as `Instigator` (npc_attacks.inl) -- retail's blob 1 carries the
    /// bear's 0xbd0fe there, the same guid its attacks on the player do
    /// (packets 132, 224). Its capsule's guid resolves to a component, and
    /// the client took it as no origin at all: "GetTransform(): Failed to
    /// find origin location. EAbilitySystemOrigin::Source, ... Source ,"
    /// then "SpawnProjectile(): Failed to find spawn transform" (Bard round
    /// 16, AOC.log 15:16:12).
    template <class Creature>
    static HitInstance launch(HitInstance hit, const Creature& struck) {
        hit.source = {struck.actor_guid, struck.server_id, struck.randomizer};
        hit.target.stat_mods.clear();
        hit.additional_targets.clear();
        hit.unnamed_first = false;
        hit.unnamed_second = false;
        return hit;
    }

    /// The whole parameter: every confirmation, framed.
    static BunchWriter batch(const std::vector<HitInstance>& hits) {
        if (hits.empty() || hits.size() > kMaxConfirmations)
            throw std::invalid_argument("A hit confirmation batch holds one to 2047 hits");
        BunchWriter out;
        out.write_bit(1);                                   // Hits is written
        out.write_bits(hits.size(), 11);
        for (const auto& hit : hits) {
            const auto blob = bytes_of(hit);
            out.write_bits(blob.size(), 15);                // the length, in bytes
            for (const auto byte : blob) out.write_uint8(byte);
        }
        return out;
    }

    /// One blob, as the wire carries it. Its length follows from the counts:
    /// 168 bytes with one stat mod, 152 with none, 16 more for each further
    /// stat mod, 8 for each interrupt and 24 for each hit mod.
    static std::vector<uint8_t> bytes_of(const HitInstance& hit) {
        if (hit.additional_targets.size() >= kMaxTargets)
            throw std::invalid_argument("A hit confirmation carries at most 40 targets");
        BunchWriter out(256);
        out.write_uint64(hit.instance);
        out.write_uint64(hit.hit_record);
        out.write_uint64(hit.source_type);
        out.write_uint64(hit.source_record);
        out.write_uint32(hit.pvp_force ? 1u : 0u);
        write_intrepid_guid(out, hit.instigator);
        write_intrepid_guid(out, hit.source);
        out.write_bits(kTargets + hit.additional_targets.size(), 7);
        const auto write_target = [&](const HitTarget& target) {
            if (target.stat_mods.size() > kMaxStatMods)
                throw std::invalid_argument("A hit target carries at most 10 stat mods");
            if (target.hit_mods.size() > kMaxHitMods)
                throw std::invalid_argument("A hit target carries at most 10 hit mods");
            write_intrepid_guid(out, target.component);
            out.write_double(target.x_cm);
            out.write_double(target.y_cm);
            out.write_double(target.z_cm);
            for (const double axis : target.normal ? *target.normal : captured_normal())
                out.write_double(axis);
            out.write_bits(target.stat_mods.size(), 5);
            for (const auto& mod : target.stat_mods) {
                out.write_uint64(mod.record);
                out.write_float(mod.value);
                out.write_float(mod.effective);
            }
            out.write_uint32(static_cast<uint32_t>(target.interrupts.size()));
            for (const auto ability : target.interrupts) out.write_uint64(ability);
            out.write_uint32(target.attempted_interrupt ? 1u : 0u);
            out.write_uint8(target.flags);
            out.write_bits(target.hit_mods.size(), 5);
            for (const auto& mod : target.hit_mods) {
                out.write_uint64(mod.record);
                write_intrepid_guid(out, mod.owner);
            }
        };
        write_target(hit.target);
        for (const auto& target : hit.additional_targets) write_target(target);
        out.write_uint32(hit.unnamed_first ? 1u : 0u);
        out.write_uint32(hit.unnamed_second ? 1u : 0u);
        while (out.bit_pos() % 8) out.write_bit(0);         // to the byte
        return {out.data(), out.data() + out.byte_size()};
    }

    /// A blob read back into the fields `bytes_of` writes.
    ///
    /// It refuses what cannot be one -- an out-of-range count, a count that
    /// runs past the end, a set bit or a whole byte after the last field --
    /// so a blob that decodes and writes back identically has been accounted
    /// for bit by bit.
    static HitInstance decode(const uint8_t* blob, size_t bytes) {
        Reader in{blob, bytes * 8};
        HitInstance hit;
        hit.instance      = in.bits(64);
        hit.hit_record    = in.bits(64);
        hit.source_type   = in.bits(64);
        hit.source_record = in.bits(64);
        hit.pvp_force     = in.bits(32) != 0;
        hit.instigator    = in.guid();
        hit.source        = in.guid();
        const auto count = in.bits(7);
        if (count < kTargets || count > kMaxTargets)
            throw std::invalid_argument("A hit confirmation needs one to 40 targets");
        const auto read_target = [&]() {
            HitTarget target;
            target.component = in.guid();
            target.x_cm = in.real();
            target.y_cm = in.real();
            target.z_cm = in.real();
            std::array<double, 3> normal{};
            for (auto& axis : normal) axis = in.real();
            target.normal = normal;
            const auto stat_mods = in.bits(5);
            if (stat_mods > kMaxStatMods)
                throw std::invalid_argument("A hit target carries at most 10 stat mods");
            for (auto left = stat_mods; left > 0; --left) {
                HitStatMod mod;
                mod.record    = in.bits(64);
                mod.value     = in.single();
                mod.effective = in.single();
                target.stat_mods.push_back(mod);
            }
            const auto interrupts = in.bits(32);
            if (interrupts > in.left() / 64)
                throw std::invalid_argument("A hit confirmation's interrupt count runs past its end");
            for (uint64_t index = 0; index < interrupts; ++index)
                target.interrupts.push_back(in.bits(64));
            target.attempted_interrupt = in.bits(32) != 0;
            target.flags = static_cast<uint8_t>(in.bits(8));
            const auto hit_mods = in.bits(5);
            if (hit_mods > kMaxHitMods)
                throw std::invalid_argument("A hit target carries at most 10 hit mods");
            for (auto left = hit_mods; left > 0; --left) {
                HitMod mod;
                mod.record = in.bits(64);
                mod.owner  = in.guid();
                target.hit_mods.push_back(mod);
            }
            return target;
        };
        hit.target = read_target();
        hit.additional_targets.reserve(static_cast<size_t>(count - kTargets));
        for (auto left = count - kTargets; left > 0; --left) hit.additional_targets.push_back(read_target());
        hit.unnamed_first  = in.bits(32) != 0;
        hit.unnamed_second = in.bits(32) != 0;
        if (in.left() >= 8 || in.bits(in.left()) != 0)
            throw std::invalid_argument("A hit confirmation has bits past its last field");
        return hit;
    }

    /// The template's own values, read back.
    ///
    /// For a caller that wants to change only some of them and leave the rest
    /// as retail wrote them -- which is how you tell a bad record id from a
    /// bad object reference without guessing which it is. The record ids in
    /// here came out of the same design data this client build loaded, so it
    /// can resolve them; the object guids point at a world that is gone, so it
    /// cannot.
    static HitInstance captured() {
        return decode(kCapturedHitConfirmation, kCapturedHitConfirmationBytes);
    }

private:
    /// The template's unit normal, (-0.37776, -0.031108, -0.925381).
    static std::array<double, 3> captured_normal() {
        Reader in{kCapturedHitConfirmation, kCapturedHitConfirmationBytes * 8, kImpactNormal};
        std::array<double, 3> normal{};
        for (auto& axis : normal) axis = in.real();
        return normal;
    }

    /// LSB-first, refusing to read past the end rather than inventing zeros.
    struct Reader {
        const uint8_t* data;
        size_t size_bits;
        size_t position = 0;

        size_t left() const { return size_bits - position; }
        uint64_t bits(size_t width) {
            if (width > left()) throw std::invalid_argument("A hit confirmation ends mid-field");
            uint64_t value = 0;
            for (size_t index = 0; index < width; ++index, ++position)
                if ((data[position >> 3] >> (position & 7)) & 1) value |= uint64_t(1) << index;
            return value;
        }
        FIntrepidNetworkGUID guid() {
            FIntrepidNetworkGUID value;
            value.ObjectId   = bits(64);
            value.ServerId   = static_cast<uint32_t>(bits(32));
            value.Randomizer = static_cast<uint32_t>(bits(32));
            return value;
        }
        float single() {
            const auto raw = static_cast<uint32_t>(bits(32));
            float value = 0; std::memcpy(&value, &raw, sizeof value); return value;
        }
        double real() {
            const uint64_t raw = bits(64);
            double value = 0; std::memcpy(&value, &raw, sizeof value); return value;
        }
    };

};
}
