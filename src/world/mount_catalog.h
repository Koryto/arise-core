#pragma once
// Which actor a mount item puts into the world (docs/mounts.md), and whether
// the client will let it be used at all.
//
// `design generator export` reads every mount item's
// `SummonNotifyClassPath` out of the client's own design data and writes
// `mount-classes.json`. The server looks the used item up here and spawns
// that class; it never needs a table of its own.
//
// `mount_records.py gate` adds what the item's activation archetype demands.
// 44 of the 149 are mayor mounts -- `Mount_Mayor_Winstead` and its kind --
// whose requirement the *client* evaluates in
// `APlayerCharacter::ValidateItemUse` before it sends anything. When it is
// false the client returns without `ServerItemUsed` and without a word on
// the screen: the Winter Gryphon (0x5429e4dcf7810004) right-clicked live on
// 2026-09-22 produced no request at all, while the ungated `Mount_Flying_
// PTR_ONLY` gryphon (0x5429e7cc49380000) summoned the same evening. The
// server cannot answer a use it never hears of, so what it does instead is
// say so where it can -- when it hands one out, and at login
// (docs/open-defects.md). A file written before the gate was read carries no
// such fields, and every mount in it then reads as ungated.
// `design generator` then adds the two components whose names
// the class's Blueprint decides: its UMountComponent (GroundMountComponent,
// FlyingMountComponent or AquaticMountComponent) and its
// InteractableComponent. A mount's open exports both, as retail's do, and a
// name the class does not carry would be a subobject the client cannot find
// -- so an entry without them gets neither (docs/mounts.md).
//
// `design generator` writes the whole of `mount-classes.json` in one
// command: every mount item's actor class out of the running client (the
// export and its gate above), the component fields mount_components.py last
// wrote, whether that class ships in the installed paks, the rider
// animation its Blueprint names and the Dash its AbilityComponent knows
// (`sprint_ability`, design generator). The passes it drives can
// each be run alone, but all of them have to run -- see `in_client` below for
// what a half-written file costs.
//
// `design generator` writes the second file, `mount-cosmetics.json`
// (`MountCatalog::load_cosmetics`): the mount cosmetics a player wears in
// equipment slots 70, 72 and 73, the class each one dresses a summoned mount
// as, and each class's `MountType` and crate flag, which decide whether it
// may (`dress_mount`, docs/mounts.md "Mount cosmetics").
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

// EMountType (client type layout), ABaseCharacter::MountType
// at +0x1090 on a mount's CDO: which cosmetic slot dresses it.
enum class MountType : uint8_t { NotMount = 0, Ground = 1, Aquatic = 2, Flying = 3 };

inline std::optional<MountType> mount_type_named(const std::string& name) {
    if (name == "NotMount") return MountType::NotMount;
    if (name == "GroundMount") return MountType::Ground;
    if (name == "AquaticMount") return MountType::Aquatic;
    if (name == "FlyingMount") return MountType::Flying;
    return std::nullopt;
}

// What a class's family says when no trait was read for it: the component
// its family base names (GroundMountComponent...). Only one class is known
// to differ, Mount_Grounded_MaelstromsCrown_0, which is aquatic.
inline MountType mount_type_of_component(const std::string& component) {
    if (component == "GroundMountComponent") return MountType::Ground;
    if (component == "AquaticMountComponent") return MountType::Aquatic;
    if (component == "FlyingMountComponent") return MountType::Flying;
    return MountType::NotMount;
}

// The two Dash records a mount's AbilityComponent can know
// (design/ability-definitions.json: both MountAbility, cooldown 30, one
// charge, disable_during_cooldown). Retail sends the Shoalskipper the second
// and the Horse, the Drake of the Canopy and the Terror Bird the first
// (docs/mounts.md, "The Dash").
inline constexpr uint64_t kMountAbilitySprint = 0x5429e6448d6619ddULL;                // MountAbility_Sprint
inline constexpr uint64_t kMountAbilitySprintAllowSwimming = 0x5429e7daf94505f4ULL;   // MountAbility_Sprint_AllowSwimming

