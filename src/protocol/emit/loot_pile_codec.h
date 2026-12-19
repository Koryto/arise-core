#pragma once
// ALootPile: the ground loot pile retail drops when a harvest's reward does
// not fit the harvester's bags -- the willow's own pcap is the only gathering
// capture that shows one (docs/gathering-wire.md "Loot piles across all
// captures", "The willow pile"; docs/open-defects.md "Gathering: the ground
// LootPile is parked"). Proven bit-exact against
// `src/protocol/tools/reference wire vector` (513 bytes = 4104
// payload bits, two partial bunches reassembled: 513 bits open,
// bHasPackageMapExports=1, + 3591 bits partial_final): the export section
// [0,513), SerializeNewActor [513,897), the actor's own content block
// [897,1601), ULootComponent [1601,2195), the empty LootContainer
// [2195,2464) and UInteractableComponent [2464,4104).
//
// Every field this codec does not take as a parameter is a constant read off
// that one capture -- there is no second gathering LootPile capture to cross
// check against (docs/gathering-wire.md "Loot piles across all captures":
// 37 loot-pile opens total, 36 of them APlayerLootPile, not ALootPile).
#include "protocol/emit/actor_movement_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/package_map_exporter.h"
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

// The pile's own identity and what it holds -- everything `open_payload`
// needs beyond the per-connection GUIDs.
struct LootPileOpenFields {
    // Sub-objects sit at actor+2 (ULootComponent), +4 (LootContainer),
    // +6 (UInteractableComponent), same ServerId/Randomizer
    // (captured_lootpile_open_pkt911.meta.txt [1601,4104)).
    FIntrepidNetworkGUID actor;
    double x_cm = 0, y_cm = 0, z_cm = 0;
    // LootPileGuid (h22-25 of the actor's own block) == ULootComponent's
    // OwnerGuid (h4-7) -- the same 128 bits, two handles apart
    // (docs/gathering-wire.md "Loot piles across all captures": "On every
    // one, ULootComponent.OwnerGuid (h4-7) equals the pile's own
    // LootPileGuid").
    std::array<uint32_t, 4> loot_pile_guid{};
    // ULootComponent.CosmeticData.TopRarity (h9): the colour the ground
    // pile shows, the highest rarity among its rolled items
    // (docs/open-defects.md "the pile's loot window opens and lists the
    // resource").
    uint8_t top_rarity = 0;
    // ULootComponent.CosmeticData.bHasEquipment (h10): ribbon vs spark VFX
    // (CL439850 ULootComponent::OnRep_CosmeticData protocol-ref). Default false
    // omits h10, keeping pkt 911 bit-exact for material-only harvest piles.
    bool has_equipment = false;
    // InteractableComponent.CurrentInputStates[0]: IndividualInteractionOnly
    // restricted to one character -- the harvester
    // (docs/gathering-wire.md "The willow pile" -- "Owner": the willow's
    // pile names the harvesting Ranger's own character GUID here, the same
    // GUID that sits as InstigatingClient in that Ranger's harvest grants).
    std::array<uint32_t, 4> owner_character_guid{};
    // h21, bHasLoot. Retail's own pkt 911 never sends this (false), the
    // evidenced default; the probe (`AOC_LOOTPILE_HAS_LOOT`, loot_piles.inl)
    // flips it to send h21=1 at open, to see whether that is what makes the
    // client draw a pile instead of the glowing-orb placeholder (live,
    // 2026-09-23).
    bool has_loot = false;
};

class LootPileCodec {
public:
    // Default__LootPile, outer /Script/GameSystemsPlugin
    // (captured_lootpile_open_pkt911.meta.txt [33,513)).
    static constexpr uint64_t kCdoObjectId = 0xe3a5fcda1f94b8c7ULL;
    static constexpr uint32_t kCdoChecksum = 0xe765ebdcu;
    // net/bootstrap/netguid_allocator.h:69 (kGameSystemsPlugin) -- a copy,
    // not an include: `protocol/` does not depend on `net/` (the same rule
    // FoliageStateIfaCodec's own kPersistentLevel/kFoliagePackageObjectId
    // already follow, docs/gathering-wire.md "AIntrepidStateIFA open").
    static constexpr uint64_t kGameSystemsPluginObjectId = 158953490572197689ULL;

