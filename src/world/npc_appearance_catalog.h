#pragma once
// What a modular NPC wears, from design/npc-appearances.json.
//
// A bandit or a node guard assembles its body from an appearance record and
// comes up bare without its gear, which is not in the Blueprint: it is two
// records further in, read out of the client by design generator
// (docs/re/npc-appearance.md).
//
// The file is keyed by the appearance record a Blueprint names, which is what
// the catalog already carries per creature, so a lookup here needs nothing the
// definition does not have -- but for the race and gender of the creature's
// class, which the look has to suit (find_look).
#include "world/appearance.h"
#include "world/race_gender.h"
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <nlohmann/json_fwd.hpp>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace aoc::world {

class NpcAppearanceCatalog {
public:
    // `path` is design/npc-appearances.json. Its sibling npc-body-looks.json, when present, holds one captured
    // CharacterCustomization stream per body (SharedAppearanceInfoId) and per race and gender that body was seen
    // worn by: a record with a `shared_guid` and no capture that suits it is dressed with its body's template for
    // the race and gender it should be, so a Dunir woman stands as one and not as the client's generic villager
    // (design generator; docs/npc-interaction-vendor-quest.md). The same file holds the pools that
    // pick_look picks a face from.
    static NpcAppearanceCatalog load(const std::filesystem::path& path);

    // The pieces for an appearance record, or nothing: a creature with its own
    // mesh has no record at all, and a record may dress nobody.
    const std::vector<AppearanceEntry>* find(uint64_t appearance_record) const {
        const auto it = gear_.find(appearance_record);
        return it == gear_.end() ? nullptr : &it->second;
    }
    // The same for an actor of Blueprint class `cls` (a `class_looks` row of the file), which retail dresses from another
    // outfit of the record than the record's own look: the class's when it has one, else the record's.
    const std::vector<AppearanceEntry>* find(uint64_t appearance_record, const std::string& cls) const {
        const auto it = class_gear_.find({appearance_record, cls});
        return it == class_gear_.end() ? find(appearance_record) : &it->second;
    }
    size_t size() const { return gear_.size(); }

    static constexpr uint8_t kNoSlot = 0xFF;   // slot_of: the name is not a piece an NPC wears
    static uint8_t slot_of(const std::string& name);

    // Whether a class whose Blueprint mesh is `mesh` keeps the appearance record that Blueprint names. A record assembles
    // a player-race body (SK_PC_MASTER, or a base body under /Game/Characters/PC/), so such a class keeps it with a look
    // (find_look) or without one. A class with a creature mesh of its own keeps it only with a look: the client drew a
    // Construct Tank's record without a customization as a tall bare man where the Construct stood, and the record with
    // its outfit and its Dunir man's customization as the Construct, hammer and shield in its hands (the 2026-11-24
    // probe, docs/re/npc-appearance.md, "A record on a creature's own mesh"). A class that loses its record is drawn
    // from its Blueprint's mesh.
    static bool keeps_record(std::string_view mesh, bool has_look);

    // The look (shared appearance guid and customization) for an actor of Blueprint class `cls` that wears
    // `appearance_record`, whose class says it is `cls_default`: what retail captured for the class; else the
    // record's own capture, when it is the race and gender `expected_race_gender` says; else the template of the
    // record's body for that race and gender. Nothing when no capture shows that body on that race and gender:
    // the stream is then the record alone, and the client builds the body from it (docs/re/npc-appearance.md).
    const NpcLook* find_look(uint64_t appearance_record, const std::string& cls, RaceGender cls_default) const;

    // The look of one actor among the many that wear `appearance_record`: find_look, except that a record that randomizes
    // its customization (bRandomizeCustomization) and has no look of its class takes the face of its body's pool, for the
    // race and gender expected_race_gender says, that `key` names -- pool[key % size], as retail gives each spawn a face of
    // its own and these are the faces it was seen sending for such records (`pools` of the body-looks file, smallest first).
    // The key is the spawn's (world/npc_face.h npc_spawn_key). A pool of one face is no choice, a record that does not
    // randomize wears its one face whatever the key, and a class look is the class's: all of these are find_look's answer.
    const NpcLook* pick_look(uint64_t appearance_record, const std::string& cls, RaceGender cls_default, uint64_t key) const;

    // The race and gender a wearer of `appearance_record` is, the first of these that says:
    //   1. the record's body names one in its RaceGenderAppearanceMap (a body whose map holds one key), whatever the
    //      record's preset says -- Starter_Dunir_F's preset is a Nikua woman and her body's only key a Dunir woman,
    //      and the captured streams of her body are Dunir women;
    //   2. the record randomizes race and gender (bRandomizeRaceAndGender): any fits, so the class's;
    //   3. the record's CustomizationPresetId, which holds a Save with a Race and a Gender;
    //   4. the class's `cls_default`, which is also all a record the file does not know has to go by.
    // The order is read off the captures (docs/re/npc-appearance.md, "Race and gender"); the protocol notes hold only the
    // names of the three fields (protocol notes). Their places in the record are
    // FNPCAppearanceRecordBase +0x69 bRandomizeRaceAndGender and +0x70 CustomizationPresetId
    // (client type layout, :40694); the body's map is
    // FAppearanceInfoRecordBase +0x40 (:13928-13933), one Male/Female<Race>Id per pair (:42008-42020); the preset's
    // Save is FCustomizationPresetRecordBase +0x68 (:23895-23901).
    RaceGender expected_race_gender(uint64_t appearance_record, RaceGender cls_default) const;

    // The protocol observations filed under a record, or of a class (`class_looks`) the record is placed with, as the file
    // holds it and whoever wears it: what a test compares bits with, and nothing a spawn should be dressed from
    // (a capture of Bandit_Healer_Dunir's is not a Kaelar man's).
    const NpcLook* captured_look(uint64_t appearance_record) const {
        const auto it = looks_.find(appearance_record);
        return it == looks_.end() ? nullptr : &it->second;
    }
    const NpcLook* captured_look(uint64_t appearance_record, const std::string& cls) const {
        const auto it = class_looks_.find({appearance_record, cls});
        return it == class_looks_.end() ? captured_look(appearance_record) : &it->second;
    }

    // The appearance record a retail population asset dresses its NPC in, from the sibling
    // population-appearance-overrides.json (design generator): the asset's
    // AppearanceOverrideId, else its retail class's NPCAppearanceRecordId, listed only where that record is a modular
    // NPC's. Two assets of one Blueprint class are two NPCs -- Node_Villager_M and _F in one gender_mix slot, an armed
    // and an unarmed Dunir guard -- so the look is the asset's (NpcPlacement::definition_guid), not the class's. 0 when
    // the file does not list the asset.
    uint64_t asset_appearance(uint64_t asset) const {
        const auto it = assets_.find(asset);
        return it == assets_.end() ? 0 : it->second.appearance;
    }
    // The race and gender of the asset's retail class (BaseCharacterInfo down its Super chain), when the file names one.
    std::optional<RaceGender> asset_race_gender(uint64_t asset) const {
        const auto it = assets_.find(asset);
        return it == assets_.end() ? std::nullopt : it->second.race_gender;
    }
    size_t asset_count() const { return assets_.size(); }

private:
    struct AssetLook {
        uint64_t appearance = 0;
        std::optional<RaceGender> race_gender;
    };
    std::unordered_map<uint64_t, AssetLook> assets_;   // population-appearance-overrides.json

    // A gear record names the slot it dresses in its own name --
    // Gear_Armor_Heavy_2ndSword_Head, ..._Legs, ..._Waist -- and carries no
    // slot field of its own, so the suffix is the only thing that says where
    // a piece goes. Values are EEquipSlot (items/inventory.h).
    //
    // An outfit also names weapons, and those name their kind and hand
    // rather than a slot: Gear_Weapon_Sword_2H_Fighter, _Focus_OH_Carphin,
    // _Longbow_2H_Sanctus.
    //
    // For a player a weapon travels as PlayerInfo.HeldItems, but an NPC has
    // no PlayerInfo -- NpcInfo and PlayerInfo are siblings under
    // CharacterInfo and only PlayerInfo carries that map. What an NPC does
    // have is this array, and the client took eight armour slots through it,
    // so the weapon slots are tried the same way. Live experiment: guards
    // stood with empty hands with the weapons dropped.
    //
    // Gathering tools (Artisan_Mining_Tool_Pickaxe_Starter) stay out. They
    // are in the outfits but nothing shows an NPC using one.

    // The export writes guids as 0x-prefixed hex, which is how they read in
    // the client and in every note about them.
    static uint64_t parse(const std::string& text);

    // What the file says about a record that bears on the look it wears (design/npc-appearances.json).
    struct Record {
        uint64_t body = 0;                     // SharedAppearanceInfoId.Guid: the body it builds; 0 for none
        bool randomizes_race_gender = false;   // bRandomizeRaceAndGender
        bool randomizes_customization = false; // bRandomizeCustomization: every spawn of the record rolls a face of its own
        std::optional<RaceGender> preset;      // the Race and Gender of its CustomizationPresetId's Save
    };
    // The body, race and gender a template is for.
    using TemplateKey = std::tuple<uint64_t, uint8_t, uint8_t>;

    std::unordered_map<uint64_t, std::vector<AppearanceEntry>> gear_;
    std::unordered_map<uint64_t, NpcLook> looks_;   // the captures of the record itself, whoever wore it
    std::map<std::pair<uint64_t, std::string>, std::vector<AppearanceEntry>> class_gear_;
    std::map<std::pair<uint64_t, std::string>, NpcLook> class_looks_;
    std::unordered_map<uint64_t, Record> records_;
    std::map<uint64_t, RaceGender> body_pairs_;   // bodies whose map holds exactly one race and gender
    std::map<TemplateKey, NpcLook> templates_;    // npc-body-looks.json
    std::map<TemplateKey, std::vector<NpcLook>> pools_;   // npc-body-looks.json "pools", in the file's order
    static std::optional<NpcLook> parse_look(const nlohmann::json& look, uint64_t shared_guid);
    static std::optional<RaceGender> parse_pair(const nlohmann::json& object);
    static std::vector<AppearanceEntry> build_gear(const nlohmann::json& row, const nlohmann::json* listing, bool by_listing);
};
}