struct MountClass {
    uint64_t item_id = 0;
    std::string name;        // the record name, e.g. Mount_Flying_Dawnbreaker
    std::string display_name;
    std::string class_path;  // "<package>.<class>", what the client spawns
    // Whether that package is in the installed client at all
    // (`design generator`): all 149 are, once the export keeps the
    // package FName's number. A summon of one that is not spawns nothing on
    // the client, and handing the player to it leaves them on a loading
    // screen for good -- there is no way out of that but to kill the client.
    //
    // So a file that does not say is NOT believed. An export that skipped
    // `mount_packages.py` costs every mount until it is run; an export that
    // is believed costs the player their session the first time they summon
    // a mount this build does not have. `design generator` writes
    // the whole file in one command so there is nothing to skip.
    bool in_client = false;
    // The item's activation archetype ("Mount", "Mount_Mayor_Winstead") and
    // the requirement it names, as the design data writes it. Empty when the
    // archetype names none -- or when the file predates the gate.
    std::string activation_archetype;
    std::string requirement;
    // The client evaluates `requirement` before it asks for the mount, and
    // refuses when it fails -- silently for `Mount_Mayor_Winstead` (live
    // 2026-09-22); `Mount_Mayor_Joeva` carries failure text and may not be.
    bool gated = false;

    // Every gate read so far is the same shape: citizen and mayor of one
    // node, or a test formula. Anything else is still gated, but is not
    // called a mayor mount.
    bool mayor_gated() const { return gated && requirement.find("Node_IsPlayerMayor") != std::string::npos; }
    std::string mount_component;         // e.g. FlyingMountComponent; empty: none known
    std::string interactable_component;  // InteractableComponent, or empty

    // The rider's own seat: the class's nearest InteractableComponent's own
    // `InteractionPoints[0]`, at `MountLinkCodec::kRiderZone`
    // (design generator). What makes the client seat the rider
    // instead of leaving it standing on the saddle -- the client never fills
    // this array itself, only the server that opens the actor does
    // (docs/mounts.md, "The riding pose after this"). Empty/zero fields:
    // not found along the chain (`MonsterCoin_Ancients_Leader`'s own point
    // hides the character instead of attaching one, and carries neither a
    // socket nor an animation), and `has_rider_interaction` says so.
    uint64_t rider_interact_guid = 0;      // PlayerInteractDefinition.Guid
    std::string rider_interact_name;       // PlayerInteractDefinition.Name; empty: None, not sent
    std::string rider_attachment_socket;   // AttachmentSocketName
    std::string rider_animation_class;     // AttachmentAnimation's "<package>.<class>"
    bool rider_held_items_hidden = false;  // bShouldHeldItemsBeHidden
    bool rider_realign_camera = true;      // bDoesAttachmentRealignCamera
    // The rider's animation Blueprint class, "<package>.<Class>_C"
    // (`design generator`): the client seats a rider only when
    // the mount's ride input names one, and stands it up otherwise.
    //
    // A second reading of the same thing, out of the mount Blueprints' name
    // tables rather than the InteractableComponent: `rider_animation_class`
    // above is the Blueprint's own `InteractionPoints[0]` value, the property
    // retail's open replicates, and differs from this one for 30 mounts (the
    // Wyrmling among them). Kept only while the server's mount open may still
    // read it; drop it once the open reads `rider_animation_class` alone.
    std::string rider_anim_class;
    // A crate mule's two saddle bags (docs/trading.md 4.5): the class carries
    // `SaddleBag1`/`SaddleBagInteract1` and `SaddleBag2`/`SaddleBagInteract2`,
    // which retail's mule open exports besides every mount's parts
    // (trading.zip tank_crates_mule_joeva_certificate pkt1253), and the summon
    // binds them at MountLayout::kSaddleBag1..kSaddleBagInteract2. Set by hand
    // on the three `Mount_Grounded_CrateMule_*` records
    // (design generator says why); false for every other mount,
    // whose Blueprint has no such parts.
    bool saddle_bags = false;
    // The class CDO's `MountType` and `bSuffersCrateCarryingMovementPenalty`
    // (mount-cosmetics.json `class_traits`): the slot a cosmetic that
    // dresses this mount is worn in, and one of the two capabilities retail
    // compares before it lets one (`dress_mount`). Without that file the
    // type is the component family's and every mount suffers the penalty,
    // which is what all but the four mules and MaelstromsCrown_0 read.
    MountType mount_type = MountType::NotMount;
    bool crate_penalty = true;
    // The class CDO's `bAllowsUnderwaterBreathing` (ABaseCharacter +0x1118;
    // design generator and mount-cosmetics.json `class_traits`):
    // retail's CanBreathe (protocol-ref) keeps the rider breathing under water
    // only when this is true on the spawned mount class.
    bool allows_underwater_breathing = false;
    // The Dash the class's AbilityComponent knows -- its Blueprint's
    // `DefaultAbilities` (`design generator`): what the summon puts
    // on the vehicle bar, in the open's RecordsToLoad and in KnownAbilities
    // when the rider gets on, and the one record whose trigger the mount
    // answers. Seven of the 149 are `MountAbility_Sprint_AllowSwimming`, the
    // Dash a swimming mount can use; a class the file names none for (the
    // Ancients Leader, the three ships) keeps plain Sprint, which is what
    // every mount was sent before the record was read. When dressed as a
    // cosmetic, retail FMountCosmeticHelper copies DefaultAbilities from
    // OriginalMount onto the cosmetic actor, so the summoned mount keeps the
    // real mount's sprint_ability (#2069).
    uint64_t sprint_ability = kMountAbilitySprint;
    // Uniform CharacterMesh0.RelativeScale3D along the Blueprint chain (`design generator`, 1.0 when
    // inherited/unscaled). AActor::OnRep_AttachmentReplication (protocol-ref) attaches the rider to CharacterMesh0
    // with KeepRelativeTransform, so scaled mounts (e.g. 1.4x Protector's Pride, 1.15x Raptor) multiply the rider's
    // world scale unless RelativeScale3D (handle 11) compensates with 1 / mesh_scale (protocol observations
    // aoc_tank_mounts_20260203_165420.pcap pkt 3859: 0.87 for a 1.15x mount).
    double mesh_scale = 1.0;

