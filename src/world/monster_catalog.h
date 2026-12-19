#pragma once
// Offline design export JSON -> immutable monster definitions. No engine, packets or
// generated C++ header required. Unknown wire profiles are not guessed.
#include "world/monster_definition.h"
#include "world/npc_appearance_catalog.h"
#include "world/race_gender.h"
#include "world/standing_height.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <set>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace aoc::world {

class MonsterCatalog {
    using Json = nlohmann::json;
    struct Blueprint {
        std::string path, name, parent, source;
        bool native_root = false;
        Json defaults = Json::object();
        std::map<std::string, Json> components;
    };
    struct Resolved {
        Json defaults = Json::object();
        std::map<std::string, Json> components;
        std::vector<std::string> lineage;
        int actor_name_depth = -1;
        std::map<std::string, int> component_name_depth;
    };
public:
    struct Rejected { std::string class_path, reason; };

    // `gear` dresses the modular creatures as they are built: a Blueprint
    // names the appearance record its body comes from and nothing about what
    // that body wears, so the outfit has to come from beside it. Omitting it
    // yields the same catalog with bare bodies, which is what the tests use.
    static MonsterCatalog load(const std::filesystem::path& directory,
                               const NpcAppearanceCatalog* gear = nullptr,
                               const std::filesystem::path& design_corrections = {}) {
        if (!std::filesystem::is_directory(directory))
            throw std::runtime_error("Blueprint directory not found: " + directory.string());
        MonsterCatalog catalog;
        catalog.directory_ = std::filesystem::absolute(directory).lexically_normal();
        auto blueprints_dir = catalog.directory_;
        if (!blueprints_dir.has_filename()) blueprints_dir = blueprints_dir.parent_path();
        // config/monsters/blueprints -> config/design-corrections.json, the house rules over the client's exports.
        const auto corrections_path = design_corrections.empty()
            ? (blueprints_dir.parent_path().parent_path() / "design-corrections.json")
            : design_corrections;
        const auto name_overrides = load_name_overrides(corrections_path);
        std::vector<std::filesystem::path> files;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(directory)) {
            if (entry.is_symlink() || !entry.is_regular_file() || lower(entry.path().extension().string()) != ".json") continue;
            files.push_back(entry.path());
            if (files.size() > 4096) throw std::runtime_error("Blueprint directory exceeds 4096 JSON files");
        }
        std::sort(files.begin(), files.end());
        std::map<std::string, Blueprint> blueprints;
        uintmax_t total = 0;
        for (const auto& file : files) {
            const auto size = std::filesystem::file_size(file);
            total += size;
            if (size > 8 * 1024 * 1024 || total > 128 * 1024 * 1024)
                throw std::runtime_error("Blueprint input size limit exceeded: " + file.string());
            try {
                std::ifstream stream(file);
                Json objects;
                stream >> objects;
                if (!objects.is_array()) throw std::runtime_error("expected a blueprint export array");
                for (const auto& cls : objects) {
                    if (!cls.is_object() || cls.value("Type", std::string{}) != "BlueprintGeneratedClass") continue;
                    Blueprint bp;
                    bp.name = cls.at("Name").get<std::string>();
                    bp.source = file.string();
                    const auto cdo_name = "Default__" + bp.name;
                    const auto cdo = std::find_if(objects.begin(), objects.end(), [&](const auto& o) {
                        return o.is_object() && o.value("Name", std::string{}) == cdo_name;
                    });
                    require(cdo != objects.end(), "missing " + cdo_name);
                    bp.path = quoted(cdo->at("Class").template get<std::string>());
                    require(bp.path.rfind("/Game/", 0) == 0 &&
                            bp.path.size() <= 384 && ascii(bp.path) && bp.name.size() <= 96 &&
                            bp.path.substr(bp.path.rfind('.') + 1) == bp.name,
                            "invalid Blueprint class path for " + bp.name);
                    bp.defaults = properties(*cdo);
                    const auto& super = cls.contains("Super") && cls["Super"].is_object()
                        ? cls.at("Super") : cls.at("SuperStruct");
                    const auto super_name = quoted(super.at("ObjectName").template get<std::string>());
                    const auto super_path = super.at("ObjectPath").template get<std::string>();
                    bp.native_root = super_name == "NPCCharacter" && super_path == "/Script/GameSystemsPlugin";
                    bp.parent = super_path.rfind("/Game/", 0) == 0
                        ? package(super_path) + "." + super_name : super_path + "." + super_name;
                    for (const auto& object : objects) {
                        if (!object.is_object() || !object.contains("Outer") || !object["Outer"].is_object()) continue;
                        const auto owner = quoted(object["Outer"].value("ObjectName", std::string{}));
                        if (owner != cdo_name) continue;
                        const auto name = object.at("Name").template get<std::string>();
                        if (!bp.components.emplace(name, object).second)
                            throw std::runtime_error("duplicate component " + name);
                    }
                    const auto class_path = bp.path;
                    if (!blueprints.emplace(class_path, std::move(bp)).second)
                        throw std::runtime_error("duplicate Blueprint class " + class_path);
                }
            } catch (const std::exception& error) {
                throw std::runtime_error(file.string() + ": " + error.what());
            }
        }
        catalog.files_ = files.size();
        std::map<std::string, Resolved> cache;
        std::set<std::string> visiting;
        std::function<Resolved(const std::string&)> resolve = [&](const std::string& path) -> Resolved {
            if (const auto it = cache.find(path); it != cache.end()) return it->second;
            require(visiting.size() < 64, "inheritance exceeds 64 classes");
            require(visiting.insert(path).second, "inheritance cycle at " + path);
            const auto it = blueprints.find(path);
            // A native super other than NPCCharacter is not a missing export,
            // it is a different kind of actor: the perched raven derives from
            // InteractableStateMachineBase, a clickable prop with one of the
            // eight components and no mesh. Saying so stops the next reader
            // looking for an export that was never going to exist.
            require(it != blueprints.end(),
                    path.rfind("/Script/", 0) == 0
                        ? "not an NPCCharacter: derives from " + path
                        : "missing parent export: " + path);
            const auto& bp = it->second;
            Resolved resolved;
            if (!bp.native_root) resolved = resolve(bp.parent);
            const auto depth = static_cast<int>(resolved.lineage.size());
            if (bp.defaults.contains("CharacterName")) {
                const auto actor_name = bp.defaults.at("CharacterName").template get<std::string>();
                resolved.actor_name_depth = actor_name.empty() ? -1 : depth;
            }
            merge(resolved.defaults, bp.defaults);
            for (const auto& [name, object] : bp.components) {
                if (properties(object).contains("CharacterName")) resolved.component_name_depth[name] = depth;
                auto& inherited = resolved.components[name];
                if (inherited.is_null()) inherited = object;
                else {
                    Json combined = properties(inherited);
                    merge(combined, properties(object));
                    inherited = object;
                    inherited["Properties"] = std::move(combined);
                }
            }
            resolved.lineage.push_back(path);
            visiting.erase(path);
            cache.emplace(path, resolved);
            return resolved;
        };
        for (const auto& [path, bp] : blueprints) {
            try {
                visiting.clear();
                const auto resolved = resolve(path);
                // First supported family: the Goblin/NPCPawn profile validated
                // by the Languid test. Other families may need different codecs.
                // Families whose wire profile has been seen working in the
                // client. The eight components above are checked for every
                // class; this list is the second gate, and an entry only goes
                // in after a live spawn confirmed the client renders it.
                static constexpr const char* kVerifiedFamilies[] = {
                    // Every class the eight components resolve for descends
                    // from this one, goblins included, and the profile has now
                    // been seen working outside the goblin family: an AlphaWolf
                    // -- a quadruped with its own skeleton -- spawned into the
                    // client on 2026-09-18 and the client finished
                    // `SerializeNewActor` on it without an error. A family that
                    // does not descend from NPCPawn needs its own entry and its
                    // own live spawn before it goes in.
                    "/Game/ThirdPersonCPP/Blueprints/NPCPawn.NPCPawn_C",
                };
                require(std::any_of(std::begin(kVerifiedFamilies), std::end(kVerifiedFamilies),
                                    [&](const char* family) {
                                        return std::find(resolved.lineage.begin(), resolved.lineage.end(),
                                                         family) != resolved.lineage.end();
                                    }),
                        "support class or unsupported family: no verified ancestry");
                auto definition = std::make_shared<MonsterDefinition>();
                definition->class_path = path;
                definition->archetype = bp.name.size() > 2 && bp.name.substr(bp.name.size()-2) == "_C"
                    ? bp.name.substr(0, bp.name.size()-2) : bp.name;
                definition->source = bp.source;
                definition->inheritance = resolved.lineage;
                const auto& defaults = resolved.defaults;
                if (defaults.contains("EliteLevelRanks")) {
                    for (const auto& row : defaults.at("EliteLevelRanks")) {
                        const int level = row.at("Level").template get<int>();
                        const int rank = row.at("Rank").template get<int>();
                        require(level >= 0 && rank >= 0 && rank <= 5, "unsupported elite rank curve");
                        require(definition->elite_ranks.emplace(level, rank).second, "duplicate elite rank level");
                    }
                }
                definition->scale = defaults.value("DefaultScale", 1.0);
                // AttachedCharacterSpawnData: the class path of its ActorPath ("/Game/.../X.X_C", the key `find`
                // takes) and its socket. A class whose own default clears the path (the totem tree's own) has none.
                if (const auto spawn = defaults.find("AttachedCharacterSpawnData");
                    spawn != defaults.end() && spawn->is_object()) {
                    std::string path;
                    if (const auto actor_path = spawn->find("ActorPath"); actor_path != spawn->end()) {
                        if (actor_path->is_string()) path = actor_path->template get<std::string>();
                        else if (actor_path->is_object()) path = actor_path->value("AssetPathName", std::string{});
                    }
                    if (!path.empty()) {
                        definition->attached_character_class = path;
                        definition->attached_character_socket = spawn->value("SocketToAttachTo", std::string{});
                        require(!definition->attached_character_socket.empty(), "attached character without a socket");
                    }
                }
                require(std::isfinite(definition->scale) && definition->scale > 0 && definition->scale <= 10,
                        "scale must be finite and in (0,10]");
                const char* fields[] = {"AlignmentComponent", "CharacterSecondaryInformationComponent",
                    "CharacterInformationComponent", "CharacterCombatInformationComponent",
                    "AbilityComponent", "StatsComponent", "FloatingText", "CapsuleComponent"};
                const char* types[] = {"alignmentcomponent", "npcsecondaryinfo", "npcinfo", "npccombatinfo",
                    "aocabilitycomponent", "aocstatscomponent", "floatingtextcomponent", "capsulecomponent"};
                std::array<Json, 8> component_properties;
                std::set<std::string> unique_components;
                for (size_t i = 0; i < 8; ++i) {
                    // A class may declare one of these and bind nothing to it:
                    // the abstract bases bind almost none, and a few finished
                    // creatures have no AbilityComponent. Said plainly here,
                    // because as a json exception it read as a parser bug for
                    // as long as it stood.
                    require(defaults.contains(fields[i]) && defaults.at(fields[i]).is_object(),
                            "no component bound to " + std::string(fields[i]));
                    const auto object_name = quoted(defaults.at(fields[i]).at("ObjectName").template get<std::string>());
                    const auto colon = object_name.rfind(':');
                    require(colon != std::string::npos, "unresolved component reference " + std::string(fields[i]));
                    const auto name = object_name.substr(colon + 1);
                    const auto component = resolved.components.find(name);
                    require(component != resolved.components.end(), "missing component export " + name);
                    require(lower(component->second.at("Type").template get<std::string>()) == types[i],
                            "unsupported component type for " + name);
                    require(unique_components.insert(name).second, "duplicate component binding " + name);
                    require(ascii(name) && name.size() <= 80, "unsupported component name");
                    definition->components[i] = name;
                    component_properties[i] = properties(component->second);
                }
                // NPCCombatInfo's own bInvulnerable/bNotTargetable
                // (component_properties[3], CharacterCombatInformationComponent),
                // but only within the Hunting_Base_C lineage `resolved.lineage`
                // already carries: Hunting_Base.json:106-112 is where every
                // "Hunting_" archetype (e.g. Hunting_Raven.json:106-108) supers
                // to Hunting_Base_C, and Hunting_Base.json:349-352 is where that
                // class's own CombatInfo sets both flags.
                //
                // bInvulnerable is not this catalog's only match for it.
                // Ancient_Boss_Base_HeWhoBeguiles.json:450 and
                // Raven_Perched1_Passive.json:289 set it too, but neither
                // descends from Hunting_Base_C: the boss's flag is a replicated
                // runtime toggle retail's encounter logic clears, and the raven
                // is a passive prop, not a huntable creature. This server has no
                // encounter logic to clear anything, so matching on the flag
                // alone would leave the boss permanently unkillable via
                // `!event rosefall_lady_of_the_rose` (events.json:13092).
                static constexpr const char* kHuntingBase =
                    "/Game/DesignAssets/Artisanship/Gathering/Hunting/Hunting_Creatures/Hunting_Base.Hunting_Base_C";
                const auto hunting_lineage = std::find(resolved.lineage.begin(), resolved.lineage.end(),
                                                       kHuntingBase) != resolved.lineage.end();
                // The ambient critters of the towns (Node_Animal_Chicken, Node_Animal_Duckling) are no hunt
                // and no fight either: no player can target or hurt them in retail, but their CombatInfo does
                // not say so -- they run ST_BasicAmbientNPC, which overrides IsTargetable and IsInvulnerable,
                // and the override values are in an opaque property bag (docs/open-defects.md, "Chicken and
                // Duckling"). So they are named by class, and anything deriving from either counts. The Hunting
                // Lodge's caged spider ("Giant Webweaver", the lodge's Village set) runs the same tree and its class
                // says what it is (#1017, #1035). The farm pigs (Node_Animal_Pig*, Node_Animal_Piglet*:
                // Pig_0 and Piglet_0, which derives from it) are the fourth (#1764): read with
                // design generator, the four classes' bags, and no other exported class's, hold
                // IsTargetable false and IsInvulnerable true (docs/open-defects.md, "Farm pigs could be killed").
                static constexpr const char* kAmbientCritters[] = {
                    "/Game/DesignAssets/Population/NPC/Beast/Chicken/Chicken_Base.Chicken_Base_C",
                    "/Game/DesignAssets/Population/NPC/Beast/Duck/Duckling.Duckling_C",
                    "/Game/DesignAssets/Population/NPC/Beast/Pig/Pig_0.Pig_0_C",
                    "/Game/DesignAssets/Population/NPC/Beast/Arachnid/GiantSpider/NODE_Spider_Ambient_NonTargetable."
                    "NODE_Spider_Ambient_NonTargetable_C"};
                const auto ambient_critter = std::any_of(
                    std::begin(kAmbientCritters), std::end(kAmbientCritters), [&](const char* critter) {
                        return std::find(resolved.lineage.begin(), resolved.lineage.end(), critter) !=
                               resolved.lineage.end();
                    });
                if (ambient_critter)
                    definition->not_targetable = true;
                else if (hunting_lineage && component_properties[3].value("bNotTargetable", false))
                    definition->not_targetable = false;
                definition->untouchable = ambient_critter ||
                    (hunting_lineage &&
                     (component_properties[3].value("bInvulnerable", false) ||
                      component_properties[3].value("bNotTargetable", false)));
                // Its alignment context, the same component's
                // `AlignmentContextRecordGuid` (Guard_Soldier.json: the
                // town guards' GuardAlignmentContext): what the relationship
                // lookup walks first when it asks (world/relationships.h).
                if (const auto context = component_properties[3].find("AlignmentContextRecordGuid");
                    context != component_properties[3].end() && context->is_object() && context->contains("Guid") &&
                    context->at("Guid").is_number_integer()) {
                    const auto value = context->at("Guid").template get<int64_t>();
                    if (value > 0) definition->alignment_context = static_cast<uint64_t>(value);
                }
                definition->display_name = component_properties[2].value("CharacterName", std::string{});
                const auto component_name = resolved.component_name_depth.find(definition->components[2]);
                const auto component_depth = component_name == resolved.component_name_depth.end() ? -1 : component_name->second;
                definition->display_name_source = definition->components[2] + ".CharacterName";
                // Named variants such as Burnrune and Mudpickler override the
                // actor's CharacterName, not BaseCharacterInfo. Prefer the
                // most-derived explicit name; actor wins a same-class tie.
                if (resolved.actor_name_depth >= 0 && resolved.actor_name_depth >= component_depth) {
                    definition->display_name = defaults.at("CharacterName").template get<std::string>();
                    definition->display_name_source = "actor.CharacterName";
                }
                // A creature that hides its nameplate is allowed to have no
                // name: Node_Villager_F/M and Ram_Docile set bHideNameplate and
                // carry an empty CharacterName everywhere, which is the pair
                // saying "nothing to show", not a blueprint with a hole in it.
                definition->hides_nameplate = component_properties[2].value("bHideNameplate", false);
                require((!definition->display_name.empty() || definition->hides_nameplate) &&
                        definition->display_name.size() <= 96 && ascii(definition->display_name),
                        "CharacterName must be nonempty ASCII unless the nameplate is hidden");
                // Modular creatures assemble a body from a design record
                // instead of carrying a mesh; without the id they arrive as a
                // nameplate over nothing (docs/re/npc-appearance.md). The
                // Blueprint carries only the guid, which is what the client
                // resolves the record by.
                // A zero guid here is not a broken Blueprint: a class in the
                // chain declares the property and leaves it unset, which says
                // the creature carries its own mesh. Only a real id is taken.
                if (defaults.contains("NPCAppearanceRecordId")) {
                    const auto& id = defaults.at("NPCAppearanceRecordId");
                    if (id.is_object() && id.contains("Guid") && id.at("Guid").is_number_integer()) {
                        const auto value = id.at("Guid").template get<int64_t>();
                        if (value > 0) definition->appearance_record = static_cast<uint64_t>(value);
                    }
                }
                // Its race and gender are the same component's Race and Gender, lineage resolved, written as the
                // engine's enum names ("ECharacterRace::Dunir", Bandit_Raider_Dunir.json). A class in the chain that
                // sets neither leaves a Kaelar man: UCharacterInfo's two are ZeroConstructor
                // (client type layout). The look is chosen for them.
                definition->race_gender.race =
                    parse_race(component_properties[2].value("Race", std::string{})).value_or(definition->race_gender.race);
                definition->race_gender.gender =
                    parse_gender(component_properties[2].value("Gender", std::string{})).value_or(definition->race_gender.gender);
                if (gear && definition->appearance_record) {
                    if (const auto* worn = gear->find(definition->appearance_record, definition->archetype))
                        definition->gear = *worn;
                    if (const auto* look = gear->find_look(definition->appearance_record, definition->archetype,
                                                           definition->race_gender))
                        definition->look = *look;
                }
                definition->body_radius_cm = component_properties[7].value("CapsuleRadius", 22.0) * definition->scale;
                require(std::isfinite(definition->body_radius_cm) && definition->body_radius_cm > 0 && definition->body_radius_cm <= 2000,
                        "invalid capsule radius");
                // Its own standing height above the ground: `CapsuleHalfHeight`
                // off the same component, the same lineage-resolved property
                // `CapsuleRadius` above comes from, scaled and given the 2 cm
                // clearance every capsule leaves above the ground
                // (`standing_height_cm`, world/standing_height.h) -- 146.0 cm
                // for a 1.5-scale goblin with no override of its own, retail's
                // captured Sickly Goblin's own figure (docs/open-defects.md,
                // "A GM goblin stands lower than the world's own"). No goblin
                // lineage sets `CapsuleHalfHeight`, but some other families do,
                // e.g. the Minotaurs' own 160.0 (config/monsters/blueprints/
                // Minotaur.json).
                definition->standing_height_cm = aoc::world::standing_height_cm(
                    component_properties[7].value("CapsuleHalfHeight", aoc::world::kDefaultCapsuleHalfHeightCm),
                    definition->scale);
                require(std::isfinite(definition->standing_height_cm) && definition->standing_height_cm > 0 &&
                        definition->standing_height_cm <= 2000, "invalid capsule half-height");
                // What it does once a player is near -- its temper and how fast it
                // runs -- is read below, the way the component bindings resolve,
                // into `intelligence` and `run_speed_cm_s`; the NPCPawn defaults a
                // reader wants when the export says nothing are
                // `MonsterDefinition::aggro_radius_or_default` and its two
                // siblings (world/monster_definition.h), not numbers written here.
                //
                // Its temper. The CDO binds an `IntelligenceComponent` the
                // same way it binds the eight wire components, so it is
                // resolved the same way rather than by looking for a
                // component with that name: a name is a convention, a
                // binding is the class saying which object it means.
                //
                // Not required. Three of the 923 exports have no
                // `AIIntelligenceComponent` at all, and a creature without
                // one is a creature this server knows nothing about the
                // temper of -- which is a reason not to make it attack, not
                // a reason to refuse the whole Blueprint.
                if (defaults.contains("IntelligenceComponent") && defaults.at("IntelligenceComponent").is_object()) {
                    const auto bound = quoted(defaults.at("IntelligenceComponent")
                                                  .at("ObjectName").template get<std::string>());
                    const auto colon = bound.rfind(':');
                    const auto name = colon == std::string::npos ? bound : bound.substr(colon + 1);
                    const auto component = resolved.components.find(name);
                    if (component != resolved.components.end() &&
                        lower(component->second.at("Type").template get<std::string>()) == "aiintelligencecomponent") {
                        const auto mind = properties(component->second);
                        auto& temper = definition->intelligence;
                        temper.read = true;
                        // A field no class of the lineage sets keeps the
                        // UAIIntelligenceComponent constructor's value
                        // (protocol-ref, SEEN; world/monster_definition.h).
                        const NpcIntelligence constructor;
                        temper.aggro_radius_cm = mind.value("AggroRadius", 1000.0);
                        temper.sight_vertical_cm = mind.value("SightVerticalTolerance", 0.0);
                        temper.leash_distance_cm = mind.value("LeashDistance", 100000.0);
                        temper.threat_cooldown_seconds = mind.value("ThreatCooldownPeriod", 0.0);
                        temper.sight_enabled = mind.value("bEnableSight", constructor.sight_enabled);
                        temper.sight_radius_cm = mind.value("SightRadius", constructor.sight_radius_cm);
                        temper.sight_cone_deg = mind.value("SightConeAngle", constructor.sight_cone_deg);
                        temper.hearing_enabled = mind.value("bEnableHearing", constructor.hearing_enabled);
                        temper.hearing_radius_cm = mind.value("HearingRadius", constructor.hearing_radius_cm);
                        temper.hearing_vertical_cm =
                            mind.value("HearingVerticalTolerance", constructor.hearing_vertical_cm);
                        temper.link_radius_cm = mind.value("AggroProximityLinkRadius", constructor.link_radius_cm);
                        temper.link_interval_s =
                            mind.value("AggroProximityLinkInterval", constructor.link_interval_s);
                        temper.detection_interval_s =
                            mind.value("PCDetectionInterval", constructor.detection_interval_s);
                        temper.detect_players = mind.value("bDetectPlayers", constructor.detect_players);
                        // Its NPC detection and whether it protects friendly
                        // players (docs/creature-ai.md, "Guards").
                        temper.detect_npcs = mind.value("bDetectNPCs", constructor.detect_npcs);
                        temper.npc_detection_interval_s =
                            mind.value("NPCDetectionInterval", constructor.npc_detection_interval_s);
                        temper.heightened_npc_detection_interval_s = mind.value(
                            "HeightenedNPCDetectionInterval", constructor.heightened_npc_detection_interval_s);
                        temper.detected_hostile_cooldown_s =
                            mind.value("DetectedHostileCooldown", constructor.detected_hostile_cooldown_s);
                        temper.protect_friendly_players =
                            mind.value("bProtectFriendlyPlayers", constructor.protect_friendly_players);
                        temper.update_protected_players_interval_s = mind.value(
                            "UpdateProtectedPlayersInterval", constructor.update_protected_players_interval_s);
                        // The curve: an object reference, or null where a
                        // class switches NPCPawn's off. design export writes the
                        // package with the export's index after it
                        // (`...NPCAggroCurve_NPCAbsoluteLevelAdjustment.0`),
                        // which names nothing; the path is the package.
                        if (const auto curve = mind.find("AggroRadiusNpcLevelCurve");
                            curve != mind.end() && curve->is_object() && curve->contains("ObjectPath") &&
                            curve->at("ObjectPath").is_string()) {
                            auto path = curve->at("ObjectPath").template get<std::string>();
                            const auto dot = path.rfind('.');
                            if (dot != std::string::npos && dot + 1 < path.size() &&
                                path.find_first_not_of("0123456789", dot + 1) == std::string::npos)
                                path.erase(dot);
                            require(path.rfind("/Game/", 0) == 0 && path.size() <= 384 && ascii(path),
                                    "unsupported AggroRadiusNpcLevelCurve path");
                            temper.level_curve_path = path;
                        }
                        if (const auto spawn_effs = mind.find("OnSpawnAbilityEffects");
                            spawn_effs != mind.end() && spawn_effs->is_array()) {
                            for (const auto& entry : *spawn_effs) {
                                if (!entry.is_object()) continue;
                                // Skip entries with an explicit false guard expression.
                                if (const auto expr = entry.find("Expression");
                                    expr != entry.end() && expr->is_object()) {
                                    const auto text = lower(expr->value("Expression", std::string{}));
                                    if (text == "false" || text == "0") continue;
                                }
                                const auto effect_ref = entry.find("EffectToApply");
                                if (effect_ref == entry.end() || !effect_ref->is_object() ||
                                    !effect_ref->contains("Guid") || !effect_ref->at("Guid").is_number_integer())
                                    continue;
                                const auto guid = effect_ref->at("Guid").template get<int64_t>();
                                if (guid <= 0) continue;
                                uint32_t stacks = 1;
                                if (const auto sc = entry.find("StackCount");
                                    sc != entry.end() && sc->is_object()) {
                                    const auto text = sc->value("Expression", std::string{});
                                    if (!text.empty() && text.find_first_not_of("0123456789") == std::string::npos) {
                                        const unsigned long parsed = std::stoul(text);
                                        if (parsed > 0 && parsed <= 999)
                                            stacks = static_cast<uint32_t>(parsed);
                                    }
                                }
                                temper.on_spawn_effects.push_back({static_cast<uint64_t>(guid), stacks});
                            }
                        }
                        // A radius that is not a number is worse than no
                        // radius: it would make a creature attack from a
                        // distance nothing in the data says.
                        const auto radius = [](double value) {
                            return std::isfinite(value) && value >= 0 && value <= 100000;
                        };
                        const auto tolerance = [](double value) { return std::isfinite(value) && value >= 0; };
                        const auto interval = [](double value) {
                            return std::isfinite(value) && value > 0 && value <= 60;
                        };
                        require(radius(temper.aggro_radius_cm) &&
                                std::isfinite(temper.leash_distance_cm) && temper.leash_distance_cm >= 0 &&
                                tolerance(temper.sight_vertical_cm) &&
                                std::isfinite(temper.threat_cooldown_seconds) &&
                                temper.threat_cooldown_seconds >= 0 && temper.threat_cooldown_seconds <= 600 &&
                                radius(temper.sight_radius_cm) && radius(temper.hearing_radius_cm) &&
                                radius(temper.link_radius_cm) &&
                                std::isfinite(temper.sight_cone_deg) && temper.sight_cone_deg >= 0 &&
                                temper.sight_cone_deg <= 360 &&
                                tolerance(temper.hearing_vertical_cm) &&
                                interval(temper.link_interval_s) && interval(temper.detection_interval_s) &&
                                interval(temper.npc_detection_interval_s) &&
                                interval(temper.heightened_npc_detection_interval_s) &&
                                interval(temper.detected_hostile_cooldown_s) &&
                                interval(temper.update_protected_players_interval_s),
                                "unsupported AIIntelligenceComponent values");
                    }
                }
                // How fast it runs, from the movement component the CDO binds
                // the same way (`CharacterMovement`). Not required either: a
                // creature whose speed is not known moves at a walk's own.
                if (defaults.contains("CharacterMovement") && defaults.at("CharacterMovement").is_object()) {
                    const auto bound = quoted(defaults.at("CharacterMovement")
                                                  .at("ObjectName").template get<std::string>());
                    const auto colon = bound.rfind(':');
                    const auto name = colon == std::string::npos ? bound : bound.substr(colon + 1);
                    const auto component = resolved.components.find(name);
                    if (component != resolved.components.end() &&
                        lower(component->second.at("Type").template get<std::string>()) == "aoccharactermovement") {
                        const auto movement = properties(component->second);
                        if (movement.contains("MaxRunSpeed") && movement.at("MaxRunSpeed").is_number()) {
                            const auto speed = movement.at("MaxRunSpeed").template get<double>();
                            require(std::isfinite(speed) && speed >= 0 && speed <= 10000, "unsupported MaxRunSpeed");
                            definition->run_speed_cm_s = speed;
                        }
                    }
                }
                // Its actor tags, `AActor::Tags` on the CDO, resolved through
                // the lineage the way the engine resolves a CDO: a class that
                // sets the array replaces its parent's (`merge`), one that does
                // not inherits it. Only `Boss` is read, the crowd-control
                // rebuild's own question (monster_definition.h, `boss_tag`).
                if (defaults.contains("Tags") && defaults.at("Tags").is_array())
                    for (const auto& tag : defaults.at("Tags"))
                        if (tag.is_string() && tag.template get<std::string>() == "Boss") definition->boss_tag = true;
                if (const auto rel = defaults.find("bAlwaysRelevant"); rel != defaults.end() && rel->is_boolean())
                    definition->always_relevant = rel->template get<bool>();
                // Its gameplay tags (`ANPCCharacter::GameplayTags`), unioned
                // across the lineage (`make_creature_loot.py` `tags()`): a child
                // class adds its own tags (`Alligator_C` adds
                // `character.saurian.alligator` to `Crocodile_C`'s
                // `character.saurian.crocodile`), whereas `merge` on `defaults`
                // replaces arrays.
                {
                    std::set<std::string> tags;
                    for (const auto& ancestor_path : resolved.lineage) {
                        const auto& ancestor_defaults = blueprints.at(ancestor_path).defaults;
                        if (!ancestor_defaults.contains("GameplayTags") ||
                            !ancestor_defaults.at("GameplayTags").is_array())
                            continue;
                        for (const auto& tag : ancestor_defaults.at("GameplayTags"))
                            if (tag.is_string()) tags.insert(tag.template get<std::string>());
                    }
                    definition->gameplay_tags.assign(tags.begin(), tags.end());
                }
                int total_weight = 0;
                for (const auto stat : {"Constitution", "Strength", "Dexterity", "Mentality", "Intelligence", "Wisdom", "MaxHealth", "MaxMana"}) {
                    require(defaults.contains("StatDistribution" + std::string(stat)), "missing weight for stat: " + std::string(stat));
                    const auto& value = defaults.at("StatDistribution" + std::string(stat));
                    require(value.is_number_integer(), "stat weight must be an integer: " + std::string(stat));
                    const auto weight = value.template get<int64_t>();
                    require(weight >= 0 && weight <= 10000, "stat weight outside supported range [0,10000]: " + std::string(stat));
                    definition->weights.emplace(stat, static_cast<int>(weight));
                    total_weight += weight;
                }
                require(total_weight > 0, "stat distribution total weight must be positive");
                // This is the stat chain the emulator evaluates. A different
                // initializer is a new profile, not silently NPC_Base again.
                const auto& stats = component_properties[5];
                // The third list is the scaling layer. Two are known and their
                // contents are extracted alike: the ordinary elite scalar, and
                // the one the node guards carry -- it is called
                // NPC_Elite_Scalar_Guard_Overtuned in the client's own design
                // data, the same kind of record with its own numbers. Anything
                // else is a profile this server has not read, and assuming
                // NPC_Base for it would give a creature wrong stats rather than
                // none.
                require(record_id(stats.at("BaseStatInitializer")) == 6064630101073724862ULL &&
                        record_id(stats.at("StatInitializerList1")) == 6064631845232640114ULL,
                        "unsupported stat initializer chain (expected CombatStats/NPC_Base)");
                const auto scaling = record_id(stats.at("StatInitializerList2"));
                if (scaling == 6064630135229120908ULL) definition->stat_scaling = "NPC_Elite_Scalar";
                else if (scaling == 6064632280717066264ULL)
                    definition->stat_scaling = "NPC_Elite_Scalar_Guard_Overtuned";
                // The elder dragons scale off a list of their own, a flat
                // 300000 rather than a multiplier.
                else if (scaling == 6064631079765217241ULL)
                    definition->stat_scaling = "ElderDragon_Base";
                // And one cultist names NPC_Base in the scaling slot as well
                // as the one before it, so its base stats are applied twice.
                // That reads like a mistake in the design data, but it is the
                // data, and the client evaluates the same chain we do.
                else if (scaling == 6064631845232640114ULL)
                    definition->stat_scaling = "NPC_Base";
                else require(false, "unsupported stat scaling list");
                // Absent, null or empty all mean the same thing and all
                // occur: a quest turn-in NPC is not a combatant and lists no
                // alignment. It still reaches the client with one, because
                // `NpcEmitter` appends the instigator alignment to every
                // creature -- which is also what a creature whose only listed
                // alignment IS the instigator ends up with, since the loop
                // below drops it.
                const auto& alignments = defaults.contains("StartingAlignments")
                    ? defaults.at("StartingAlignments") : nlohmann::json::array();
                require(alignments.is_null() || alignments.is_array(), "invalid StartingAlignments");
                require(alignments.is_null() || alignments.size() <= 16, "too many StartingAlignments");
                for (const auto& alignment : (alignments.is_null() ? nlohmann::json::array() : alignments)) {
                    require(alignment.at("TypeId").template get<uint64_t>() == 6221802054776738159ULL,
                            "unsupported alignment record type");
                    const auto id = record_id(alignment);
                    if (id != MonsterDefinition::kInstigatorAlignment &&
                        std::find(definition->alignments.begin(), definition->alignments.end(), id) == definition->alignments.end())
                        definition->alignments.push_back(id);
                }
                // Harvest-only huntables carrying HuntingCreature (0x5429e6f44f57003b,
                // design/character-relationships.json) are untouchable even when their
                // Blueprint does not descend from Hunting_Base_C (Hunting_Alligator,
                // Hunting_BroodTyrant, Hunting_Hawk, Hunting_MountainLion, Hunting_Ram,
                // Hunting_SoulmawDevourer; #1687). Leaving not_targetable unset
                // keeps Target Nearest Ally (#1166) and Rogue Shadowstep (#1636) intact.
                if (definition->hunting_creature()) definition->untouchable = true;
                // What it is to anyone its alignments say nothing about, the
                // last step of the client's resolver (world/relationships.h).
                // One class in the exports sets it -- `Quest_NPC_Master`,
                // Friendly -- and it decides nothing about a player today,
                // because that class and the one below it also carry
                // `NPC_Questgiver`, which answers first. A quest giver with
                // only the instigator would be undefined without it. A zero
                // or an absent one is none.
                if (defaults.contains("DefaultOutgoingRelationship")) {
                    const auto& id = defaults.at("DefaultOutgoingRelationship");
                    if (id.is_object() && id.contains("Guid") && id.at("Guid").is_number_integer()) {
                        const auto value = id.at("Guid").template get<int64_t>();
                        if (value > 0) definition->default_outgoing_relationship = static_cast<uint64_t>(value);
                    }
                }
                // Visuals stay in the client's class defaults. Keep references
                // for inspection; do not substitute meshes across skeletons.
                // Said plainly rather than as a json exception: the base
                // classes that carry no body at all reject here, and "cannot
                // use at() with null" does not tell the next reader why.
                require(defaults.contains("Mesh") && defaults.at("Mesh").is_object(),
                        "no mesh in class defaults");
                const auto mesh_name = quoted(defaults.at("Mesh").at("ObjectName").template get<std::string>());
                const auto mesh = resolved.components.find(mesh_name.substr(mesh_name.rfind(':') + 1));
                require(mesh != resolved.components.end(), "missing mesh component export");
                const auto mesh_properties = properties(mesh->second);
                require(mesh_properties.contains("SkeletalMesh") &&
                        mesh_properties.at("SkeletalMesh").is_object(),
                        "mesh component has no skeletal mesh");
                definition->mesh = mesh_properties.at("SkeletalMesh").at("ObjectPath").template get<std::string>();
                if (mesh_properties.contains("AnimClass") && mesh_properties["AnimClass"].is_object())
                    definition->animation = mesh_properties["AnimClass"].value("ObjectPath", std::string{});
                require(!definition->mesh.empty(), "missing skeletal mesh default");
                // A record dresses a player-race body. A class with a creature mesh of its own keeps the record its
                // Blueprint names only when a look came with it above (NpcAppearanceCatalog::keeps_record): the 25
                // ConstructDunzenkell classes on SK_DUN_M_Undead*, whose six records stand on a body with a Dunir
                // man's customization. Dunir_Cleric, Najash_Tracker*/Mender* and Rafflesia* (10 classes) have none
                // and are drawn from their Blueprint's mesh, as every one of the 35 was from 2026-10-15: with a
                // record and no customization the client draws a tall bare man in the creature's place (the
                // 2026-11-24 probe, docs/re/npc-appearance.md, "A record on a creature's own mesh";
                // docs/open-defects.md, "The Veinbreaker Mines' Construct Dunzenkell creatures stand undressed").
                // What retail sends for any of them is open: no local capture shows one.
                if (!NpcAppearanceCatalog::keeps_record(definition->mesh, definition->look.has_value())) {
                    definition->appearance_record = 0;
                    definition->gear.clear();
                    definition->look.reset();
                }
                if (const auto renamed = name_overrides.find(path); renamed != name_overrides.end())
                    definition->display_name_override = renamed->second;
                catalog.definitions_.emplace(path, definition);
                catalog.add_alias(path, path);
                catalog.add_alias(bp.name, path);
                catalog.add_alias(definition->archetype, path);
                auto short_name = lower(definition->archetype);
                if (short_name.rfind("goblin_", 0) == 0) short_name.erase(0, 7);
                if (short_name == "languidgoblin") short_name = "languid";
                catalog.add_alias(short_name, path);
            } catch (const std::exception& error) {
                catalog.rejected_.push_back({path, error.what()});
            }
        }
        return catalog;
    }

    std::shared_ptr<const MonsterDefinition> find(const std::string& name) const {
        const auto it = aliases_.find(lower(name));
        if (it == aliases_.end()) return {};
        if (it->second.size() != 1) throw std::runtime_error("Ambiguous monster name; use its full /Game/...class path");
        return definitions_.at(*it->second.begin());
    }
    const auto& definitions() const { return definitions_; }
    const auto& rejected() const { return rejected_; }
    const auto& directory() const { return directory_; }
    size_t files() const { return files_; }
    static std::string lower(std::string value) {
        for (auto& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return value;
    }
private:
    /// `creature_name_overrides` of config/design-corrections.json: class path -> {"name", "reason"}. A missing file or
    /// key is no override; a name that is not 1..96 ASCII characters throws, as a Blueprint's own would be refused.
    static std::map<std::string, std::string> load_name_overrides(const std::filesystem::path& path) {
        std::map<std::string, std::string> out;
        std::ifstream stream(path);
        if (!stream) return out;
        const auto document = Json::parse(stream);
        const auto found = document.find("creature_name_overrides");
        if (found == document.end()) return out;
        for (const auto& [class_path, entry] : found->items()) {
            const auto name = entry.at("name").get<std::string>();
            if (name.empty() || name.size() > 96 || !ascii(name))
                throw std::runtime_error("creature_name_overrides: " + class_path + " needs a 1..96 character ASCII name");
            out[class_path] = name;
        }
        return out;
    }

    static bool ascii(const std::string& value) {
        return std::all_of(value.begin(), value.end(), [](unsigned char c) { return c >= 32 && c < 127; });
    }
    static void require(bool condition, const std::string& reason) { if (!condition) throw std::runtime_error(reason); }
    static std::string quoted(const std::string& value) {
        const auto begin = value.find('\''), end = value.rfind('\'');
        require(begin != std::string::npos && end > begin, "invalid blueprint object reference: " + value);
        return value.substr(begin + 1, end - begin - 1);
    }
    static std::string package(const std::string& path) {
        const auto dot = path.rfind('.');
        require(dot != std::string::npos, "missing package export index: " + path);
        return path.substr(0, dot);
    }
    static Json properties(const Json& object) {
        const auto it = object.find("Properties");
        if (it == object.end() || it->is_null()) return Json::object();
        require(it->is_object(), "Properties must be an object");
        return *it;
    }
    static uint64_t record_id(const Json& record) {
        const auto& id = record.at("Guid");
        require(id.is_number_integer() && (id.is_number_unsigned() || id.template get<int64_t>() > 0),
                "record GUID must be a positive integer, not a floating point value");
        const auto value = id.template get<uint64_t>();
        require(value != 0, "record GUID is zero");
        return value;
    }
    static void merge(Json& parent, const Json& child) {
        for (const auto& [key, value] : child.items()) {
            if (value.is_object() && parent.contains(key) && parent[key].is_object()) merge(parent[key], value);
            else parent[key] = value; // arrays replace; they are not concatenated
        }
    }
    void add_alias(const std::string& name, const std::string& path) { aliases_[lower(name)].insert(path); }
    std::filesystem::path directory_;
    size_t files_ = 0;
    std::map<std::string, std::shared_ptr<const MonsterDefinition>> definitions_;
    std::map<std::string, std::set<std::string>> aliases_;
    std::vector<Rejected> rejected_;
};

} // namespace aoc::world
