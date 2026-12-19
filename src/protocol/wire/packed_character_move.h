#pragma once
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>

namespace aoc::wire {
struct PackedCharacterMove {
    uint32_t timestamp_bits = 0;
    std::array<double, 3> location{}; // world centimeters, not scaled integers
    // Where the character is looking, which is the direction a melee swing
    // sweeps. This is `ControlRotation`, the aim rather than the mesh, and it
    // travels as UE's compressed short: a flag bit per axis and, when set, the
    // angle as `degrees * 65536 / 360`. Pitch, yaw, roll in that order; only
    // the yaw matters on the ground.
    //
    // `has_yaw` records the encoded nonzero flag, not a delta-presence flag.
    // An omitted axis decodes to zero: native protocol-ref clears the yaw word
    // and protocol-ref writes it back unconditionally. Consumers must accept
    // yaw_deg even when has_yaw is false (docs/character-position-persistence.md).
    double yaw_deg = 0;
    bool has_yaw = false;
    // The same rotation's pitch, the same compressed short, as degrees in
    // (-180, 180]: UE stores a look down as a pitch near 360. Read only for
    // the `[World]` line (net/world_view.h); no rule here depends on it.
    double pitch_deg = 0;
    bool has_pitch = false;
    uint8_t movement_mode = 0;
    // The move's Acceleration, cm/s^2 (scale 10; serializer protocol-ref, docs/character-position-persistence.md). On
    // the ground it is the input direction times 8192 and zero when the player lets go, which the client sends in
    // the same move as the zero input below (docs/mounts.md:432: "acceleration magnitude 8192" with W held).
    // Zero while the player holds no movement key, whatever the character drifts (`has_move_input`).
    std::array<double, 3> acceleration{};
    // The four AoC input bits after the move's tail: FPlayerMovementInput::NetSerialize, the same four bits as
    // CurrentMovementInput (handle 67) -- bit 0 X > 0, bit 1 X < 0, bit 2 Y > 0, bit 3 Y < 0
    // (protocol notes). Bit 0 is "forward", the value h67 carries for a body that walks.
    // A driven vehicle's turn is not in the move's rotation (that is the camera's) but in these (docs/caravans-driving.md 6.2); `kMoveInput*` below names the bits.
    uint8_t input = 0;
    // A move on a movement base -- a ship's or a boat's deck -- carries its
    // location relative to that base, not in world space. Only
    // `read_based_character_move` returns one; the base is the object the
    // client stands on, an FIntrepidNetworkGUID (object id, server id,
    // randomizer: 128 bits, no package-map index), and the bone name it may
    // add. Retail's Corsair deck: base (0x87716ec2b3c5a55c, 21, 0x2e5d9969),
    // no bone, location (940.7, -153.6, 441.0) (Sports Fishing - Bucktail
    // Lure, 1642 of 1793 moves); this server's Rowboat, live 2026-10-03:
    // base (0x1b81b50, 60, 0x9ce0086d), bone "Root" (4339 of 4506 moves).
    bool based = false;
    uint64_t base_object = 0;
    uint32_t base_server = 0, base_randomizer = 0;
    // Unexported default subobject MovementBase (`ObjectId == 1, ServerId == 0, Randomizer == 0`,
    // `UPackageMapClient::InternalLoadObject` in `protocol notes,174-292`;
    // `docs/guilds.md:510-511`): `base_object`/`base_server`/`base_randomizer` hold the resolved
    // outer actor GUID, `base_inline` is true, and `base_subobject` preserves the known default-subobject path.
    // `base_cylinder` remains the CollisionCylinder check used by creature movement bases.
    enum class BaseSubobject : uint8_t { Unknown, CollisionCylinder, CharacterMesh0, WaterShapeComponent, SmHull, SmWheel, SmRudder };
    bool base_inline = false;
    bool base_cylinder = false;
    BaseSubobject base_subobject = BaseSubobject::Unknown;
    bool has_base_bone = false;
    // The bone is "Root" with number 0 on a boat or land wagon's mesh, or "Hull" with number 0 on a water raft's mesh
    // (docs/caravans-driving.md:409); any other bone is only skipped.
    bool base_bone_root = false;
    bool base_bone_hull = false;
    // A based move the server put in the world: a ship's deck (GameServer::deck_move, boats.inl). `location` is then the
    // world place and `based` is clear; the base fields above stay, `deck_location` is the place on the deck the client
    // sent (relative to the base, clamped), and `deck_ship_yaw_deg` its base's world yaw, including a climb spline's local yaw.
    bool on_deck = false;
    std::array<double, 3> deck_location{};
    double deck_ship_yaw_deg = 0;
    double deck_base_pitch_deg = 0; // server-derived spline pitch; not a client wire field
};
// Whether the player is pressing to move: any input acceleration at all.
inline bool has_move_input(const PackedCharacterMove& move) {
    return move.acceleration[0] != 0.0 || move.acceleration[1] != 0.0 || move.acceleration[2] != 0.0;
}
// FPlayerMovementInput's bits: forward and backward along the vehicle's X, right and left along its Y.
inline constexpr uint8_t kMoveInputForward = 1u << 0, kMoveInputBackward = 1u << 1, kMoveInputRight = 1u << 2,
                         kMoveInputLeft = 1u << 3;
namespace move_detail {
// CL439850 only. See docs/character-position-persistence.md for serializer
// addresses and captured fixtures. Reject an unsupported form atomically.
struct Reader {
    const uint8_t* data;
    size_t pos = 0, end;
    bool ok = true;
    uint64_t bits(unsigned n) {
        if (!ok || n > 64 || pos > end || n > end - pos) { ok = false; return 0; }
        if (n == 0) return 0;
        uint64_t v = 0;
        size_t byte_pos = pos >> 3;
        unsigned bit_off = static_cast<unsigned>(pos & 7);
        unsigned done = 0;
        while (done < n) {
            const unsigned avail = 8u - bit_off;
            const unsigned take = (n - done) < avail ? (n - done) : avail;
            const uint64_t chunk = (static_cast<uint64_t>(data[byte_pos]) >> bit_off) & ((uint64_t{1} << take) - 1u);
            v |= chunk << done;
            done += take;
            bit_off = 0;
            ++byte_pos;
        }
        pos += n;
        return v;
    }
    uint32_t packed() {
        uint32_t v = 0;
        for (unsigned shift = 0; shift < 35; shift += 7) {
            const auto b = bits(8);
            if (!ok || (shift == 28 && (b >> 1) > 15)) { ok = false; return 0; }
            v |= uint32_t(b >> 1) << shift;
            if (!(b & 1)) return v;
        }
        ok = false; return 0;
    }
    uint32_t bounded(uint32_t max) {
        uint32_t v = 0;
        for (uint32_t mask = 1; v + mask < max; mask <<= 1)
            if (bits(1)) v |= mask;
        return v;
    }
    bool vector(unsigned scale, std::array<double, 3>& out) {
        // Modern packed vector: seven-bit header = scaled flag + signed
        // component width. Unlike the old format, there is no offset bias.
        const auto header = bits(7);
        const unsigned width = header & 63;
        // Raw float/double fallbacks and very large coordinates are outside
        // the observed local-world form; do not reinterpret their bytes.
        if (!width || width > 40) return false;
        for (auto& value : out) {
            const auto raw = bits(width);
            const int64_t sign = int64_t{1} << (width - 1);
            value = (int64_t(raw ^ sign) - sign) / double(header & 64 ? scale : 1);
        }
        return ok;
    }
    // An FName as UPackageMap::StaticSerializeName writes it: [bHardcoded] and
    // a packed index, or the FString ([int32 length], UTF-8 bytes with their
    // terminator, or -length UTF-16 units) and [int32 number]. Skipped; `root`
    // and `hull` say whether it was "Root" or "Hull" with number 0.
    bool name(bool* root = nullptr, bool* hull = nullptr) {
        if (root) *root = false;
        if (hull) *hull = false;
        if (bits(1)) { packed(); return ok; }
        const auto length = int32_t(uint32_t(bits(32)));
        if (!ok || length > 1024 || length < -1024) return false;
        const auto units = length >= 0 ? size_t(length) : size_t(-int64_t(length)) * 2;
        static constexpr char kRoot[] = "Root";   // with its terminator: 5 bytes
        static constexpr char kHull[] = "Hull";   // with its terminator: 5 bytes
        bool is_root = length == int32_t(sizeof(kRoot));
        bool is_hull = length == int32_t(sizeof(kHull));
        for (size_t i = 0; i < units && ok; ++i) {
            const auto byte = bits(8);
            if (is_root && byte != uint8_t(kRoot[i])) is_root = false;
            if (is_hull && byte != uint8_t(kHull[i])) is_hull = false;
        }
        const auto number = bits(32); // the name's number
        if (root) *root = ok && is_root && number == 0;
        if (hull) *hull = ok && is_hull && number == 0;
        return ok;
    }
    bool skip_fstring(PackedCharacterMove::BaseSubobject* subobject = nullptr) {
        using Subobject = PackedCharacterMove::BaseSubobject;
        if (subobject) *subobject = Subobject::Unknown;
        const int32_t raw_len = int32_t(uint32_t(bits(32)));
        if (!ok) return false;
        if (raw_len == 0) return true;
        static constexpr char kCyl[] = "CollisionCylinder";
        static constexpr char kMesh[] = "CharacterMesh0";
        static constexpr char kWater[] = "WaterShapeComponent";
        static constexpr char kSmHull[] = "SM_Hull";
        static constexpr char kSmWheel[] = "SM_Wheel";
        static constexpr char kSmRudder[] = "SM_Rudder";
        const int64_t count = raw_len < 0 ? -int64_t(raw_len) : raw_len;
        const unsigned width = raw_len < 0 ? 16 : 8;
        if (count > 1024 || pos > end || uint64_t(count) * width > end - pos) { ok = false; return false; }
        const char* expected = nullptr;
        Subobject kind = Subobject::Unknown;
        if (count == int64_t(sizeof(kCyl))) { expected = kCyl; kind = Subobject::CollisionCylinder; }
        else if (count == int64_t(sizeof(kMesh))) { expected = kMesh; kind = Subobject::CharacterMesh0; }
        else if (count == int64_t(sizeof(kWater))) { expected = kWater; kind = Subobject::WaterShapeComponent; }
        else if (count == int64_t(sizeof(kSmHull))) { expected = kSmHull; kind = Subobject::SmHull; }
        else if (count == int64_t(sizeof(kSmWheel))) { expected = kSmWheel; kind = Subobject::SmWheel; }
        else if (count == int64_t(sizeof(kSmRudder))) { expected = kSmRudder; kind = Subobject::SmRudder; }
        // UObject path lookup uses FNames, whose ASCII spelling is case-insensitive.
        const auto fold = [](uint16_t ch) { return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch; };
        bool match = subobject && expected;
        for (int64_t i = 0; i < count && ok; ++i) {
            const auto ch = uint16_t(bits(width));
            if (match && fold(ch) != fold(uint8_t(expected[i]))) match = false;
        }
        if (subobject && ok && match) *subobject = kind;
        return ok;
    }
    // UPackageMapClient::InternalLoadObject (protocol notes,174-292):
    // ObjectId == 1 && ServerId == 0 && Randomizer == 0 carries uint8 ExportFlags and, when
    // ExportFlags & 1 (bHasPath), the outer FIntrepidNetworkGUID, FString PathName, and
    // optional uint32 NetworkChecksum (ExportFlags & 4).
    bool net_guid(uint64_t& obj, uint32_t& srv, uint32_t& rnd,
                  bool* was_inline = nullptr, PackedCharacterMove::BaseSubobject* subobject = nullptr, unsigned depth = 0) {
        if (depth > 4) { ok = false; return false; }
        if (was_inline) *was_inline = false;
        if (subobject) *subobject = PackedCharacterMove::BaseSubobject::Unknown;
        obj = bits(64);
        srv = uint32_t(bits(32));
        rnd = uint32_t(bits(32));
        if (!ok) return false;
        if (obj == 1 && srv == 0 && rnd == 0) {
            if (was_inline) *was_inline = true;
            const uint8_t export_flags = uint8_t(bits(8));
            if (!ok) return false;
            if (export_flags & 1u) {
                if (!net_guid(obj, srv, rnd, nullptr, nullptr, depth + 1)) return false;
                if (!skip_fstring(depth == 0 ? subobject : nullptr)) return false;
                if (export_flags & 4u) (void)bits(32);
            }
        }
        return ok;
    }
    // `allow_base`: a move on a movement base is read (its location relative
    // to the base) instead of refused.
    bool move(PackedCharacterMove& out, bool allow_base = false) {
        out = {};
        out.timestamp_bits = uint32_t(bits(32));
        float timestamp;
        std::memcpy(&timestamp, &out.timestamp_bits, sizeof(timestamp));
        if (!std::isfinite(timestamp) || timestamp <= 0 || timestamp >= 1000000
            || !vector(10, out.acceleration) || !vector(100, out.location)) return false;
        for (int axis = 0; axis < 3; ++axis) {           // control rotation
            if (!bits(1)) continue;
            const auto compressed = bits(16);
            if (axis == 0) {
                const double pitch = double(compressed) * 360.0 / 65536.0;
                out.pitch_deg = pitch > 180.0 ? pitch - 360.0 : pitch;
                out.has_pitch = true;
            }
            if (axis == 1) {
                out.yaw_deg = double(compressed) * 360.0 / 65536.0;
                out.has_yaw = true;
            }
        }
        if (bits(1)) bits(8); // compressed flags (default zero)
        // A movement base can make Location relative to a moving object.
        // Without resolving that object, it is unsafe to persist as world space,
        // so only a caller that asks for it (`read_based_character_move`) gets
        // one: the base an FIntrepidNetworkGUID (plain or ObjectId == 1 inline path), then the bone name's FName.
        if (bits(1)) {                                   // base object
            if (!allow_base) return false;
            out.based = true;
            if (!net_guid(out.base_object, out.base_server, out.base_randomizer,
                          &out.base_inline, &out.base_subobject))
                return false;
            out.base_cylinder = out.base_subobject == PackedCharacterMove::BaseSubobject::CollisionCylinder;
        }
        if (bits(1)) {                                   // bone name
            if (!allow_base || !name(&out.base_bone_root, &out.base_bone_hull)) return false;
            out.has_base_bone = true;
        }
        out.movement_mode = bits(1) ? uint8_t(bits(8)) : 1;
        out.input = uint8_t(bits(4)); // AoC directional input signs (protocol-ref), followed by container flags
        return ok;
    }
};
} // namespace move_detail

// Caller must establish an unreliable actor content bunch with no exports,
// GUID list or partial fragments. All nested lengths and the full move tail
// must match; merely recognizing a timestamp/coordinate prefix is insufficient.
//
// `field_bound` is the channel's class net cache size, which decides how many
// bits the field index occupies. The player's own pawn uses 198; a mount is a
// different class with fewer fields, so its moves carry the same
// `ServerMovePacked` index 44 in fewer bits and are rejected outright when
// read with the pawn's bound (docs/mounts.md).
namespace move_detail {
inline std::optional<PackedCharacterMove> read_envelope(const uint8_t* data, size_t bytes, size_t bit_count,
                                                        uint32_t field_bound, bool allow_base) {
    // Pending/old move records inside an unbased step-off can still carry full base headers above 1800 bits.
    constexpr size_t max_bits = 3200;
    if (!data || bit_count > bytes * 8 || bit_count < 100 || bit_count > max_bits)
        return std::nullopt;
    Reader r{data, 0, bit_count};
    if (r.bits(2) != 2) return std::nullopt; // actor, no RepLayout
    const auto content_bits = r.packed();
    if (!r.ok || content_bits != bit_count - r.pos || r.bounded(field_bound) != 44)
        return std::nullopt; // ServerMovePacked live cache index
    const auto parameter_bits = r.packed();
    if (!r.ok || parameter_bits != bit_count - r.pos || r.bits(1) != 1)
        return std::nullopt;
    const auto packed_bits = r.packed();
    if (!r.ok || packed_bits != bit_count - r.pos) return std::nullopt;
    PackedCharacterMove newest, ignored;
    if (!r.move(newest, allow_base)) return std::nullopt;
    if (r.bits(1)) { // pending move; the newest record is always first
        r.bits(1); // dual hybrid root motion
        if (!r.move(ignored, true)) return std::nullopt;
    }
    if (r.bits(1) && !r.move(ignored, true)) return std::nullopt; // old move
    r.bits(1); // disable combined scoped move
    if (!r.ok || r.pos != bit_count) return std::nullopt;
    return newest;
}
} // namespace move_detail

inline std::optional<PackedCharacterMove> read_packed_character_move(
        const uint8_t* data, size_t bytes, size_t bit_count, uint32_t field_bound = 198) {
    return move_detail::read_envelope(data, bytes, bit_count, field_bound, false);
}

// A move on a movement base -- walking on a ship's or a boat's deck -- which
// `read_packed_character_move` refuses: the same envelope, checked to the last
// bit the same way, and returned only when its newest record names a base.
// Its location is relative to that base, so it is never where the player is
// as it stands; what it does say is whether the player presses to move
// (`has_move_input`), which is all `IsMoving` asks (docs/sport-fishing.md 7.6).
// The server puts it in the world, and answers it, only when it knows the
// base: a lift's platform (`ride_elevator`) or a ship's part (`ride_deck`).
inline std::optional<PackedCharacterMove> read_based_character_move(
        const uint8_t* data, size_t bytes, size_t bit_count, uint32_t field_bound = 198) {
    auto move = move_detail::read_envelope(data, bytes, bit_count, field_bound, true);
    if (!move || !move->based) return std::nullopt;
    return move;
}

// The same move when the sender's class is not known. Every candidate bound is
// checked by the decode itself -- the nested lengths have to match three times
// over and the tail has to land exactly on the last bit -- so a wrong bound is
// rejected rather than guessed past. Measured against two live mount moves,
// bounds from 45 up decode identically to index 44; the pawn's 198 is tried
// first so nothing changes for the channel that already worked.
inline std::optional<PackedCharacterMove> read_packed_character_move_any_class(
        const uint8_t* data, size_t bytes, size_t bit_count) {
    for (const uint32_t bound : {198u, 64u, 48u, 96u, 128u, 256u}) {
        if (auto move = read_packed_character_move(data, bytes, bit_count, bound)) return move;
    }
    return std::nullopt;
}
} // namespace aoc::wire
