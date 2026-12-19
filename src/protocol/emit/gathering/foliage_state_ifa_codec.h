#pragma once
// AIntrepidStateIFA: the actor a world foliage cell opens so its
// IntrepidFoliageStateComponent sub-objects exist for the client to read
// `bInteractObject`/`IndexedStates` off (docs/gathering-wire.md
// "AIntrepidStateIFA open"). Proven bit-exact against
// `src/protocol/tools/reference wire vector` (replay ch146
// pkt354-355, 4715 payload bits): the export section [0,1473), SerializeNewActor
// [1473,1941), the actor's own content block [1941,2479) and three
// IntrepidFoliageStateComponent blocks [2479,3187), [3187,3951), [3951,4715).
//
// Before this codec the server never opened one of these actors at all --
// `FoliageStateActorLookup` stayed at 0 in a live memory probe while
// `FoliageActorLookup` (the foliage instances themselves) held 21 -- which is
// why the client never drew an "F Interact" prompt over a tree.
#include "protocol/emit/actor_movement_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/floating_text_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/package_map_exporter.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

// One entry of a component's `IndexedStates` map (client type layout,
// 306-320). Sent after a harvest depletes the instance (States=3/Empty); not
// wired into the harvest flow yet (docs/open-defects.md).
struct FoliageComponentItem {
    uint32_t rep_id = 0;
    uint8_t  states = 0;
    uint16_t key = 0;
};

// One IntrepidGatherableFISMC sub-object. `items` absent writes the 283-bit
// map-less form a retail component can carry (replay ch165 FISMC#11);
// present (even empty) writes the field-4 IndexedStates map, whole bits
// `1 + 4*32 + 32*deleted.size() + 56*items.size()`. `base_key` is the
// previous ArrayReplicationKey this connection was sent for this component
// (0 on a fresh open, the coconut reopen's own 3778 on a dormancy reopen,
// `captured_ifa_coconut_pkt1082.meta.txt:39`); `deleted` are the RepIDs
// leaving the map, written before the changed items -- the same
// header-then-deletions-then-changes order `CalloutQueueCodec::write_header`
// already uses (`callout_queue_codec.h:87-94`).
struct FoliageComponentFields {
    std::string uuid_name = "IntrepidGatherableFISMC";
    int32_t uuid_number = 0;
    uint32_t array_rep_key = 0;
    uint32_t base_key = 0;
    std::vector<uint32_t> deleted;
    std::optional<std::vector<FoliageComponentItem>> items;
};

// The cell's own identity and placement, everything `open_payload` needs
// beyond the per-connection GUIDs.
struct FoliageCellOpenFields {
    FIntrepidNetworkGUID actor;             // component GUIDs are actor+2, +4, ... (same ServerId/Randomizer)
    double x_cm = 0, y_cm = 0, z_cm = 0;
    // AuthServerID, handle 1 of the actor's own content block. 0 for an
    // actor this server owns; a foreign shard's id otherwise -- configurable
    // per catalog (design/foliage-cells.json "auth_server_id",
    // docs/gathering-wire.md).
    uint32_t h1 = 0;
    std::string foliage_name;
    int32_t foliage_name_number = 0;
    // A node-layout foliage actor carries its node's yaw in SerializeNewActor
    // (as a compressed-short rotator) and in FRepMovement (byte rotation):
    // Winstead's open, node yaw -40.79 deg, sends short 58110 = 319.21 deg and
    // byte 227 (src/protocol/tools/captured_node_ifa_winstead_f720.json,
    // docs/gathering-wire.md "Node-layout foliage"). A world cell sends neither
    // (all three rotation flags 0), which unset keeps bit for bit.
    std::optional<double> yaw_deg;
    std::vector<FoliageComponentFields> components;
};

class FoliageStateIfaCodec {
public:
    // Default__IntrepidStateIFA, outer /Script/Foliage
    // (reference wire vector [0,297)).
    static constexpr uint64_t kCdoObjectId = 0xfdda8bf60590e119ULL;
    static constexpr uint32_t kCdoChecksum = 0xb3c1ad52u;
    static constexpr uint64_t kFoliagePackageObjectId = 0xb04c85695bb124a9ULL; // /Script/Foliage
    // IntrepidFoliageStateComponent, same outer package referenced by GUID
    // only (the export section names it once already) ([1025,1473)).
    static constexpr uint64_t kComponentClassObjectId = 0x7c556aab7afad2e5ULL;
    static constexpr uint32_t kComponentClassChecksum = 0x1ca71698u;

    // The two classes this actor's open carries. Every open re-exports them
    // (docs/gathering-wire.md "AIntrepidStateIFA open" -- "Later opens": the
    // replay's 15 captured IFA opens all carry a bit-identical 1473-bit
    // export section; the "export once per connection" optimization a live
    // coconut capture's later opens hint at is not reproduced here).
    static std::vector<ExportEntry> exports();

    // SerializeNewActor: actor/archetype/level GUIDs, then the cell's
    // location as a quantized vector at scale 10 (0.1 cm units, header 88 =
    // 0x40|24 in the fixture). No rotation, scale or velocity -- all three
    // "has" flags are 0 in the fixture. Forwards to the shared free function
    // (component_block.h) with this class's own CDO as the archetype --
    // moved there so LootPileCodec can call the same function with its own
    // archetype (docs/gathering-wire.md "Loot piles across all captures").
    static void new_actor(BunchWriter& out, const FIntrepidNetworkGUID& actor,
                          double x_cm, double y_cm, double z_cm, std::optional<double> yaw_deg = std::nullopt) {
        aoc::protocol::emit::new_actor(out, actor, kCdoObjectId, x_cm, y_cm, z_cm,
                                       yaw_deg ? std::optional<std::array<double, 3>>{{0.0, *yaw_deg, 0.0}}
                                               : std::nullopt);
    }

    // The actor's own content block: h1 (AuthServerID), h7 (FRepMovement,
    // the cell at rest), h8 (RemoteRole=SimulatedProxy), h16 (Role=Authority)
    // and h19 (FoliageName).
    static BunchWriter actor_block(uint32_t h1, double x_cm, double y_cm, double z_cm,
                                   const std::string& foliage_name, int32_t foliage_name_number,
                                   std::optional<double> yaw_deg = std::nullopt);

    // One IntrepidGatherableFISMC sub-object.
    static BunchWriter component(const FIntrepidNetworkGUID& guid, const FoliageComponentFields& fields);

    // The whole open: exports (when `with_exports`), SerializeNewActor, the
    // actor block and one block per component, laid out the way
    // `open_fragments` (net/npc/npc_emitter.h) splits an N-fragment chain.
    // `exports_end_bit` receives the split point, the same convention
    // `build_monster_payload` uses -- 0 when `with_exports` is false, which
    // is exactly what `open_fragments` reads as "no export section" (the
    // dormancy-reopen shape it fragments without exports, docs/gathering-
    // wire.md "Depletion on the wire", "N-fragment opens").
    //
    // A fresh open re-exports (`with_exports=true`, the default), as the
    // replay does on every one of its 15 captured IFA opens (bit-identical
    // 1473-bit export sections). A post-harvest reopen sends
    // `with_exports=false` -- the client already knows the class
    // (docs/gathering-wire.md "Later opens", "No exports"; bit-exact against
    // `reference wire vector`, 5139 bits).
    static size_t open_payload(const FoliageCellOpenFields& cell, BunchWriter& out, size_t* exports_end_bit,
                               bool with_exports = true);
};
}
