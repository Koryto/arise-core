#pragma once
// A plot's own crafting/processing station, building scaffold and light opens
// (docs/plot-actors.md, "RE finding B" and "Fixture spans"). Every kind
// shares the 225-bit `UAoCNodePlotComponent` every plot actor carries
// (protocol/emit/node_plot_codec.h). A station's own actor block (StationGuid,
// StationModifications, bPersistenceLoaded) and its stably-named IC (shared
// `ComponentDefId` `0x628bae965678`; fast maps empty on the fixtures, the
// viewer's own entry on a runtime open) are modeled too.
//
// A plot's commission board and turn-in box are not emitted here: they open
// through CommissionBoardEmitter and TurnInBoxEmitter (net/emitters/), which
// PlotActors drives. A plot's service NPC is not emitted here either: it opens
// as a creature (NpcEmitter, docs/plot-actors.md "Service NPC: standing"), with
// this plot's AoCNodePlot component (protocol/emit/node_plot_codec.h).
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/node_plot_codec.h"
#include "features/plots/data/plot_population_catalog.h"
#include "features/plots/wire/station_h15.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

// `ArrayReplicationKey` a fresh instance's own IC fast maps start at --
// ponytail: retail's own per-session counter has no derivation this batch
// found (four different fixtures show four different values, 75, 359, 406,
// 509); ceiling: a runtime open's own fast maps are indistinguishable from
// any other fresh ArrayKey a client has not seen before, revisit if a client
// ever keys anything on this number. Fixture tests pass the captured value.
inline constexpr uint32_t kPlotLiveArrayKey = 2;

// `InputEffectStatuses[0].InputEffectStatus` on a fresh open: low nibble 4,
// the value every plot fixture's word ends in (0x50000004, 0xf0000004,
// 0x48000004, 0x90000004 -- docs/plot-actors.md "RE finding B"); the top
// nibble is a per-send counter (docs/gathering-wire.md:1423-1426), sent as 0
// the way EmberspringEmitter sends its plain 4 (docs/embersprings.md:264-269).
inline constexpr uint32_t kPlotLiveIcStatus = 4;

// A dynamic actor's class, as an export entry needs it. `with_checksums` is set
// when reproducing a fixture (the captured export section carries real
// checksums for the package and the CDO) and on a light's runtime open, which
// sends retail's (PlotActorEmitter::kMasterLightChecksum); a station's runtime
// open sends none -- the client only checks a stored checksum when it is non-zero
// (client_routine.txt:453-495, the same citation `EmberspringEmitter`'s own
// header note gives for its own class export).
struct PlotActorClass {
    std::string package_path;
    uint64_t package_id = 0;
    std::string cdo_name;
    uint64_t cdo_id = 0;
    uint32_t package_checksum = 0;
    uint32_t cdo_checksum = 0;
    bool with_checksums = false;
};

struct PlotStationOpen {
    protocol::emit::FIntrepidNetworkGUID actor;
    PlotActorClass klass;
    double x_cm = 0, y_cm = 0, z_cm = 0, yaw_deg = 0;
    // ProcessingStation carries handle 26 (`bPersistenceLoaded`); the
    // captured CraftingStation does not (docs/plot-actors.md). The processing
    // fixture's trailing static-guid SceneComponent block is not modeled
    // (docs/plot-actors.md "Fixture spans").
    bool processing = false;
    // When true, the IC's h15 is the class's own retail shape
    // (h15_for_station: none, 92-bit crafting public, 80-bit four public, or
    // 44-bit template override). A no-override class stays at the IC
    // constructor's Busy x4 without it, and the client refuses the interact
    // ("Interactable is busy", live 2026-09-29, docs/plot-actors.md
    // "Interacting with a station"). Off only to reproduce a fixture whose
    // captured IC carries no h15.
    bool public_input_states = true;
    std::array<uint32_t, 4> station_guid{};
    // `StationModifications` -- the base building's own
    // `NodeLayoutCatalog::BuildingRecord::node_modifications`, then its
    // plot's finished expansions' (PlotActors::sync) and the node's relics'.
    std::vector<int64_t> dynamic_recipe_sets;
    std::vector<int64_t> modifications;
    aoc::world::NodePlotRef node_plot;
    // The stably-named IC's own h3 status word and fast-map ArrayKey (see
    // kPlotLiveIcStatus/kPlotLiveArrayKey); tests pass the captured values.
    uint32_t ic_status = kPlotLiveIcStatus;
    uint32_t ic_array_key = kPlotLiveArrayKey;
    // The connection's own CharacterGuid (`CharacterGuidCodec::parse`): both
    // IC fast maps then carry {viewer: true} under key 0. Without it the
    // client never stores the station as its interaction target -- its
    // visibility predicate (protocol-ref) looks the local character up in
    // InteractVisibleStateMap and fails on a miss (docs/plot-actors.md
    // "Interacting with a station"). Unset only to reproduce a fixture, whose
    // captured maps are empty.
    std::optional<std::array<uint32_t, 4>> viewer_guid;
};

