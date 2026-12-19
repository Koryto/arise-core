#pragma once
// A creature's corpse as retail makes it lootable (docs/mob-drops.md).
//
// Retail spawns no loot pile for a creature: the corpse itself becomes the
// container, in ONE reliable bunch on the creature's own actor channel
// (captured_mobloot_death_breakhold_pkt1835, 5450 bits):
//
//   [exports: LootComponent, ItemStorageComponent (+ InteractableComponent)]
//                                 the connection's first loot only
//   +8  NPCSecondaryInfo          [0][SIP29 LootComponent objref]
//                                 [SIP30 LootContainerComponent objref][SIP0], 281 bits
//   +12 NPCCombatInfo             bIsDead 1
//   N   ULootComponent            NEW: OwnerGuid h4-7 (the creature's own
//                                 identity), TopRarity h9, bHasEquipment h10
//                                 when gear dropped, ServerLootContainer h11
//   N+2 UItemStorageComponent     NEW, no rep layout
//   N+4 UInteractableComponent    NEW: ICD_DefaultLoot, bAlwaysShowCue,
//                                 LootPileInteraction on input 0, input 0
//                                 IndividualInteractionOnly for the killer
//                                 (current and cached), 1..3 Public
//
// then the interactable's two FastMaps (custom-delta fields 9 and 10) in a
// block of their own, {killer: true}. F on the corpse (pawn 78) answers the
// loot window (224, ItemStorageCodec::storage_payload) and an
// InputEffectStatuses update naming the looter; the take (797) answers a 236
// Remove per item but the last, a 241 for the last, and the Adds; once the
// container is empty TopRarity goes to 7 and every input to Busy, and the
// corpse's channel closes (Destroyed) about four seconds later. Unlooted, the
// loot turns public at 60 s (bPublicLoot).
//
// Everything below is bit for bit against the Lance Feb 7 captures
// (src/protocol/tools/captured_mobloot_*, test_mob_loot_codec). The
// LootComponent and container bodies are origin/develop's LootPileCodec's;
// the interactable differs from the willow's pile in three places the
// captures show: LootPileInteraction rather than FoliageLootPileInteraction,
// the CachedStateGuids leaf, and fields 9/10 in a block of their own.
// Every later update of these sub-objects repeats the full dynamic header
// (stably-named 0 and the class GUID), as retail's do.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/interactable_component_class.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/package_map_exporter.h"
#include "protocol/emit/saddle_bag_codec.h"
// A party's Need / Greed / Pass over a corpse's items: its wire and its rules, for mob_loot.inl beside the corpse's own.
#include "protocol/emit/group_loot_roll_codec.h"
#include "world/group_loot_roll.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {

/// The three sub-objects a corpse's loot adds to the creature's actor.
struct MobCorpseGuids {
    FIntrepidNetworkGUID loot;          // ULootComponent, N
    FIntrepidNetworkGUID container;     // UItemStorageComponent, N+2
    FIntrepidNetworkGUID interactable;  // UInteractableComponent, N+4
    static MobCorpseGuids at(uint64_t n, uint32_t server_id, uint32_t randomizer) {
        return {{n, server_id, randomizer}, {n + 2, server_id, randomizer}, {n + 4, server_id, randomizer}};
    }
};

class MobLootCodec {
public:
    static constexpr uint64_t kLootComponentClass = 3582454228883901891ULL;        // 0x31b76f23f8b88dc3
    static constexpr uint64_t kItemStorageComponentClass = 10120083206535799101ULL; // 0x8c71c20ecef6613d
    static constexpr uint32_t kLootComponentChecksum = 0x0235ce89u;
    static constexpr uint32_t kItemStorageComponentChecksum = 0x24e4d927u;
    // ICD_DefaultLoot and LootPileInteraction (CacheDB tables 155 and 223).
    static constexpr uint64_t kDefaultLootInteractable = 0x5429e8820be70000ULL;
    static constexpr uint64_t kLootPileInteraction = 0x5429e39c553f0000ULL;
    // UNPCSecondaryInfo::LootComponent / ::LootContainerComponent
    // (client type layout).
    static constexpr uint32_t kSecondaryLootComponent = 29, kSecondaryLootContainer = 30;
    // ULootComponent: bPublicLoot, OwnerGuid A..D, CosmeticData.TopRarity,
    // CosmeticData.bHasEquipment, ServerLootContainer.
    static constexpr uint32_t kPublicLoot = 3, kOwnerGuid = 4, kTopRarity = 9, kHasEquipment = 10,
                              kServerLootContainer = 11;
    // TopRarity 7, cCount: nothing left.
    static constexpr uint8_t kNothingLeft = 7;
    // EInteractionState.
    static constexpr uint8_t kBusy = 0, kPublic = 1, kIndividualOnly = 2;