    static constexpr uint64_t kLootComponentClassGuid = 3582454228883901891ULL;          // ULootComponent
    static constexpr uint64_t kLootContainerClassGuid = 10120083206535799101ULL;         // UItemStorageComponent
    static constexpr uint64_t kInteractableComponentClassGuid = 8542084888825683641ULL;  // UInteractableComponent

    // The single top-level export: the CDO, outer the GameSystemsPlugin
    // package referenced by GUID only. Unlike FoliageStateIfaCodec's
    // two-class export (a component class needs its own package-with-path
    // entry the first time), a LootPile open only ever introduces the one
    // class, so there is no separate top-level package entry -- confirmed by
    // the fixture's own `u32 export count 1`
    // (captured_lootpile_open_pkt911.meta.txt [1,33)).
    static std::vector<ExportEntry> exports();

    // One class export entry: the class GUID, outer the GameSystemsPlugin
    // package referenced by GUID only (the same "cosmetic no-path package"
    // shape every entry below shares). Hoisted out of `class_exports()` so
    // the IC entry alone can be reused where a caller needs only that one
    // class -- the hunting-carcass IC (npc_emitter.cpp) opens a Hunting_*
    // NPC with a UInteractableComponent sub-object and needs this same
    // export without the other two.
    static ExportEntry class_export_entry(uint64_t class_guid, const char* path, uint32_t checksum);

    // UInteractableComponent alone, the same bytes `class_exports()` below
    // includes as its third entry (docs/gathering-wire.md "Hunting
    // carcass").
    static ExportEntry interactable_component_export() {
        return class_export_entry(kInteractableComponentClassGuid, "InteractableComponent", 0x8163c481u);
    }

    // The three sub-object classes an open also references by bare static
    // GUID (h19/h20's LootContainer/LootComponent objref classes, and each
    // dynamic component block's own class guid, `append_dynamic_component_
    // block`) -- retail's own client already knows these because it
    // received their exports earlier in the session; this server's client
    // never has, which crashed it on the very first live pile open:
    // "ReadContentBlockHeader: Unable to read sub-object class ...
    // ClassNetGuid 3582454228883901891" (2026-09-2x). Not evidenced by any
    // ALootPile open -- the willow's own pkt 911 capture is mid-session and
    // already knew them -- so this is assembled from a PlayerLootPile's own
    // export section instead, which carries the same three sub-object
    // classes (`captured_loot_class_exports_ashesfinalui_pkt4119.meta.txt`
    // [1057,2521), bit-identical in `aoc_rogue_getting_kill_while_c_
    // 20260204_083413.pcap` pkt 318 and the Lance "Sladeborn Forager"
    // capture). No protocol observations shows a LootPile open WITH these classes
    // exported -- assembled, not observed whole; a live test is what
    // actually settles it.
    static std::vector<ExportEntry> class_exports();

    // SerializeNewActor: forwards to the shared free function
    // (component_block.h) with the LootPile CDO as the archetype.
    static void new_actor(BunchWriter& out, const FIntrepidNetworkGUID& actor,
                          double x_cm, double y_cm, double z_cm) {
        aoc::protocol::emit::new_actor(out, actor, kCdoObjectId, x_cm, y_cm, z_cm);
    }