// The `NodeLayoutRegistration` component's own fields (docs/plot-actors.md
// "Building-state actors: captured opens", decoded there to the bit): the
// layout item this scaffold stands for. The package path and asset name are
// implied by the scaffold class (PlotScaffoldOpen::one_wide).
struct PlotLayoutRegistration {
    int64_t node = 0;            // h3 Node
    int64_t owner = 0;           // h4 OwnerGuid
    int32_t secondary = 0;       // h5 OwnerSecondaryId
    int32_t array_index = 0;     // h6 OwnerArrayIndex
    int64_t asset_set = 0;       // h7 AssetSet
    int32_t set_index = 0;       // h8 AssetSetArrayIndex
    int64_t definition = 0;      // h9 AssetDef
};

// A ServiceBuilding_Scaffolding[_1Wide]_C: the actor of a type-0 layout item
// of a building under construction (docs/plot-actors.md "Building-state
// actors: captured opens"). Components, like a station: IC +2, Synchronized-
// Montage +4, AoCNodePlot +12, NodeLayoutRegistration +14 (actor ObjectId + n).
struct PlotScaffoldOpen {
    protocol::emit::FIntrepidNetworkGUID actor;
    bool one_wide = true;  // ServiceBuilding_Scaffolding_1Wide_C, else ServiceBuilding_Scaffolding_C
    double x_cm = 0, y_cm = 0, z_cm = 0, yaw_deg = 0;
    // ACTOR h19-h22: four random u32 per instance in retail (docs/plot-actors.md
    // "Per-block constancy"); written like a station's StationGuid.
    std::array<uint32_t, 4> guid{};
    PlotLayoutRegistration layout;
    aoc::world::NodePlotRef node_plot;
    // The connection's own CharacterGuid: the IC then carries both visibility maps (fields 9 and 10) for it,
    // key 1 (ViewDetailsInspect) true always and key 0 (UseConstructionCrate) true while `carries_crate`.
    // Unset: no maps (the fresh-open fixtures' 4911 bits).
    std::optional<std::array<uint32_t, 4>> viewer_guid;
    bool carries_crate = false;
    // The delivery's wake reopen: h3 InputEffectStatuses[0] (InteractingPlayer = this pawn) and h9
    // PlayerGuidsActiveChanneling [viewer_guid] ahead of h14, as deliver_mining f581 (+217 +192 bits over the
    // fresh open's 4911). Needs viewer_guid.
    std::optional<protocol::emit::FIntrepidNetworkGUID> channeler_pawn;
};

// A MasterLightActor light of a type-64 layout item (a BP_LA_KAE_* light, a
// BP_CandleGroup_N): class export + SNA + a 71-bit actor block, nothing else
// (docs/plot-actors.md, "Light layout"). `klass` is the caller's: any
// MasterLightActor class opens the same way, only its path and ids differ
// (torch f1031, CandleGroup_12 f23896).
struct PlotLightOpen {
    protocol::emit::FIntrepidNetworkGUID actor;
    PlotActorClass klass;
    double x_cm = 0, y_cm = 0, z_cm = 0, yaw_deg = 0;
};

class PlotActorEmitter {
public:
    // A station's own shared `ComponentDefId.Guid`
    // (design/crafting-station-defs.json:68-72, all 129 non-null
    // `interaction_type` values agree).
    static constexpr uint64_t kStationPidGuid = 0x628bae965678ULL;