    /// The classes a loot bunch names by GUID, exported the first time a
    /// connection is sent one: LootComponent and ItemStorageComponent
    /// (captured_mobloot_death_exports_ram_pkt2605, 985 bits), and
    /// InteractableComponent too for a client that has not met one
    /// (captured_mobloot_death_crabtamer_pkt3371, 1497 bits).
    static std::vector<ExportEntry> class_exports(bool with_interactable) {
        std::vector<ExportEntry> out;
        out.push_back(class_entry(kLootComponentClass, "LootComponent", kLootComponentChecksum));
        out.push_back(class_entry(kItemStorageComponentClass, "ItemStorageComponent", kItemStorageComponentChecksum));
        if (with_interactable) out.push_back(InteractableComponentClass::export_entry());
        return out;
    }

    /// NPCSecondaryInfo (the creature's InteractInfo, actor+8) naming its
    /// loot: 281 bits of properties in a stably named block.
    static BunchWriter secondary_info(const FIntrepidNetworkGUID& interact_info, const MobCorpseGuids& corpse) {
        BunchWriter body;
        body.write_bit(0);  // no checksum
        body.write_sip(kSecondaryLootComponent);
        write_intrepid_guid(body, corpse.loot);
        body.write_sip(kSecondaryLootContainer);
        write_intrepid_guid(body, corpse.container);
        body.write_sip(0);
        BunchWriter out;
        append_component_block(out, body, interact_info.ObjectId, true, interact_info.ServerId,
                               interact_info.Randomizer);
        return out;
    }

