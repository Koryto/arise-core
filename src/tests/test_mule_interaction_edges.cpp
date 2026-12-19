// The layout these edge cases run against is cited in src/tests/test_mule_interaction.cpp
// (docs/trading.md). The bit counts and values asserted below are this code's own
// output at the edges, pinned so that a change shows; they are not captured
// values, and where one disagrees with a capture the capture is right.

// Edge cases, boundaries and permutations for crate mule saddle-bag decisions, mount parts, and RPC 78 wire encoding.
#include "net/character/mule_interaction.h"
#include "net/npc/mount_channels.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/home_attunement_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/mount_link_codec.h"
#include "protocol/emit/pawn_rpc_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <array>
#include <cstdint>
#include <iostream>
#include <optional>
#include <vector>

using aoc::net::kMountGuidStride;
using aoc::net::kPlaceCrateZone;
using aoc::net::MountLayout;
using aoc::net::MountPart;
using aoc::net::MuleAction;
using aoc::net::MuleDecision;
using aoc::net::decide_mule_interaction;
using aoc::net::part_of_own_mount;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::HomeAttunementCodec;
using aoc::protocol::emit::MountLinkCodec;
using aoc::protocol::emit::PawnRpcCodec;

int main() {
    // ---- 1. Constant values and enum distinctness ----------------------------
    // The mount slot stride is 32 GUIDs, Place Crate is zone 0, and RiderZone is 2.
    assert((kMountGuidStride == 32));
    assert((kPlaceCrateZone == 0));
    assert((MountLinkCodec::kRiderZone == 2));
    assert((MountLayout::kInteractable == 20));
    assert((MountLayout::kSaddleBagInteract1 == 24));
    assert((MountLayout::kSaddleBagInteract2 == 28));
    assert((MountPart::NotOwn != MountPart::Interactable));
    assert((MountPart::Interactable != MountPart::SaddleBag1));
    assert((MountPart::SaddleBag1 != MountPart::SaddleBag2));
    assert((MountPart::SaddleBag2 != MountPart::Other));
    assert((MuleAction::None != MuleAction::Ride));
    assert((MuleAction::Ride != MuleAction::Load));
    assert((MuleAction::Load != MuleAction::Unload));
    assert((MuleAction::Unload != MuleAction::Empty));
    assert((MuleAction::Empty != MuleAction::Full));

    // Default-constructed MuleDecision has action None, bag -1, and zone 2 (kRiderZone).
    const MuleDecision def_decision{};
    assert((def_decision.action == MuleAction::None));
    assert((def_decision.bag == -1));
    assert((def_decision.zone == MountLinkCodec::kRiderZone));

    // ---- 2. part_of_own_mount: actor validation and field matching -----------
    const FIntrepidNetworkGUID actor{8000000ULL, 55u, 987654321u};

    // Zero ObjectId on actor rejects any target as NotOwn.
    assert((part_of_own_mount(FIntrepidNetworkGUID{0ULL, 55u, 987654321u}, actor, true) == MountPart::NotOwn));
    assert((part_of_own_mount(FIntrepidNetworkGUID{0ULL, 55u, 987654321u}, FIntrepidNetworkGUID{0ULL, 55u, 987654321u}, true) == MountPart::NotOwn));

    // ServerId mismatch rejects as NotOwn at, below, and above actor's ServerId.
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{8000020ULL, 54u, 987654321u}, true) == MountPart::NotOwn));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{8000020ULL, 56u, 987654321u}, true) == MountPart::NotOwn));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{8000020ULL, 0u, 987654321u}, true) == MountPart::NotOwn));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{8000020ULL, 0xFFFFFFFFu, 987654321u}, true) == MountPart::NotOwn));

    // Randomizer mismatch rejects as NotOwn at, below, and above actor's Randomizer.
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{8000020ULL, 55u, 987654320u}, true) == MountPart::NotOwn));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{8000020ULL, 55u, 987654322u}, true) == MountPart::NotOwn));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{8000020ULL, 55u, 0u}, true) == MountPart::NotOwn));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{8000020ULL, 55u, 0xFFFFFFFFu}, true) == MountPart::NotOwn));

    // Lower boundary: target.ObjectId == actor.ObjectId - 1 is NotOwn, actor.ObjectId (offset 0) is Other.
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{8000000ULL - 1ULL, 55u, 987654321u}, true) == MountPart::NotOwn));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{8000000ULL, 55u, 987654321u}, true) == MountPart::Other));

    // Upper boundary: offset 31 (actor + 31) is inside [actor, actor + 32) and returns Other; offset 32 and 33 return NotOwn.
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{8000000ULL + 31ULL, 55u, 987654321u}, true) == MountPart::Other));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{8000000ULL + 32ULL, 55u, 987654321u}, true) == MountPart::NotOwn));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{8000000ULL + 33ULL, 55u, 987654321u}, true) == MountPart::NotOwn));

    // High 64-bit object IDs verify arithmetic without 32-bit truncation.
    const FIntrepidNetworkGUID high_actor{(1ULL << 36) | 500000ULL, 77u, 11223344u};
    assert((part_of_own_mount(high_actor, FIntrepidNetworkGUID{high_actor.ObjectId + 20ULL, 77u, 11223344u}, true) == MountPart::Interactable));
    assert((part_of_own_mount(high_actor, FIntrepidNetworkGUID{high_actor.ObjectId + 24ULL, 77u, 11223344u}, true) == MountPart::SaddleBag1));
    assert((part_of_own_mount(high_actor, FIntrepidNetworkGUID{high_actor.ObjectId + 28ULL, 77u, 11223344u}, true) == MountPart::SaddleBag2));
    assert((part_of_own_mount(high_actor, FIntrepidNetworkGUID{high_actor.ObjectId + 31ULL, 77u, 11223344u}, true) == MountPart::Other));
    assert((part_of_own_mount(high_actor, FIntrepidNetworkGUID{high_actor.ObjectId + 32ULL, 77u, 11223344u}, true) == MountPart::NotOwn));

    // ---- 3. part_of_own_mount: subobject offsets and saddle_bags flag --------
    // Ride interactable (+20) resolves to Interactable with or without saddle bags; immediate neighbors (+19, +21) resolve to Other.
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{actor.ObjectId + 19ULL, 55u, 987654321u}, true) == MountPart::Other));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{actor.ObjectId + 20ULL, 55u, 987654321u}, true) == MountPart::Interactable));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{actor.ObjectId + 21ULL, 55u, 987654321u}, true) == MountPart::Other));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{actor.ObjectId + 20ULL, 55u, 987654321u}, false) == MountPart::Interactable));

    // SaddleBagInteract1 (+24) requires saddle_bags=true; neighbors (+22, +23, +25) are Other.
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{actor.ObjectId + 22ULL, 55u, 987654321u}, true) == MountPart::Other));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{actor.ObjectId + 23ULL, 55u, 987654321u}, true) == MountPart::Other));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{actor.ObjectId + 24ULL, 55u, 987654321u}, true) == MountPart::SaddleBag1));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{actor.ObjectId + 25ULL, 55u, 987654321u}, true) == MountPart::Other));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{actor.ObjectId + 24ULL, 55u, 987654321u}, false) == MountPart::Other));

    // SaddleBagInteract2 (+28) requires saddle_bags=true; neighbors (+26, +27, +29, +30) are Other.
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{actor.ObjectId + 26ULL, 55u, 987654321u}, true) == MountPart::Other));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{actor.ObjectId + 27ULL, 55u, 987654321u}, true) == MountPart::Other));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{actor.ObjectId + 28ULL, 55u, 987654321u}, true) == MountPart::SaddleBag2));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{actor.ObjectId + 29ULL, 55u, 987654321u}, true) == MountPart::Other));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{actor.ObjectId + 30ULL, 55u, 987654321u}, true) == MountPart::Other));
    assert((part_of_own_mount(actor, FIntrepidNetworkGUID{actor.ObjectId + 28ULL, 55u, 987654321u}, false) == MountPart::Other));

    // Complete partition of all 32 offsets [0..31] for mounts with and without saddle bags.
    for (uint64_t off = 0; off < kMountGuidStride; ++off) {
        const FIntrepidNetworkGUID target{actor.ObjectId + off, actor.ServerId, actor.Randomizer};
        const MountPart with_bags = part_of_own_mount(actor, target, true);
        const MountPart without_bags = part_of_own_mount(actor, target, false);

        if (off == 20) {
            assert((with_bags == MountPart::Interactable));
            assert((without_bags == MountPart::Interactable));
        } else if (off == 24) {
            assert((with_bags == MountPart::SaddleBag1));
            assert((without_bags == MountPart::Other));
        } else if (off == 28) {
            assert((with_bags == MountPart::SaddleBag2));
            assert((without_bags == MountPart::Other));
        } else {
            assert((with_bags == MountPart::Other));
            assert((without_bags == MountPart::Other));
        }
    }

    // ---- 4. Complete Cartesian product for saddle bag decisions (no ZoneID) ---
    // Enumerate (crate on back: 2) x (bag 1 loaded: 2) x (bag 2 loaded: 2) x (which bag is named: 2) = 16 combinations.
    // Combinations not pinned in test_mule_interaction:
    // Empty hands, both bags empty, SaddleBag1: returns Empty, bag 0.
    assert((decide_mule_interaction(std::nullopt, MountPart::SaddleBag1, false, std::array<bool, 2>{false, false}, false) ==
            MuleDecision{MuleAction::Empty, 0, MountLinkCodec::kRiderZone}));
    // Empty hands, bag 1 loaded and bag 2 empty, SaddleBag1: returns Unload, bag 0.
    assert((decide_mule_interaction(std::nullopt, MountPart::SaddleBag1, false, std::array<bool, 2>{true, false}, false) ==
            MuleDecision{MuleAction::Unload, 0, MountLinkCodec::kRiderZone}));
    // Empty hands, both bags empty, SaddleBag2: returns Empty, bag 1.
    assert((decide_mule_interaction(std::nullopt, MountPart::SaddleBag2, false, std::array<bool, 2>{false, false}, false) ==
            MuleDecision{MuleAction::Empty, 1, MountLinkCodec::kRiderZone}));
    // Empty hands, bag 1 loaded and bag 2 empty, SaddleBag2: returns Empty on bag 2 even with bag 1 loaded.
    assert((decide_mule_interaction(std::nullopt, MountPart::SaddleBag2, false, std::array<bool, 2>{true, false}, false) ==
            MuleDecision{MuleAction::Empty, 1, MountLinkCodec::kRiderZone}));
    // Empty hands, both bags loaded, SaddleBag2: returns Unload, bag 1.
    assert((decide_mule_interaction(std::nullopt, MountPart::SaddleBag2, false, std::array<bool, 2>{true, true}, false) ==
            MuleDecision{MuleAction::Unload, 1, MountLinkCodec::kRiderZone}));
    // Crate in hands, both bags empty, SaddleBag2: loads into bag 1.
    assert((decide_mule_interaction(std::nullopt, MountPart::SaddleBag2, true, std::array<bool, 2>{false, false}, false) ==
            MuleDecision{MuleAction::Load, 1, MountLinkCodec::kRiderZone}));
    // Crate in hands, bag 1 loaded and bag 2 empty, SaddleBag2: loads into bag 1 even with bag 0 loaded.
    assert((decide_mule_interaction(std::nullopt, MountPart::SaddleBag2, true, std::array<bool, 2>{true, false}, false) ==
            MuleDecision{MuleAction::Load, 1, MountLinkCodec::kRiderZone}));
    // Crate in hands, both bags loaded, SaddleBag2: returns Full, bag 1.
    assert((decide_mule_interaction(std::nullopt, MountPart::SaddleBag2, true, std::array<bool, 2>{true, true}, false) ==
            MuleDecision{MuleAction::Full, 1, MountLinkCodec::kRiderZone}));

    // Comprehensive matrix sweep over all 16 states for nullopt and explicit zone 0 (kPlaceCrateZone).
    for (const bool crate : {false, true}) {
        for (const bool b1 : {false, true}) {
            for (const bool b2 : {false, true}) {
                for (const auto part : {MountPart::SaddleBag1, MountPart::SaddleBag2}) {
                    const std::array<bool, 2> bags{b1, b2};
                    const int bag_idx = (part == MountPart::SaddleBag1) ? 0 : 1;
                    const bool loaded = bags[static_cast<size_t>(bag_idx)];
                    const MuleAction expected_action =
                        crate ? (loaded ? MuleAction::Full : MuleAction::Load)
                              : (loaded ? MuleAction::Unload : MuleAction::Empty);
                    const MuleDecision expected{expected_action, bag_idx, MountLinkCodec::kRiderZone};

                    // std::nullopt (client leaves ZoneID unwritten)
                    assert((decide_mule_interaction(std::nullopt, part, crate, bags, false) == expected));
                    // Explicit kPlaceCrateZone (0) behaves identically to nullopt
                    assert((decide_mule_interaction(kPlaceCrateZone, part, crate, bags, false) == expected));
                }
            }
        }
    }

    // ---- 5. ZoneID cases on saddle bags: zone 2 (Ride) and invalid zones -----
    // ZoneID 2 on SaddleBag1 rides for all combinations of crate, bag states, and riding flag.
    for (const bool crate : {false, true}) {
        for (const bool b1 : {false, true}) {
            for (const bool b2 : {false, true}) {
                const std::array<bool, 2> bags{b1, b2};
                // Unridden
                assert((decide_mule_interaction(MountLinkCodec::kRiderZone, MountPart::SaddleBag1, crate, bags, false) ==
                        MuleDecision{MuleAction::Ride, -1, MountLinkCodec::kRiderZone}));
                // Already riding: ZoneID 2 still reports Ride because line 88 precedes the riding refusal
                assert((decide_mule_interaction(MountLinkCodec::kRiderZone, MountPart::SaddleBag1, crate, bags, true) ==
                        MuleDecision{MuleAction::Ride, -1, MountLinkCodec::kRiderZone}));
                assert((decide_mule_interaction(MountLinkCodec::kRiderZone, MountPart::SaddleBag2, crate, bags, true) ==
                        MuleDecision{MuleAction::Ride, -1, MountLinkCodec::kRiderZone}));
            }
        }
    }

    // Saddle bags have only inputs 0 and 2: zone 1, zone 3, zone 4, and UINT16_MAX are rejected on SaddleBag2.
    assert((decide_mule_interaction(uint16_t{1}, MountPart::SaddleBag2, true, std::array<bool, 2>{false, false}, false) == MuleDecision{}));
    assert((decide_mule_interaction(uint16_t{3}, MountPart::SaddleBag2, true, std::array<bool, 2>{false, false}, false) == MuleDecision{}));
    assert((decide_mule_interaction(uint16_t{4}, MountPart::SaddleBag1, false, std::array<bool, 2>{true, true}, false) == MuleDecision{}));
    assert((decide_mule_interaction(uint16_t{4}, MountPart::SaddleBag2, false, std::array<bool, 2>{true, true}, false) == MuleDecision{}));
    assert((decide_mule_interaction(UINT16_MAX, MountPart::SaddleBag1, true, std::array<bool, 2>{false, false}, false) == MuleDecision{}));
    assert((decide_mule_interaction(UINT16_MAX, MountPart::SaddleBag2, true, std::array<bool, 2>{false, false}, false) == MuleDecision{}));

    // ---- 6. Riding refusal on saddle bags ------------------------------------
    // When riding=true, loading or emptying saddle bags (ZoneID nullopt or 0) returns empty MuleDecision{}.
    assert((decide_mule_interaction(std::nullopt, MountPart::SaddleBag2, true, std::array<bool, 2>{false, false}, true) == MuleDecision{}));
    assert((decide_mule_interaction(std::nullopt, MountPart::SaddleBag2, false, std::array<bool, 2>{true, true}, true) == MuleDecision{}));
    assert((decide_mule_interaction(std::nullopt, MountPart::SaddleBag1, false, std::array<bool, 2>{true, false}, true) == MuleDecision{}));
    assert((decide_mule_interaction(std::nullopt, MountPart::SaddleBag1, true, std::array<bool, 2>{true, true}, true) == MuleDecision{}));
    assert((decide_mule_interaction(kPlaceCrateZone, MountPart::SaddleBag1, true, std::array<bool, 2>{false, false}, true) == MuleDecision{}));
    assert((decide_mule_interaction(kPlaceCrateZone, MountPart::SaddleBag2, false, std::array<bool, 2>{false, true}, true) == MuleDecision{}));

    // ---- 7. Pass-through for every other 78 on the player's own mount --------
    // Interactable and Other pass through ZoneID unchanged, defaulting to kRiderZone when nullopt.
    assert((decide_mule_interaction(std::nullopt, MountPart::Interactable, false, std::array<bool, 2>{false, false}, false) ==
            MuleDecision{MuleAction::Ride, -1, MountLinkCodec::kRiderZone}));
    assert((decide_mule_interaction(std::nullopt, MountPart::Other, false, std::array<bool, 2>{true, true}, false) ==
            MuleDecision{MuleAction::Ride, -1, MountLinkCodec::kRiderZone}));
    assert((decide_mule_interaction(uint16_t{1}, MountPart::Interactable, false, std::array<bool, 2>{false, false}, false) ==
            MuleDecision{MuleAction::Ride, -1, 1}));
    assert((decide_mule_interaction(uint16_t{3}, MountPart::Interactable, false, std::array<bool, 2>{false, false}, false) ==
            MuleDecision{MuleAction::Ride, -1, 3}));
    assert((decide_mule_interaction(UINT16_MAX, MountPart::Interactable, false, std::array<bool, 2>{false, false}, false) ==
            MuleDecision{MuleAction::Ride, -1, UINT16_MAX}));

    assert((decide_mule_interaction(uint16_t{0}, MountPart::Other, false, std::array<bool, 2>{false, false}, false) ==
            MuleDecision{MuleAction::Ride, -1, 0}));
    assert((decide_mule_interaction(uint16_t{1}, MountPart::Other, false, std::array<bool, 2>{false, false}, false) ==
            MuleDecision{MuleAction::Ride, -1, 1}));
    assert((decide_mule_interaction(uint16_t{2}, MountPart::Other, false, std::array<bool, 2>{false, false}, false) ==
            MuleDecision{MuleAction::Ride, -1, 2}));
    assert((decide_mule_interaction(uint16_t{3}, MountPart::Other, false, std::array<bool, 2>{false, false}, false) ==
            MuleDecision{MuleAction::Ride, -1, 3}));
    assert((decide_mule_interaction(UINT16_MAX, MountPart::Other, false, std::array<bool, 2>{false, false}, false) ==
            MuleDecision{MuleAction::Ride, -1, UINT16_MAX}));

    // Pass-through continues even when riding=true, since non-saddlebag parts return before the riding refusal.
    assert((decide_mule_interaction(std::nullopt, MountPart::Interactable, true, std::array<bool, 2>{true, true}, true) ==
            MuleDecision{MuleAction::Ride, -1, MountLinkCodec::kRiderZone}));
    assert((decide_mule_interaction(uint16_t{5}, MountPart::Other, true, std::array<bool, 2>{false, false}, true) ==
            MuleDecision{MuleAction::Ride, -1, 5}));

    // ---- 8. MountPart::NotOwn refuses all interactions -----------------------
    // Any interaction naming NotOwn returns empty MuleDecision{} regardless of ZoneID, crate, bags, or riding.
    assert((decide_mule_interaction(std::nullopt, MountPart::NotOwn, false, std::array<bool, 2>{false, false}, false) == MuleDecision{}));
    assert((decide_mule_interaction(uint16_t{0}, MountPart::NotOwn, true, std::array<bool, 2>{true, true}, false) == MuleDecision{}));
    assert((decide_mule_interaction(uint16_t{1}, MountPart::NotOwn, false, std::array<bool, 2>{false, false}, false) == MuleDecision{}));
    assert((decide_mule_interaction(MountLinkCodec::kRiderZone, MountPart::NotOwn, false, std::array<bool, 2>{false, false}, false) == MuleDecision{}));
    assert((decide_mule_interaction(uint16_t{3}, MountPart::NotOwn, true, std::array<bool, 2>{false, false}, true) == MuleDecision{}));
    assert((decide_mule_interaction(UINT16_MAX, MountPart::NotOwn, true, std::array<bool, 2>{true, true}, true) == MuleDecision{}));

    // ---- 9. Wire serialization round-trip with ue5:: primitives --------------
    // 147-bit load request on SaddleBag1: 1 bit flag, 128-bit GUID, 1 bit flag, 16-bit counter, 1 bit flag (zone absent).
    {
        const FIntrepidNetworkGUID sb1_guid{actor.ObjectId + MountLayout::kSaddleBagInteract1, actor.ServerId, actor.Randomizer};
        HomeAttunementCodec::InteractRequest req147;
        req147.interactable = sb1_guid;
        req147.counter = 42;
        req147.zone_id = std::nullopt;

        const auto block147 = HomeAttunementCodec::interact_parameters(req147);
        assert((block147.bit_pos() == 1 + 128 + 1 + 16 + 1));

        const uint8_t* data = block147.data();
        const size_t len = (block147.bit_pos() + 7) / 8;
        size_t at = 0;

        assert((ue5::read_bits(data, len, at, 1) == 1));  // interactable present
        const uint32_t lo = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
        const uint32_t hi = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
        const uint64_t read_obj = static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
        assert((read_obj == sb1_guid.ObjectId));
        assert((ue5::read_bits(data, len, at, 32) == sb1_guid.ServerId));
        assert((ue5::read_bits(data, len, at, 32) == sb1_guid.Randomizer));
        assert((ue5::read_bits(data, len, at, 1) == 1));   // counter present
        assert((ue5::read_bits(data, len, at, 16) == 42)); // counter value
        assert((ue5::read_bits(data, len, at, 1) == 0));   // zone absent
        assert((at == block147.bit_pos()));

        const auto decoded = HomeAttunementCodec::read_interact(data, len, 0, block147.bit_pos());
        assert((decoded.has_value()));
        assert((decoded->counter == 42));
        assert((!decoded->zone_id.has_value()));

        const auto part = part_of_own_mount(actor, decoded->interactable, true);
        assert((part == MountPart::SaddleBag1));
        assert((decide_mule_interaction(decoded->zone_id, part, true, std::array<bool, 2>{false, true}, false) ==
                MuleDecision{MuleAction::Load, 0, MountLinkCodec::kRiderZone}));
    }

    // 163-bit ride request on SaddleBag2: 147 bits + 16-bit ZoneID (2).
    {
        const FIntrepidNetworkGUID sb2_guid{actor.ObjectId + MountLayout::kSaddleBagInteract2, actor.ServerId, actor.Randomizer};
        HomeAttunementCodec::InteractRequest req163;
        req163.interactable = sb2_guid;
        req163.counter = 99;
        req163.zone_id = MountLinkCodec::kRiderZone;  // 2

        const auto block163 = HomeAttunementCodec::interact_parameters(req163);
        assert((block163.bit_pos() == 1 + 128 + 1 + 16 + 1 + 16));

        const uint8_t* data = block163.data();
        const size_t len = (block163.bit_pos() + 7) / 8;
        size_t at = 0;

        assert((ue5::read_bits(data, len, at, 1) == 1));  // interactable present
        at += 128;  // skip GUID
        assert((ue5::read_bits(data, len, at, 1) == 1));   // counter present
        assert((ue5::read_bits(data, len, at, 16) == 99)); // counter value
        assert((ue5::read_bits(data, len, at, 1) == 1));   // zone present
        assert((ue5::read_bits(data, len, at, 16) == MountLinkCodec::kRiderZone));
        assert((at == block163.bit_pos()));

        const auto decoded = HomeAttunementCodec::read_interact(data, len, 0, block163.bit_pos());
        assert((decoded.has_value()));
        assert((decoded->zone_id.has_value() && *decoded->zone_id == MountLinkCodec::kRiderZone));

        const auto part = part_of_own_mount(actor, decoded->interactable, true);
        assert((part == MountPart::SaddleBag2));
        assert((decide_mule_interaction(decoded->zone_id, part, true, std::array<bool, 2>{true, true}, false) ==
                MuleDecision{MuleAction::Ride, -1, MountLinkCodec::kRiderZone}));
    }

    // Full RPC 78 bunch block parsed with ue5::read_sip and ue5::read_serialize_int.
    {
        const FIntrepidNetworkGUID sb2_guid{actor.ObjectId + MountLayout::kSaddleBagInteract2, actor.ServerId, actor.Randomizer};
        HomeAttunementCodec::InteractRequest req;
        req.interactable = sb2_guid;
        req.counter = 7;
        req.zone_id = kPlaceCrateZone;  // explicit 0

        const auto params = HomeAttunementCodec::interact_parameters(req);
        const auto rpc_block = PawnRpcCodec::block(HomeAttunementCodec::kServerInteractWithInteractableComponent, params);

        const uint8_t* data = rpc_block.data();
        const size_t len = (rpc_block.bit_pos() + 7) / 8;
        size_t at = 0;

        assert((ue5::read_bits(data, len, at, 1) == 0));  // bRepLayout = 0 (an RPC)
        assert((ue5::read_bits(data, len, at, 1) == 1));  // on channel's actor
        const uint64_t total_payload_bits = ue5::read_sip(data, len, at);
        const size_t payload_start = at;
        const uint32_t field_idx = ue5::read_serialize_int(data, len, at, PawnRpcCodec::kFieldMax + 1);
        assert((field_idx == HomeAttunementCodec::kServerInteractWithInteractableComponent));
        const uint64_t param_bits = ue5::read_sip(data, len, at);
        assert((param_bits == params.bit_pos()));
        assert((payload_start + total_payload_bits == at + param_bits));

        const auto decoded = HomeAttunementCodec::read_interact(data, len, at, param_bits);
        assert((decoded.has_value()));
        assert((decoded->zone_id.has_value() && *decoded->zone_id == kPlaceCrateZone));

        const auto part = part_of_own_mount(actor, decoded->interactable, true);
        assert((part == MountPart::SaddleBag2));
        assert((decide_mule_interaction(decoded->zone_id, part, false, std::array<bool, 2>{true, true}, false) ==
                MuleDecision{MuleAction::Unload, 1, MountLinkCodec::kRiderZone}));

        at += static_cast<size_t>(param_bits);
        assert((at == rpc_block.bit_pos()));
    }

    // ---- 10. Mule state lifecycle: sequential transitions ---------------------
    // Drive the crate mule through a multi-step sequence checking state after each step.
    {
        std::array<bool, 2> mule_bags{false, false};
        bool player_has_crate = true;
        bool player_riding = false;

        // Step 1: Place crate into empty saddle bag 1.
        const auto step1 = decide_mule_interaction(std::nullopt, MountPart::SaddleBag1, player_has_crate, mule_bags, player_riding);
        assert((step1 == MuleDecision{MuleAction::Load, 0, MountLinkCodec::kRiderZone}));
        mule_bags[0] = true;
        player_has_crate = false;

        // Step 2: Unload crate from loaded saddle bag 1.
        const auto step2 = decide_mule_interaction(std::nullopt, MountPart::SaddleBag1, player_has_crate, mule_bags, player_riding);
        assert((step2 == MuleDecision{MuleAction::Unload, 0, MountLinkCodec::kRiderZone}));
        mule_bags[0] = false;
        player_has_crate = true;

        // Step 3: Fill both bags (e.g. from trade depot).
        mule_bags = {true, true};
        const auto step3a = decide_mule_interaction(std::nullopt, MountPart::SaddleBag1, player_has_crate, mule_bags, player_riding);
        assert((step3a == MuleDecision{MuleAction::Full, 0, MountLinkCodec::kRiderZone}));
        const auto step3b = decide_mule_interaction(std::nullopt, MountPart::SaddleBag2, player_has_crate, mule_bags, player_riding);
        assert((step3b == MuleDecision{MuleAction::Full, 1, MountLinkCodec::kRiderZone}));

        // Step 4: Empty bag 0; interacting with bag 0 says Empty, bag 1 unloads.
        mule_bags = {false, true};
        player_has_crate = false;
        const auto step4a = decide_mule_interaction(std::nullopt, MountPart::SaddleBag1, player_has_crate, mule_bags, player_riding);
        assert((step4a == MuleDecision{MuleAction::Empty, 0, MountLinkCodec::kRiderZone}));
        const auto step4b = decide_mule_interaction(std::nullopt, MountPart::SaddleBag2, player_has_crate, mule_bags, player_riding);
        assert((step4b == MuleDecision{MuleAction::Unload, 1, MountLinkCodec::kRiderZone}));
        mule_bags[1] = false;

        // Step 5: Mount mule via saddle bag 2 (ZoneID 2).
        const auto step5 = decide_mule_interaction(MountLinkCodec::kRiderZone, MountPart::SaddleBag2, player_has_crate, mule_bags, player_riding);
        assert((step5 == MuleDecision{MuleAction::Ride, -1, MountLinkCodec::kRiderZone}));
        player_riding = true;

        // Step 6: While riding, saddle bag crate interactions are refused.
        const auto step6 = decide_mule_interaction(std::nullopt, MountPart::SaddleBag1, player_has_crate, mule_bags, player_riding);
        assert((step6 == MuleDecision{}));

        // Step 7: Dismount and mount via ride input (+20).
        player_riding = false;
        const auto step7 = decide_mule_interaction(std::nullopt, MountPart::Interactable, player_has_crate, mule_bags, player_riding);
        assert((step7 == MuleDecision{MuleAction::Ride, -1, MountLinkCodec::kRiderZone}));
    }

    std::cout << "test_mule_interaction_edges: ok\n";
    return 0;
}