    // The actor's own content block: h1 (AuthServerID=0, this server's own
    // pile), h7 (FRepMovement, the pile at rest), h8 (RemoteRole=
    // SimulatedProxy), h16 (Role=Authority), h19 (LootContainer objref),
    // h20 (LootComponent objref), h22-25 (LootPileGuid A-D, four separate
    // u32 handles, the same shape FoliageGatheringCodec's tool-instance GUID
    // already writes). h21 (bHasLoot) is never sent at open in pkt 911
    // (docs/gathering-wire.md "The willow pile": "bHasLoot ... is not
    // sent, so it is false at open") -- default here matches that, bit-exact
    // against captured_lootpile_open_pkt911.meta.txt [897,1601). `has_loot`
    // (the `AOC_LOOTPILE_HAS_LOOT` probe, loot_piles.inl) sends h21=1
    // instead, between h20 and h22 as its handle order requires -- the same
    // [SIP][1 raw bit] shape `reference wire vector`'s
    // own h21=0 write already proves (an APlayerLootPile fixture, checked
    // structurally against this actor_block's own has_loot=true stream in
    // test_loot_pile_codec.cpp, not decoded by a codec here -- our plain
    // ALootPile never sends that property update at all, docs/gathering-
    // wire.md "Ground LootPile").
    static BunchWriter actor_block(const FIntrepidNetworkGUID& actor, double x_cm, double y_cm, double z_cm,
                                   const std::array<uint32_t, 4>& loot_pile_guid, bool has_loot = false);

    // ULootComponent: h4-7 (OwnerGuid = the pile's own LootPileGuid, four
    // separate u32 handles), h9 (CosmeticData.TopRarity, 4 bits -- the
    // colour the ground pile shows), h11 (ServerLootContainer objref). Bit-
    // exact against captured_lootpile_open_pkt911.meta.txt [1601,2195).
    static BunchWriter loot_component(const FIntrepidNetworkGUID& actor,
                                      const std::array<uint32_t, 4>& loot_pile_guid, uint8_t top_rarity,
                                      bool has_equipment = false);

    // A surviving pile's changed cosmetic data: ULootComponent h9 (TopRarity), plus
    // optional h10 (bHasEquipment) when gear presence transitions (CL439850
    // ULootComponent::UpdateCosmeticData protocol-ref). Omitting has_equipment emits
    // h9 alone (bit-exact with steal frame 426).
    // Takes the component's actual GUID: creature corpses allocate theirs
    // independently of the actor, unlike a ground pile's actor+2.
    // Accepts Common..Artifact and cCount (the empty sentinel), rejects MAX.
    static BunchWriter rarity_update(const FIntrepidNetworkGUID& loot_component, uint8_t top_rarity,
                                     std::optional<bool> has_equipment = std::nullopt);

    // UItemStorageComponent (LootContainer): empty at open, `has_rep 0` --
    // no rep-layout stream at all, just the 261-bit dynamic header + an
    // 8-bit SIP(0) for a zero-length body, 269 bits total
    // (docs/gathering-wire.md "Loot piles across all captures";
    // captured_lootpile_open_pkt911.meta.txt [2195,2464)).
    static BunchWriter loot_container(const FIntrepidNetworkGUID& actor);

    // UInteractableComponent: constants from the meta except the harvester's
    // own character GUID. h5 ComponentDefId.Guid, h8 bAlwaysShowCue, h14
    // InteractionInputData (one entry: a PlayerInteractDefinition and its
    // MountedInteractionMode), h15 CurrentInputStates (index 0:
    // IndividualInteractionOnly with the owner's GUID as its sole
    // StateGuids entry -- itself a nested stream of four individually
    // SIP-handled u32 words, h1-h4, not one raw 128-bit FGuid; indices
    // 1-3: PublicInteraction). Bit-exact against
    // captured_lootpile_open_pkt911.meta.txt [2464,4104).
    static BunchWriter interactable_component(const FIntrepidNetworkGUID& actor,
                                              const std::array<uint32_t, 4>& owner_character_guid);