    /// ULootComponent as it is created: the creature's identity as OwnerGuid,
    /// the colour of the best item, whether gear dropped, the container. A
    /// public corpse (a newcomer after 60 s) carries bPublicLoot as well.
    static BunchWriter loot_component(const MobCorpseGuids& corpse, const std::array<uint32_t, 4>& owner,
                                      uint8_t top_rarity, bool has_equipment, bool public_loot = false) {
        BunchWriter body;
        body.write_bit(0);
        if (public_loot) { body.write_sip(kPublicLoot); body.write_bit(1); }
        for (uint32_t i = 0; i < 4; ++i) {
            body.write_sip(kOwnerGuid + i);
            body.write_uint32(owner[i]);
        }
        body.write_sip(kTopRarity);
        body.write_bits(top_rarity, 4);
        if (has_equipment) { body.write_sip(kHasEquipment); body.write_bit(1); }
        body.write_sip(kServerLootContainer);
        write_intrepid_guid(body, corpse.container);
        body.write_sip(0);
        return loot_block(corpse, body);
    }
    /// The container: no rep layout, nothing in it -- what it holds travels
    /// in the 224.
    static BunchWriter loot_container(const MobCorpseGuids& corpse) {
        BunchWriter out;
        append_dynamic_component_block(out, BunchWriter{}, corpse.container,
                                       {kItemStorageComponentClass, 0, 0}, /*rep_layout=*/false);
        return out;
    }
    /// The interactable as it is created: input 0 the killer's alone, now and
    /// cached, inputs 1..3 public. A public corpse's input 0 is public too,
    /// with no one named.
    static BunchWriter interactable(const MobCorpseGuids& corpse, const std::array<uint32_t, 4>& killer,
                                    bool public_loot = false) {
        BunchWriter body;
        body.write_bit(0);
        body.write_sip(5); body.write_uint64(kDefaultLootInteractable);  // ComponentDefId.Guid
        body.write_sip(8); body.write_bit(1);                            // bAlwaysShowCue
        body.write_sip(14);                                              // InteractionInputData
        body.write_uint16(4);
        body.write_sip(6); body.write_uint64(kLootPileInteraction);      // [0].PlayerInteractDefinition.Guid
        body.write_sip(12); body.write_bits(2, 3);                       // [0].MountedInteractionMode
        body.write_sip(0);
        body.write_sip(15);                                              // CurrentInputStates
        body.write_uint16(4);
        if (public_loot) {
            body.write_sip(1); body.write_bits(kPublic, 4);
            body.write_sip(2); write_guids(body, {});
        } else {
            body.write_sip(1); body.write_bits(kIndividualOnly, 4);     // [0].Current
            body.write_sip(2); write_guids(body, {killer});             // [0].Current.StateGuids
            body.write_sip(3); body.write_bits(kIndividualOnly, 4);     // [0].Cached
            body.write_sip(4); write_guids(body, {killer});             // [0].Cached.StateGuids
        }
        for (uint32_t input = 1; input < 4; ++input) {
            body.write_sip(1 + 4 * input);
            body.write_bits(kPublic, 4);
        }
        body.write_sip(0);
        body.write_sip(0);
        return interactable_block(corpse, body);
    }
    /// Custom-delta fields 9 InteractVisibleStateMap and 10
    /// InteractGameplayStateMap, {input 0: {killer: true}}, in a block with
    /// no rep layout of its own (captured_mobloot_ic_maps_breakhold_pkt1841).
    static BunchWriter interactable_maps(const MobCorpseGuids& corpse, const std::array<uint32_t, 4>& killer) {
        BunchWriter body;
        for (const uint32_t field : {9u, 10u}) {
            BunchWriter map;
            map.write_bit(1);     // legacy
            map.write_uint32(2);  // ArrayReplicationKey
            map.write_uint32(0);  // BaseReplicationKey
            map.write_uint32(0);  // NumDeletes
            map.write_uint32(1);  // NumChanged
            map.write_uint32(1);  // RepID
            map.write_uint64(0);  // the key: input 0
            map.write_uint32(1);
            for (const auto word : killer) map.write_uint32(word);
            map.write_uint32(1);  // true
            body.write_bits(field, 4);  // SerializeInt(field, 19)
            body.write_sip(map.bit_pos());
            body.write_bit_range(map.data(), 0, map.bit_pos());
        }
        BunchWriter out;
        append_dynamic_component_block(out, body, corpse.interactable,
                                       {InteractableComponentClass::kClassGuid, 0, 0}, /*rep_layout=*/false);
        return out;
    }
    /// After the 224: InputEffectStatuses[0] = {0x08000004, bWasInteractedWith,
    /// the looter's pawn} (captured_mobloot_ic_interacted_breakhold_pkt1911).
    static BunchWriter interacted(const MobCorpseGuids& corpse, const FIntrepidNetworkGUID& looter_pawn) {
        return interactable_block(corpse, SaddleBagCodec::input_effect(0, SaddleBagCodec::effect_status(1), looter_pawn));
    }
    /// The last item gone: TopRarity 7, and every input Busy -- input 0's
    /// StateGuids emptied, 1..3 cached Public (captured_mobloot_emptied_
    /// breakhold_pkt1939, 724 bits).
    static BunchWriter emptied(const MobCorpseGuids& corpse) {
        BunchWriter loot;
        loot.write_bit(0);
        loot.write_sip(kTopRarity);
        loot.write_bits(kNothingLeft, 4);
        loot.write_sip(0);
        BunchWriter ic;
        ic.write_bit(0);
        ic.write_sip(15);
        ic.write_uint16(4);
        ic.write_sip(1); ic.write_bits(kBusy, 4);
        ic.write_sip(2); write_guids(ic, {});
        for (uint32_t input = 1; input < 4; ++input) {
            ic.write_sip(1 + 4 * input); ic.write_bits(kBusy, 4);
            ic.write_sip(3 + 4 * input); ic.write_bits(kPublic, 4);
        }
        ic.write_sip(0);
        ic.write_sip(0);
        auto out = loot_block(corpse, loot);
        const auto second = interactable_block(corpse, ic);
        out.write_bit_range(second.data(), 0, second.bit_pos());
        return out;
    }
    /// Unlooted for 60 s: bPublicLoot (captured_mobloot_public_boneguard_
    /// pkt9271, 287 bits), and input 0 public with no one named -- the rogue
    /// capture's pkt 197 switch, whose bits are not held to here.
    static BunchWriter made_public(const MobCorpseGuids& corpse) {
        BunchWriter loot;
        loot.write_bit(0);
        loot.write_sip(kPublicLoot);
        loot.write_bit(1);
        loot.write_sip(0);
        auto out = loot_block(corpse, loot);
        BunchWriter ic;
        ic.write_bit(0);
        ic.write_sip(15);
        ic.write_uint16(4);
        ic.write_sip(1); ic.write_bits(kPublic, 4);
        ic.write_sip(2); write_guids(ic, {});
        ic.write_sip(0);
        ic.write_sip(0);
        const auto second = interactable_block(corpse, ic);
        out.write_bit_range(second.data(), 0, second.bit_pos());
        return out;
    }
    /// The public bPublicLoot block alone, the one retail's capture holds.
    static BunchWriter public_loot(const MobCorpseGuids& corpse) {
        BunchWriter loot;
        loot.write_bit(0);
        loot.write_sip(kPublicLoot);
        loot.write_bit(1);
        loot.write_sip(0);
        return loot_block(corpse, loot);
    }