    double rider_scale() const { return mesh_scale > 0.0 ? 1.0 / mesh_scale : 1.0; }

    bool has_rider_interaction() const {
        return rider_interact_guid != 0 && !rider_attachment_socket.empty() &&
               !rider_animation_class.empty();
    }
};

// A mount cosmetic: an item worn in slot 70, 72 or 73 (items/inventory.h
// EquipSlot) whose record names the class a summoned mount is dressed as,
// `FItemRecordBase::MountCosmeticBP` (+0x450). 18 of the 84 name none and
// dress nothing.
struct MountCosmetic {
    uint64_t item_id = 0;
    std::string name;           // Cosmetic_Mount_Grounded_GoldenBeetle
    std::string display_name;   // "Cosmetic: Gilded Scarab"
    std::string cosmetic_name;  // its CosmeticName, "Dynasty Beetle"
    uint8_t slot = 0;
    std::string class_path;     // its MountCosmeticBP; empty: none
};

// The equip slot a mount of this type is dressed from, as
// FMountCosmeticHelper::GetCosmeticMountData (protocol-ref) picks it: ground
// 70, aquatic 73, flying 72. A class that is not a mount has none.
inline std::optional<uint8_t> cosmetic_slot(MountType type) {
    switch (type) {
    case MountType::Ground: return uint8_t{70};
    case MountType::Aquatic: return uint8_t{73};
    case MountType::Flying: return uint8_t{72};
    default: return std::nullopt;
    }
}