    // The whole open: exports, SerializeNewActor, the actor block, then
    // ULootComponent, LootContainer and UInteractableComponent in that
    // order -- the same order the fixture's own bunch carries them, and the
    // order `NpcEmitter::open_fragments` (net/npc/npc_emitter.h) splits at
    // the export section's own end into a two-fragment chain
    // (docs/gathering-wire.md "N-fragment opens"). `with_class_exports`
    // appends `class_exports()` after the CDO -- true for the first pile
    // open a connection ever sees (export count 4, 1977 bits of export
    // section instead of 513), false after (export count 1, matching pkt
    // 911 bit for bit) -- the per-connection "has this client been sent the
    // sub-object classes yet" flag lives on the connection
    // (`ClientState::loot_pile_classes_exported`, loot_piles.inl), not
    // here.
    static size_t open_payload(const LootPileOpenFields& pile, BunchWriter& out, size_t* exports_end_bit,
                               bool with_class_exports = false);

    // A dormant channel's reopen: no exports, but WITH SerializeNewActor --
    // getting this wrong broke the channel outright (docs/gathering-wire.md
    // "Destroying a dormant actor"). The earlier reading of
    // `captured_playerlootpile_payload_224_pkt72.meta.txt`:6 ("bOpen, no
    // exports, 3077 bits") took "no exports" to mean "no NewActor either";
    // it does not -- `reference wire vector` (the reopen
    // bunch that meta line was only describing in aggregate, fixed as its
    // own fixture) shows the first 487 of its 3077 bits are
    // SerializeNewActor, bit-identical to that same actor's fresh open in a
    // different capture. Without it the client reads the actor's own
    // content-block header as a GUID and marks the channel Broken
    // (`protocol notes/client_routine.txt:124,144-149,236-239`) -- every later
    // bunch on it, including a close, then has no actor to act on, which is
    // why neither close variant this server tried ever removed an expired
    // pile client-side. `new_actor` is called with no rotation (unevidenced
    // for our own pile -- the pkt 72 fixture's yaw is a PlayerLootPile's
    // own heading, not proof our stationary ground pile ever sends one),
    // then the same actor+component tail the fresh open writes, sent as a
    // single non-partial bunch (`NpcEmitter::open_fragments(..., split=0,
    // ...)`), the same "no export section" shape a foliage cell's own delta
    // reopen uses. Bit-exact against the pkt 72 fixture for the
    // SerializeNewActor range only (a PlayerLootPile's content follows it,
    // not ours) -- `test_loot_pile_codec.cpp`.
    static size_t reopen_payload(const LootPileOpenFields& pile, BunchWriter& out);
};

// EPlayerLootPileType (client type layout), the value of
// APlayerLootPile::LootPileType (h26). cCount (4) is no value a pile takes.
enum class PlayerLootPileType : uint8_t {
    Corpse = 0,  // the body only, no loot sub-objects (captured_playerlootpile_corpse_open_pkt329.meta.txt)
    Loot = 1,    // loot, no body: 1 at the pkt 72 reopen (captured_playerlootpile_reopen_pkt72.meta.txt)
    Both = 2,    // body and loot: 2 at the death open (captured_playerlootpile_fresh_open_pkt308.meta.txt)
    Empty = 3,   // nothing left (captured_playerlootpile_emptied_pkt188.meta.txt [20,31))
};

