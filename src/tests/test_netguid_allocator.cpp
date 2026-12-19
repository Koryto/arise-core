// Dynamic NetGUID allocation, server identity, and captured Hatemost NetGUID override.
#include "net/bootstrap/netguid_allocator.h"
#include "net/bootstrap/character_profile.h"
#include "protocol/net_guid_allocator.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>

using aoc::net::bootstrap::CharacterProfile;
using aoc::net::bootstrap::IntrepidNetGUID;
using aoc::net::bootstrap::NetGUIDAllocator;

int main() {
    // Default constructor reports server_id 60; custom constructor reports specified id.
    NetGUIDAllocator default_alloc;
    assert(default_alloc.server_id() == 60);

    const uint32_t custom_id = 77;
    NetGUIDAllocator custom_alloc(custom_id);
    assert(custom_alloc.server_id() == custom_id);
    assert(custom_alloc.server_id() != default_alloc.server_id());

    // First character allocation assigns non-zero, pairwise distinct, consecutive IDs from 10,000,000.
    CharacterProfile char1;
    default_alloc.allocate_for_character(char1);

    assert(char1.pc_netguid_obj != 0);
    assert(char1.pawn_netguid_obj != 0);
    assert(char1.player_state_netguid_obj != 0);

    assert(char1.pc_netguid_obj != char1.pawn_netguid_obj);
    assert(char1.pawn_netguid_obj != char1.player_state_netguid_obj);
    assert(char1.pc_netguid_obj != char1.player_state_netguid_obj);

    assert(char1.pc_netguid_obj == 10'000'000ULL);
    assert(char1.pawn_netguid_obj == 10'000'001ULL);
    assert(char1.player_state_netguid_obj == 10'000'002ULL);

    assert(char1.pawn_netguid_obj == char1.pc_netguid_obj + 1);
    assert(char1.player_state_netguid_obj == char1.pawn_netguid_obj + 1);

    // Second character allocation continues the sequence monotonically without repeating prior IDs.
    CharacterProfile char2;
    default_alloc.allocate_for_character(char2);

    assert(char2.pc_netguid_obj == 10'000'003ULL);
    assert(char2.pawn_netguid_obj == 10'000'004ULL);
    assert(char2.player_state_netguid_obj == 10'000'005ULL);

    assert(char2.pc_netguid_obj == char1.player_state_netguid_obj + 1);
    assert(char2.pawn_netguid_obj == char2.pc_netguid_obj + 1);
    assert(char2.player_state_netguid_obj == char2.pawn_netguid_obj + 1);

    assert(char2.pc_netguid_obj != char1.pc_netguid_obj);
    assert(char2.pc_netguid_obj != char1.pawn_netguid_obj);
    assert(char2.pc_netguid_obj != char1.player_state_netguid_obj);
    assert(char2.pawn_netguid_obj != char1.pc_netguid_obj);
    assert(char2.pawn_netguid_obj != char1.pawn_netguid_obj);
    assert(char2.pawn_netguid_obj != char1.player_state_netguid_obj);
    assert(char2.player_state_netguid_obj != char1.pc_netguid_obj);
    assert(char2.player_state_netguid_obj != char1.pawn_netguid_obj);
    assert(char2.player_state_netguid_obj != char1.player_state_netguid_obj);

    // Actor NetGUID accessors populate obj from profile, srv from allocator, and rnd via randomizer_for.
    const IntrepidNetGUID pc_guid1 = default_alloc.pc_actor_netguid(char1);
    assert(pc_guid1.obj == char1.pc_netguid_obj);
    assert(pc_guid1.srv == default_alloc.server_id());
    assert(pc_guid1.srv == 60);
    assert(pc_guid1.rnd == aoc::protocol::randomizer_for(char1.pc_netguid_obj));

    const IntrepidNetGUID pawn_guid1 = default_alloc.pawn_actor_netguid(char1);
    assert(pawn_guid1.obj == char1.pawn_netguid_obj);
    assert(pawn_guid1.srv == default_alloc.server_id());
    assert(pawn_guid1.srv == 60);
    assert(pawn_guid1.rnd == aoc::protocol::randomizer_for(char1.pawn_netguid_obj));

    const IntrepidNetGUID ps_guid1 = default_alloc.player_state_netguid(char1);
    assert(ps_guid1.obj == char1.player_state_netguid_obj);
    assert(ps_guid1.srv == default_alloc.server_id());
    assert(ps_guid1.srv == 60);
    assert(ps_guid1.rnd == aoc::protocol::randomizer_for(char1.player_state_netguid_obj));

    // Allocators with different server ids produce matching obj and rnd but differing srv for the same profile.
    const IntrepidNetGUID custom_pc = custom_alloc.pc_actor_netguid(char1);
    assert(custom_pc.obj == pc_guid1.obj);
    assert(custom_pc.rnd == pc_guid1.rnd);
    assert(custom_pc.srv != pc_guid1.srv);
    assert(custom_pc.srv == custom_id);

    const IntrepidNetGUID custom_pawn = custom_alloc.pawn_actor_netguid(char1);
    assert(custom_pawn.obj == pawn_guid1.obj);
    assert(custom_pawn.rnd == pawn_guid1.rnd);
    assert(custom_pawn.srv != pawn_guid1.srv);
    assert(custom_pawn.srv == custom_id);

    const IntrepidNetGUID custom_ps = custom_alloc.player_state_netguid(char1);
    assert(custom_ps.obj == ps_guid1.obj);
    assert(custom_ps.rnd == ps_guid1.rnd);
    assert(custom_ps.srv != ps_guid1.srv);
    assert(custom_ps.srv == custom_id);

    // use_captured_hatemost_netguids assigns pc_netguid_obj 10341530 from pc_spawn fixture and zeroes others.
    CharacterProfile hatemost_profile;
    hatemost_profile.pc_netguid_obj = 999;
    hatemost_profile.pawn_netguid_obj = 888;
    hatemost_profile.player_state_netguid_obj = 777;

    default_alloc.use_captured_hatemost_netguids(hatemost_profile);
    // Cited source: 10341530 is from pc_spawn fixture (src/net/bootstrap/netguid_allocator.h:114)
    assert(hatemost_profile.pc_netguid_obj == 10341530ULL);
    assert(hatemost_profile.pawn_netguid_obj == 0ULL);
    assert(hatemost_profile.player_state_netguid_obj == 0ULL);

    const IntrepidNetGUID hatemost_pc = default_alloc.pc_actor_netguid(hatemost_profile);
    assert(hatemost_pc.obj == 10341530ULL);
    assert(hatemost_pc.srv == 60);
    assert(hatemost_pc.rnd == aoc::protocol::randomizer_for(10341530ULL));

    const IntrepidNetGUID hatemost_pawn = default_alloc.pawn_actor_netguid(hatemost_profile);
    assert(hatemost_pawn.obj == 0ULL);
    assert(hatemost_pawn.srv == 60);
    // Hand-traced: randomizer_for(0) == 0 because 0 * multiplier is 0 and 0 ^ (0 >> 33) is 0
    assert(hatemost_pawn.rnd == 0U);
    assert(hatemost_pawn.rnd == aoc::protocol::randomizer_for(0ULL));

    const IntrepidNetGUID hatemost_ps = default_alloc.player_state_netguid(hatemost_profile);
    assert(hatemost_ps.obj == 0ULL);
    assert(hatemost_ps.srv == 60);
    assert(hatemost_ps.rnd == 0U);
    assert(hatemost_ps.rnd == aoc::protocol::randomizer_for(0ULL));

    // use_captured_hatemost_netguids does not consume or advance the dynamic object counter.
    NetGUIDAllocator fresh_alloc;
    CharacterProfile dummy;
    fresh_alloc.use_captured_hatemost_netguids(dummy);
    CharacterProfile fresh_char;
    fresh_alloc.allocate_for_character(fresh_char);
    assert(fresh_char.pc_netguid_obj == 10'000'000ULL);
    assert(fresh_char.pawn_netguid_obj == 10'000'001ULL);
    assert(fresh_char.player_state_netguid_obj == 10'000'002ULL);

    std::cout << "test_netguid_allocator: passed\n";
    return 0;
}
