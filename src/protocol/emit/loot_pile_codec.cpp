// Holds the bodies moved out of loot_pile_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/loot_pile_codec.h"

#include <array>
#include <stdexcept>
#include <utility>
#include <vector>

namespace aoc::protocol::emit {

namespace {

// What the ground pile's codec and the killed player's pile codec both write.
// The wrapper of the actor's own content block: [1 rep layout][1 the channel's actor][SIP body length][body].
void append_actor_content(BunchWriter& out, const BunchWriter& body) {
    out.write_bit(1); out.write_bit(1);
    out.write_sip(body.bit_pos());
    out.write_bit_range(body.data(), 0, body.bit_pos());
}

// Four consecutive u32 handles, each its own SIP (h22-25 and h27-30: an FGuid replicated as four leaves).
void write_guid_handles(BunchWriter& body, uint32_t first_handle, const std::array<uint32_t, 4>& guid) {
    for (uint32_t i = 0; i < 4; ++i) { body.write_sip(first_handle + i); body.write_uint32(guid[i]); }
}

FIntrepidNetworkGUID sub_object(const FIntrepidNetworkGUID& actor, uint64_t offset) {
    return FIntrepidNetworkGUID{actor.ObjectId + offset, actor.ServerId, actor.Randomizer};
}

// One IC FastMap, [legacy 1][ArrayReplicationKey][Base 0][NumDeletes 0][NumChanged 1][RepID 1][int64 key 0][count]
// [count x (FGuid, u32 1)] -- the layout of pkt 911's map (count 1, 417 bits) and of pkt 308's (count 2, 577 bits:
// fresh_open_pkt308 payload [317,894) and [914,1491)). ArrayReplicationKey is 1 + count in both: 2 and 3; two points.
void write_state_map(BunchWriter& body, uint32_t field, const std::vector<std::array<uint32_t, 4>>& guids) {
    BunchWriter map;
    map.write_bit(1);                                          // legacy
    map.write_uint32(1 + static_cast<uint32_t>(guids.size())); // ArrayReplicationKey
    map.write_uint32(0);                                       // BaseReplicationKey
    map.write_uint32(0);                                       // NumDeletes
    map.write_uint32(1);                                       // NumChanged
    map.write_uint32(1);                                       // RepID
    map.write_uint64(0);                                       // the key, an int64
    map.write_uint32(static_cast<uint32_t>(guids.size()));
    for (const auto& guid : guids) {
        for (const uint32_t word : guid) map.write_uint32(word);
        map.write_uint32(1);
    }
    body.write_bits(field, 4);
    body.write_sip(map.bit_pos());
    body.write_bit_range(map.data(), 0, map.bit_pos());
}

}  // namespace

std::vector<ExportEntry> LootPileCodec::exports() {
        ExportEntry package_by_guid;
        package_by_guid.guid.ObjectId = kGameSystemsPluginObjectId;
        package_by_guid.has_path = false;
        package_by_guid.has_checksum = true; // cosmetic: no checksum bytes follow when has_path=0

        ExportEntry cdo = ExportEntry::asset(kCdoObjectId, "Default__LootPile", kCdoChecksum);
        cdo.outer = std::make_unique<ExportEntry>(std::move(package_by_guid));

        std::vector<ExportEntry> out;
        out.push_back(std::move(cdo));
        return out;
}

ExportEntry LootPileCodec::class_export_entry(uint64_t class_guid, const char* path, uint32_t checksum) {
        ExportEntry package_by_guid;
        package_by_guid.guid.ObjectId = kGameSystemsPluginObjectId;
        package_by_guid.has_path = false;
        package_by_guid.has_checksum = true; // cosmetic: no checksum bytes follow when has_path=0
        ExportEntry entry = ExportEntry::asset(class_guid, path, checksum);
        entry.outer = std::make_unique<ExportEntry>(std::move(package_by_guid));
        return entry;
}

std::vector<ExportEntry> LootPileCodec::class_exports() {
        std::vector<ExportEntry> out;
        out.push_back(class_export_entry(kLootComponentClassGuid, "LootComponent", 0x0235ce89u));
        out.push_back(class_export_entry(kLootContainerClassGuid, "ItemStorageComponent", 0x24e4d927u));
        out.push_back(interactable_component_export());
        return out;
}

BunchWriter LootPileCodec::actor_block(const FIntrepidNetworkGUID& actor, double x_cm, double y_cm, double z_cm,
                                       const std::array<uint32_t, 4>& loot_pile_guid, bool has_loot) {
        BunchWriter body;
        body.write_bit(0); // checksums disabled
        body.write_sip(1);
        body.write_uint32(0); // AuthServerID: this server's own pile
        body.write_sip(7);
        // FRepMovement at rest, the same shared writer FoliageStateIfaCodec's
        // actor block uses (develop's ActorMovementCodec::write, not the
        // duplicate this codec used to carry -- review of MR !30, finding 5).
        aoc::protocol::emit::ActorMovementCodec::write(body, aoc::protocol::emit::ActorMovement{x_cm, y_cm, z_cm});
        body.write_sip(8);
        body.write_bits(1, 3); // RemoteRole = ROLE_SimulatedProxy
        body.write_sip(16);
        body.write_bits(4, 3); // Role = ROLE_Authority
        body.write_sip(19);
        write_intrepid_guid(body, sub_object(actor, 4)); // LootContainer
        body.write_sip(20);
        write_intrepid_guid(body, sub_object(actor, 2)); // LootComponent
        if (has_loot) { body.write_sip(21); body.write_bit(1); } // bHasLoot -- AOC_LOOTPILE_HAS_LOOT probe only
        write_guid_handles(body, 22, loot_pile_guid);
        body.write_sip(0); // end of the property stream
        BunchWriter out;
        append_actor_content(out, body); // a rep layout stream, the channel's own actor
        return out;
}

BunchWriter LootPileCodec::loot_component(const FIntrepidNetworkGUID& actor,
                                          const std::array<uint32_t, 4>& loot_pile_guid, uint8_t top_rarity,
                                          bool has_equipment) {
        BunchWriter body;
        body.write_bit(0); // checksums disabled
        write_guid_handles(body, 4, loot_pile_guid);
        body.write_sip(9); body.write_bits(top_rarity, 4);
        if (has_equipment) { body.write_sip(10); body.write_bit(1); }
        body.write_sip(11); write_intrepid_guid(body, sub_object(actor, 4));
        body.write_sip(0); // end of the property stream
        BunchWriter out;
        const FIntrepidNetworkGUID class_guid{kLootComponentClassGuid, 0, 0};
        append_dynamic_component_block(out, body, sub_object(actor, 2), class_guid);
        return out;
}

BunchWriter LootPileCodec::rarity_update(const FIntrepidNetworkGUID& loot_component, uint8_t top_rarity,
                                         std::optional<bool> has_equipment) {
    // wire fixture cb283618ea2e6c1c7f0043760f4489f4de57be32, steal frame 426:
    // body [269,290) = checksum 0, SIP h9, four-bit TopRarity, SIP 0.
    // When gear presence changes (CL439850 ULootComponent::UpdateCosmeticData protocol-ref),
    // h10 (bHasEquipment) follows h9 in ascending handle order.
    // EItemRarity::cCount is the empty sentinel, not EItemRarity_MAX:
    // client type layout
    constexpr uint8_t kEmptyRarity = 7;
    if (top_rarity > kEmptyRarity) throw std::invalid_argument("LootPile rarity exceeds EItemRarity::cCount");
    BunchWriter body;
    body.write_bit(0);
    body.write_sip(9); body.write_bits(top_rarity, 4);
    if (has_equipment) { body.write_sip(10); body.write_bit(*has_equipment ? 1 : 0); }
    body.write_sip(0);
    BunchWriter out;
    append_dynamic_component_block(out, body, loot_component,
                                   FIntrepidNetworkGUID{kLootComponentClassGuid, 0, 0});
    return out;
}

BunchWriter LootPileCodec::loot_container(const FIntrepidNetworkGUID& actor) {
        BunchWriter out;
        const FIntrepidNetworkGUID class_guid{kLootContainerClassGuid, 0, 0};
        append_dynamic_component_block(out, BunchWriter{}, sub_object(actor, 4), class_guid, /*rep_layout=*/false);
        return out;
}

BunchWriter LootPileCodec::interactable_component(const FIntrepidNetworkGUID& actor,
                                                  const std::array<uint32_t, 4>& owner_character_guid) {
        BunchWriter body;
        body.write_bit(0); // checksums disabled
        body.write_sip(5); body.write_uint64(0x5429e8820be70000ULL); // ComponentDefId.Guid
        body.write_sip(8); body.write_bit(1); // bAlwaysShowCue
        body.write_sip(14); // InteractionInputData
        body.write_uint16(4); // ArrayNum
        body.write_sip(6); body.write_uint64(0x5429e6e2ea740000ULL); // [0].PlayerInteractDefinition.Guid
        body.write_sip(12); body.write_bits(2, 3); // [0].MountedInteractionMode
        body.write_sip(0); // end of InteractionInputData's own inner stream
        body.write_sip(15); // CurrentInputStates
        body.write_uint16(4); // ArrayNum
        body.write_sip(1); body.write_bits(2, 4); // [0].Current.InteractionState = IndividualInteractionOnly
        body.write_sip(2); // [0].Current.StateGuids
        body.write_uint16(1); // count 1
        body.write_sip(1); body.write_uint32(owner_character_guid[0]);
        body.write_sip(2); body.write_uint32(owner_character_guid[1]);
        body.write_sip(3); body.write_uint32(owner_character_guid[2]);
        body.write_sip(4); body.write_uint32(owner_character_guid[3]);
        body.write_sip(0); // end of the StateGuids element's own nested stream
        body.write_sip(3); body.write_bits(2, 4); // [0].Cached.InteractionState
        body.write_sip(5); body.write_bits(1, 4); // [1].Current.InteractionState = PublicInteraction
        body.write_sip(9); body.write_bits(1, 4); // [2].Current.InteractionState
        body.write_sip(13); body.write_bits(1, 4); // [3].Current.InteractionState
        body.write_sip(0); // end of CurrentInputStates' own inner stream
        body.write_sip(0); // end of the property stream

        // Two custom-delta FastMap fields (9 and 10), the same 417-bit payload twice: write_state_map's layout with the one owner
        // (ArrayReplicationKey 2). The field index is a raw 4-bit value here, not a SerializeInt bound -- the same shape a
        // `FoliageComponentFields` map's own 3-bit field index uses (foliage_state_ifa_codec.h).
        write_state_map(body, 9, {owner_character_guid});
        write_state_map(body, 10, {owner_character_guid});

        BunchWriter out;
        const FIntrepidNetworkGUID class_guid{kInteractableComponentClassGuid, 0, 0};
        append_dynamic_component_block(out, body, sub_object(actor, 6), class_guid);
        return out;
}

size_t LootPileCodec::open_payload(const LootPileOpenFields& pile, BunchWriter& out, size_t* exports_end_bit,
                                   bool with_class_exports) {
        const size_t start = out.bit_pos();
        auto entries = exports();
        if (with_class_exports) {
            auto classes = class_exports();
            for (auto& entry : classes) entries.push_back(std::move(entry));
        }
        PackageMapExporter::write_export_section(out, entries);
        if (exports_end_bit) *exports_end_bit = out.bit_pos() - start;
        new_actor(out, pile.actor, pile.x_cm, pile.y_cm, pile.z_cm);
        const auto actor_content = actor_block(pile.actor, pile.x_cm, pile.y_cm, pile.z_cm, pile.loot_pile_guid, pile.has_loot);
        out.write_bit_range(actor_content.data(), 0, actor_content.bit_pos());
        const auto loot_comp = loot_component(pile.actor, pile.loot_pile_guid, pile.top_rarity, pile.has_equipment);
        out.write_bit_range(loot_comp.data(), 0, loot_comp.bit_pos());
        const auto container = loot_container(pile.actor);
        out.write_bit_range(container.data(), 0, container.bit_pos());
        const auto ic = interactable_component(pile.actor, pile.owner_character_guid);
        out.write_bit_range(ic.data(), 0, ic.bit_pos());
        return out.bit_pos() - start;
}

size_t LootPileCodec::reopen_payload(const LootPileOpenFields& pile, BunchWriter& out) {
        const size_t start = out.bit_pos();
        new_actor(out, pile.actor, pile.x_cm, pile.y_cm, pile.z_cm);
        const auto actor_content = actor_block(pile.actor, pile.x_cm, pile.y_cm, pile.z_cm, pile.loot_pile_guid, pile.has_loot);
        out.write_bit_range(actor_content.data(), 0, actor_content.bit_pos());
        const auto loot_comp = loot_component(pile.actor, pile.loot_pile_guid, pile.top_rarity, pile.has_equipment);
        out.write_bit_range(loot_comp.data(), 0, loot_comp.bit_pos());
        const auto container = loot_container(pile.actor);
        out.write_bit_range(container.data(), 0, container.bit_pos());
        const auto ic = interactable_component(pile.actor, pile.owner_character_guid);
        out.write_bit_range(ic.data(), 0, ic.bit_pos());
        return out.bit_pos() - start;
}

// ---- APlayerLootPile --------------------------------------------------------------------------------------------

namespace {

// UInteractableComponent handles of the pile's IC (reference wire vector payload [3516,5007)
// and reference wire vector payload [2531,3077), both decoded by test_player_loot_pile_codec.cpp).
constexpr uint32_t kInputEffectStatuses = 3;           // InputEffectStatuses, three leaves an element (docs/gathering-wire.md:4185-4186)
constexpr uint32_t kComponentDefId = 5;
constexpr uint32_t kAlwaysShowCue = 8;
constexpr uint32_t kPlayerGuidsActiveChanneling = 9;   // interactable_channel_codec.h kPlayerGuidsActiveChannelingHandle
constexpr uint32_t kInteractionInputData = 14;
constexpr uint32_t kCurrentInputStates = 15;
constexpr uint64_t kComponentDefIdGuid = 0x5429e8820be70000ULL;      // the same value as pkt 911's, fresh_open_pkt308 payload [9,73)
constexpr uint64_t kPlayerInteractDefinitionGuid = 0x5429e3e269670000ULL;  // fresh_open_pkt308 payload [106,170); pkt 911's ground pile has another
constexpr uint32_t kPublicInteraction = 1;             // EInteractionPointPermissionStates, client type layout
constexpr uint32_t kBusyInteraction = 0;
// The FastMaps are custom-delta fields 9 and 10 of the IC, a raw 4-bit index (fresh_open_pkt308 payload [297,301), [894,898)).
constexpr uint32_t kInteractVisibleStateMapField = 9;
constexpr uint32_t kInteractGameplayStateMapField = 10;

// SerializeNewActor: the CDO as archetype and the heading as the rotation, yaw only.
void append_new_actor(BunchWriter& out, const PlayerLootPileFields& pile) {
    new_actor(out, pile.actor, PlayerLootPileCodec::kCdoObjectId, pile.x_cm, pile.y_cm, pile.z_cm,
              std::array<double, 3>{0.0, pile.yaw_deg, 0.0});
}

// What an open and a reopen share after the export section: SerializeNewActor, the actor block, ULootComponent, the
// empty LootContainer (the one of the ground pile: fresh_open_pkt308 payload [2970,3239) is its 269 bits) and the IC.
void append_loot_pile(BunchWriter& out, const PlayerLootPileFields& pile, const BunchWriter& interactable) {
    append_new_actor(out, pile);
    const auto actor_content = PlayerLootPileCodec::actor_block(pile, /*with_loot_sub_objects=*/true);
    out.write_bit_range(actor_content.data(), 0, actor_content.bit_pos());
    const auto loot_comp = PlayerLootPileCodec::loot_component(pile);
    out.write_bit_range(loot_comp.data(), 0, loot_comp.bit_pos());
    const auto container = LootPileCodec::loot_container(pile.actor);
    out.write_bit_range(container.data(), 0, container.bit_pos());
    out.write_bit_range(interactable.data(), 0, interactable.bit_pos());
}

// h5 and h8: the IC's constants, which the open and the reopen both carry.
void write_definition_fields(BunchWriter& body) {
    body.write_sip(kComponentDefId); body.write_uint64(kComponentDefIdGuid);
    body.write_sip(kAlwaysShowCue); body.write_bit(1);
}

void write_interaction_input_data(BunchWriter& body) {
    body.write_sip(kInteractionInputData);
    body.write_uint16(4); // ArrayNum
    body.write_sip(6); body.write_uint64(kPlayerInteractDefinitionGuid); // [0].PlayerInteractDefinition.Guid
    body.write_sip(12); body.write_bits(2, 3);                           // [1].MountedInteractionMode
    body.write_sip(0); // end of InteractionInputData's own inner stream
}

// CurrentInputStates with the leaves of `handles` set to `state`; element e's Current is leaf 4e+1, its Cached 4e+3
// (the guid arrays take 4e+2 and 4e+4), as in LootPileCodec::interactable_component and the pkt 188 meta.
void write_input_states(BunchWriter& body, const std::vector<std::pair<uint32_t, uint32_t>>& handle_states) {
    body.write_sip(kCurrentInputStates);
    body.write_uint16(4); // ArrayNum
    for (const auto& [handle, state] : handle_states) { body.write_sip(handle); body.write_bits(state, 4); }
    body.write_sip(0); // end of CurrentInputStates' own inner stream
}

}  // namespace

ExportEntry PlayerLootPileCodec::cdo_export() {
        ExportEntry package = ExportEntry::asset(kBlueprintPackageObjectId, "/Game/GameBlueprints/PlayerLootPile");
        package.has_checksum = true; // the package's checksum is written, and is 0
        package.outer = std::make_unique<ExportEntry>(ExportEntry::null());

        ExportEntry cdo = ExportEntry::asset(kCdoObjectId, "Default__PlayerLootPile_C", kCdoChecksum);
        cdo.outer = std::make_unique<ExportEntry>(std::move(package));
        return cdo;
}

BunchWriter PlayerLootPileCodec::actor_block(const PlayerLootPileFields& pile, bool with_loot_sub_objects) {
        BunchWriter body;
        body.write_bit(0); // checksums disabled
        body.write_sip(1);
        body.write_uint32(0); // AuthServerID: this server's own pile
        body.write_sip(8);
        body.write_bits(1, 3); // RemoteRole = ROLE_SimulatedProxy
        body.write_sip(16);
        body.write_bits(4, 3); // Role = ROLE_Authority
        // No h7: the placement is SerializeNewActor's location and rotation (pkt 308 and pkt 329 send no FRepMovement).
        if (with_loot_sub_objects) {
            body.write_sip(19); write_intrepid_guid(body, sub_object(pile.actor, 4)); // LootContainer
            body.write_sip(20); write_intrepid_guid(body, sub_object(pile.actor, 2)); // LootComponent
            body.write_sip(21); body.write_bit(1);                                    // bHasLoot
        }
        write_guid_handles(body, 22, pile.loot_pile_guid);
        // A pile without loot sub-objects is a Corpse, the default, which is never sent (pkt 329 has no h26).
        if (with_loot_sub_objects && pile.type != PlayerLootPileType::Corpse) {
            body.write_sip(26); body.write_bits(static_cast<uint8_t>(pile.type), 3);
        }
        write_guid_handles(body, 27, pile.player_guid);
        body.write_sip(31); body.write_fstring_ansi(pile.player_name);
        if (pile.owner_corrupted) { body.write_sip(32); body.write_bit(1); } // bIsOwnerCorrupted
        body.write_sip(0); // end of the property stream
        BunchWriter out;
        append_actor_content(out, body);
        return out;
}

BunchWriter PlayerLootPileCodec::loot_component(const PlayerLootPileFields& pile) {
        BunchWriter body;
        body.write_bit(0); // checksums disabled
        body.write_sip(3); body.write_bit(1);                           // bPublicLoot
        write_guid_handles(body, 4, pile.loot_pile_guid);              // OwnerGuid
        body.write_sip(9); body.write_bits(pile.top_rarity, 4);        // CosmeticData.TopRarity
        if (pile.has_equipment) { body.write_sip(10); body.write_bit(1); } // CosmeticData.bHasEquipment
        body.write_sip(11); write_intrepid_guid(body, sub_object(pile.actor, 4)); // ServerLootContainer
        body.write_sip(0); // end of the property stream
        BunchWriter out;
        append_dynamic_component_block(out, body, sub_object(pile.actor, 2),
                                       FIntrepidNetworkGUID{LootPileCodec::kLootComponentClassGuid, 0, 0});
        return out;
}

BunchWriter PlayerLootPileCodec::interactable_open(const PlayerLootPileFields& pile) {
        BunchWriter body;
        body.write_bit(0); // checksums disabled
        write_definition_fields(body);
        write_interaction_input_data(body);
        // Public to everyone: [0] Current and Cached, [1] [2] [3] Current (fresh_open_pkt308 payload [197,289)).
        write_input_states(body, {{1, kPublicInteraction}, {3, kPublicInteraction}, {5, kPublicInteraction},
                                  {9, kPublicInteraction}, {13, kPublicInteraction}});
        body.write_sip(0); // end of the property stream
        write_state_map(body, kInteractVisibleStateMapField, pile.state_map_guids);
        write_state_map(body, kInteractGameplayStateMapField, pile.state_map_guids);
        BunchWriter out;
        append_dynamic_component_block(out, body, sub_object(pile.actor, 6),
                                       FIntrepidNetworkGUID{LootPileCodec::kInteractableComponentClassGuid, 0, 0});
        return out;
}

BunchWriter PlayerLootPileCodec::interactable_reopen(const PlayerLootPileFields& pile, const PlayerLootPileInteraction& interaction) {
        BunchWriter body;
        body.write_bit(0); // checksums disabled
        body.write_sip(kInputEffectStatuses);
        body.write_uint16(4); // ArrayNum
        body.write_sip(1); body.write_uint32(interaction.input_effect_status); // [0].InputEffectStatus
        body.write_sip(2); body.write_bit(1);                                  // [0].bWasInteractedWith
        body.write_sip(3); write_intrepid_guid(body, interaction.interacting_pawn); // [0].InteractingPlayer
        body.write_sip(0); // end of InputEffectStatuses' own inner stream
        write_definition_fields(body);
        body.write_sip(kPlayerGuidsActiveChanneling);
        body.write_uint16(0); // ArrayNum 0: nobody channels
        body.write_sip(0);    // end of its own inner stream
        write_interaction_input_data(body);
        write_input_states(body, {{1, kPublicInteraction}, {3, kPublicInteraction}, {5, kPublicInteraction},
                                  {9, kPublicInteraction}, {13, kPublicInteraction}});
        body.write_sip(0); // end of the property stream
        BunchWriter out;
        append_dynamic_component_block(out, body, sub_object(pile.actor, 6),
                                       FIntrepidNetworkGUID{LootPileCodec::kInteractableComponentClassGuid, 0, 0});
        return out;
}

size_t PlayerLootPileCodec::open(const PlayerLootPileFields& pile, const std::vector<ExportEntry>& exports, BunchWriter& out,
                                 size_t* exports_end_bit) {
        const size_t start = out.bit_pos();
        PackageMapExporter::write_export_section(out, exports);
        if (exports_end_bit) *exports_end_bit = out.bit_pos() - start;
        append_loot_pile(out, pile, interactable_open(pile));
        return out.bit_pos() - start;
}

size_t PlayerLootPileCodec::reopen(const PlayerLootPileFields& pile, const PlayerLootPileInteraction& interaction, BunchWriter& out) {
        const size_t start = out.bit_pos();
        append_loot_pile(out, pile, interactable_reopen(pile, interaction));
        return out.bit_pos() - start;
}

size_t PlayerLootPileCodec::corpse_open(const PlayerLootPileFields& pile, const std::vector<ExportEntry>& exports, BunchWriter& out,
                                        size_t* exports_end_bit) {
        const size_t start = out.bit_pos();
        PackageMapExporter::write_export_section(out, exports);
        if (exports_end_bit) *exports_end_bit = out.bit_pos() - start;
        append_new_actor(out, pile);
        const auto actor_content = actor_block(pile, /*with_loot_sub_objects=*/false);
        out.write_bit_range(actor_content.data(), 0, actor_content.bit_pos());
        return out.bit_pos() - start;
}

BunchWriter PlayerLootPileCodec::emptied_update(const FIntrepidNetworkGUID& actor) {
        BunchWriter out;
        // The actor: h21 bHasLoot 0 is written (it was 1), h26 LootPileType Empty (pkt188 [0,39)).
        BunchWriter actor_body;
        actor_body.write_bit(0); // checksums disabled
        actor_body.write_sip(21); actor_body.write_bit(0);
        actor_body.write_sip(26); actor_body.write_bits(static_cast<uint8_t>(PlayerLootPileType::Empty), 3);
        actor_body.write_sip(0);
        append_actor_content(out, actor_body);

        // ULootComponent: h9 TopRarity 7 = EItemRarity::cCount, nothing left; h10 bHasEquipment 0 (pkt188 [39,338)).
        BunchWriter loot_body;
        loot_body.write_bit(0);
        loot_body.write_sip(9); loot_body.write_bits(7, 4);
        loot_body.write_sip(10); loot_body.write_bit(0);
        loot_body.write_sip(0);
        append_dynamic_component_block(out, loot_body, sub_object(actor, 2),
                                       FIntrepidNetworkGUID{LootPileCodec::kLootComponentClassGuid, 0, 0});

        // UInteractableComponent: every Current state Busy; the Cached states of the elements 1-3 are Public, which the
        // open never sent for them (pkt188 [338,732)). Element 0's Cached (leaf 3) stays what the open said.
        BunchWriter ic_body;
        ic_body.write_bit(0);
        write_input_states(ic_body, {{1, kBusyInteraction}, {5, kBusyInteraction}, {7, kPublicInteraction},
                                     {9, kBusyInteraction}, {11, kPublicInteraction}, {13, kBusyInteraction},
                                     {15, kPublicInteraction}});
        ic_body.write_sip(0);
        append_dynamic_component_block(out, ic_body, sub_object(actor, 6),
                                       FIntrepidNetworkGUID{LootPileCodec::kInteractableComponentClassGuid, 0, 0});
        return out;
}

}  // namespace aoc::protocol::emit