// One APlayerLootPile -- the pile a killed player leaves, Default__PlayerLootPile_C <-
// /Game/GameBlueprints/PlayerLootPile, archetype 0x2eeebb3b730ec691 (docs/gathering-wire.md:630-632). Everything
// `PlayerLootPileCodec` writes that is not a constant of the class.
struct PlayerLootPileFields {
    // The sub-objects sit at actor+2 (ULootComponent), +4 (LootContainer) and +6 (UInteractableComponent), same
    // ServerId/Randomizer (captured_playerlootpile_fresh_open_pkt308.meta.txt [2358,5007)).
    FIntrepidNetworkGUID actor;
    double x_cm = 0, y_cm = 0, z_cm = 0;
    // The pile's heading: SerializeNewActor carries a rotation on every PlayerLootPile open (the pkt 308 and pkt 329
    // metas: rotation short [0, 27636, 0] and [0, 14253, 0]), yaw only.
    double yaw_deg = 0;
    // h22-25 LootPileGuid == ULootComponent h4-7 OwnerGuid (docs/gathering-wire.md:660-661).
    std::array<uint32_t, 4> loot_pile_guid{};
    // h27-30 PlayerGuid and h31 PlayerName: the dead player's (docs/gathering-wire.md:659-661).
    std::array<uint32_t, 4> player_guid{};
    std::string player_name;
    // h26. Corpse is the class default and is never sent (the corpse-only pile has no h26).
    PlayerLootPileType type = PlayerLootPileType::Corpse;
    // h32, APlayerLootPile::bIsOwnerCorrupted (client type layout): 1 in both pkt 308 and pkt 72,
    // whose owner is marked corrupted at docs/gathering-wire.md:671; absent from the pkt 329 corpse, which is not.
    bool owner_corrupted = false;
    // ULootComponent: h9 CosmeticData.TopRarity (4 bits, EItemRarity: the colour the pile shows), h10
    // CosmeticData.bHasEquipment (1 at the pkt 308 and pkt 72 opens, whose pile holds a worn-gear item,
    // captured_playerlootpile_payload_224_pkt72.meta.txt [692,1788)); h10 is sent only when true. A pile with loot
    // sub-objects also sends h21 bHasLoot (the actor) and h3 bPublicLoot (this component), both 1 at every loot-bearing open
    // (docs/gathering-wire.md:663-692, columns Loot and Pub), so neither is a field; the corpse-only pile sends neither ("0*", :656).
    uint8_t top_rarity = 0;
    bool has_equipment = false;
    // UInteractableComponent custom-delta fields 9 and 10, the FastMaps InteractVisibleStateMap and
    // InteractGameplayStateMap (client type layout, in that order; that the fields are these two
    // is read from the declaration order, not proven): the same FGuids in both. The pkt 308 open lists two -- the dead
    // player's own character and the capture's other account (docs/player-trade.md:135-138 names 3b619c74-...). What
    // makes retail list a player is not evidenced.
    std::vector<std::array<uint32_t, 4>> state_map_guids;
};

// What a looter's interaction leaves in the pile's UInteractableComponent: InputEffectStatuses[0]
// (client type layout). The pkt 72 reopen carries one; the fresh open does not.
struct PlayerLootPileInteraction {
    uint32_t input_effect_status = 0;       // InputEffectStatus; 0xc8000004 at pkt 72
    FIntrepidNetworkGUID interacting_pawn;  // InteractingPlayer: the looter's pawn, 802192/33/... at pkt 72
};

// APlayerLootPile's opens and its emptied update. Pure codec, no I/O. Proven bit-exact in
// test_player_loot_pile_codec.cpp against reference wire vector,
// reference wire vector, reference wire vector and
// reference wire vector. The ALootPile paths of LootPileCodec are untouched: h26 on a plain
// ALootPile drops the client (src/net/game_server/loot_piles.inl:286-297), so nothing here is reachable from them.
class PlayerLootPileCodec {
public:
    // Default__PlayerLootPile_C: the CDO, its checksum, and the blueprint package it sits in
    // (captured_playerlootpile_corpse_open_pkt329.meta.txt [33,1057); the entry chain decoded from the same bits:
    // flags 5 both, the package's own outer a null entry, its checksum written as 0).
    static constexpr uint64_t kCdoObjectId = 0x2eeebb3b730ec691ULL;
    static constexpr uint32_t kCdoChecksum = 0x51c10f35u;
    static constexpr uint64_t kBlueprintPackageObjectId = 9487626017944076013ULL;