class MountCatalog {
public:
    static MountCatalog load(const std::filesystem::path& path) {
        MountCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        for (const auto& entry : document.value("mounts", nlohmann::json::array())) {
            const auto id = entry.value("item_id", std::string{});
            if (id.empty() || entry.value("class_path", std::string{}).empty()) continue;
            MountClass mount = read_class(entry);
            mount.item_id = std::stoull(id, nullptr, 0);
            catalog.mounts_.push_back(std::move(mount));
        }
        std::sort(catalog.mounts_.begin(), catalog.mounts_.end(),
                  [](const auto& left, const auto& right) { return left.item_id < right.item_id; });
        return catalog;
    }

    /// mount-cosmetics.json: the cosmetics, the classes only a cosmetic
    /// names (read like a mount's, with no item), and every class's traits,
    /// which overwrite what the component family said. A missing file adds
    /// nothing, and then no cosmetic dresses anything.
    void load_cosmetics(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return;
        nlohmann::json document;
        input >> document;
        for (const auto& entry : document.value("cosmetics", nlohmann::json::array())) {
            const auto id = entry.value("item_id", std::string{});
            if (id.empty()) continue;
            MountCosmetic cosmetic;
            cosmetic.item_id = std::stoull(id, nullptr, 0);
            cosmetic.name = entry.value("name", std::string{});
            cosmetic.display_name = entry.value("display_name", cosmetic.name);
            cosmetic.cosmetic_name = entry.value("cosmetic_name", std::string{});
            cosmetic.slot = entry.value("slot", uint8_t{0});
            cosmetic.class_path = entry.value("class_path", std::string{});
            cosmetics_.push_back(std::move(cosmetic));
        }
        std::sort(cosmetics_.begin(), cosmetics_.end(),
                  [](const auto& left, const auto& right) { return left.item_id < right.item_id; });
        for (const auto& entry : document.value("classes", nlohmann::json::array()))
            if (!entry.value("class_path", std::string{}).empty()) cosmetic_classes_.push_back(read_class(entry));
        const auto traits = document.value("class_traits", nlohmann::json::object());
        const auto apply = [&traits](MountClass& mount) {
            const auto found = traits.find(mount.class_path);
            if (found == traits.end()) return;
            if (const auto type = mount_type_named(found->value("mount_type", std::string{}))) mount.mount_type = *type;
            mount.crate_penalty = found->value("crate_penalty", true);
            mount.allows_underwater_breathing =
                found->value("allows_underwater_breathing", mount.allows_underwater_breathing);
            if (const double scale = found->value("mesh_scale", 0.0); scale > 0.0) mount.mesh_scale = scale;
        };
        for (auto& mount : mounts_) apply(mount);
        for (auto& mount : cosmetic_classes_) apply(mount);
    }

    bool empty() const { return mounts_.empty(); }
    size_t size() const { return mounts_.size(); }
    size_t in_client() const {
        return static_cast<size_t>(std::count_if(mounts_.begin(), mounts_.end(),
                                                 [](const MountClass& mount) { return mount.in_client; }));
    }
    const std::vector<MountClass>& all() const { return mounts_; }
    const std::vector<MountCosmetic>& cosmetics() const { return cosmetics_; }
    // The classes only a cosmetic names, which no mount item summons.
    const std::vector<MountClass>& cosmetic_classes() const { return cosmetic_classes_; }

    const MountClass* find(uint64_t item_id) const {
        const auto it = std::lower_bound(mounts_.begin(), mounts_.end(), item_id,
                                         [](const MountClass& mount, uint64_t id) { return mount.item_id < id; });
        return it != mounts_.end() && it->item_id == item_id ? &*it : nullptr;
    }

    /// The mount cosmetic `item_id` is, or null when it is not one.
    const MountCosmetic* cosmetic(uint64_t item_id) const {
        const auto it = std::lower_bound(cosmetics_.begin(), cosmetics_.end(), item_id,
                                         [](const MountCosmetic& c, uint64_t id) { return c.item_id < id; });
        return it != cosmetics_.end() && it->item_id == item_id ? &*it : nullptr;
    }

