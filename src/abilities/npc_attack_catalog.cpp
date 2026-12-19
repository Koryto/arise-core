// Holds the bodies moved out of npc_attack_catalog.h.
// The header's own file comment explains the thing.
#include "abilities/npc_attack_catalog.h"

#include "abilities/lingering_zone_catalog.h"
#include "abilities/npc_heal_landing_policy.h"
#include "abilities/npc_shot_fire_planner.h"
#include "abilities/npc_zone_landing_policy.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <map>
#include <stdexcept>
#include <utility>

#include <nlohmann/json.hpp>

namespace aoc::abilities {

namespace {

// The hit `from` fires in turn (its `recursive` links) that `accept` takes,
// depth first and at most three deep, the first found; nullptr for none.
// `accept` is given the linked hit and the hit that links it. The one walk of
// `resolve` (a swing's) and `resolve_shot` (a projectile's).
const EffectHit* recursive_carrier(const EffectRecordCatalog& records, const EffectHit& from,
                                   const std::function<bool(const EffectHit&, const EffectHit&)>& accept,
                                   int depth = 1) {
    constexpr int kDeepest = 3;
    for (const auto& link : from.recursive) {
        const EffectHit* next = link.hit_id ? records.hit_by_id(link.hit_id) : nullptr;
        if (!next && !link.hit.empty()) next = records.hit(link.hit);
        if (!next) continue;
        if (accept(*next, from)) return next;
        if (depth < kDeepest)
            if (const auto* deeper = recursive_carrier(records, *next, accept, depth + 1)) return deeper;
    }
    return nullptr;
}

// Whether a zone's hit deals Health damage, not a heal, that may strike an
// enemy -- or anyone, in a file that did not carry whom its hits are for
// (`LingeringHit::whom_read`): its magnitude, or null. What makes a zone a
// shot's damage (`resolve_shot`, `zones`) and its arrival a blow
// (`zone_arrival`).
const EffectMagnitude* zone_hit_damage(const EffectRecordCatalog& records, const LingeringHit& hit) {
    constexpr uint8_t kEnemy = 2;
    if (hit.damage.empty() || (hit.whom_read && !(hit.targets & kEnemy))) return nullptr;
    const auto* magnitude = records.magnitude(hit.damage);
    if (!magnitude || magnitude->stat != "Health" || !magnitude->damages() || magnitude->heals()) return nullptr;
    return magnitude;
}

// Where a usage range (`valid_distance`) stops being a melee swing's own and a ranged ability's begins. No melee usage
// range seen is over 1000 cm and no targeted ability's is under 2400 (the reasoning is in the comment where a swing's
// reach reads this, below). The one number both the reach and the sight rule read.
constexpr float kMeleeUsageRangeCeiling = 1500.0f;   // cm

// INFERRED (no protocol observations). asks_sight_on_hit() ANDs bCheckTargetValidity
// with bPerformLoSCheck, so a lock-on that sets only the sight flag asks
// nothing. An NPC landing of a ranged lock-on -- no volumes, ValidDistance
// (on the targeting record or the ability itself, e.g. General_SingleTarget on
// Bandit_Arsonist_FlameThrow, #1920) above the melee usage ceiling -- honors
// that sight flag anyway. Animyst ChainShock's Initial record is that shape
// and was landing through walls (#1528). Melee lock-ons keep the client formula.
// Player abilities never call this. Do not fold it into asks_sight_on_hit().
bool npc_landing_asks_sight(const AbilityTargeting& record, float ability_reach_cm = 0.0f) {
    if (record.has_volumes) return record.asks_sight_on_hit();
    const float effective_range = std::max(record.distance, ability_reach_cm);
    if (record.line_of_sight && effective_range > kMeleeUsageRangeCeiling) return true;
    return record.asks_sight_on_hit();
}

bool has_finite_montage_effect(const std::vector<NpcMontageEffect>& montage_effects,
                               const EffectRecordCatalog& records) {
    for (const auto& entry : montage_effects) {
        if (entry.duration > 0.0) return true;
        const auto* rec = records.find_by_id(entry.effect_id);
        if (!rec || rec->infinite_duration || rec->duration.empty()) continue;
        try {
            size_t consumed = 0;
            const double parsed = std::stod(rec->duration, &consumed);
            if (consumed == rec->duration.size() && std::isfinite(parsed) && parsed > 0.0) return true;
        } catch (const std::exception&) {
        }
    }
    return false;
}

void populate_montage_metadata(NpcSwing& swing, const AbilityTiming& step,
                               const AbilityKeys* keys, const EffectRecordCatalog* records) {
    swing.root_motion_montage = step.root_motion_montage;
    if (step.target_snapshot_at && std::isfinite(*step.target_snapshot_at)) {
        swing.target_snapshot_at = static_cast<double>(*step.target_snapshot_at);
    } else {
        swing.target_snapshot_at.reset();
    }
    swing.montage_effects.clear();
    if (!keys || !records || step.effects.empty()) return;
    for (const auto& event : step.effects) {
        if (event.at < 0.0f) continue;
        const auto mapped = keys->effects.find(event.key);
        if (mapped == keys->effects.end() || !mapped->second) continue;
        const auto* rec = records->find_by_id(mapped->second);
        if (!rec || !rec->id) continue;
        swing.montage_effects.push_back({static_cast<double>(event.at),
                                         event.duration > 0.0f ? static_cast<double>(event.duration) : 0.0,
                                         rec->id, rec->name});
    }
    std::stable_sort(swing.montage_effects.begin(), swing.montage_effects.end(),
                     [](const NpcMontageEffect& left, const NpcMontageEffect& right) { return left.at < right.at; });
}

// Resolve a held NPC ability's montage release timestamp: prefer the authored
// anim-branch resume point (`resume_at`), and when absent fall back to a
// montage Release/Complete/Exit section (`exit_at`) that follows a loop section
// (e.g. `Elderdragon_Fire_AirMobileStraightBreath`: Default 0.0 -> Loop 2.3667
// -> Release 4.0, where `ability-cast-sections.json` leaves `resume` at 0).
double held_release_at(const CastSectionCatalog& sections, std::string_view ability, int step_index) {
    if (const float resume = sections.resume_at(ability, step_index); resume > 0.0f) return resume;
    const float exit = sections.exit_at(ability, step_index);
    if (exit > 0.0f && sections.has_loop_section_before(ability, step_index, exit)) return exit;
    return 0.0;
}

}  // namespace

NpcAttackCatalog NpcAttackCatalog::load(const std::filesystem::path& file) {
        NpcAttackCatalog catalog;
        std::ifstream input(file);
        if (!input) return catalog;
        const auto document = nlohmann::json::parse(input, nullptr, false);
        if (document.is_discarded() || !document.is_object()) {
            catalog.problem_ = "it is not a JSON object";
            return catalog;
        }
        // A version this does not know is a file whose fields may not mean
        // what they are read as, and nothing that attacks is safer than
        // something that attacks by a misreading.
        const auto version = document.value("schema_version", nlohmann::json());
        if (!version.is_number_integer() || version.get<int>() != kSchemaVersion) {
            catalog.problem_ = "schema_version is " + version.dump() + ", and this reads " +
                               std::to_string(kSchemaVersion);
            return catalog;
        }
        const auto default_reach = document.value("reach_cm", nlohmann::json(0.0));
        if (!default_reach.is_number()) {
            catalog.problem_ = "\"reach_cm\" is not a number";
            return catalog;
        }
        catalog.default_reach_ = default_reach.get<double>();
        const auto attacks = document.value("attacks", nlohmann::json::array());
        if (!attacks.is_array()) {
            catalog.problem_ = "\"attacks\" is not an array";
            return catalog;
        }
        for (const auto& entry : attacks) {
            NpcAttack attack;
            try {
                attack.class_path = entry.value("class", std::string{});
                attack.hit = entry.value("hit", std::string{});
                attack.reach_cm = entry.value("reach_cm", default_reach.get<double>());
                for (const auto& name : entry.value("abilities", nlohmann::json::array()))
                    attack.abilities.push_back(name.get<std::string>());
            } catch (const nlohmann::json::exception& ex) {
                catalog.problem_ = "an entry was skipped: " + std::string(ex.what());
                continue;
            }
            if (attack.class_path.empty() || attack.abilities.empty()) continue;
            catalog.attacks_[attack.class_path] = std::move(attack);
        }
        // The classes kept unarmed on purpose -- the guards -- whose trees
        // would otherwise arm them (`for_lineage`).
        const auto unarmed = document.value("unarmed", nlohmann::json::array());
        if (!unarmed.is_array()) {
            catalog.problem_ = "\"unarmed\" is not an array";
            return catalog;
        }
        for (const auto& path : unarmed)
            if (path.is_string()) catalog.unarmed_.insert(path.get<std::string>());
        // Only now is it known which classes no tree may arm (`add_rotations`).
        catalog.unarmed_read_ = true;
        return catalog;
}

size_t NpcAttackCatalog::add_rotations(const std::filesystem::path& file, const AbilityCatalog& abilities,
                                      const EffectRecordCatalog& records, const TimingCatalog& timing,
                                      const CastSectionCatalog& sections, const TargetingCatalog* targeting,
                                      const AbilityHitCatalog* joined, const NpcResolveRules& rules) {
        // The file names the classes no tree may arm -- the guards -- so a
        // file that was not read whole arms nothing from the trees either:
        // nothing fighting back is the safe fall-back, a guard swinging is not.
        if (!unarmed_read_) {
            if (problem_.empty()) problem_ = "no attack file was read, so no StateTree arms a class";
            return 0;
        }
        std::ifstream input(file);
        if (!input) return 0;
        const auto document = nlohmann::json::parse(input, nullptr, false);
        if (document.is_discarded() || !document.is_object() ||
            document.value("schema_version", nlohmann::json()) != nlohmann::json(1)) {
            problem_ = file.filename().string() + " is not a version 1 rotation file";
            return 0;
        }
        // Held by value: a range-for over `document.value(...).items()`
        // would walk a temporary already destroyed.
        const auto trees = document.value("trees", nlohmann::json::object());
        const auto classes = document.value("classes", nlohmann::json::object());
        size_t added = 0;
        for (const auto& [class_path, entry] : classes.items()) {
            // The tool writes a class whose StateTreeRef names no tree with a
            // null tree, and value("tree", std::string{}) would throw on it.
            if (!entry.is_object() || !entry.contains("tree") || !entry["tree"].is_string()) continue;
            const auto tree = trees.find(entry["tree"].get<std::string>());
            // The class names its own tree, but the file does not carry it
            // at all (`unexported_trees`; none in today's file -- the three
            // StateTree_Library trees a class or a link once left out this
            // way, ST_BasicPassiveNPC, ST_BasicAmbientNPC and
            // ST_Shared_NPCInteraction, are read from the retail packages
            // now, `--pak-export`, and carry no ability): record it so
            // `for_lineage` does not climb past it to an ancestor's tree
            // this class does not run.
            if (tree == trees.end() || !tree->is_object()) { tree_unarmed_.insert(class_path); continue; }
            // By id, the way `abilities` and `bound` below name one too: what
            // this class's own gate values shut for it (`closed`,
            // statetree_rotations.py's docstring, "Gates").
            std::set<std::string> closed;
            for (const auto& shut : entry.value("closed", nlohmann::json::array()))
                if (shut.is_object() && shut.value("id", nlohmann::json()).is_string())
                    closed.insert(shut["id"].get<std::string>());
            // `attack` is what the class's gates leave it; `ungated` is
            // everything its tree names regardless of them, kept in case
            // closing leaves `attack` with nothing `resolve` can land at all.
            NpcAttack attack, ungated;
            attack.class_path = ungated.class_path = class_path;
            attack.reach_cm = ungated.reach_cm = default_reach_;
            attack.from_tree = ungated.from_tree = true;
            // `ability.value("id", ...)` past a non-string "id" would throw
            // rather than simply not match a closed one, for a file this
            // does not otherwise validate the shape of; `is_string()` first
            // is the same guard `entry`'s own "tree" read above already uses.
            const auto closes = [&closed](const nlohmann::json& ability) {
                const auto id = ability.value("id", nlohmann::json());
                return id.is_string() && closed.count(id.get<std::string>()) != 0;
            };
            // The tree's own timers (`statetree_rotations.py`'s "Timers"),
            // one `NpcTimerGate` per gated state, `attack`'s and `ungated`'s
            // each filled below the same way `abilities` is: an ability
            // under one is never also in `abilities` -- it does not cycle
            // with the rest -- so `timer_of` is asked before either list
            // gets a name.
            std::vector<NpcTimerGate> attack_timers, ungated_timers;
            std::map<std::string, size_t> timer_of;   // ability id -> index into both above
            for (const auto& timer : tree->value("timers", nlohmann::json::array())) {
                if (!timer.is_object()) continue;
                NpcTimerGate gate;
                gate.task_identifier = timer.value("task_identifier", std::string{});
                gate.threshold_seconds = timer.value("threshold_seconds", 0.0);
                const size_t index = attack_timers.size();
                for (const auto& id : timer.value("abilities", nlohmann::json::array()))
                    if (id.is_string()) timer_of[id.get<std::string>()] = index;
                attack_timers.push_back(gate);
                ungated_timers.push_back(std::move(gate));
            }
            for (const auto& ability : tree->value("abilities", nlohmann::json::array())) {
                if (!ability.is_object() || !ability.value("name", nlohmann::json()).is_string()) continue;
                const auto name = ability["name"].get<std::string>();
                const auto id = ability.value("id", nlohmann::json());
                const auto timer = id.is_string() ? timer_of.find(id.get<std::string>()) : timer_of.end();
                if (timer != timer_of.end()) {
                    ungated_timers[timer->second].abilities.push_back(name);
                    if (!closes(ability)) attack_timers[timer->second].abilities.push_back(name);
                    continue;
                }
                ungated.abilities.push_back(name);
                if (!closes(ability)) attack.abilities.push_back(name);
            }
            // What the class's bound parameters hold -- its own bag, its
            // lineage's or the tree's defaults, read out of the retail
            // packages -- once each: two of a golem's parameters hold the
            // same charge, and a wolf's Pounce is a task of its own too.
            // None of the ten is ever also under a timer in this export
            // (`statetree_rotations.py`'s `timers` only ever names an
            // `"ability"` step, never a `"parameter"` one), so `timer_of` is
            // not asked here.
            for (const auto& ability : entry.value("bound", nlohmann::json::array())) {
                if (!ability.is_object() || !ability.value("name", nlohmann::json()).is_string()) continue;
                auto name = ability["name"].get<std::string>();
                if (std::find(ungated.abilities.begin(), ungated.abilities.end(), name) == ungated.abilities.end())
                    ungated.abilities.push_back(name);
                if (closes(ability)) continue;
                if (std::find(attack.abilities.begin(), attack.abilities.end(), name) == attack.abilities.end())
                    attack.abilities.push_back(std::move(name));
            }
            for (auto& gate : attack_timers) if (!gate.abilities.empty()) attack.timers.push_back(std::move(gate));
            for (auto& gate : ungated_timers)
                if (!gate.abilities.empty()) ungated.timers.push_back(std::move(gate));
            // The class's tree named nothing at all, gated or not: nothing
            // to fall back to either. Same fate as an unexported tree above.
            // A tree that is nothing but timers -- 77 of the 232 the reading
            // finds one in -- still names plenty, so this reads `timers`
            // too, not `abilities` alone (fixed alongside the timer reading
            // itself: the check missed it first).
            if (ungated.abilities.empty() && ungated.timers.empty()) {
                tree_unarmed_.insert(class_path);
                continue;
            }
            // Armed by what it lands, a shot included (`lands_a_blow`): a
            // creature whose every blow is a projectile -- the Highwayman
            // Arsonist's Firebolt, the Highwayman Healer's and the Corrupted
            // Ramkin Healer's Divine Shot -- has nothing `rotation()` alone
            // resolves, since a shot's montage fires no hit notify, and asked
            // that alone it was put in `tree_unarmed_` below and stood idle
            // while it was hit (bug #2, 2026-10-09; docs/open-defects.md).
            if (lands_a_blow(attack, abilities, records, timing, sections, targeting, joined, rules)) {
                rotations_[class_path] = std::move(attack);
                ++added;
                continue;
            }
            // Closing left nothing this server can land: keep the ungated
            // rotation instead, if that lands something, and say so once at
            // startup (`closed_out`, `closed_out_classes`) rather than
            // leaving the class mute over a gate this server does not yet
            // have the other side of (a self-buff, a heal).
            if (lands_a_blow(ungated, abilities, records, timing, sections, targeting, joined, rules)) {
                rotations_[class_path] = std::move(ungated);
                ++added;
                ++closed_out_;
                closed_out_classes_.push_back(class_path);
                continue;
            }
            // Neither the gated nor the ungated rotation lands a blow, by a
            // swing or by a shot: this class does not fight, closed or not,
            // and `for_lineage` stops its walk here rather than reaching for
            // an ancestor's rotation.
            tree_unarmed_.insert(class_path);
        }
        return added;
}

NpcRotation NpcAttackCatalog::rotation_with_shots(const NpcAttack& attack, const AbilityCatalog& abilities,
                                                  const EffectRecordCatalog& records, const TimingCatalog& timing,
                                                  const CastSectionCatalog& sections,
                                                  const TargetingCatalog* targeting, const AbilityHitCatalog* joined,
                                                  const NpcResolveRules& rules,
                                                  std::map<uint64_t, double>* shot_speeds,
                                                  const LingeringZoneCatalog* timer_zones) {
        auto built = rotation(attack, abilities, records, timing, sections, targeting, joined, rules, timer_zones);
        if (!targeting || !joined) return built;
        // One list's shots spliced in among the swings it already resolved,
        // in the list's own order, and each taken off the refusals (or its
        // refusal reworded, for one that launches something that is still
        // not a shot). `zones` for a timer's list only (`timer_zones`).
        const auto splice = [&](const std::vector<std::string>& names, std::vector<NpcSwing>& resolved,
                                const LingeringZoneCatalog* zones) {
            std::vector<NpcSwing> swings;
            bool added = false;
            for (const auto& name : names) {
                const auto found = std::find_if(resolved.begin(), resolved.end(),
                                                [&](const NpcSwing& swing) { return swing.ability == name; });
                if (found != resolved.end()) {
                    swings.push_back(*found);
                    continue;
                }
                std::string why;
                double speed = 0;
                auto shot = resolve_shot(attack, name, abilities, records, timing, sections, *targeting, *joined,
                                         why, &speed, rules.recursive_damage, zones);
                const auto refusal = name + "'s montage fires no hit";
                const auto refused = std::find(built.refused.begin(), built.refused.end(), refusal);
                if (shot) {
                    if (shot_speeds) (*shot_speeds)[shot->ability_id] = speed;
                    if (refused != built.refused.end()) built.refused.erase(refused);
                    swings.push_back(std::move(*shot));
                    added = true;
                } else if (!why.empty() && refused != built.refused.end()) {
                    *refused = why;   // it does launch something: say why that is not a shot either
                }
            }
            if (added) resolved = std::move(swings);
        };
        splice(attack.abilities, built.swings, nullptr);
        // Where the next gate's cycle goes if it is new: after the last one
        // already built for a gate before it.
        size_t place = 0;
        for (const auto& gate : attack.timers) {
            if (gate.abilities.empty()) continue;
            const auto existing = std::find_if(built.timers.begin(), built.timers.end(), [&](const auto& one) {
                return one.task_identifier == gate.task_identifier;
            });
            if (existing != built.timers.end()) {
                splice(gate.abilities, existing->swings, timer_zones);
                place = static_cast<size_t>(existing - built.timers.begin()) + 1;
                continue;
            }
            NpcRotation::NpcTimerRotation fresh;
            fresh.task_identifier = gate.task_identifier;
            fresh.threshold_seconds = gate.threshold_seconds;
            splice(gate.abilities, fresh.swings, timer_zones);
            if (fresh.empty()) continue;
            place = std::min(place, built.timers.size());
            built.timers.insert(built.timers.begin() + static_cast<std::ptrdiff_t>(place), std::move(fresh));
            ++place;
        }
        return built;
}

bool NpcAttackCatalog::lands_a_blow(const NpcAttack& attack, const AbilityCatalog& abilities,
                                    const EffectRecordCatalog& records, const TimingCatalog& timing,
                                    const CastSectionCatalog& sections, const TargetingCatalog* targeting,
                                    const AbilityHitCatalog* joined, const NpcResolveRules& rules) {
        return !rotation_with_shots(attack, abilities, records, timing, sections, targeting, joined, rules).empty();
}

const NpcAttack* NpcAttackCatalog::for_lineage(const std::vector<std::string>& lineage) const {
        for (auto step = lineage.rbegin(); step != lineage.rend(); ++step)
            if (const auto it = attacks_.find(*step); it != attacks_.end()) return &it->second;
        for (const auto& step : lineage)
            if (unarmed_.count(step)) return nullptr;
        // The most derived class the rotation file names at all -- armed or
        // not -- decides. A class whose own StateTree is known but arms
        // nothing (`tree_unarmed_`) stops the walk here: an ancestor's
        // rotation is that ancestor's StateTree, not the one this class
        // runs, and doubt means nothing fights back rather than fighting
        // with someone else's swings (`add_rotations`).
        for (auto step = lineage.rbegin(); step != lineage.rend(); ++step) {
            if (const auto it = rotations_.find(*step); it != rotations_.end()) return &it->second;
            if (tree_unarmed_.count(*step)) return nullptr;
        }
        return nullptr;
}

NpcSwing NpcAttackCatalog::resolve(const NpcAttack& attack, size_t use,
                                   const AbilityCatalog& abilities, const EffectRecordCatalog& records,
                                   const TimingCatalog& timing, const CastSectionCatalog& sections,
                                   const TargetingCatalog* targeting, const AbilityHitCatalog* joined,
                                   const NpcResolveRules& rules, int step_index,
                                   const LingeringZoneCatalog* zones) {
        NpcSwing swing;
        swing.reach_cm = attack.reach_cm;
        if (attack.abilities.empty()) { swing.refused = "the entry names no ability"; return swing; }
        swing.ability = attack.abilities[use % attack.abilities.size()];
        const auto* definition = abilities.find_by_name(swing.ability);
        if (!definition) {
            swing.refused = "no ability record called " + swing.ability;
            return swing;
        }
        swing.ability_id = definition->id;
        // The ability's own hurt box wins over the file's number wherever
        // the design data has one. It is read as a radius rather than as the
        // box it is, because a box stands in front of a character and this
        // server does not turn a creature to face what it is hitting -- read
        // as a box, a goblin would reach only whichever way it happened to
        // have been spawned.
        //
        // `AbilityReach::reach()` is not it: that getter answers
        // `valid_distance` first, which is the ability's *usage* range
        // (`FAoCAbilityRecordBase::ValidDistance`) -- how far a player may be
        // from a target to press the button -- not the hurt box a melee
        // swing actually connects within. `BanditCaptain_Bash` carries both:
        // valid_distance 1000, volume_reach 250 (design/ability-targeting.json).
        // Taking `reach()` here let a Dunir captain stop and land a 1.5x
        // blow from 9 m, ten times the 250 cm its own box reaches
        // (docs/open-defects.md).
        //
        // Taking the smaller of the two, unconditionally, is not it either
        // -- it is right for a melee swing whose usage range runs a little
        // past its own box (`BanditCaptain_Bash`/`_Slash`, 1000 vs 250; the
        // same shape as `GiantIguana_Poison_TailSplit`'s 300 vs 600, the
        // other way round), but wrong for a targeted or ranged ability: its
        // volume is the area it strikes *around the target*, not how far
        // the caster reaches, the same distinction `target_in_reach`
        // (game_server_combat.inl) already draws for a player's own cast --
        // `Mage_LightningStrike` is valid_distance 3000 with a 500 cm
        // sphere, and the player side is never limited by that sphere.
        // `design/ability-targeting.json` carries the same shape for
        // `Dunir_Mage_ChainEnfeeble` (3000 vs 500), `Mycellion_MushroomMissile`
        // (5000 vs 250) and `CyclopsShaman_StompFrenzy_LongRange` (2400 vs
        // 977): taking the smaller number there shrank a spell's reach by a
        // factor of 2 to 20 (found in review, 2026-09-25).
        //
        // Nothing in this record tells the two shapes apart -- a targeted
        // spell's incidental volume and a melee swing's own inflated usage
        // range read the same way, a bigger `valid_distance` beside a
        // smaller `volume_reach`. What separates every melee case seen from
        // every targeted one is scale: no melee usage range above is over
        // 1000 cm and no targeted ability's is under 2400. `kMeleeUsageRangeCeiling`
        // sits between them. A `valid_distance` under it is read as a melee
        // swing's own -- the box may still be the tighter number, as
        // `GiantIguana_Poison_TailSplit`'s is not -- and the box wins only
        // then. At or past it, `valid_distance` is trusted alone, the way
        // `target_in_reach` already trusts it for a player's cast.
        //
        // `Dunir_Fighter_AnvilSlam` (valid_distance 3000, volume_reach 250)
        // falls on the targeted side of that line by the same rule, so it
        // keeps reaching 3000 cm here -- this server does not yet know
        // whether that number is its own inflated usage range or a real
        // one, the way it now knows for the three named above
        // (docs/open-defects.md).
        if (targeting) {
            if (const auto* reach = targeting->reach_of(swing.ability_id);
                reach && (reach->volume_reach > 0 || reach->valid_distance > 0)) {
                const bool melee_scale = reach->valid_distance <= 0
                                       || reach->valid_distance <= kMeleeUsageRangeCeiling;
                if (melee_scale && reach->volume_reach > 0 && reach->valid_distance > 0)
                    swing.reach_cm = std::min(reach->volume_reach, reach->valid_distance);
                else if (melee_scale && reach->volume_reach > 0)
                    swing.reach_cm = reach->volume_reach;
                else
                    swing.reach_cm = reach->valid_distance;
                swing.reach_from_record = true;
                swing.usage_range_cm = reach->valid_distance;
            } else {
                // Animated volumes whose base radius at t = 0 is 0 (e.g. Elderdragon_Fire_HeatWave 0 -> 2500 cm,
                // Elderdragon_Fire_HeavyStomp, Dunir_Fighter_Shockwave) have no non-zero entry in `reach_`:
                // take their animated peak reach from `AbilityReach::bound(1.0)` so the catalog sees their true sweep.
                // Check `joined->find(ability_id)` as fallback when ability-definitions vs targeting-volumes casing differs.
                double peak = 0.0;
                const auto scan = [&](const std::vector<AbilityReach>* volumes) {
                    if (!volumes) return;
                    for (const auto& vol : *volumes)
                        if (vol.has_animation_keys()) peak = std::max(peak, vol.bound(1.0));
                };
                if (const auto* volumes = targeting->volumes_of(swing.ability)) {
                    scan(volumes);
                } else if (const auto* hit_keys = joined ? joined->find(swing.ability_id) : nullptr) {
                    for (const auto& [tkey, rec_name] : hit_keys->targeting)
                        scan(targeting->volumes_named(rec_name));
                }
                if (peak > 0.0) {
                    swing.reach_cm = peak;
                    swing.reach_from_record = true;
                }
            }
        }
        if (!(swing.reach_cm > 0)) {
            swing.refused = swing.ability + " has no reach, in its record or in the file";
            return swing;
        }
        // Every hit notify the montage fires, not only the first: a swing
        // whose montage plays several -- `CyclopsShaman_StompFrenzy`'s six
        // among them -- lands every one, in the order they fire (h03). And,
        // with `rules.hit_windows`, every hit window it opens, at the moment
        // it opens (round 2, stage 2.2): a window is a notify whose landing
        // lasts (`NpcSwingLanding::window`).
        struct Notify {
            double at = 0;
            int key = 0;
            int targeting = 0;                     // its TargetingKey
            const AbilityWindow* window = nullptr; // `step`'s own, for a window
        };
        std::vector<Notify> notifies;
        AbilityTiming step;
        const auto* record = timing.find(swing.ability);
        if (!record) {
            // Montage-less instant self abilities (e.g. `CyclopsShamanTree_RootFissures`,
            // 0x5429e3e260690001): no montage in `design/ability-gates.json`, only `HitsIds`
            // entries whose Self hit spawns a placeable lingering zone or applies self effects.
            constexpr uint8_t kSelfTarget = 1, kEnemyTarget = 2;
            const auto* instant_keys = joined ? joined->find(swing.ability_id) : nullptr;
            if (attack.hit.empty() && rules.self_landings && rules.effect_swings && instant_keys) {
                for (const auto& [hit_key, hit_id] : instant_keys->hits) {
                    const auto* hit = hit_id ? records.hit_by_id(hit_id) : nullptr;
                    if (!hit || !(hit->targets & kSelfTarget) || (hit->targets & kEnemyTarget)) continue;
                    notifies.push_back({0.0, hit_key, 0, nullptr});
                }
            }
            if (notifies.empty()) {
                swing.refused = "no montage timing for " + swing.ability;
                return swing;
            }
            swing.instant_self = true;
        } else {
            step = record->for_step(step_index);
            for (const auto& hit : step.hits)
                if (hit.at >= 0) notifies.push_back({hit.at, hit.key, hit.targeting, nullptr});
            if (rules.hit_windows)
                for (const auto& window : step.windows)
                    if (window.at >= 0 && window.duration > 0)
                        notifies.push_back({window.at, window.key, window.targeting_key, &window});
            if (notifies.empty()) {
                const auto* keys = joined ? joined->find(swing.ability_id) : nullptr;
                if (rules.self_landings && rules.effect_swings && keys && !step.effects.empty()) {
                    populate_montage_metadata(swing, step, keys, &records);
                    if (has_finite_montage_effect(swing.montage_effects, records)) {
                        swing.montage = sections.montage(swing.ability, step_index);
                        if (!swing.montage.exportable()) {
                            swing.refused = "no montage path for " + swing.ability + ", so the client could not be shown it";
                            return swing;
                        }
                        if (swing.montage.name != step.montage) {
                            swing.refused = swing.ability + " is timed on " + step.montage + " but plays " + swing.montage.name;
                            return swing;
                        }
                        swing.frees_at = step.gate();
                        if (!(swing.frees_at > 0)) {
                            swing.refused = swing.ability + "'s montage has no usable AoCAnimEnd";
                            return swing;
                        }
                        swing.cast_duration = step.cast_end > 0 ? step.cast_end : 0.0;
                        if (definition->held) swing.releases_at = held_release_at(sections, swing.ability, step_index);
                        return swing;
                    }
                }
                swing.refused = swing.ability + "'s montage fires no hit";
                return swing;
            }
            std::stable_sort(notifies.begin(), notifies.end(),
                             [](const Notify& left, const Notify& right) { return left.at < right.at; });
        }
        // What a key names, as the ability's own record maps it: nothing
        // when the join is not there or does not carry the ability, and zero
        // for a key the record maps to no hit. `keys` is the ability's own,
        // asked again below for every notify in turn, not only the one that
        // ends up the anchor.
        const auto* keys = joined ? joined->find(swing.ability_id) : nullptr;
        // The file's own fixed hit, where the entry names one: every notify
        // lands this, whatever its own key maps to -- an override does not
        // change by key -- and only the disagreement text differs between
        // them. Read once, ability-wide, the same way `keys` is.
        const EffectHit* fixed_hit = nullptr;
        if (!attack.hit.empty()) {
            fixed_hit = records.hit(attack.hit);
            if (!fixed_hit || !fixed_hit->id) { swing.refused = "no hit record called " + attack.hit; return swing; }
            swing.hit_from_file = true;
        } else {
            if (!joined || joined->empty()) {
                swing.refused = "the entry names no hit for " + swing.ability +
                                ", and there is no design/ability-hits.json to take one from";
                return swing;
            }
            if (!keys) {
                swing.refused = swing.ability + " (" + hex(swing.ability_id) +
                                ") is not in design/ability-hits.json";
                return swing;
            }
        }
        // Trying to resolve one notify into a landing: the file's fixed hit
        // if the entry names one, or the join's own hit for this notify's
        // own key otherwise, and then the first magnitude that hit moves
        // Health by a damage coefficient. A hit may move several stats -- a
        // flayer's spin knocks back as well as cuts -- and only Health is
        // the number the health bar follows. A number the creature answers
        // -- its elite rank, a roll -- has to read for every rank a
        // creature can hold and wherever the roll falls, so that no blow of
        // the swing comes out unread (`survey`). `ok` false leaves `reason`
        // for the caller and `landing` unfinished; `disagreement` is only
        // ever read back for whichever notify becomes the anchor.
        struct Attempt {
            bool ok = false;
            NpcSwingLanding landing;
            // A second landing the same notify makes: a Launch's knock, 0.267 s
            // after its damage (`kLaunchKnockAfterSeconds`).
            std::optional<NpcSwingLanding> then;
            std::string reason;
            std::string disagreement;
        };
        constexpr uint8_t kSelf = 1, kEnemy = 2;
        // A cap the record writes as a plain number; anything else is none.
        const auto cap = [](const std::string& text) {
            if (text.empty()) return 0;
            try {
                const double value = std::stod(text);
                return value > 0 ? static_cast<int>(value) : 0;
            } catch (const std::exception&) {
                return 0;
            }
        };
        // Where a notify's hit is dealt, and how many it may strike: its
        // window, its TargetingKey's record and that record's volumes, and
        // `hit`'s caps (round 2, stages 2.2-2.4). A key the ability's
        // `TargetingIds` does not map takes its only entry, where it has
        // one: every resolvable creature window's key does either way
        // (round 2, angle 2, window_targeting_keys.txt).
        const auto place = [&](NpcSwingLanding& landing, const Notify& notify, const EffectHit& hit) {
            if (notify.window) {
                landing.window = true;
                landing.until = notify.window->at + notify.window->duration;
                landing.interval = notify.window->multiple_hits && notify.window->interval > 0
                                       ? notify.window->interval
                                       : 0.0;
            }
            landing.targeting_key = notify.targeting;
            landing.targeting_record.clear();
            landing.volumes.clear();
            if (keys) {
                const auto named = keys->targeting.find(notify.targeting);
                if (named != keys->targeting.end()) landing.targeting_record = named->second;
                else if (keys->targeting.size() == 1) landing.targeting_record = keys->targeting.begin()->second;
            }
            if (targeting && !landing.targeting_record.empty())
                if (const auto* shapes = targeting->volumes_named(landing.targeting_record))
                    for (const auto& shape : *shapes)
                        if (shape.has_volume && shape.shape >= 1 && shape.shape <= 4) landing.volumes.push_back(shape);
            // Whether the struck must see the creature when it lands (round 2,
            // line of sight): the record's own, with the ranged-lock-on
            // exception in npc_landing_asks_sight (INFERRED, #1528, #1920).
            landing.line_of_sight = false;
            if (targeting && !landing.targeting_record.empty())
                if (const auto* record = targeting->record_named(landing.targeting_record)) {
                    const auto* reach = targeting->reach_of(swing.ability_id);
                    const float ability_reach_cm = reach && reach->valid_distance > 0 ? reach->valid_distance : 0.0f;
                    landing.line_of_sight = npc_landing_asks_sight(*record, ability_reach_cm);
                }
            landing.max_targets = cap(hit.caps.max_targets);
            landing.max_per_target = cap(hit.caps.max_per_target);
            landing.max_global = cap(hit.caps.max_global);
        };
        // A hit that does nothing of its own: no stat it moves, nothing it
        // applies, modifies, removes or fires. Mycellion_MushroomMissile_HitScanStub.
        const auto bare = [](const EffectHit& hit) {
            return hit.stat_mods.empty() && hit.recursive.empty() && hit.effects.empty() && hit.self_effects.empty() &&
                   hit.modifies.empty() && hit.removes.empty();
        };
        // Whether a hit that moves no Health still does something to whom it
        // strikes: applies, modifies or removes an effect, or moves another
        // stat. One that deals Health damage this cannot read -- the hippo's
        // Bite, whose magnitude binds a penetration term -- is a blow left
        // unresolved, never an effect landing that would bite for nothing.
        const auto acts = [&records](const EffectHit& hit) {
            bool other_stat = false;
            for (const auto& name : hit.stat_mods) {
                const auto* magnitude = records.magnitude(name);
                if (!magnitude) continue;
                // Any Health it moves that is not a heal is a blow: the
                // bear's Ravage grab deals `GetStat(GetInstigator(), ...)`,
                // no DamageMod at all, and must not land as a trip alone.
                if (magnitude->stat == "Health" && !magnitude->heals()) return false;
                if (!magnitude->stat.empty() && magnitude->stat != "Health") other_stat = true;
            }
            return !hit.effects.empty() || !hit.modifies.empty() || !hit.removes.empty() || other_stat ||
                   !hit.self_effects.empty();
        };
        const auto attempt = [&](const Notify& event) {
            Attempt out;
            out.landing.at = event.at;
            out.landing.hit_key = event.key;
            out.landing.hit_from_file = swing.hit_from_file;
            const auto key_text = std::to_string(event.key);
            const auto keyed = keys ? keys->hits.find(event.key) : std::map<int, uint64_t>::const_iterator{};
            const bool joins = keys && keyed != keys->hits.end();
            const EffectHit* fired = fixed_hit;
            if (swing.hit_from_file) {
                if (keys && (!joins || keyed->second != fixed_hit->id))
                    out.disagreement = swing.ability + " lands " + attack.hit + " (" + hex(fixed_hit->id) +
                                       ") as the file says, where its HitsIds name " +
                                       (joins && keyed->second ? hex(keyed->second) : std::string("no hit")) +
                                       " for key " + key_text + ", the key its montage lands on";
            } else {
                if (!joins || !keyed->second) {
                    out.reason = swing.ability + "'s HitsIds name no hit for key " + key_text +
                                ", which its montage lands on";
                    return out;
                }
                fired = records.hit_by_id(keyed->second);
                if (!fired) {
                    out.reason = swing.ability + "'s key " + key_text + " names hit " + hex(keyed->second) +
                                ", which design/effect-records.json does not carry";
                    return out;
                }
            }
            out.landing.hit_id = fired->id;
            place(out.landing, event, *fired);
            // The first magnitude `hit` moves Health by a damage coefficient
            // that reads, put on the landing; false for none.
            const auto read_damage = [&](const EffectHit& hit) {
                for (const auto& name : hit.stat_mods) {
                    const auto* magnitude = records.magnitude(name);
                    if (!magnitude || magnitude->stat != "Health" || !magnitude->damages()) continue;
                    const auto read = survey(*magnitude);
                    if (!read.value) continue;
                    out.landing.damage_id = magnitude->id;
                    out.landing.coefficient = *read.value;
                    out.landing.damage = *magnitude;
                    out.landing.asks_rank = read.asks_rank;
                    out.landing.rolls = read.rolls;
                    out.landing.asks_angle = read.asks_angle;
                    out.landing.asks_effects = read.asks_effects;
                    return true;
                }
                return false;
            };
            // A hit whose ApplicableTargets names targets but not Enemy is no
            // blow on whom the creature swings at (zero, unset, is left as it
            // was). Ooze_Magma_SelfDestruct's key 1,
            // Ooze_Magma_SelfDestruct_SelfKill (ApplicableTargets Self,
            // targeting Default_Self, 50x the key-0 blow), landed on the
            // player instead of the ooze, past the 600 cm sphere (#1213).
            const bool not_for_enemy = fired->targets && !(fired->targets & kEnemy);
            if (!not_for_enemy && read_damage(*fired)) {
                out.ok = true;
                return out;
            }
            // A hit that moves no Health of its own may fire, in turn, the
            // one that does (`recursive_damage`, `attacks.recursive_damage`;
            // round 2, stage 1.3): ClayDunzenkell_Mage_ChainShock_Hit moves
            // nothing and fires ClayDunzenkell_Mage_ChainShockBounce_Hit,
            // whose ClayDunzenkell_Mage_ChainShock_Damage is the blow -- retail
            // confirms both in one packet, the bounce with the damage
            // (Lance Feb 7, Cinderclay Animyst, packets 278 to 1877). Depth
            // first, at most three deep, the first that moves readable
            // Health damage and may strike an enemy (ApplicableTargets has
            // Enemy: SERVER, a recursion onto the caster or its allies is not
            // a blow on the player).
            if (rules.recursive_damage) {
                const EffectHit* carried = recursive_carrier(
                    records, *fired, [&](const EffectHit& next, const EffectHit& from) {
                        return ((next.targets & kEnemy) || (next.targets == 0 && (from.targets & kEnemy)))
                            && read_damage(next);
                    });
                if (carried) {
                    out.landing.recursive_hit_id = carried->id;
                    out.ok = true;
                    return out;
                }
            }
            // A window whose key names a hit that does nothing -- a
            // HitScanStub -- deals the ability's key-1 hit, and lands its
            // key-3 hit 0.267 s later (`rules.hit_windows`; round 2, stage
            // 2.2). Mycellette_Launch and Mycellion_Kid_Launch map key 2 to
            // Mycellion_MushroomMissile_HitScanStub, key 1 to their
            // Launch_Hit and key 3 to Mycellette_Launch_Knock_Hit, and carry a
            // conditional branch on key 1 (design/ability-hits.json); retail
            // lands the first with the damage and the knock 0.267 s on with a
            // half-second stun (Lance Feb 7, c070 packets 383 and 402). The
            // branch it rides is INFERRED, the offset SEEN.
            if (rules.hit_windows && event.window && keys && !swing.hit_from_file && bare(*fired)) {
                const auto first = keys->hits.find(1);
                const EffectHit* launched =
                    first != keys->hits.end() && first->second ? records.hit_by_id(first->second) : nullptr;
                if (launched && (launched->targets & kEnemy) && read_damage(*launched)) {
                    out.landing.hit_key = 1;
                    out.landing.hit_id = launched->id;
                    place(out.landing, event, *launched);
                    out.ok = true;
                    const auto third = keys->hits.find(3);
                    const EffectHit* knock =
                        third != keys->hits.end() && third->second ? records.hit_by_id(third->second) : nullptr;
                    if (rules.effect_landings && knock && (knock->targets & kEnemy) && acts(*knock)) {
                        NpcSwingLanding then;
                        then.at = event.at + kLaunchKnockAfterSeconds;
                        then.hit_key = 3;
                        then.hit_id = knock->id;
                        then.kind = NpcLandingKind::Effects;
                        // Where the launch landed, as a moment rather than a
                        // window: whom the knock finds in the same volume.
                        Notify moment = event;
                        moment.window = nullptr;
                        place(then, moment, *knock);
                        out.then = std::move(then);
                    }
                    return out;
                }
            }
            // Nothing it deals: a hit that still applies effects to an enemy
            // lands them (`rules.effect_landings`), one for its caster alone
            // lands on the creature (`rules.self_landings`; round 2, stage 2.6).
            if (rules.effect_landings && (fired->targets & kEnemy) && acts(*fired)) {
                out.landing.kind = NpcLandingKind::Effects;
                out.ok = true;
                return out;
            }
            if (rules.self_landings && (fired->targets & kSelf) && !(fired->targets & kEnemy) &&
                (read_damage(*fired) || acts(*fired) ||
                 NpcHealLandingPolicy::is_friendly_heal_hit(*fired, records))) {
                out.landing.kind = NpcLandingKind::Self;
                out.ok = true;
                return out;
            }
            // Bare zone-spawning hits (e.g. `CoalGolem_CoalBreath_SpawnLingering_Hit`,
            // `FlameElemental_FlameRush_SpawnLingering_Hit`, `Bandit_Rogue_SmokeBomb_Spawn`)
            // carry no `stat_mods` or `effects` of their own — their action is spawning
            // a placeable lingering zone (`NpcZoneLandingPolicy`).
            if (const auto* zone = NpcZoneLandingPolicy::placeable_zone_for_hit(*fired, records, zones)) {
                if (rules.self_landings && (fired->targets & kSelf) && !(fired->targets & kEnemy)) {
                    out.landing.kind = NpcLandingKind::Self;
                    out.landing.zone = zone->name;
                    out.ok = true;
                    return out;
                }
                if (rules.effect_landings && !not_for_enemy) {
                    out.landing.kind = NpcLandingKind::Effects;
                    out.landing.zone = zone->name;
                    out.ok = true;
                    return out;
                }
            }
            if (not_for_enemy) {
                out.reason = fired->name + " is not for an enemy (ApplicableTargets " +
                             std::to_string(fired->targets) + ")";
                return out;
            }
            out.reason = fired->name + " moves no readable Health damage" +
                         (rules.recursive_damage && !fired->recursive.empty() ? ", nor does a hit it fires in turn"
                                                                             : "");
            return out;
        };
        // The montage's own first notify that resolves this way is the
        // swing's anchor -- not always its chronologically first, since a
        // self effect, a mark or a web can fire before the blow that
        // actually deals it (docs/open-defects.md, "Forty-three creature
        // montages were read from a same-named asset..."): FleshGolem_FogCloth
        // fires a Self effect at 3.5s before its own burn at 3.51s,
        // FleshGolem_RottenSpine a mark at 0.032s before its strike at
        // 2.1667s, and both spiders' Pounce a web before their bite --
        // Spider_Pounce's own HitsIds do not even map the web's key. Every
        // notify tried before the anchor is found is kept only once the
        // swing is known to resolve at all; until then losing one is not
        // fatal, refusing the whole swing is -- by the first notify's own
        // reason, exactly as a montage with only the one notify already was.
        //
        // The anchor is the first that deals damage. A notify that only
        // lands effects or lands on the creature (`rules.effect_landings`,
        // `rules.self_landings`) is a landing of the swing wherever it falls,
        // but never its anchor -- unless none deals damage and the caller
        // takes such a swing (`rules.effect_swings`): a roar, a buff.
        std::vector<Attempt> tried;
        tried.reserve(notifies.size());
        for (const auto& notify : notifies) tried.push_back(attempt(notify));
        size_t anchor = tried.size();
        for (size_t index = 0; index < tried.size() && anchor == tried.size(); ++index)
            if (tried[index].ok && tried[index].landing.deals_damage()) anchor = index;
        if (anchor == tried.size() && rules.effect_swings)
            for (size_t index = 0; index < tried.size() && anchor == tried.size(); ++index)
                if (tried[index].ok &&
                    (tried[index].landing.zone.empty() ||
                     (swing.instant_self && tried[index].landing.kind == NpcLandingKind::Self)))
                    anchor = index;
        if (anchor == tried.size()) {
            const bool was_instant = swing.instant_self;
            swing.instant_self = false;
            if (was_instant) {
                swing.refused = "no montage timing for " + swing.ability;
                return swing;
            }
            const auto failed = std::find_if(tried.begin(), tried.end(), [](const Attempt& one) { return !one.ok; });
            swing.refused = failed != tried.end()
                                ? failed->reason
                                : swing.ability + " deals no damage: it only lands effects, or lands on itself";
            return swing;
        }
        auto& anchored = tried[anchor];
        swing.disagreement = anchored.disagreement;
        if (!swing.instant_self) {
            swing.montage = sections.montage(swing.ability, step_index);
            if (!swing.montage.exportable()) {
                swing.refused = "no montage path for " + swing.ability + ", so the client could not be"
                                " shown it";
                return swing;
            }
            // The clock below is the timed montage's. Played under another
            // name, the blow would fall on one animation's notify while the
            // client drew a different one.
            if (swing.montage.name != step.montage) {
                swing.refused = swing.ability + " is timed on " + step.montage + " but plays " +
                                swing.montage.name;
                return swing;
            }
            // `AoCAnimEnd` is when the creature may act again, which is what
            // decides how often it swings. Where the export has none, the
            // landing is all that is known, and a creature that could swing
            // again the instant its blow lands is not something the data says --
            // so the swing is refused instead.
            //
            // A landing after it is not a bad marker, though: the montage plays
            // on past `AoCAnimEnd`, and its hit notifies in that tail still fire
            // (`NpcAggro::begin_swing` holds the swing open to the last of
            // them). `FlameElemental_FlameRush` and its Spiritfire and
            // UntendedFlame kin have no damaging notify before it, at 4.086 s of a
            // montage whose `AoCAnimEnd` is at 2.4573, and `AshenHaunt_Rebuke`
            // has one hit, at 4.7718 s against an end at 3.957: refused for it,
            // as this used to, a creature never threw them at all.
            swing.frees_at = step.gate();
            if (!(swing.frees_at > 0)) {
                swing.refused = swing.ability + "'s montage has no usable AoCAnimEnd";
                return swing;
            }
            swing.cast_duration = step.cast_end > 0 ? step.cast_end : 0.0;
        } else {
            swing.frees_at = 0.0;
            swing.cast_duration = 0.0;
        }
        // The anchor is the first entry of `landings`; a montage with only the
        // one notify that resolves carries exactly this and nothing more.
        swing.landings.push_back(std::move(anchored.landing));
        if (anchored.then) swing.landings.push_back(std::move(*anchored.then));
        // Every other notify, in the order they fire: one before the anchor
        // that did not resolve is left out and said once -- exactly the way
        // one after it is -- rather than refusing a swing whose anchor was
        // good. One that resolved as an effect or self landing is a landing
        // wherever it falls, which only the rules above make possible ahead
        // of the anchor (the server schedules by `at`).
        for (size_t index = 0; index < tried.size(); ++index) {
            if (index == anchor) continue;
            auto& one = tried[index];
            if (!one.ok) {
                swing.unresolved_landings.push_back(std::move(one.reason));
                continue;
            }
            swing.landings.push_back(std::move(one.landing));
            if (one.then) swing.landings.push_back(std::move(*one.then));
        }
        if (!swing.instant_self) {
            // A charge travels by root motion through its window; one with a
            // lunge window of its own is driven by that (`lunges`, below).
            if (step.lunges.empty()) {
                swing.charges = charge_marked(swing.ability);
                for (const auto& landing : swing.landings)
                    if (landing.window && charge_marked(landing.targeting_record)) swing.charges = true;
            }
            // A held one waits in its loop for the jump to its resume section
            // (`NpcSwing::releases_at`).
            if (definition->held) swing.releases_at = held_release_at(sections, swing.ability, step_index);
            // This swing's own lunge windows: `VEL_RelativeTarget` (2) and
            // `VEL_Relative` (1) affecting the creature itself (`TARGET_Self`, 0)
            // are driven (docs/creature-lunges.md). A window of another kind is
            // left unmoved and counted once (`unresolved_lunges`).
            // `VEL_RelativeClicked` (3) too: a creature's "clicked" location is the TargetingLocation its tree hands the
            // UseAbility, where its target stood (Firebrand's Bursting Pounce, ST_ElderDragon_Fire #157/#158 bound to
            // "Get Pounce Location", the target's GetLocation as the subtree began; the Gorilla's Leap).
            constexpr int kVelRelative = 1, kVelRelativeTarget = 2, kVelRelativeClicked = 3, kTargetSelf = 0;
            for (const auto& window : step.lunges) {
                const bool finite_loc = std::isfinite(window.location[0]) && std::isfinite(window.location[1]) &&
                                        std::isfinite(window.location[2]);
                if (window.affected == kTargetSelf &&
                    (window.location_type == kVelRelativeTarget || window.location_type == kVelRelativeClicked ||
                     (window.location_type == kVelRelative && finite_loc))) {
                    swing.lunges.push_back(window);
                    continue;
                }
                swing.unresolved_lunges.push_back(
                    swing.ability + "'s lunge is location_type " + std::to_string(window.location_type) +
                    " affected " + std::to_string(window.affected) + ", not a self-targeted lunge (location_type 1, 2 or 3,"
                    " affected 0); left unmoved through it");
            }
            populate_montage_metadata(swing, step, keys, &records);
        }
        return swing;
}

NpcSwing NpcAttackCatalog::resolve_motion(const std::string& ability, double reach_cm,
                                          const AbilityCatalog& abilities, const TimingCatalog& timing,
                                          const CastSectionCatalog& sections, const EffectRecordCatalog* records,
                                          const AbilityHitCatalog* hits) {
    NpcSwing swing;
    swing.ability = ability;
    swing.reach_cm = reach_cm;
    swing.motion_only = true;
    const auto* definition = abilities.find_by_name(ability);
    if (!definition) {
        swing.refused = "no ability record called " + ability;
        return swing;
    }
    swing.ability_id = definition->id;
    const auto* record = timing.find(ability);
    if (!record) {
        swing.refused = "no montage timing for " + ability;
        return swing;
    }
    const auto step = record->for_step(0);
    // Only a montage that lands nothing is a motion: one that fires a hit
    // notify or opens a hit window is a blow -- SkeletonPirate_Stab lands
    // through its window alone -- and one this server cannot land is not
    // made a harmless one here.
    const auto* keys = hits ? hits->find(definition->id) : nullptr;
    const auto for_friends_alone = [&](const AbilityEvent& event) {
        constexpr uint8_t kSelf = 1, kEnemy = 2;
        if (!keys || !records) return false;
        const auto named = keys->hits.find(event.key);
        const auto* hit = named != keys->hits.end() && named->second ? records->hit_by_id(named->second) : nullptr;
        return hit && hit->targets && !(hit->targets & (kSelf | kEnemy));
    };
    if (std::any_of(step.hits.begin(), step.hits.end(),
                    [&](const auto& hit) { return hit.at >= 0 && !for_friends_alone(hit); }) ||
        !step.windows.empty()) {
        swing.refused = ability + "'s montage fires a hit or opens a hit window: it is a blow, not a motion";
        return swing;
    }
    // Played under the timed montage's own name only, and only where the
    // client can be told its path -- the same two refusals `resolve` makes.
    swing.montage = sections.montage(ability, 0);
    if (!swing.montage.exportable()) {
        swing.refused = "no montage path for " + ability + ", so the client could not be shown it";
        return swing;
    }
    if (swing.montage.name != step.montage) {
        swing.refused = ability + " is timed on " + step.montage + " but plays " + swing.montage.name;
        return swing;
    }
    swing.frees_at = step.gate();
    if (!(swing.frees_at > 0)) {
        swing.refused = ability + "'s montage has no usable AoCAnimEnd";
        return swing;
    }
    swing.cast_duration = step.cast_end > 0 ? step.cast_end : 0.0;
    constexpr int kVelRelative = 1, kVelRelativeTarget = 2, kVelRelativeClicked = 3, kTargetSelf = 0;
    for (const auto& window : step.lunges) {
        const bool finite_loc = std::isfinite(window.location[0]) && std::isfinite(window.location[1]) &&
                                std::isfinite(window.location[2]);
        if (window.affected == kTargetSelf &&
            (window.location_type == kVelRelativeTarget || window.location_type == kVelRelativeClicked ||
             (window.location_type == kVelRelative && finite_loc)))
            swing.lunges.push_back(window);
        else
            swing.unresolved_lunges.push_back(
                ability + "'s lunge is location_type " + std::to_string(window.location_type) + " affected " +
                std::to_string(window.affected) + ", not a self-targeted lunge (location_type 1, 2 or 3, "
                "affected 0); left unmoved through it");
    }
    populate_montage_metadata(swing, step, keys, records);
    return swing;
}

std::optional<NpcSwing> NpcAttackCatalog::resolve_shot(const NpcAttack& attack, const std::string& name,
                                                       const AbilityCatalog& abilities,
                                                       const EffectRecordCatalog& records,
                                                       const TimingCatalog& timing, const CastSectionCatalog& sections,
                                                       const TargetingCatalog& targeting,
                                                       const AbilityHitCatalog& hits, std::string& why,
                                                       double* speed_cm_s, bool recursive_damage,
                                                       const LingeringZoneCatalog* zones) {
    const auto* record = timing.find(name);
    if (!record) return std::nullopt;
    const auto step = record->for_step(0);
    // What throws a projectile is what has a projectile speed (the
    // playtest brain's `throws_projectile`); a launch notify is not
    // needed -- the healer's Divine Shot has none.
    if (step.speeds.empty()) return std::nullopt;
    const auto* definition = abilities.find_by_name(name);
    if (!definition) return std::nullopt;
    NpcSwing swing;
    swing.ability = name;
    swing.ability_id = definition->id;
    swing.reach_cm = attack.reach_cm;
    const auto launches = NpcShotFirePlanner::launches(step);
    if (launches.empty()) return std::nullopt;
    swing.montage = sections.montage(name, 0);
    if (!swing.montage.exportable()) {
        why = "no montage path for " + name + ", so the client could not be shown it";
        return std::nullopt;
    }
    if (swing.montage.name != step.montage) {
        why = name + " is timed on " + step.montage + " but plays " + swing.montage.name;
        return std::nullopt;
    }
    // `AoCAnimEnd`, else the montage's own length (`AbilityTiming::gate`),
    // else the playtest brain's 1.5 s swing: a record that gives neither
    // -- the healer's Divine Shot -- still frees the creature.
    swing.frees_at = step.gate() > 0 ? step.gate() : kShotFallbackSeconds;
    swing.cast_duration = step.cast_end > 0 ? step.cast_end : 0.0;
    if (definition->held) swing.releases_at = held_release_at(sections, name, 0);

    // Where it is dealt: the ability's key-0 targeting record, or its only
    // one -- the archers' BanditAerialist_LongbowShot_Targeting, a lock-on
    // whose validity check asks line of sight when it lands (round 2, line
    // of sight). A ranged lock-on asks it even without that validity check
    // (`npc_landing_asks_sight`, INFERRED, #1528). No volume: a shot lands
    // on whom it was loosed at.
    std::string shared_targeting_record;
    bool shared_line_of_sight = false;
    if (const auto* keys = hits.find(swing.ability_id)) {
        const auto named = keys->targeting.find(0);
        if (named != keys->targeting.end()) shared_targeting_record = named->second;
        else if (keys->targeting.size() == 1) shared_targeting_record = keys->targeting.begin()->second;
    }
    if (!shared_targeting_record.empty()) {
        if (const auto* own = targeting.record_named(shared_targeting_record)) {
            const auto* reach = targeting.reach_of(swing.ability_id);
            const float ability_reach_cm = reach && reach->valid_distance > 0 ? reach->valid_distance : 0.0f;
            // Every ability entering `resolve_shot` is a ranged projectile shot (never a melee lock-on):
            // a non-volume lock-on record with `bPerformLoSCheck` (e.g. `General_SingleTarget` on
            // `Bandit_Arsonist_FlameThrow` / `Bandit_Arsonist_Firebolt`, #1920) honors LOS on landing
            // even when `valid_distance` is 0 on the targeting record and/or ability.
            shared_line_of_sight = (!own->has_volumes && own->line_of_sight) ||
                                   npc_landing_asks_sight(*own, ability_reach_cm);
        }
    }

    int primary_key = launches.front().key;
    bool primary_key_set = false;
    std::string first_why;
    constexpr uint8_t kEnemy = 2;

    for (const auto& launch : launches) {
        const int key = launch.key;
        const float launched_at = launch.at;
        if (swing.frees_at < launched_at) {
            if (first_why.empty()) first_why = name + "'s montage ends before it launches";
            continue;
        }
        // What it lands: the entry's own hit where the file names one, as a
        // swing's is (`resolve`), else the projectile's.
        std::vector<const EffectHit*> candidates;
        if (!attack.hit.empty()) {
            if (const auto* named = records.hit(attack.hit)) candidates.push_back(named);
            if (candidates.empty()) {
                if (first_why.empty()) first_why = "no hit record called " + attack.hit;
                continue;
            }
        } else {
            const auto projectile = hits.projectile_of(swing.ability_id, key);
            const auto* landed = projectile ? hits.projectile_hits(projectile) : nullptr;
            if (!landed || landed->empty()) {
                if (first_why.empty()) {
                    first_why = name + " launches key " + std::to_string(key) +
                                ", and design/ability-hits.json names no hit its projectile lands";
                }
                continue;
            }
            for (const auto id : *landed)
                if (const auto* hit = records.hit_by_id(id)) candidates.push_back(hit);
        }

        NpcSwingLanding landing;
        const auto read_damage = [&](const EffectHit& hit) {
            for (const auto& magnitude_name : hit.stat_mods) {
                const auto* magnitude = records.magnitude(magnitude_name);
                if (!magnitude || magnitude->stat != "Health" || !magnitude->damages()) continue;
                const auto read = survey(*magnitude);
                if (!read.value) continue;
                landing.damage_id = magnitude->id;
                landing.coefficient = *read.value;
                landing.damage = *magnitude;
                landing.asks_rank = read.asks_rank;
                landing.rolls = read.rolls;
                landing.asks_angle = read.asks_angle;
                landing.asks_effects = read.asks_effects;
                return true;
            }
            return false;
        };
        const auto carries_damage = [&](const EffectHit& next, const EffectHit& from) {
            const bool strikes = (next.targets & kEnemy) || (next.targets == 0 && (from.targets & kEnemy));
            return strikes && read_damage(next);
        };

        const EffectHit* fired = nullptr;
        for (const auto* hit : candidates)
            if (read_damage(*hit)) {
                fired = hit;
                break;
            }
        if (!fired && recursive_damage) {
            for (const auto* hit : candidates) {
                const auto* carried = recursive_carrier(records, *hit, carries_damage);
                if (carried) {
                    fired = hit;
                    landing.recursive_hit_id = carried->id;
                    break;
                }
            }
        }
        if (!fired && zones) {
            const auto recursion_of = [&](const std::string& hit_name) {
                std::vector<std::string> next;
                if (const auto* hit = records.hit(hit_name))
                    for (const auto& link : hit->recursive) {
                        if (!link.hit.empty()) next.push_back(link.hit);
                        else if (const auto* linked = link.hit_id ? records.hit_by_id(link.hit_id) : nullptr)
                            next.push_back(linked->name);
                    }
                return next;
            };
            const auto harms = [&](const LingeringHit& hit) { return zone_hit_damage(records, hit) != nullptr; };
            const auto deals = [&](const LingeringZone& zone) {
                for (const auto* list : {&zone.initial, &zone.hits, &zone.on_enter, &zone.ending})
                    if (std::any_of(list->begin(), list->end(), harms)) return true;
                return false;
            };
            for (const auto* hit : candidates) {
                for (const auto* zone : zones->spawned_through(hit->name, recursion_of))
                    if (zone->complete() && deals(*zone)) {
                        fired = hit;
                        landing.kind = NpcLandingKind::Effects;
                        landing.zone = zone->name;
                        break;
                    }
                if (fired) break;
            }
        }
        if (!fired) {
            if (first_why.empty()) {
                first_why = name + "'s projectile lands no readable Health damage" +
                            (zones ? ", and leaves no zone that does" : std::string());
            }
            continue;
        }

        landing.hit_key = key;
        landing.hit_id = fired->id;
        landing.hit_from_file = !attack.hit.empty();
        swing.hit_from_file = landing.hit_from_file;
        landing.at = launched_at;
        landing.targeting_record = shared_targeting_record;
        landing.line_of_sight = shared_line_of_sight;

        std::optional<NpcSwingLanding> rank_gated;
        if (recursive_damage && landing.deals_damage() &&
            fired->requirement.find("GetNpcEliteRank") != std::string::npos) {
            auto saved = landing;
            for (const auto* hit : candidates) {
                if (hit == fired || hit->requirement == fired->requirement) continue;
                if (hit->requirement.find("GetNpcEliteRank") == std::string::npos) continue;
                landing = NpcSwingLanding{};
                const EffectHit* carried = nullptr;
                const bool direct = read_damage(*hit);
                if (!direct) carried = recursive_carrier(records, *hit, carries_damage);
                if (!direct && !carried) continue;
                NpcSwingLanding extra = landing;
                extra.hit_key = saved.hit_key;
                extra.hit_id = hit->id;
                extra.hit_from_file = saved.hit_from_file;
                extra.recursive_hit_id = carried ? carried->id : 0;
                extra.at = saved.at;
                extra.targeting_record = saved.targeting_record;
                extra.line_of_sight = saved.line_of_sight;
                extra.kind = NpcLandingKind::Damage;
                rank_gated = std::move(extra);
                break;
            }
            landing = std::move(saved);
        }

        if (!primary_key_set) {
            primary_key = key;
            primary_key_set = true;
        }
        swing.landings.push_back(std::move(landing));
        if (rank_gated) swing.landings.push_back(std::move(*rank_gated));
    }

    if (swing.landings.empty()) {
        why = first_why.empty() ? (name + " launches no resolvable projectile") : first_why;
        return std::nullopt;
    }
    if (const auto* reach = targeting.reach_of(swing.ability_id); reach && reach->valid_distance > 0) {
        swing.reach_cm = reach->valid_distance;
        swing.reach_from_record = true;
    }
    swing.reach_cm = std::min(swing.reach_cm, kShotLimitCm);
    if (!(swing.reach_cm > 0)) {
        why = name + " has no reach, in its record or in the file";
        return std::nullopt;
    }
    // A projectile whose speed the data does not give flies at the
    // playtest brain's fallback.
    if (speed_cm_s) {
        const double speed = step.speed_of(primary_key);
        *speed_cm_s = speed > 0 ? speed : kShotFallbackCmS;
    }
    populate_montage_metadata(swing, step, hits.find(swing.ability_id), &records);
    return swing;
}

std::optional<NpcSwingLanding> NpcAttackCatalog::zone_arrival(const NpcSwingLanding& landing,
                                                              const LingeringZoneCatalog& zones,
                                                              const EffectRecordCatalog& records) {
    if (landing.zone.empty()) return std::nullopt;
    const auto* zone = zones.find(landing.zone);
    if (!zone) return std::nullopt;
    // The hit it bites with as it arrives, else its first tick: the first of
    // them whose damage this creature reads at every rank and roll
    // (`survey`), as a shot's own damage is read.
    for (const auto* list : {&zone->initial, &zone->hits})
        for (const auto& hit : *list) {
            const auto* magnitude = zone_hit_damage(records, hit);
            if (!magnitude) continue;
            const auto read = survey(*magnitude);
            if (!read.value) continue;
            const auto* record = hit.hit_id ? records.hit_by_id(hit.hit_id) : records.hit(hit.hit);
            if (!record) continue;
            auto blow = landing;
            blow.kind = NpcLandingKind::Damage;
            blow.damage_id = magnitude->id;
            blow.coefficient = *read.value;
            blow.damage = *magnitude;
            blow.asks_rank = read.asks_rank;
            blow.rolls = read.rolls;
            blow.asks_angle = read.asks_angle;
            blow.asks_effects = read.asks_effects;
            blow.recursive_hit_id = record->id;
            return blow;
        }
    return std::nullopt;
}

NpcRotation NpcAttackCatalog::rotation(const NpcAttack& attack, const AbilityCatalog& abilities,
                                       const EffectRecordCatalog& records, const TimingCatalog& timing,
                                       const CastSectionCatalog& sections, const TargetingCatalog* targeting,
                                       const AbilityHitCatalog* joined, const NpcResolveRules& rules,
                                       const LingeringZoneCatalog* zones) {
        NpcRotation rotation;
        if (attack.abilities.empty() && attack.timers.empty())
            rotation.refused.push_back("the entry names no ability");
        // The plain cycle takes no swing that lands only through a hit
        // window: nothing holds its turn back there, and a charge or a
        // breath the tree gates by what its generator does not read would
        // come round every other swing (round 2, stage 2.2: the crocodile's
        // ScaleBreak, the rhino beetle's charge). A timer's own swings take
        // them, held by their cooldown; a plan's option takes them through
        // its own resolve.
        NpcResolveRules plain = rules;
        plain.hit_windows = false;
        for (size_t use = 0; use < attack.abilities.size(); ++use) {
            auto swing = resolve(attack, use, abilities, records, timing, sections, targeting, joined, plain, 0, zones);
            if (!swing.disagreement.empty()) rotation.disagreements.push_back(swing.disagreement);
            for (auto& why : swing.unresolved_landings)
                rotation.unresolved_landings.push_back(std::move(why));
            for (auto& why : swing.unresolved_lunges)
                rotation.unresolved_lunges.push_back(std::move(why));
            if (swing.complete()) rotation.swings.push_back(std::move(swing));
            else rotation.refused.push_back(std::move(swing.refused));
        }
        // Each timer's own abilities, resolved the same way over that
        // gate's list alone -- `resolve` reads `NpcAttack::abilities`, so a
        // one-off copy stands in for `attack` with just that swapped, the
        // way `attack`'s own `hit` and `reach_cm` still apply to it.
        for (const auto& gate : attack.timers) {
            NpcRotation::NpcTimerRotation built;
            built.task_identifier = gate.task_identifier;
            built.threshold_seconds = gate.threshold_seconds;
            if (gate.abilities.empty()) continue;
            NpcAttack solo;
            solo.class_path = attack.class_path;
            solo.hit = attack.hit;
            solo.reach_cm = attack.reach_cm;
            solo.abilities = gate.abilities;
            for (size_t use = 0; use < solo.abilities.size(); ++use) {
                auto swing = resolve(solo, use, abilities, records, timing, sections, targeting, joined, rules, 0, zones);
                if (!swing.disagreement.empty()) rotation.disagreements.push_back(swing.disagreement);
                for (auto& why : swing.unresolved_landings)
                    rotation.unresolved_landings.push_back(std::move(why));
                for (auto& why : swing.unresolved_lunges)
                    rotation.unresolved_lunges.push_back(std::move(why));
                if (swing.complete()) built.swings.push_back(std::move(swing));
                else rotation.refused.push_back(std::move(swing.refused));
            }
            if (!built.empty()) rotation.timers.push_back(std::move(built));
        }
        return rotation;
}

std::optional<double> NpcAttackCatalog::coefficient_of(const EffectMagnitude& magnitude, int elite_rank,
                                                       double roll, double target_angle_deg,
                                                       const CreatureEffects& effects) {
        return evaluate_coefficient(magnitude, elite_rank, roll, target_angle_deg, effects).value;
}

NpcAttackCatalog::Coefficient NpcAttackCatalog::survey(const EffectMagnitude& magnitude) {
        auto out = evaluate_coefficient(magnitude, 0, kMiddleRoll);
        if (!out.value) return out;
        // Every rank, both ends and the middle of a roll, and -- for one that
        // asks where the creature stands off its target's facing -- the
        // front and the back: a backstab that read only from the front would
        // be a blow some players could be struck by and others not.
        for (int rank = 0; rank <= kMaxEliteRank; ++rank)
            for (const double roll : {0.0, kMiddleRoll, 1.0})
                for (const double angle : {0.0, 180.0}) {
                    const auto one = evaluate_coefficient(magnitude, rank, roll, angle);
                    if (!one.value) return {};
                    out.asks_rank = out.asks_rank || one.asks_rank;
                    out.rolls = out.rolls || one.rolls;
                    out.asks_angle = out.asks_angle || one.asks_angle;
                    out.asks_effects = out.asks_effects || one.asks_effects;
                }
        return out;
}

std::optional<double> NpcAttackCatalog::coefficient_at(const NpcSwingLanding& landing, int elite_rank,
                                                       double roll, double target_angle_deg,
                                                       const CreatureEffects& effects) {
        if (!landing.asks_rank && !landing.rolls && !landing.asks_angle && !landing.asks_effects)
            return landing.coefficient;
        return coefficient_of(landing.damage, elite_rank, roll, target_angle_deg, effects);
}

bool NpcAttackCatalog::charge_marked(std::string_view name) {
    std::string lower(name);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const char* mark : {"charge", "rampage", "dash", "rush", "lunge", "rolling"})
        if (lower.find(mark) != std::string::npos) return true;
    return false;
}