    // ---- Looting someone else's ashes: a channel (#1641, docs/player-death-ashes.md "Looting takes 3 s") ----
    // The pile's input is PlayerLootPileInteraction 0x5429e3e269670000 (CacheDB t223 FPlayerInteractionDefRecord:
    // ChannelDuration 3.0, ChannelAnimation All_No_Gather_M_Montage, ActivePredicate !IsPlayerHardCrowdControlled,
    // CancelChannelIfActivePredicateEverFails, InteractTolerance 500). Retail ran it: the 78 to the 224 took 3.09 s
    // and 3.11 s in interactable_ashes_start_looting_only_no_steal and ..._steal_get_rekt_by_guards_kekw, with the
    // looter's ChannelingData and the IC's status updates between (src/protocol/tools/captured_playerlootpile_channel.meta.txt);
    // the owner's own pile opened 89 ms after the 78 (aoc_fighter_inventory_management_pickup_item_corrupted_drop).
    static constexpr double kChannelSeconds = 3.0;
    // The IC's InputEffectStatus while it runs: the count in the top five bits odd and stepping by 2 an update,
    // wrapping (0x08000001 at the start, 0x18000001, ... 0xf8000001, 0x08000001, ...), the low nibble 1; then one
    // more for the end with the nibble 4 (0x98000001 -> 0xa0000004). `update` counts from 1, the start's.
    static constexpr uint32_t channel_status(uint32_t update) { return (((2 * update - 1) & 31u) << 27) | 1u; }
    static constexpr uint32_t channel_done_status(uint32_t updates) { return (((2 * updates) & 31u) << 27) | 4u; }

    // The CDO's export entry, 1024 bits. A connection needs it once: the pkt 329 open carries it, the pkt 308 open
    // (a later pile of the same session) carries only the two component classes.
    static ExportEntry cdo_export();

    // The fresh open of a pile that holds loot (the death, type Both; Loot for a pile with no body): `exports`, then
    // SerializeNewActor, the actor block, ULootComponent, LootContainer and UInteractableComponent. `exports` is the
    // section the connection still needs -- `cdo_export()` and `LootPileCodec::class_exports()` as far as it has not
    // seen them. `exports_end_bit`, when given, is where the section ends (985 at pkt 308). Returns the bits written.
    static size_t open(const PlayerLootPileFields& pile, const std::vector<ExportEntry>& exports, BunchWriter& out,
                       size_t* exports_end_bit);

    // The dormancy reopen when a looter interacts: no exports, SerializeNewActor, then the same actor block,
    // ULootComponent and LootContainer as the open, and an IC that carries the interaction (InputEffectStatuses[0])
    // and no FastMaps (captured_playerlootpile_reopen_pkt72.meta.txt). Returns the bits written.
    static size_t reopen(const PlayerLootPileFields& pile, const PlayerLootPileInteraction& interaction, BunchWriter& out);

    // The corpse-only pile: `exports`, SerializeNewActor and the actor block, no sub-object at all (pkt 329).
    // `pile.type` is not sent and `has_loot` is ignored. Returns the bits written.
    static size_t corpse_open(const PlayerLootPileFields& pile, const std::vector<ExportEntry>& exports, BunchWriter& out,
                              size_t* exports_end_bit);

    // The property update after the last item was taken (reference wire vector, 732 bits): the
    // actor block (h21 bHasLoot 0, h26 Empty), ULootComponent (h9 TopRarity 7 = no item, h10 bHasEquipment 0) and the
    // IC's CurrentInputStates with every Current state Busy -- the pile stays drawn and cannot be interacted with.
    static BunchWriter emptied_update(const FIntrepidNetworkGUID& actor);

    // The blocks the above compose, each one bit-exact on its own in the test.
    // Actor content block, handles 1, 8, 16, [19, 20, 21, 26 with loot sub-objects], 22-25, 27-30, 31, [32].
    static BunchWriter actor_block(const PlayerLootPileFields& pile, bool with_loot_sub_objects);
    // ULootComponent: h3, h4-7, h9, h10, h11.
    static BunchWriter loot_component(const PlayerLootPileFields& pile);
    // UInteractableComponent of a fresh open: h5, h8, h14, h15 (Public) and the two FastMaps.
    static BunchWriter interactable_open(const PlayerLootPileFields& pile);
    // UInteractableComponent of the interaction reopen: h3, h5, h8, h9 (empty), h14, h15 (Public), no FastMaps.
    static BunchWriter interactable_reopen(const PlayerLootPileFields& pile, const PlayerLootPileInteraction& interaction);
};
}