    /// A class by its path: a mount's own (53 of the 65 cosmetic classes are
    /// one -- the first in the client, since two items can share a class),
    /// else one only a cosmetic names.
    const MountClass* find_class(const std::string& class_path) const {
        const MountClass* any = nullptr;
        for (const auto& mount : mounts_)
            if (mount.class_path == class_path) {
                if (mount.in_client) return &mount;
                if (!any) any = &mount;
            }
        if (any) return any;
        for (const auto& mount : cosmetic_classes_)
            if (mount.class_path == class_path) return &mount;
        return nullptr;
    }

private:
    // The class-level fields, which a mount item's entry and a cosmetic
    // class's entry write the same way.
    static MountClass read_class(const nlohmann::json& entry) {
        MountClass mount;
        mount.name = entry.value("name", std::string{});
        mount.display_name = entry.value("display_name", std::string{});
        mount.class_path = entry.value("class_path", std::string{});
        mount.in_client = entry.value("in_client", false);
        mount.activation_archetype = entry.value("activation_archetype", std::string{});
        mount.requirement = entry.value("requirement", std::string{});
        mount.gated = !mount.requirement.empty();
        mount.mount_component = entry.value("mount_component", std::string{});
        mount.interactable_component = entry.value("interactable_component", std::string{});
        const auto rider_guid = entry.value("rider_guid", std::string{});
        if (!rider_guid.empty()) mount.rider_interact_guid = std::stoull(rider_guid, nullptr, 0);
        mount.rider_interact_name = entry.value("rider_name", std::string{});
        mount.rider_attachment_socket = entry.value("rider_socket", std::string{});
        mount.rider_animation_class = entry.value("rider_animation_class", std::string{});
        mount.rider_held_items_hidden = entry.value("rider_held_items_hidden", false);
        mount.rider_realign_camera = entry.value("rider_realign_camera", true);
        mount.rider_anim_class = entry.value("rider_anim_class", std::string{});
        mount.saddle_bags = entry.value("saddle_bags", false);
        mount.allows_underwater_breathing = entry.value("allows_underwater_breathing", false);
        mount.mount_type = mount_type_of_component(mount.mount_component);
        const auto sprint = entry.value("sprint_ability", std::string{});
        if (!sprint.empty()) mount.sprint_ability = std::stoull(sprint, nullptr, 0);
        if (const double scale = entry.value("mesh_scale", 1.0); scale > 0.0) mount.mesh_scale = scale;
        return mount;
    }

    std::vector<MountClass> mounts_;
    std::vector<MountCosmetic> cosmetics_;
    std::vector<MountClass> cosmetic_classes_;
};

// ── what a worn cosmetic dresses a mount as ────────────────────────────────
// Retail's summon (HandleMountSummon, protocol-ref) spawns the class
// GetCosmeticMountData hands back, and the mount's own when it hands back
// none. That function takes the slot from the mount's MountType, the item
// worn there and its MountCosmeticBP, and refuses a class whose flight
// capability (vfunc +0xbd8) or crate flag (+0x10b9) differs from the
// mount's ("flight capabilities don't match", "crate capabilities").
//
// Everything the summon takes from the visual class -- the archetype, the
// component names, the rider's animation and seat -- comes from `opened`;
// everything it takes from the real mount -- its id, its instance, its stats,
// its DefaultAbilities Dash (`FMountCosmeticHelper`, #2069), its label and
// gate -- stays the mount's.
struct MountDress {
    const MountClass* opened = nullptr;          // what to spawn: the cosmetic's class, or the mount
    const MountCosmetic* cosmetic = nullptr;     // the one that dressed it; null when none did
    std::string refused;                         // why a worn cosmetic dressed nothing; empty otherwise
    bool dressed() const { return cosmetic != nullptr; }
};

