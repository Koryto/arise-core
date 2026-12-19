// Character profile: dynamic spawn identity, appearance, placement, stats, and Hatemost capture defaults.
#include "net/bootstrap/character_profile.h"
#include <array>
#include <cstdint>
#include <iostream>
#include <string>
#include <type_traits>
#include <vector>
#undef NDEBUG
#include <cassert>

using aoc::net::bootstrap::AoCArchetype;
using aoc::net::bootstrap::AoCGender;
using aoc::net::bootstrap::AoCRace;
using aoc::net::bootstrap::CharacterProfile;
using aoc::net::bootstrap::FRotatorCompressed;
using aoc::net::bootstrap::FVectorScaled;

int main() {
    // FVectorScaled default coordinates and constexpr Hatemost spawn coordinates
    assert((std::is_same_v<decltype(FVectorScaled::x), int32_t>));
    assert((std::is_same_v<decltype(FVectorScaled::y), int32_t>));
    assert((std::is_same_v<decltype(FVectorScaled::z), int32_t>));
    const FVectorScaled vec_default;
    assert(vec_default.x == 0);
    assert(vec_default.y == 0);
    assert(vec_default.z == 0);
    constexpr FVectorScaled hatemost_spawn = FVectorScaled::kCapturedHatemostSpawn();
    assert(hatemost_spawn.x == -5940754);
    assert(hatemost_spawn.y == -502674);
    assert(hatemost_spawn.z == -7750527);

    // FRotatorCompressed default component values and uncompressed serialization flags
    assert((std::is_same_v<decltype(FRotatorCompressed::pitch), uint16_t>));
    assert((std::is_same_v<decltype(FRotatorCompressed::yaw), uint16_t>));
    assert((std::is_same_v<decltype(FRotatorCompressed::roll), uint16_t>));
    assert((std::is_same_v<decltype(FRotatorCompressed::has_pitch), bool>));
    assert((std::is_same_v<decltype(FRotatorCompressed::has_yaw), bool>));
    assert((std::is_same_v<decltype(FRotatorCompressed::has_roll), bool>));
    const FRotatorCompressed rot_default;
    assert(rot_default.pitch == 0);
    assert(rot_default.yaw == 0);
    assert(rot_default.roll == 0);
    assert(!rot_default.has_pitch);
    assert(!rot_default.has_yaw);
    assert(!rot_default.has_roll);

    // AoCArchetype enum values and contiguous 8-class range (protocol notes Part 2)
    assert((std::is_same_v<std::underlying_type_t<AoCArchetype>, uint32_t>));
    assert(static_cast<uint32_t>(AoCArchetype::Unknown) == 0);
    assert(static_cast<uint32_t>(AoCArchetype::Fighter) == 17747);
    assert(static_cast<uint32_t>(AoCArchetype::Tank) == 17748);
    assert(static_cast<uint32_t>(AoCArchetype::Rogue) == 17749);
    assert(static_cast<uint32_t>(AoCArchetype::Ranger) == 17750);
    assert(static_cast<uint32_t>(AoCArchetype::Mage) == 17751);
    assert(static_cast<uint32_t>(AoCArchetype::Cleric) == 17752);
    assert(static_cast<uint32_t>(AoCArchetype::Summoner) == 17753);
    assert(static_cast<uint32_t>(AoCArchetype::Bard) == 17754);
    assert(static_cast<uint32_t>(AoCArchetype::Bard) - static_cast<uint32_t>(AoCArchetype::Fighter) == 7);

    // AoCRace enum values and contiguous 10-race range (protocol notes)
    assert((std::is_same_v<std::underlying_type_t<AoCRace>, uint32_t>));
    assert(static_cast<uint32_t>(AoCRace::Unknown) == 0);
    assert(static_cast<uint32_t>(AoCRace::Kaelar) == 2);
    assert(static_cast<uint32_t>(AoCRace::Vaelune) == 3);
    assert(static_cast<uint32_t>(AoCRace::Empyrean) == 4);
    assert(static_cast<uint32_t>(AoCRace::Pyrai) == 5);
    assert(static_cast<uint32_t>(AoCRace::Renkai) == 6);
    assert(static_cast<uint32_t>(AoCRace::Vek) == 7);
    assert(static_cast<uint32_t>(AoCRace::Nikua) == 8);
    assert(static_cast<uint32_t>(AoCRace::Dunzenkell) == 9);
    assert(static_cast<uint32_t>(AoCRace::Dunir) == 10);
    assert(static_cast<uint32_t>(AoCRace::Tulnar) == 11);
    assert(static_cast<uint32_t>(AoCRace::Tulnar) - static_cast<uint32_t>(AoCRace::Kaelar) == 9);

    // AoCGender enum values (Unknown=0, Male=1, Female=2)
    assert((std::is_same_v<std::underlying_type_t<AoCGender>, uint32_t>));
    assert(static_cast<uint32_t>(AoCGender::Unknown) == 0);
    assert(static_cast<uint32_t>(AoCGender::Male) == 1);
    assert(static_cast<uint32_t>(AoCGender::Female) == 2);

    // CharacterProfile default identity and appearance state
    const CharacterProfile profile_default;
    assert(profile_default.name.empty());
    assert(profile_default.archetype == AoCArchetype::Fighter);
    assert(profile_default.race == AoCRace::Kaelar);
    assert(profile_default.gender == AoCGender::Male);
    assert(profile_default.level == 1);
    assert(profile_default.adventure_level == 1);
    assert(profile_default.title.empty());
    assert(profile_default.guild_name.empty());
    assert(profile_default.customization.size() == 16);
    for (size_t i = 0; i < profile_default.customization.size(); ++i) {
        assert(profile_default.customization[i] == 0.0f);
    }
    assert(profile_default.appearance_ids.empty());

    // CharacterProfile default world placement, rotation, and quantizer width
    assert(profile_default.spawn_location.x == -5940754);
    assert(profile_default.spawn_location.y == -502674);
    assert(profile_default.spawn_location.z == -7750527);
    assert(profile_default.spawn_rotation.pitch == 0);
    assert(profile_default.spawn_rotation.yaw == 0);
    assert(profile_default.spawn_rotation.roll == 0);
    assert(!profile_default.spawn_rotation.has_pitch);
    assert(!profile_default.spawn_rotation.has_yaw);
    assert(!profile_default.spawn_rotation.has_roll);
    assert((std::is_same_v<decltype(CharacterProfile::location_bits), uint8_t>));
    assert(profile_default.location_bits == 24);

    // CharacterProfile default vitals, citizenship, PlayerState, and NetGUID metadata
    assert(profile_default.max_health == 100.0f);
    assert(profile_default.cur_health == 100.0f);
    assert(profile_default.max_mana == 50.0f);
    assert(profile_default.cur_mana == 50.0f);
    assert(profile_default.max_stamina == 100.0f);
    assert(profile_default.cur_stamina == 100.0f);
    assert(profile_default.citizen_node_id_obj == 0);
    assert(profile_default.citizen_node_id_srv == 0);
    assert(profile_default.citizen_node_id_rnd == 0);
    assert(profile_default.player_id == 0);
    assert(profile_default.platform_name.empty());
    assert(profile_default.character_guid.size() == 16);
    for (size_t i = 0; i < profile_default.character_guid.size(); ++i) {
        assert(profile_default.character_guid[i] == 0);
    }
    assert(profile_default.pc_netguid_obj == 0);
    assert(profile_default.pawn_netguid_obj == 0);
    assert(profile_default.player_state_netguid_obj == 0);

    // CharacterProfile::fill_from_captured_hatemost populates capture defaults on a fresh profile
    CharacterProfile profile_hatemost;
    profile_hatemost.fill_from_captured_hatemost();
    assert(profile_hatemost.name == "Hatemost");
    assert(profile_hatemost.archetype == AoCArchetype::Fighter);
    assert(profile_hatemost.race == AoCRace::Kaelar);
    assert(profile_hatemost.gender == AoCGender::Male);
    assert(profile_hatemost.level == 1);
    assert(profile_hatemost.spawn_location.x == -5940754);
    assert(profile_hatemost.spawn_location.y == -502674);
    assert(profile_hatemost.spawn_location.z == -7750527);
    assert(profile_hatemost.location_bits == 24);

    // CharacterProfile::fill_from_captured_hatemost overwrites identity while preserving unmanaged fields
    CharacterProfile dirty_profile;
    dirty_profile.name = "CustomName";
    dirty_profile.archetype = AoCArchetype::Mage;
    dirty_profile.race = AoCRace::Tulnar;
    dirty_profile.gender = AoCGender::Female;
    dirty_profile.level = 50;
    dirty_profile.adventure_level = 50;
    dirty_profile.title = "Grandmaster";
    dirty_profile.guild_name = "Legatum";
    dirty_profile.customization[0] = 0.75f;
    dirty_profile.customization[15] = 1.0f;
    dirty_profile.appearance_ids = std::vector<uint32_t>{101, 102};
    dirty_profile.spawn_location = FVectorScaled{1234, 5678, 9012};
    dirty_profile.spawn_rotation = FRotatorCompressed{10, 20, 30, true, true, true};
    dirty_profile.location_bits = 16;
    dirty_profile.max_health = 500.0f;
    dirty_profile.cur_health = 250.0f;
    dirty_profile.max_mana = 300.0f;
    dirty_profile.cur_mana = 150.0f;
    dirty_profile.max_stamina = 200.0f;
    dirty_profile.cur_stamina = 80.0f;
    dirty_profile.citizen_node_id_obj = 0x12345678ULL;
    dirty_profile.citizen_node_id_srv = 1;
    dirty_profile.citizen_node_id_rnd = 2;
    dirty_profile.player_id = 999;
    dirty_profile.platform_name = "SteamUser";
    dirty_profile.character_guid[0] = 0xAA;
    dirty_profile.character_guid[15] = 0xFF;
    dirty_profile.pc_netguid_obj = 1000ULL;
    dirty_profile.pawn_netguid_obj = 2000ULL;
    dirty_profile.player_state_netguid_obj = 3000ULL;

    dirty_profile.fill_from_captured_hatemost();

    assert(dirty_profile.name == "Hatemost");
    assert(dirty_profile.archetype == AoCArchetype::Fighter);
    assert(dirty_profile.race == AoCRace::Kaelar);
    assert(dirty_profile.gender == AoCGender::Male);
    assert(dirty_profile.level == 1);
    assert(dirty_profile.spawn_location.x == -5940754);
    assert(dirty_profile.spawn_location.y == -502674);
    assert(dirty_profile.spawn_location.z == -7750527);
    assert(dirty_profile.location_bits == 24);

    assert(dirty_profile.adventure_level == 50);
    assert(dirty_profile.title == "Grandmaster");
    assert(dirty_profile.guild_name == "Legatum");
    assert(dirty_profile.customization[0] == 0.75f);
    assert(dirty_profile.customization[15] == 1.0f);
    assert(dirty_profile.appearance_ids.size() == 2);
    assert(dirty_profile.appearance_ids[0] == 101);
    assert(dirty_profile.appearance_ids[1] == 102);
    assert(dirty_profile.spawn_rotation.pitch == 10);
    assert(dirty_profile.spawn_rotation.yaw == 20);
    assert(dirty_profile.spawn_rotation.roll == 30);
    assert(dirty_profile.spawn_rotation.has_pitch);
    assert(dirty_profile.spawn_rotation.has_yaw);
    assert(dirty_profile.spawn_rotation.has_roll);
    assert(dirty_profile.max_health == 500.0f);
    assert(dirty_profile.cur_health == 250.0f);
    assert(dirty_profile.max_mana == 300.0f);
    assert(dirty_profile.cur_mana == 150.0f);
    assert(dirty_profile.max_stamina == 200.0f);
    assert(dirty_profile.cur_stamina == 80.0f);
    assert(dirty_profile.citizen_node_id_obj == 0x12345678ULL);
    assert(dirty_profile.citizen_node_id_srv == 1);
    assert(dirty_profile.citizen_node_id_rnd == 2);
    assert(dirty_profile.player_id == 999);
    assert(dirty_profile.platform_name == "SteamUser");
    assert(dirty_profile.character_guid[0] == 0xAA);
    assert(dirty_profile.character_guid[15] == 0xFF);
    assert(dirty_profile.pc_netguid_obj == 1000ULL);
    assert(dirty_profile.pawn_netguid_obj == 2000ULL);
    assert(dirty_profile.player_state_netguid_obj == 3000ULL);

    // CharacterProfile::fill_from_captured_hatemost is idempotent across successive calls
    dirty_profile.fill_from_captured_hatemost();
    assert(dirty_profile.name == "Hatemost");
    assert(dirty_profile.archetype == AoCArchetype::Fighter);
    assert(dirty_profile.race == AoCRace::Kaelar);
    assert(dirty_profile.gender == AoCGender::Male);
    assert(dirty_profile.level == 1);
    assert(dirty_profile.spawn_location.x == -5940754);
    assert(dirty_profile.spawn_location.y == -502674);
    assert(dirty_profile.spawn_location.z == -7750527);
    assert(dirty_profile.location_bits == 24);

    std::cout << "character profile: identity, placement, stats, and Hatemost defaults verified\n";
    return 0;
}