std::string NpcAttackCatalog::hex(uint64_t id) {
        char text[24];
        std::snprintf(text, sizeof text, "0x%llx", static_cast<unsigned long long>(id));
        return text;
}

NpcAttackCatalog::Coefficient NpcAttackCatalog::evaluate_coefficient(const EffectMagnitude& magnitude, int elite_rank,
                                                                     double roll, double target_angle_deg,
                                                                     const CreatureEffects& effects) {
        CreatureAsks asks;
        asks.elite_rank = elite_rank;
        asks.roll = roll;
        asks.target_angle_deg = target_angle_deg;
        asks.effects = effects;
        const auto read = damage_mod_coefficient(magnitude, asks, EffectMagnitude::kDamageModFormulaId, "DamageMod",
                                                 "Base", false, true);
        return {read.value, asks.asked_rank, asks.rolled, asks.asked_angle, read.penetration, asks.asked_effects};
}

std::optional<bool> NpcAttackCatalog::rank_requirement_holds(std::string_view requirement, int elite_rank) {
        CreatureAsks asks;
        asks.elite_rank = elite_rank;
        float value = 0;
        try {
            value = aoc::stats::evaluate(requirement, asks);
        } catch (const std::runtime_error&) {
            // Something it cannot answer without a struck player (the target's rank, a stat, an alignment):
            // `CreatureAsks` refuses it, and so does this.
            return std::nullopt;
        }
        // Answered, but not by the rank alone: no rank asked, or a roll, the struck player's angle or effects.
        if (!asks.asked_rank || asks.rolled || asks.asked_angle || asks.asked_effects) return std::nullopt;
        return value != 0.0f;
}

std::optional<bool> NpcAttackCatalog::landing_rank_gate(const EffectRecordCatalog& records, int elite_rank,
                                                        const NpcSwing& swing, const NpcSwingLanding& landing) {
        // A swing with two landings gated on different elite ranks (Flame Throw, #1762) must ask that gate of
        // every target. The catalog kept both because each deals damage the other does not; without this, a
        // target would take both. A one-landing swing still lands as it always did -- the rank was how the
        // catalog chose that landing.
        if (swing.landings.size() < 2) return std::nullopt;
        const auto* hit = records.hit_by_id(landing.hit_id);
        if (!hit || hit->requirement.empty()) return std::nullopt;
        return rank_requirement_holds(hit->requirement, elite_rank);
}

}  // namespace aoc::abilities