    /// The death bunch's content after its exports, in retail's order: the
    /// secondary info, `dead` (the creature's bIsDead block, when this bunch
    /// is the one that carries it), the LootComponent, the container and the
    /// interactable. `exports_end`, when given, receives where the export
    /// section ends for `ReliableActorFragments::encode`.
    struct Corpse {
        FIntrepidNetworkGUID interact_info;     // the creature's NPCSecondaryInfo, actor+8
        MobCorpseGuids guids;
        std::array<uint32_t, 4> owner{};        // the creature's identity
        std::array<uint32_t, 4> killer{};       // the killer's CharacterGuid
        uint8_t top_rarity = 0;
        bool has_equipment = false;
        bool public_loot = false;
    };
    static BunchWriter death_bunch(const Corpse& corpse, const BunchWriter* dead,
                                   const std::vector<ExportEntry>* exports, size_t* exports_end = nullptr) {
        BunchWriter out;
        if (exports && !exports->empty()) PackageMapExporter::write_export_section(out, *exports);
        if (exports_end) *exports_end = out.bit_pos();
        const auto append = [&](const BunchWriter& block) { out.write_bit_range(block.data(), 0, block.bit_pos()); };
        append(secondary_info(corpse.interact_info, corpse.guids));
        if (dead) append(*dead);
        append(loot_component(corpse.guids, corpse.owner, corpse.top_rarity, corpse.has_equipment, corpse.public_loot));
        append(loot_container(corpse.guids));
        append(interactable(corpse.guids, corpse.killer, corpse.public_loot));
        return out;
    }

private:
    static ExportEntry class_entry(uint64_t class_guid, const char* path, uint32_t checksum) {
        ExportEntry package;
        package.guid.ObjectId = InteractableComponentClass::kGameSystemsPluginObjectId;
        package.has_path = false;
        package.has_checksum = true;  // cosmetic: no checksum bytes follow when has_path is 0
        ExportEntry entry = ExportEntry::asset(class_guid, path, checksum);
        entry.outer = std::make_unique<ExportEntry>(std::move(package));
        return entry;
    }
    // A TArray<FGuid> inside a replicated struct: [u16 n], each element's
    // four words as handles 1..4 (then 5..8), and the array's own
    // terminator -- written for an empty array too, which is the 8 bits the
    // emptied update would be short without.
    static void write_guids(BunchWriter& out, const std::vector<std::array<uint32_t, 4>>& guids) {
        out.write_uint16(static_cast<uint16_t>(guids.size()));
        for (size_t i = 0; i < guids.size(); ++i)
            for (uint32_t w = 0; w < 4; ++w) {
                out.write_sip(static_cast<uint32_t>(1 + 4 * i + w));
                out.write_uint32(guids[i][w]);
            }
        out.write_sip(0);
    }
    static BunchWriter loot_block(const MobCorpseGuids& corpse, const BunchWriter& body) {
        BunchWriter out;
        append_dynamic_component_block(out, body, corpse.loot, {kLootComponentClass, 0, 0});
        return out;
    }
    static BunchWriter interactable_block(const MobCorpseGuids& corpse, const BunchWriter& body) {
        BunchWriter out;
        append_dynamic_component_block(out, body, corpse.interactable, {InteractableComponentClass::kClassGuid, 0, 0});
        return out;
    }
};

}  // namespace aoc::protocol::emit
