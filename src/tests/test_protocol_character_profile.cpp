// CharacterProfile pins: default values, field types, and downstream builder invariants.
#include "protocol/character_profile.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <utility>

using aoc::protocol::CharacterProfile;
using aoc::protocol::emit::BunchWriter;

int main() {
    // 1. Default constructor sets all identity and metadata fields to zero/empty
    CharacterProfile def;
    assert(def.name.empty());
    assert(def.name == "");
    assert(def.name.length() == 0);
    assert(def.archetype_id == 0ULL);
    assert(def.race_id == 0ULL);
    assert(def.gender_id == 0ULL);
    assert(def.actor_netguid_hint == 0U);

    // 2. Default spawn transform vectors are at the world origin (0, 0, 0)
    assert(def.spawn_location.x == 0.0f);
    assert(def.spawn_location.y == 0.0f);
    assert(def.spawn_location.z == 0.0f);
    assert(def.spawn_rotation.pitch == 0.0f);
    assert(def.spawn_rotation.yaw == 0.0f);
    assert(def.spawn_rotation.roll == 0.0f);

    // 3. Standalone default construction of nested Vec3 and Rot3 structs
    CharacterProfile::Vec3 vec;
    assert(vec.x == 0.0f);
    assert(vec.y == 0.0f);
    assert(vec.z == 0.0f);
    CharacterProfile::Rot3 rot;
    assert(rot.pitch == 0.0f);
    assert(rot.yaw == 0.0f);
    assert(rot.roll == 0.0f);

    // 4. Field sizes match AoC 64-bit ID, 32-bit NetGUID, and 32-bit IEEE float types
    assert(sizeof(def.archetype_id) == 8);
    assert(sizeof(def.race_id) == 8);
    assert(sizeof(def.gender_id) == 8);
    assert(sizeof(def.actor_netguid_hint) == 4);
    assert(sizeof(CharacterProfile::Vec3) == 12);
    assert(sizeof(CharacterProfile::Rot3) == 12);

    // 5. A customized profile, from values cited in comments and captures: what the copy and move checks below carry over
    CharacterProfile prof;
    prof.name = "HATEMOSTTT";                  // cited in character_profile.h:27
    prof.archetype_id = 17749ULL;              // Fighter, cited in xclient_service.h:276
    prof.race_id = 2ULL;                       // Kaelar, cited in xclient_service.h:459
    prof.gender_id = 1ULL;                     // Male, cited in xclient_service.h:452
    prof.spawn_location.x = 100.0f;
    prof.spawn_location.y = -200.5f;
    prof.spawn_location.z = 300.25f;
    prof.spawn_rotation.pitch = 45.0f;
    prof.spawn_rotation.yaw = 90.0f;
    prof.spawn_rotation.roll = -180.0f;
    prof.actor_netguid_hint = 16777216U;       // kDynamicBase 0x01000000, net_guid_allocator.h:130

    // 6. Copy construction preserves all fields independently
    CharacterProfile copy(prof);
    assert(copy.name == "HATEMOSTTT");
    assert(copy.archetype_id == 17749ULL);
    assert(copy.race_id == 2ULL);
    assert(copy.gender_id == 1ULL);
    assert(copy.spawn_location.x == 100.0f);
    assert(copy.spawn_location.y == -200.5f);
    assert(copy.spawn_location.z == 300.25f);
    assert(copy.spawn_rotation.pitch == 45.0f);
    assert(copy.spawn_rotation.yaw == 90.0f);
    assert(copy.spawn_rotation.roll == -180.0f);
    assert(copy.actor_netguid_hint == 16777216U);

    // 7. Mutating source does not affect copy (independent value semantics)
    prof.name = "RandomChar";                  // cited in player_controller.h:53
    assert(prof.name == "RandomChar");
    assert(copy.name == "HATEMOSTTT");

    // 8. Copy assignment duplicates state
    CharacterProfile copy2;
    copy2 = prof;
    assert(copy2.name == "RandomChar");
    assert(copy2.archetype_id == 17749ULL);

    // 9. Move construction transfers dynamic resources
    CharacterProfile moved(std::move(copy));
    assert(moved.name == "HATEMOSTTT");
    assert(moved.archetype_id == 17749ULL);
    assert(moved.spawn_location.x == 100.0f);

    // 10. Move assignment transfers state
    CharacterProfile moved2;
    moved2 = std::move(copy2);
    assert(moved2.name == "RandomChar");
    assert(moved2.actor_netguid_hint == 16777216U);

    // 11. actor_netguid_hint == 0 defaults to kDefaultActorNetGuid (1) with 2-byte SIP (player_controller.cpp:148-158)
    const uint64_t kDefaultActorNetGuid = 1u;
    const uint64_t default_guid = (def.actor_netguid_hint != 0)
        ? def.actor_netguid_hint
        : kDefaultActorNetGuid;
    assert(default_guid == 1u);

    BunchWriter writer1;
    if (def.actor_netguid_hint == 0) {
        // Redundant 2-byte SIP for value 1: byte0=0x03 (data=1, cont=1), byte1=0x00 (data=0, cont=0)
        writer1.write_bits(0x03u, 8);
        writer1.write_bits(0x00u, 8);
    } else {
        writer1.write_sip(default_guid);
    }
    assert(writer1.bit_pos() == 16);

    size_t at1 = 0;
    const uint64_t read_default_guid = ue5::read_sip(writer1.data(), writer1.byte_size(), at1);
    assert(read_default_guid == 1u);
    assert(at1 == writer1.bit_pos());

    // 12. Non-zero actor_netguid_hint writes minimal SIP for dynamic NetGUID
    const uint64_t explicit_guid = (prof.actor_netguid_hint != 0)
        ? prof.actor_netguid_hint
        : kDefaultActorNetGuid;
    assert(explicit_guid == 16777216u);

    BunchWriter writer2;
    if (prof.actor_netguid_hint == 0) {
        writer2.write_bits(0x03u, 8);
        writer2.write_bits(0x00u, 8);
    } else {
        writer2.write_sip(explicit_guid);
    }
    // 16777216 = 2^24: 24 bits / 7 bits-per-byte = 4 bytes (32 bits)
    assert(writer2.bit_pos() == 32);

    size_t at2 = 0;
    const uint64_t read_explicit_guid = ue5::read_sip(writer2.data(), writer2.byte_size(), at2);
    assert(read_explicit_guid == 16777216u);
    assert(at2 == writer2.bit_pos());

    // 13. Default profile has no rotation: falls back to captured rotator (pitch=24266, yaw=0, roll=0)
    // Traced from player_controller.cpp:183-196
    const bool def_has_rotation =
        def.spawn_rotation.pitch != 0.0f ||
        def.spawn_rotation.yaw   != 0.0f ||
        def.spawn_rotation.roll  != 0.0f;
    assert(!def_has_rotation);

    // Captured rotator constants from player_controller.cpp:71-73
    const uint16_t kCapturedPitch = 24266u;

    BunchWriter rot_writer1;
    // bSerializeRotation = true
    rot_writer1.write_bits(1u, 1);
    // Pitch: non-zero flag 1 + 16-bit short (24266)
    rot_writer1.write_bits(1u, 1);
    rot_writer1.write_bits(kCapturedPitch, 16);
    // Yaw: zero flag 0
    rot_writer1.write_bits(0u, 1);
    // Roll: zero flag 0
    rot_writer1.write_bits(0u, 1);
    // Total: 1 (flag) + 1 (pitch flag) + 16 (pitch) + 1 (yaw flag) + 1 (roll flag) = 20 bits
    assert(rot_writer1.bit_pos() == 20);

    size_t rot_at1 = 0;
    assert(ue5::read_bits(rot_writer1.data(), rot_writer1.byte_size(), rot_at1, 1) == 1);
    assert(ue5::read_bits(rot_writer1.data(), rot_writer1.byte_size(), rot_at1, 1) == 1);
    assert(ue5::read_bits(rot_writer1.data(), rot_writer1.byte_size(), rot_at1, 16) == 24266u);
    assert(ue5::read_bits(rot_writer1.data(), rot_writer1.byte_size(), rot_at1, 1) == 0);
    assert(ue5::read_bits(rot_writer1.data(), rot_writer1.byte_size(), rot_at1, 1) == 0);
    assert(rot_at1 == rot_writer1.bit_pos());

    // 14. Testing rotation branches: each axis tested individually for non-zero detection
    CharacterProfile pitch_only;
    pitch_only.spawn_rotation.pitch = 45.0f;
    assert((pitch_only.spawn_rotation.pitch != 0.0f || pitch_only.spawn_rotation.yaw != 0.0f || pitch_only.spawn_rotation.roll != 0.0f));

    CharacterProfile yaw_only;
    yaw_only.spawn_rotation.yaw = 90.0f;
    assert((yaw_only.spawn_rotation.pitch != 0.0f || yaw_only.spawn_rotation.yaw != 0.0f || yaw_only.spawn_rotation.roll != 0.0f));

    CharacterProfile roll_only;
    roll_only.spawn_rotation.roll = 180.0f;
    assert((roll_only.spawn_rotation.pitch != 0.0f || roll_only.spawn_rotation.yaw != 0.0f || roll_only.spawn_rotation.roll != 0.0f));

    // 15. Quantization of custom angles via UE5 CompressAxisToShort formula
    auto to_short = [](float deg) -> uint16_t {
        return static_cast<uint16_t>((deg / 360.0f) * 65536.0f);
    };
    const uint16_t q_yaw = to_short(180.0f);    // 180 / 360 * 65536 = 32768
    assert(q_yaw == 32768u);
    const uint16_t q_pitch = to_short(90.0f);   // 90 / 360 * 65536 = 16384
    assert(q_pitch == 16384u);

    BunchWriter rot_writer2;
    rot_writer2.write_bits(1u, 1);              // bSerializeRotation
    rot_writer2.write_bits(1u, 1);              // pitch flag
    rot_writer2.write_bits(q_pitch, 16);        // pitch value
    rot_writer2.write_bits(1u, 1);              // yaw flag
    rot_writer2.write_bits(q_yaw, 16);          // yaw value
    rot_writer2.write_bits(0u, 1);              // roll flag
    // Total: 1 + 17 + 17 + 1 = 36 bits
    assert(rot_writer2.bit_pos() == 36);

    size_t rot_at2 = 0;
    assert(ue5::read_bits(rot_writer2.data(), rot_writer2.byte_size(), rot_at2, 1) == 1);
    assert(ue5::read_bits(rot_writer2.data(), rot_writer2.byte_size(), rot_at2, 1) == 1);
    assert(ue5::read_bits(rot_writer2.data(), rot_writer2.byte_size(), rot_at2, 16) == 16384u);
    assert(ue5::read_bits(rot_writer2.data(), rot_writer2.byte_size(), rot_at2, 1) == 1);
    assert(ue5::read_bits(rot_writer2.data(), rot_writer2.byte_size(), rot_at2, 16) == 32768u);
    assert(ue5::read_bits(rot_writer2.data(), rot_writer2.byte_size(), rot_at2, 1) == 0);
    assert(rot_at2 == rot_writer2.bit_pos());

    // 16. Default profile location is at origin: non-zero check evaluates to false
    // Traced from character_profile.h:38-40
    const bool def_has_location =
        def.spawn_location.x != 0.0f ||
        def.spawn_location.y != 0.0f ||
        def.spawn_location.z != 0.0f;
    assert(!def_has_location);

    // Origin serializes as single 1-bit clear flag (was_serialized = 0)
    BunchWriter loc_writer;
    loc_writer.write_bit(def_has_location ? 1 : 0);
    assert(loc_writer.bit_pos() == 1);
    size_t loc_at = 0;
    assert(ue5::read_bits(loc_writer.data(), loc_writer.byte_size(), loc_at, 1) == 0);
    assert(loc_at == loc_writer.bit_pos());

    // 17. Location branches: each coordinate tested individually for non-zero detection
    CharacterProfile x_only;
    x_only.spawn_location.x = 1.0f;
    assert((x_only.spawn_location.x != 0.0f || x_only.spawn_location.y != 0.0f || x_only.spawn_location.z != 0.0f));

    CharacterProfile y_only;
    y_only.spawn_location.y = -1.0f;
    assert((y_only.spawn_location.x != 0.0f || y_only.spawn_location.y != 0.0f || y_only.spawn_location.z != 0.0f));

    CharacterProfile z_only;
    z_only.spawn_location.z = 0.5f;
    assert((z_only.spawn_location.x != 0.0f || z_only.spawn_location.y != 0.0f || z_only.spawn_location.z != 0.0f));

    // 18. FString wire encoding and bit-level read-back of profile.name
    BunchWriter str_writer;
    str_writer.write_fstring_ansi(moved.name);  // "HATEMOSTTT" (10 chars + NUL = 11); `copy` was moved from above
    // 32-bit length (11) + 10 * 8-bit chars + 8-bit NUL = 32 + 88 = 120 bits
    assert(str_writer.bit_pos() == 120);

    size_t str_at = 0;
    const uint32_t save_num = static_cast<uint32_t>(ue5::read_bits(str_writer.data(), str_writer.byte_size(), str_at, 32));
    assert(save_num == 11u);
    std::string decoded_name;
    for (uint32_t i = 0; i < save_num - 1; ++i) {
        decoded_name += static_cast<char>(ue5::read_bits(str_writer.data(), str_writer.byte_size(), str_at, 8));
    }
    assert(decoded_name == "HATEMOSTTT");
    assert(ue5::read_bits(str_writer.data(), str_writer.byte_size(), str_at, 8) == 0); // NUL terminator
    assert(str_at == str_writer.bit_pos());

    // 19. SIP wire round-trip of archetype_id (Fighter=17749)
    BunchWriter arch_writer;
    arch_writer.write_sip(copy.archetype_id);
    // 17749 fits in 3 bytes (24 bits)
    assert(arch_writer.bit_pos() == 24);
    size_t arch_at = 0;
    assert(ue5::read_sip(arch_writer.data(), arch_writer.byte_size(), arch_at) == 17749ULL);
    assert(arch_at == arch_writer.bit_pos());

    // 20. SIP wire round-trip of race_id (Kaelar=2) and gender_id (Male=1)
    BunchWriter id_writer;
    id_writer.write_sip(copy.race_id);
    id_writer.write_sip(copy.gender_id);
    // 2 and 1 each fit in 1 byte (8 bits)
    assert(id_writer.bit_pos() == 16);
    size_t id_at = 0;
    assert(ue5::read_sip(id_writer.data(), id_writer.byte_size(), id_at) == 2ULL);
    assert(ue5::read_sip(id_writer.data(), id_writer.byte_size(), id_at) == 1ULL);
    assert(id_at == id_writer.bit_pos());

    std::cout << "protocol character profile: all invariants verified\n";
    return 0;
}