    // Stable, class-wide export checksums (docs/plot-actors.md "Fixture
    // spans"): the same value on every capture of a component class,
    // regardless of instance -- `AoCNodePlot`/`NodePlotComponent` share one
    // checksum across all four fixtures (npc/crafting/processing/board
    // alike), the strongest evidence this is a class checksum, not
    // per-instance state. Sent on every open, fixture or runtime, unlike the
    // class package/CDO pair (`PlotActorClass::with_checksums`) -- these are
    // not secrets an emulator has to withhold, they are simply what the
    // class always checksums to. The station IC's own is
    // GatherableActorCodec::kInteractableComponentChecksum.
    static constexpr uint32_t kNodePlotChecksum = protocol::emit::NodePlotCodec::kChecksum;
    static constexpr uint32_t kMapRegistrationChecksum = 0x807d2948u;
    // The 225-bit `UAoCNodePlotComponent` body is protocol/emit/node_plot_codec.h's (an NPC of a plot sends it too).

    // A station's own `InteractableComponent` body (639 bits with
    // StationInputStates::None; plus the h15 of `h15`). Fast maps empty
    // or, with `viewer_guid`, {viewer: true} each.
    static protocol::emit::BunchWriter station_interactable(
        world::StationInputStates h15, uint32_t status = kPlotLiveIcStatus, uint32_t array_key = kPlotLiveArrayKey,
        const std::optional<std::array<uint32_t, 4>>& viewer_guid = std::nullopt);

    // The whole open payload, `with_exports` controlling whether the export
    // section is written (a dormancy-wake reopen has none, matching every
    // other actor kind on this wire); `split` receives the export section's
    // own end bit (0 when `with_exports` is false), what `open_fragments`
    // partitions on. Returns the payload's own bit count.
    static size_t station_payload(const PlotStationOpen& station, bool with_exports,
                                   protocol::emit::BunchWriter& out, size_t* split);

    // Building-state actors (docs/plot-actors.md "Building-state actors:
    // captured opens"). `with_exports` false = the class is already exported on
    // this connection (a later light arrives without an export section, f1046).
    static constexpr uint32_t kSynchronizedMontageChecksum = 0x6c52bce0u;
    static constexpr uint32_t kNodeLayoutRegistrationChecksum = 0x2d5bfd2du;
    // A MasterLightActor class's CDO export checksum, its package's being 0:
    // the same on every captured light class (torch, captured_plot_light_f1031;
    // Standing_Lantern and WallMounted_Lanter_A, woodshop_build f1063/f1080;
    // BP_CandleGroup_12, captured_plot_light_candlegroup12_f23896). It is the
    // plain AActor's net checksum (BP_AOCHUD_C's, a Landscape proxy's):
    // AMasterLightActor adds no replicated property.
    static constexpr uint32_t kMasterLightChecksum = 0xac6f1251u;
    // The two scaffold classes' ids/paths/checksums, from the fixtures' export
    // sections (captured_plot_scaffold_*.meta.txt).
    static PlotActorClass scaffold_class(bool one_wide);
    // The 4911-bit InteractableComponent payload, built from named constants; with `viewer_guid` fields 9
    // and 10 follow, key 0 = {viewer: carries_crate}, key 1 = {viewer: true}. `channeler_pawn` (with viewer_guid)
    // adds h3 and h9 for a channel in progress: the first 5320 bits then equal deliver_mining f581's reopen IC.
    static protocol::emit::BunchWriter scaffold_interactable(
        const std::optional<std::array<uint32_t, 4>>& viewer_guid = std::nullopt, bool carries_crate = false,
        const std::optional<protocol::emit::FIntrepidNetworkGUID>& channeler_pawn = std::nullopt);
    // The 1451 (1Wide) / 1355 bit NodeLayoutRegistration payload.
    static protocol::emit::BunchWriter node_layout_registration(const PlotLayoutRegistration& layout, bool one_wide);
    static size_t scaffold_payload(const PlotScaffoldOpen& open, bool with_exports, protocol::emit::BunchWriter& out,
                                    size_t* split);
    static size_t light_payload(const PlotLightOpen& open, bool with_exports, protocol::emit::BunchWriter& out,
                                 size_t* split);
    // The fragments of the open, headers included, ready to send
    // (`NpcEmitter::open_fragments`, `split == 0` meaning no export section
    // at all -- a dormancy-wake reopen).
    static std::vector<protocol::emit::BunchWriter> build_open(const PlotScaffoldOpen& open, uint32_t channel,
                                                                uint32_t ch_sequence, bool with_exports);
    static std::vector<protocol::emit::BunchWriter> build_open(const PlotLightOpen& open, uint32_t channel,
                                                                uint32_t ch_sequence, bool with_exports);
    static std::vector<protocol::emit::BunchWriter> build_open(const PlotStationOpen& station, uint32_t channel,
                                                                uint32_t ch_sequence, bool with_exports);
};

}  // namespace aoc::net