// `worn_item_id`: what the mount's slot (`cosmetic_slot(mount.mount_type)`)
// holds, 0 for nothing.
inline MountDress dress_mount(const MountCatalog& catalog, const MountClass& mount, uint64_t worn_item_id) {
    MountDress out{&mount, nullptr, {}};
    if (!worn_item_id) return out;
    const auto* cosmetic = catalog.cosmetic(worn_item_id);
    if (!cosmetic) {
        out.refused = "it is not a mount cosmetic";
        return out;
    }
    if (cosmetic_slot(mount.mount_type) != cosmetic->slot) {
        out.refused = "it is worn for another kind of mount";
        return out;
    }
    if (cosmetic->class_path.empty()) {
        out.refused = "its record names no Blueprint";
        return out;
    }
    const auto* opened = catalog.find_class(cosmetic->class_path);
    if (!opened) {
        out.refused = "its class has no class data";
        return out;
    }
    if (!opened->in_client) {
        out.refused = "its class is not in the installed client";
        return out;
    }
    if ((opened->mount_type == MountType::Flying) != (mount.mount_type == MountType::Flying)) {
        out.refused = "flight capabilities don't match";
        return out;
    }
    // A crate mule's bags are bound on its actor by their own names
    // (net/npc/saddle_bag_parts.h); a class without them would leave the
    // saddle bags nowhere, which the crate flag already refuses in retail.
    if (opened->crate_penalty != mount.crate_penalty || opened->saddle_bags != mount.saddle_bags) {
        out.refused = "crate capabilities don't match";
        return out;
    }
    out.opened = opened;
    out.cosmetic = cosmetic;
    return out;
}

// ── what the server says about a gated mount ────────────────────────────────
// The gryphon the client lets anyone ride: `Mount_Flying_PTR_ONLY`, displayed
// as "Eagle Gryphon" like five gated records, archetype `Mount`, no
// requirement. Summoned live on 2026-09-22 at 20:30.
inline constexpr uint64_t kUngatedGryphon = 0x5429e7cc49380000ULL;

inline std::string mount_item_id(uint64_t item_id) {
    char text[24];
    std::snprintf(text, sizeof text, "0x%llx", static_cast<unsigned long long>(item_id));
    return text;
}

// The line `!giveitem` adds after granting a gated mount.
inline std::string gated_mount_warning(const std::string& name, const MountClass& mount) {
    const std::string alternative = ". Ungated gryphon: !giveitem " + mount_item_id(kUngatedGryphon);
    if (mount.mayor_gated())
        return name + " is a mayor mount (" + mount.activation_archetype +
               "): the client will refuse to use it without being mayor of that node" + alternative;
    return name + " is a gated mount (" + mount.activation_archetype +
           "): the client checks \"" + mount.requirement + "\" before it will use it" + alternative;
}

// What a `!giveitem` short list appends to an entry that is gated, so two
// items of the same display name ("Eagle Gryphon" is seven records, five of
// them mayor mounts) can be told apart before one is picked.
inline std::string gated_mount_note(const MountClass* mount) {
    if (!mount || !mount->gated) return {};
    return std::string("  -- ") + (mount->mayor_gated() ? "mayor mount" : "gated") + " (" +
           mount->activation_archetype + "), the client will refuse it";
}

// The login line: one, however many gated mounts are carried. `held` is
// (name shown, mount) per distinct entry as printed -- four of the five gated
// "Eagle Gryphon" records are `Mount_Mayor_Winstead`, and two of them held
// would otherwise print the same words twice; empty means no line at all. The
// command is only offered to a character that can type it.
inline std::string gated_mounts_held(const std::vector<std::pair<std::string, const MountClass*>>& held,
                                     bool game_master) {
    if (held.empty()) return {};
    const bool all_mayor = std::all_of(held.begin(), held.end(),
                                       [](const auto& entry) { return entry.second->mayor_gated(); });
    std::string line = "You carry " + std::to_string(held.size()) + " mount" + (held.size() == 1 ? "" : "s") +
                       " the client will refuse to use" +
                       (all_mayor ? " without being mayor of " + std::string(held.size() == 1 ? "its" : "their") + " node"
                                  : std::string{}) + ": ";
    for (size_t i = 0; i < held.size(); ++i)
        line += (i ? ", " : "") + held[i].first + " (" + held[i].second->activation_archetype + ")";
    if (game_master) line += ". Ungated gryphon: !giveitem " + mount_item_id(kUngatedGryphon);
    return line;
}
}
