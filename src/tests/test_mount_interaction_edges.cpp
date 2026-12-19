// Edge cases and boundaries for mount interaction: subobject offsets, partial GUID matches, and zone limits.
#include "net/character/mount_interaction.h"
#include "protocol/emit/home_attunement_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/mount_link_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <optional>

using aoc::net::MountLayout;
using aoc::net::MountRiderQuery;
using aoc::net::mount_interact_requests_mounting;
using aoc::net::names_mount_interactable;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::HomeAttunementCodec;
using aoc::protocol::emit::MountLinkCodec;

int main() {
    // 1. Default-constructed MountRiderQuery has zeroed fields and unseated state, resolving actor {0,0,0}.
    {
        const MountRiderQuery def{};
        assert((def.object_id == 0));
        assert((def.server_id == 0));
        assert((def.randomizer == 0));
        assert((!def.seated));

        // Actor is {0, 0, 0}. MountLayout::kInteractable is 20, so expected component is {20, 0, 0}.
        const FIntrepidNetworkGUID comp_exact{MountLayout::kInteractable, 0u, 0u};
        const FIntrepidNetworkGUID comp_actor{0u, 0u, 0u};
        const FIntrepidNetworkGUID comp_just_below{MountLayout::kInteractable - 1u, 0u, 0u};
        const FIntrepidNetworkGUID comp_just_above{MountLayout::kInteractable + 1u, 0u, 0u};

        assert((names_mount_interactable(def, comp_exact)));
        assert((!names_mount_interactable(def, comp_actor)));
        assert((!names_mount_interactable(def, comp_just_below)));
        assert((!names_mount_interactable(def, comp_just_above)));

        assert((mount_interact_requests_mounting(def, comp_exact, MountLinkCodec::kRiderZone)));
        assert((!mount_interact_requests_mounting(def, comp_actor, MountLinkCodec::kRiderZone)));
        assert((!mount_interact_requests_mounting(def, comp_just_below, MountLinkCodec::kRiderZone)));
        assert((!mount_interact_requests_mounting(def, comp_just_above, MountLinkCodec::kRiderZone)));
    }

    // 2. Exact offset MountLayout::kInteractable (20) matches; adjacent offsets 19 and 21 and other subobject offsets are rejected.
    {
        // Use an actor ID distinct from pkt 1025's 1894440
        const MountRiderQuery mount{5000000ULL, 45u, 777777u, /*seated=*/false};
        const uint64_t base = mount.object_id;
        const uint32_t srv = mount.server_id;
        const uint32_t rnd = mount.randomizer;

        const auto comp_at = [&](uint64_t offset) {
            return FIntrepidNetworkGUID{base + offset, srv, rnd};
        };

        // Exact interactable offset (+20)
        assert((names_mount_interactable(mount, comp_at(MountLayout::kInteractable))));
        assert((mount_interact_requests_mounting(mount, comp_at(MountLayout::kInteractable), MountLinkCodec::kRiderZone)));

        // Immediately adjacent offsets (+19 and +21)
        assert((!names_mount_interactable(mount, comp_at(MountLayout::kInteractable - 1u))));
        assert((!mount_interact_requests_mounting(mount, comp_at(MountLayout::kInteractable - 1u), MountLinkCodec::kRiderZone)));
        assert((!names_mount_interactable(mount, comp_at(MountLayout::kInteractable + 1u))));
        assert((!mount_interact_requests_mounting(mount, comp_at(MountLayout::kInteractable + 1u), MountLinkCodec::kRiderZone)));

        // Immediate subobject neighbors in MountLayout: kMountComponent (+18) and kMesh (+22)
        assert((!names_mount_interactable(mount, comp_at(MountLayout::kMountComponent))));
        assert((!mount_interact_requests_mounting(mount, comp_at(MountLayout::kMountComponent), MountLinkCodec::kRiderZone)));
        assert((!names_mount_interactable(mount, comp_at(MountLayout::kMesh))));
        assert((!mount_interact_requests_mounting(mount, comp_at(MountLayout::kMesh), MountLinkCodec::kRiderZone)));

        // All remaining MountLayout subobject offsets (+4, +6, +8, +10, +12, +14, +24)
        assert((!names_mount_interactable(mount, comp_at(MountLayout::kAlignment))));
        assert((!names_mount_interactable(mount, comp_at(MountLayout::kInteractInfo))));
        assert((!names_mount_interactable(mount, comp_at(MountLayout::kCharacterInfo))));
        assert((!names_mount_interactable(mount, comp_at(MountLayout::kCombatInfo))));
        assert((!names_mount_interactable(mount, comp_at(MountLayout::kAbility))));
        assert((!names_mount_interactable(mount, comp_at(MountLayout::kStats))));
        assert((!names_mount_interactable(mount, comp_at(MountLayout::kSpan))));
    }

    // 3. FIntrepidNetworkGUID field independence: mismatching any one or two fields rejects the interaction.
    {
        const MountRiderQuery mount{5000000ULL, 45u, 777777u, /*seated=*/false};
        const uint64_t expected_obj = mount.object_id + MountLayout::kInteractable;
        const uint32_t srv = mount.server_id;
        const uint32_t rnd = mount.randomizer;

        // ServerId mismatches (ObjectId and Randomizer match)
        const FIntrepidNetworkGUID srv_below{expected_obj, srv - 1u, rnd};
        const FIntrepidNetworkGUID srv_above{expected_obj, srv + 1u, rnd};
        const FIntrepidNetworkGUID srv_zero{expected_obj, 0u, rnd};
        const FIntrepidNetworkGUID srv_max{expected_obj, 0xFFFFFFFFu, rnd};

        assert((!names_mount_interactable(mount, srv_below)));
        assert((!names_mount_interactable(mount, srv_above)));
        assert((!names_mount_interactable(mount, srv_zero)));
        assert((!names_mount_interactable(mount, srv_max)));
        assert((!mount_interact_requests_mounting(mount, srv_below, MountLinkCodec::kRiderZone)));
        assert((!mount_interact_requests_mounting(mount, srv_above, MountLinkCodec::kRiderZone)));

        // Randomizer mismatches (ObjectId and ServerId match)
        const FIntrepidNetworkGUID rnd_below{expected_obj, srv, rnd - 1u};
        const FIntrepidNetworkGUID rnd_above{expected_obj, srv, rnd + 1u};
        const FIntrepidNetworkGUID rnd_zero{expected_obj, srv, 0u};
        const FIntrepidNetworkGUID rnd_max{expected_obj, srv, 0xFFFFFFFFu};

        assert((!names_mount_interactable(mount, rnd_below)));
        assert((!names_mount_interactable(mount, rnd_above)));
        assert((!names_mount_interactable(mount, rnd_zero)));
        assert((!names_mount_interactable(mount, rnd_max)));
        assert((!mount_interact_requests_mounting(mount, rnd_below, MountLinkCodec::kRiderZone)));
        assert((!mount_interact_requests_mounting(mount, rnd_above, MountLinkCodec::kRiderZone)));

        // Swapped fields
        const FIntrepidNetworkGUID swapped_obj_srv{static_cast<uint64_t>(srv), static_cast<uint32_t>(expected_obj), rnd};
        const FIntrepidNetworkGUID swapped_srv_rnd{expected_obj, rnd, srv};

        assert((!names_mount_interactable(mount, swapped_obj_srv)));
        assert((!names_mount_interactable(mount, swapped_srv_rnd)));

        // Only one field matches (kills any || mutations where 1 match would return true)
        const FIntrepidNetworkGUID only_obj_matches{expected_obj, 999u, 111u};
        const FIntrepidNetworkGUID only_srv_matches{123ULL, srv, 111u};
        const FIntrepidNetworkGUID only_rnd_matches{123ULL, 999u, rnd};

        assert((!names_mount_interactable(mount, only_obj_matches)));
        assert((!names_mount_interactable(mount, only_srv_matches)));
        assert((!names_mount_interactable(mount, only_rnd_matches)));
        assert((!mount_interact_requests_mounting(mount, only_obj_matches, MountLinkCodec::kRiderZone)));
        assert((!mount_interact_requests_mounting(mount, only_srv_matches, MountLinkCodec::kRiderZone)));
        assert((!mount_interact_requests_mounting(mount, only_rnd_matches, MountLinkCodec::kRiderZone)));
    }

    // 4. ZoneID edges: only MountLinkCodec::kRiderZone (2) is accepted; adjacent zones 1 and 3, uint16 max, and non-rider zones are rejected.
    {
        const MountRiderQuery mount{5000000ULL, 45u, 777777u, /*seated=*/false};
        const FIntrepidNetworkGUID valid_comp{mount.object_id + MountLayout::kInteractable,
                                              mount.server_id, mount.randomizer};

        // Edge just below: zone 1 (kRiderZone - 1)
        assert((!mount_interact_requests_mounting(mount, valid_comp, MountLinkCodec::kRiderZone - 1u)));
        // Exact zone: zone 2 (kRiderZone)
        assert((mount_interact_requests_mounting(mount, valid_comp, MountLinkCodec::kRiderZone)));
        // Edge just above: zone 3 (kRiderZone + 1)
        assert((!mount_interact_requests_mounting(mount, valid_comp, MountLinkCodec::kRiderZone + 1u)));
        // Extreme value: UINT16_MAX
        assert((!mount_interact_requests_mounting(mount, valid_comp, UINT16_MAX)));

        // Exhaustive check across all four InteractionInputData array zones (0, 1, 2, 3)
        for (uint16_t z = 0; z < 4; ++z) {
            const bool expected = (z == MountLinkCodec::kRiderZone);
            assert((mount_interact_requests_mounting(mount, valid_comp, z) == expected));
        }
    }

    // 5. Compound failure cases: seated mount, invalid zone, or invalid component reject regardless of which conditions fail.
    {
        const MountRiderQuery seated_mount{5000000ULL, 45u, 777777u, /*seated=*/true};
        const FIntrepidNetworkGUID valid_comp{seated_mount.object_id + MountLayout::kInteractable,
                                              seated_mount.server_id, seated_mount.randomizer};
        const FIntrepidNetworkGUID invalid_comp{seated_mount.object_id + MountLayout::kInteractable + 1u,
                                                seated_mount.server_id, seated_mount.randomizer};

        // Seated mount rejects even when zone is invalid (both conditions fail)
        assert((!mount_interact_requests_mounting(seated_mount, valid_comp, 1u)));
        assert((!mount_interact_requests_mounting(seated_mount, valid_comp, 3u)));

        // Seated mount rejects when component is also invalid
        assert((!mount_interact_requests_mounting(seated_mount, invalid_comp, MountLinkCodec::kRiderZone)));
        assert((!mount_interact_requests_mounting(seated_mount, invalid_comp, 1u)));

        // Nullopt mount rejects when zone is invalid or nullopt
        assert((!mount_interact_requests_mounting(std::nullopt, valid_comp, 1u)));
        assert((!mount_interact_requests_mounting(std::nullopt, valid_comp, 3u)));
        assert((!mount_interact_requests_mounting(std::nullopt, valid_comp, std::nullopt)));

        // Nullopt mount rejects default GUID
        const FIntrepidNetworkGUID default_guid{};
        assert((!names_mount_interactable(std::nullopt, default_guid)));
        assert((!mount_interact_requests_mounting(std::nullopt, default_guid, MountLinkCodec::kRiderZone)));
    }

    // 6. Large 64-bit object IDs, uint32 limits, and 64-bit modular wrapping around MountLayout::kInteractable (20).
    {
        // High 64-bit value where high 32 bits are non-zero: ensures no 32-bit truncation in ObjectId arithmetic
        const uint64_t high_base = (0x00000002ULL << 32) | 0x80000000ULL;
        const MountRiderQuery high_mount{high_base, 0xFFFFFFFEu, 0xAAAAAAAAu, false};
        const FIntrepidNetworkGUID high_comp{high_base + MountLayout::kInteractable,
                                             0xFFFFFFFEu, 0xAAAAAAAAu};
        assert((names_mount_interactable(high_mount, high_comp)));
        assert((mount_interact_requests_mounting(high_mount, high_comp, MountLinkCodec::kRiderZone)));

        // 32-bit truncated ObjectId must NOT match
        const FIntrepidNetworkGUID truncated_comp{static_cast<uint32_t>(high_comp.ObjectId),
                                                  0xFFFFFFFEu, 0xAAAAAAAAu};
        assert((!names_mount_interactable(high_mount, truncated_comp)));

        // Boundary at UINT64_MAX: base + 20 reaches exactly UINT64_MAX without wrapping
        const uint64_t max_base = UINT64_MAX - MountLayout::kInteractable;
        const MountRiderQuery max_mount{max_base, 0xFFFFFFFFu, 0xFFFFFFFFu, false};
        const FIntrepidNetworkGUID max_comp{UINT64_MAX, 0xFFFFFFFFu, 0xFFFFFFFFu};
        assert((names_mount_interactable(max_mount, max_comp)));
        assert((mount_interact_requests_mounting(max_mount, max_comp, MountLinkCodec::kRiderZone)));

        // Just below UINT64_MAX
        const FIntrepidNetworkGUID max_comp_below{UINT64_MAX - 1u, 0xFFFFFFFFu, 0xFFFFFFFFu};
        assert((!names_mount_interactable(max_mount, max_comp_below)));

        // Modular wrapping: (UINT64_MAX - 4) + 20 wraps to 15 (modular 2^64 arithmetic)
        const uint64_t wrap_base = UINT64_MAX - 4ULL;
        const MountRiderQuery wrap_mount{wrap_base, 10u, 20u, false};
        const FIntrepidNetworkGUID wrap_comp{15ULL, 10u, 20u};
        const FIntrepidNetworkGUID wrap_comp_below{14ULL, 10u, 20u};
        const FIntrepidNetworkGUID wrap_comp_above{16ULL, 10u, 20u};
        assert((names_mount_interactable(wrap_mount, wrap_comp)));
        assert((!names_mount_interactable(wrap_mount, wrap_comp_below)));
        assert((!names_mount_interactable(wrap_mount, wrap_comp_above)));
    }

    // 7. Wire serialization round-trip: RPC 78 InteractRequest bit stream read with ue5::read_bits feeds names_mount_interactable.
    {
        const MountRiderQuery mount{2500000ULL, 88u, 123456u, /*seated=*/false};
        const FIntrepidNetworkGUID expected_comp{mount.object_id + MountLayout::kInteractable,
                                                 mount.server_id, mount.randomizer};

        // Build RPC 78 interact parameters for the mount's interactable component
        HomeAttunementCodec::InteractRequest request;
        request.interactable = expected_comp;
        request.counter = 50;
        request.zone_id = MountLinkCodec::kRiderZone; // 2

        const auto block = HomeAttunementCodec::interact_parameters(request);
        // Wire shape: 1 bit (interactable) + 128 bits (GUID) + 1 bit (counter) + 16 bits (counter) + 1 bit (zone) + 16 bits (zone) = 163 bits
        assert((block.bit_pos() == 1 + 128 + 1 + 16 + 1 + 16));

        const uint8_t* data = block.data();
        const size_t len = (block.bit_pos() + 7) / 8;
        size_t at = 0;

        // Read back field by field with ue5:: primitives in exact write order
        assert((ue5::read_bits(data, len, at, 1) == 1)); // interactable present
        const uint32_t lo = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
        const uint32_t hi = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
        const uint64_t read_obj = static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
        assert((read_obj == expected_comp.ObjectId));
        assert((ue5::read_bits(data, len, at, 32) == expected_comp.ServerId));
        assert((ue5::read_bits(data, len, at, 32) == expected_comp.Randomizer));
        assert((ue5::read_bits(data, len, at, 1) == 1)); // counter present
        assert((ue5::read_bits(data, len, at, 16) == 50));
        assert((ue5::read_bits(data, len, at, 1) == 1)); // zone present
        assert((ue5::read_bits(data, len, at, 16) == MountLinkCodec::kRiderZone));
        assert((at == block.bit_pos()));

        // Read back through HomeAttunementCodec::read_interact
        const auto decoded = HomeAttunementCodec::read_interact(data, len, 0, block.bit_pos());
        assert((decoded.has_value()));
        assert((decoded->counter == 50));
        assert((decoded->zone_id.has_value()));
        assert((*decoded->zone_id == MountLinkCodec::kRiderZone));
        assert((names_mount_interactable(mount, decoded->interactable)));
        assert((mount_interact_requests_mounting(mount, decoded->interactable, decoded->zone_id)));

        // When zone_id is absent: 147 bits (1 + 128 + 1 + 16 + 1), rejected by mount_interact_requests_mounting
        HomeAttunementCodec::InteractRequest no_zone_request = request;
        no_zone_request.zone_id = std::nullopt;
        const auto no_zone_block = HomeAttunementCodec::interact_parameters(no_zone_request);
        assert((no_zone_block.bit_pos() == 1 + 128 + 1 + 16 + 1));

        const uint8_t* nz_data = no_zone_block.data();
        const size_t nz_len = (no_zone_block.bit_pos() + 7) / 8;
        size_t nz_at = 0;
        assert((ue5::read_bits(nz_data, nz_len, nz_at, 1) == 1)); // interactable present
        nz_at += 128; // skip GUID
        assert((ue5::read_bits(nz_data, nz_len, nz_at, 1) == 1)); // counter present
        nz_at += 16;  // skip counter
        assert((ue5::read_bits(nz_data, nz_len, nz_at, 1) == 0)); // zone absent
        assert((nz_at == no_zone_block.bit_pos()));

        const auto nz_decoded = HomeAttunementCodec::read_interact(nz_data, nz_len, 0, no_zone_block.bit_pos());
        assert((nz_decoded.has_value()));
        assert((!nz_decoded->zone_id.has_value()));
        assert((names_mount_interactable(mount, nz_decoded->interactable)));
        assert((!mount_interact_requests_mounting(mount, nz_decoded->interactable, nz_decoded->zone_id)));
    }

    std::cout << "test_mount_interaction_edges: ok\n";
    return 0;
}
