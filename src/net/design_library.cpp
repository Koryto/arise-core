// Holds the bodies of DesignLibrary's accessors.
// The header's own file comment explains the library.
#include "net/design_library.h"
#include "config/dev_settings.h"
#include "util/runtime_paths.h"

#include "features/marketplace/data/marketplace_manager.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace aoc::net {

const aoc::abilities::MontageChoiceCatalog& DesignLibrary::montage_choices(const std::filesystem::path& design) {
    if (!montage_choice_catalog_loaded_) {
        montage_choice_catalog_loaded_ = true;
        try {
            montage_choice_catalog_ = aoc::abilities::MontageChoiceCatalog::load(design / "ability-montage-choices.json");
            spdlog::info("[Combat] Ordered montage choices loaded: {}", montage_choice_catalog_.size());
        } catch (const std::exception& ex) {
            spdlog::warn("[Combat] Cannot read ability-montage-choices.json: {}", ex.what());
        }
    }
    return montage_choice_catalog_;
}

const aoc::abilities::AbilityMontageGroupCatalog& DesignLibrary::montage_groups(const std::filesystem::path& design) {
    if (!montage_groups_loaded_) {
        montage_groups_loaded_ = true;
        montage_groups_ = aoc::abilities::AbilityMontageGroupCatalog::load(
            design / aoc::abilities::AbilityMontageGroupCatalog::kFile);
        if (montage_groups_.ok())
            spdlog::info("[Combat] Ability montage groups loaded: {} abilities", montage_groups_.rows());
        else
            spdlog::warn("[Combat] {}: a harvest ends on any admitted ability", montage_groups_.problem());
    }
    return montage_groups_;
}

const aoc::abilities::SkillTreeCatalog& DesignLibrary::skill_tree_catalog(const std::filesystem::path& design) {
        if (!skill_tree_catalog_loaded_) {
            skill_tree_catalog_loaded_ = true;
            try {
                skill_tree_catalog_ = aoc::abilities::SkillTreeCatalog::load(
                    design / "skill-trees.json");
                spdlog::info("[Skills] Design data loaded: {} skill trees", skill_tree_catalog_.size());
                // A node with neither a skill nor a slot's choices is an
                // export that did not read the slots (docs/abilities.md, "What
                // a character knows"). A class whose tree, or the universal
                // tree, has one falls back to every active of the class
                // (`SkillTreeCatalog::complete`), and nothing else would say so.
                for (const auto& [tree, hollow] : skill_tree_catalog_.hollow_trees())
                    spdlog::warn("[Skills] Tree {} has {} node(s) with no skill and no slot choices; an "
                                 "export without the slots? A class tree like it, or the universal tree, "
                                 "sends the whole class instead (tools/re/add_skill_slots.py)", tree, hollow);
            } catch (const std::exception& ex) {
                spdlog::warn("[Skills] Cannot read skill-trees.json: {}", ex.what());
            }
        }
        return skill_tree_catalog_;
}

const aoc::world::LevelingCatalog& DesignLibrary::leveling_catalog(const std::filesystem::path& design) {
        if (!leveling_catalog_loaded_) {
            leveling_catalog_loaded_ = true;
            try {
                leveling_catalog_ = aoc::world::LevelingCatalog::load(
                    design / "leveling-types.json");
                spdlog::info("[Leveling] Design data loaded: {} leveling types, {} professions",
                             leveling_catalog_.size(), leveling_catalog_.professions().size());
                // 22 professions -- Crafting/Gathering/Processing
                // (docs/gathering-wire.md "Certification gate") -- is what
                // every export has carried so far; a different count is
                // worth a log line, not a silent short bootstrap.
                if (leveling_catalog_.professions().size() != 22)
                    spdlog::warn("[Leveling] Expected 22 professions, found {}",
                                 leveling_catalog_.professions().size());
            } catch (const std::exception& ex) {
                spdlog::warn("[Leveling] Cannot read leveling-types.json: {}", ex.what());
            }
            try {
                // The certification tiers, a separate export
                // (docs/gathering-wire.md "Certification gate"). Missing
                // leaves starting_certification() at 0; the codec itself
                // accepts a 0 value (it only rejects a negative one), so it
                // is the caller's guard -- game_server_world_entry.inl's
                // cert-bunch construction -- that skips sending the block
                // rather than a bogus all-zero guid.
                leveling_catalog_.load_certifications(design / "profession-certifications.json");
                spdlog::info("[Leveling] Certification tiers loaded: {} from profession-certifications.json",
                             leveling_catalog_.certifications().size());
            } catch (const std::exception& ex) {
                spdlog::warn("[Leveling] Cannot read profession-certifications.json: {}", ex.what());
            }
            try {
                // The real profession curves (design/profession-level-curves.json,
                // docs/experience-progress.md "Profession levels"): another
                // separate export, replacing the empty placeholder every
                // profession's own record carries. Missing leaves every
                // profession at level_for() == 1, same as before this file
                // existed.
                const size_t curved = leveling_catalog_.load_profession_curves(
                    design / "profession-level-curves.json");
                if (curved == 0)
                    spdlog::warn("[Leveling] No profession curves loaded from profession-level-curves.json "
                                 "(missing file or no category matched); every profession stays at level_for() == 1");
                else
                    spdlog::info("[Leveling] Profession curves loaded: {} professions from "
                                 "profession-level-curves.json", curved);
            } catch (const std::exception& ex) {
                spdlog::warn("[Leveling] Cannot read profession-level-curves.json: {}", ex.what());
            }
        }
        return leveling_catalog_;
}

const aoc::world::GatheringCatalog& DesignLibrary::gathering_catalog(const std::filesystem::path& design) {
        if (!gathering_catalog_loaded_) {
            gathering_catalog_loaded_ = true;
            try {
                gathering_catalog_ = aoc::world::GatheringCatalog::load(design / "gathering-records.json");
                spdlog::info("[Gathering] Design data loaded: {} foliage species, {} interactions, {} reward "
                             "tables, {} gatherable actor defs",
                             gathering_catalog_.foliage_data_size(), gathering_catalog_.interactions_size(),
                             gathering_catalog_.reward_tables_size(), gathering_catalog_.gatherable_actor_defs_size());
            } catch (const std::exception& ex) {
                spdlog::warn("[Gathering] Cannot read gathering-records.json: {}", ex.what());
            }
            // The seasonal regrowth rates (docs/seasons.md); missing, every species regrows at 1. The count is read
            // before the species are counted: two arguments of one call have no order.
            try {
                const size_t defs = gathering_catalog_.load_dynamic_defs(design / "foliage-dynamic-defs.json");
                spdlog::info("[Gathering] Foliage dynamic defs loaded: {} defs, {} species with a seasonal regrowth rate",
                             defs, gathering_catalog_.dynamic_empty_species_size());
            } catch (const std::exception& ex) {
                spdlog::warn("[Gathering] Cannot read foliage-dynamic-defs.json: {}", ex.what());
            }
        }
        return gathering_catalog_;
}

const aoc::world::GatherableActorPidCatalog& DesignLibrary::gatherable_actor_pids(const std::filesystem::path& design) {
        if (!gatherable_actor_pids_loaded_) {
            gatherable_actor_pids_loaded_ = true;
            try {
                gatherable_actor_pids_ =
                    aoc::world::GatherableActorPidCatalog::load(design / "gatherable-actor-pids.json");
                const auto total = gathering_catalog(design).gatherable_actor_defs_size();
                spdlog::info("[Gathering] Actor PIDs loaded: {} of {} gatherable actor defs have a seeded "
                             "PlayerInteractDefinition", gatherable_actor_pids_.size(), total);
                if (total > gatherable_actor_pids_.size())
                    spdlog::warn("[Gathering] {} gatherable actor def(s) have no seeded PID and cannot open a "
                                 "gatherable interaction on the wire yet (design/gatherable-actor-pids.json)",
                                 total - gatherable_actor_pids_.size());
            } catch (const std::exception& ex) {
                spdlog::warn("[Gathering] Cannot read gatherable-actor-pids.json: {}", ex.what());
            }
        }
        return gatherable_actor_pids_;
}

const aoc::world::FoliageCellCatalog& DesignLibrary::foliage_cells(const std::filesystem::path& design) {
        if (!foliage_cells_loaded_) {
            foliage_cells_loaded_ = true;
            try {
                foliage_cells_ = aoc::world::FoliageCellCatalog::load(
                    design / "foliage-cells.json");
                // `load` itself never throws on a missing file -- it just
                // returns an empty catalog -- so an empty result is caught
                // here too, not only a parse error below. A silent empty
                // catalog here is exactly the original "no F Interact" bug
                // (docs/open-defects.md): nothing opens and nothing says why.
                if (foliage_cells_.empty())
                    spdlog::warn("[Foliage] foliage-cells.json missing or empty at {}; no world foliage cell will open",
                                 (design / "foliage-cells.json").string());
                else
                    spdlog::info("[Foliage] Design data loaded: {} cells", foliage_cells_.size());
            } catch (const std::exception& ex) {
                spdlog::warn("[Foliage] Cannot read foliage-cells.json: {}", ex.what());
            }
        }
        return foliage_cells_;
}

const aoc::world::FoliageInstancePositionCatalog& DesignLibrary::foliage_instance_positions(const std::filesystem::path& design) {
        if (!foliage_instance_positions_loaded_) {
            foliage_instance_positions_loaded_ = true;
            try {
                foliage_instance_positions_ = aoc::world::FoliageInstancePositionCatalog::load(
                    design / "foliage-instances.json");
                if (foliage_instance_positions_.empty())
                    spdlog::info("[Foliage] foliage-instances.json missing or empty at {}; ground loot piles fall "
                                "back to the harvester's own position", (design / "foliage-instances.json").string());
                else
                    spdlog::info("[Foliage] Design data loaded: {} instance-positioned components",
                                 foliage_instance_positions_.size());
            } catch (const std::exception& ex) {
                spdlog::warn("[Foliage] Cannot read foliage-instances.json: {}", ex.what());
            }
        }
        return foliage_instance_positions_;
}

const aoc::world::NpcStatCatalog& DesignLibrary::npc_stats(const std::filesystem::path& design) {
        if (!npc_stats_loaded_) {
            npc_stats_loaded_ = true;
            try {
                npc_stats_ = aoc::world::NpcStatCatalog::load(
                    design / "npc-stat-distributions.json");
                spdlog::info("[Combat] Stat distributions loaded: {} NPC classes", npc_stats_.size());
            } catch (const std::exception& ex) {
                spdlog::warn("[Combat] Cannot read npc-stat-distributions.json: {}", ex.what());
            }
        }
        return npc_stats_;
}

const aoc::world::DynamicLevelTable& DesignLibrary::dynamic_levels(const std::filesystem::path& design) {
        if (!dynamic_levels_loaded_) {
            dynamic_levels_loaded_ = true;
            try {
                dynamic_levels_ = aoc::world::DynamicLevelTable::load(design / "dynamic-level-curves.json");
                spdlog::info("[Population] Dynamic level curves loaded: {} curves for {} population rows",
                             dynamic_levels_.curve_count(), dynamic_levels_.row_count());
            } catch (const std::exception& ex) {
                spdlog::warn("[Population] Cannot read dynamic-level-curves.json: {}; every row stays at its rolled level",
                             ex.what());
            }
        }
        return dynamic_levels_;
}

const aoc::abilities::CastSectionCatalog& DesignLibrary::cast_sections(const std::filesystem::path& design) {
        if (!cast_section_catalog_loaded_) {
            cast_section_catalog_loaded_ = true;
            try {
                cast_section_catalog_ = aoc::abilities::CastSectionCatalog::load(
                    design / "ability-cast-sections.json");
                // And a montage for the abilities the sections do not cover.
                // Without one the client is confirmed with a null montage and
                // plays nothing -- which is what kept Tank_Wall and
                // Tank_AbsorptionField silent.
                cast_section_catalog_.add_montage_paths(design / "ability-montage-paths.json");
                spdlog::info("[Combat] Cast sections loaded: {} abilities whose montage loops, "
                             "{} more with a montage and no sections",
                             cast_section_catalog_.size(),
                             cast_section_catalog_.fallback_montages());
            } catch (const std::exception& ex) {
                spdlog::warn("[Combat] Cannot read ability-cast-sections.json: {}", ex.what());
            }
            // Every variant of the anim branches, for a branch the server
            // picks itself (abilities/anim_branch_catalog.h). Its own try: a
            // broken export costs the variants, never the sections above.
            try {
                cast_section_catalog_.add_branches(design / "ability-branches.json");
                spdlog::info("[Combat] Anim branches loaded: {} abilities, {} whose branch the server picks",
                             cast_section_catalog_.branches().size(),
                             cast_section_catalog_.branches().server_chosen());
            } catch (const std::exception& ex) {
                spdlog::warn("[Combat] Cannot read ability-branches.json: {}", ex.what());
            }
        }
        return cast_section_catalog_;
}

const aoc::abilities::LingeringZoneCatalog& DesignLibrary::lingering_catalog(const std::filesystem::path& design) {
        if (!lingering_catalog_loaded_) {
            lingering_catalog_loaded_ = true;
            try {
                lingering_catalog_ = aoc::abilities::LingeringZoneCatalog::load(
                    design / "lingering-zones.json");
                spdlog::info("[Combat] Lingering zones loaded: {} records, {} that can stand up",
                             lingering_catalog_.size(), lingering_catalog_.complete());
            } catch (const std::exception& ex) {
                spdlog::warn("[Combat] Cannot read lingering-zones.json: {}", ex.what());
            }
        }
        return lingering_catalog_;
}

const aoc::abilities::EffectRecordCatalog& DesignLibrary::effect_records(const std::filesystem::path& design) {
        if (!effect_records_loaded_) {
            effect_records_loaded_ = true;
            try {
                effect_records_ = aoc::abilities::EffectRecordCatalog::load(
                    design / "effect-records.json");
                spdlog::info("[Combat] Effect records loaded: {} effects, {} hits, {} magnitudes",
                             effect_records_.size(), effect_records_.hits(),
                             effect_records_.magnitudes());
                // And the terms the damage export kept for a magnitude the
                // effect export wrote without them. A magnitude that asks
                // `GetTerm` for a number nothing binds throws, and the
                // modifier is lost whole -- the Menacing song's damage and
                // the Pensive song's mana are each entirely one such term.
                const auto terms = effect_records_.adopt_damage_terms(design / "ability-damage.json");
                spdlog::info("[Combat] {} magnitudes took a term from the damage records", terms);
            } catch (const std::exception& ex) {
                spdlog::warn("[Combat] Cannot read effect-records.json: {}", ex.what());
            }
        }
        return effect_records_;
}

const aoc::abilities::CrowdControlRecordCatalog& DesignLibrary::crowd_control_records(const std::filesystem::path& design) {
        if (!crowd_control_records_loaded_) {
            crowd_control_records_loaded_ = true;
            try {
                crowd_control_records_ = aoc::abilities::CrowdControlRecordCatalog::load(
                    design / "crowd-control-records.json");
                spdlog::info("[Combat] Crowd-control records loaded: {}", crowd_control_records_.size());
            } catch (const std::exception& ex) {
                spdlog::warn("[Combat] Cannot read crowd-control-records.json: {}", ex.what());
            }
        }
        return crowd_control_records_;
}

const aoc::abilities::ReactionCatalog& DesignLibrary::reactions(const std::filesystem::path& design) {
        if (!reactions_loaded_) {
            reactions_loaded_ = true;
            try {
                reactions_ = aoc::abilities::ReactionCatalog::load(design / "effect-reactions.json");
                spdlog::info("[Combat] Reactions loaded: {} effects, {} reactions, {} hit mods",
                             reactions_.effects(), reactions_.reactions(), reactions_.hit_mods());
            } catch (const std::exception& ex) {
                spdlog::warn("[Combat] Cannot read effect-reactions.json: {}", ex.what());
            }
        }
        return reactions_;
}

const aoc::abilities::RedirectCatalog& DesignLibrary::redirects(const std::filesystem::path& design) {
    if (!redirects_loaded_) {
        redirects_loaded_ = true;
        try {
            redirects_ = aoc::abilities::RedirectCatalog::load(design / "redirect-records.json");
            spdlog::info("[Combat] Redirects loaded: {} redirects, {} effect links",
                         redirects_.redirects_count(), redirects_.effects_count());
        } catch (const std::exception& ex) {
            spdlog::warn("[Combat] Cannot read redirect-records.json: {}", ex.what());
        }
    }
    return redirects_;
}

const aoc::abilities::ProjectilePathCatalog& DesignLibrary::projectile_paths(const std::filesystem::path& design) {
        if (!projectile_paths_loaded_) {
            projectile_paths_loaded_ = true;
            try {
                projectile_paths_ = aoc::abilities::ProjectilePathCatalog::load(
                    design / "projectile-trajectories.json");
                // And the projectile records' own numbers over them, read from
                // the design database rather than from a running client.
                projectile_paths_.adopt_records(
                    design / "projectile-records.json");
                spdlog::info("[Combat] Projectile paths loaded: {} montage variants, "
                             "{} read from the records", projectile_paths_.size(),
                             projectile_paths_.adopted());
            } catch (const std::exception& ex) {
                spdlog::warn("[Combat] Cannot read projectile-trajectories.json: {}", ex.what());
            }
        }
        return projectile_paths_;
}

const aoc::abilities::AbilityHitCatalog& DesignLibrary::ability_hits(const std::filesystem::path& design) {
        if (!ability_hits_loaded_) {
            ability_hits_loaded_ = true;
            try {
                ability_hits_ = aoc::abilities::AbilityHitCatalog::load(design / "ability-hits.json");
                ability_hits_.adopt_projectile_hits(design / "projectile-records.json");
                spdlog::info("[Combat] Ability keys loaded: {} abilities, {} of them naming a hit; {} projectiles"
                             " launched, with the hits each lands", ability_hits_.size(), ability_hits_.with_hits(),
                             ability_hits_.projectiles());
                if (ability_hits_.mistyped())
                    spdlog::warn("[Combat] ability-hits.json: {} entries left out for naming a record of the"
                                 " wrong table", ability_hits_.mistyped());
            } catch (const std::exception& ex) {
                spdlog::warn("[Combat] Cannot read ability-hits.json: {}", ex.what());
            }
        }
        return ability_hits_;
}

const aoc::abilities::DamageCatalog& DesignLibrary::damage_catalog(const std::filesystem::path& design) {
        if (!damage_catalog_loaded_) {
            damage_catalog_loaded_ = true;
            try {
                damage_catalog_ = aoc::abilities::DamageCatalog::load(
                    design / "ability-damage.json");
                const auto& magnitudes = effect_records(design);
                damage_catalog_.name_records_by_id([&](uint64_t id) { return magnitudes.magnitude_name(id); });
                spdlog::info("[Combat] Damage data loaded: {} abilities with a coefficient", damage_catalog_.size());
                // And the hits of the abilities that deal none -- a poison's
                // self buff, a cloak -- which the damage join never had.
                const auto added = damage_catalog_.add_ability_hits(design / "ability-hits.json");
                if (added) spdlog::info("[Combat] Ability hits loaded: {} hits the damage data did not name", added);
                else spdlog::warn("[Combat] No ability hits in {}: buffs an ability puts on through "
                                  "its own hit will not land", (design / "ability-hits.json").string());
            } catch (const std::exception& ex) {
                spdlog::warn("[Combat] Cannot read ability-damage.json: {}", ex.what());
            }
        }
        return damage_catalog_;
}

bool DesignLibrary::apply_design_overrides(const std::filesystem::path& design, const std::vector<aoc::live_rates::DesignOverride>& wanted,
                                           aoc::items::RewardTableCatalog* loot, aoc::stats::StatDesignData* stats) {
        // The three catalogs are loaded first, as any reader would; one that failed to load is empty and every row on it is skipped.
        ability_catalog(design);
        effect_records(design);
        damage_catalog(design);
        const auto done = design_overrides_.apply(wanted, ability_catalog_, damage_catalog_, effect_records_, loot, stats);
        spdlog::info("[DesignOverrides] {} rows read: {} applied, {} restored, {} skipped; {} in effect; {} gather_band row(s) handed to the spawn service",
                     wanted.size(), done.applied, done.restored, done.skipped, design_overrides_.active(), done.bands);
        return done.applied + done.restored > 0;
}

const aoc::abilities::TargetingCatalog& DesignLibrary::targeting_catalog(const std::filesystem::path& design) {
        if (!targeting_catalog_loaded_) {
            targeting_catalog_loaded_ = true;
            try {
                targeting_catalog_ = aoc::abilities::TargetingCatalog::load(
                    design / "ability-targeting.json");
                // And the hurt-box shapes read from the design database, which
                // supersede the flattened one that export carries.
                targeting_catalog_.adopt_volumes(
                    design / "targeting-volumes.json");
                targeting_catalog_.adopt_aim(
                    design / "ability-aim.json");
                spdlog::info("[Combat] Targeting data loaded: {} abilities, {} with read volumes, "
                             "{} sweeping a gathering record over the first one listed",
                             targeting_catalog_.size(), targeting_catalog_.shaped(),
                             targeting_catalog_.regathered());
                if (!targeting_catalog_.roles_read())
                    spdlog::warn("[Combat] effect-records.json or lingering-zones.json is missing beside "
                                 "targeting-volumes.json: every ability sweeps its first-listed record");
            } catch (const std::exception& ex) {
                spdlog::warn("[Combat] Cannot read ability-targeting.json: {}", ex.what());
            }
        }
        return targeting_catalog_;
}

const aoc::abilities::TimingCatalog& DesignLibrary::timing_catalog(const std::filesystem::path& design) {
        if (!timing_catalog_loaded_) {
            timing_catalog_loaded_ = true;
            try {
                // The containers are the base now, not the filler. They hold
                // every montage rather than the ones a session happened to
                // load -- 1993 abilities against 314 -- and, since the reader
                // learned to tell a point notify from a state, they are the
                // only one of the two that is right about *when* a hit lands:
                // the client-memory export collects hits by a name both
                // classes answer to, so its `hit_times` hold window starts
                // and miss impacts. `Mage_Blizzard` read one hit 14 ms into a
                // seven-second channel there and reads its four real ones
                // here (docs/attack-impact-research-2026-09-14.md).
                const auto containers = design / "ability-gates.json";
                if (std::filesystem::exists(containers))
                    timing_catalog_ = aoc::abilities::TimingCatalog::load(containers);
                const auto read = timing_catalog_.size();
                // The containers read the notify objects too, so a hit's
                // key -- which record a landing names -- comes with its
                // time for every montage on disk. The client-memory export
                // still knows what the containers do not: a projectile's
                // key on a spawn or a launch. It hands those over where the
                // two agree on the time, and fills any ability the
                // containers have no montage for.
                const auto client = aoc::abilities::TimingCatalog::load(
                    design / "ability-timing.json");
                const auto keys = timing_catalog_.adopt_keys_from(client);
                const auto added = timing_catalog_.fill_from(client);
                // And a projectile's speed from the records, for the
                // abilities neither export gives one: without a speed a
                // launch lands at once, which is not "unknown" to the
                // arrival, it is instant (docs/open-defects.md).
                auto speeds = timing_catalog_.adopt_speeds_from(projectile_paths(design));
                // And from the records for everything neither export saw:
                // the ability's `ProjectilesIds` joined with CacheDB's own
                // speeds (design generator).
                speeds += timing_catalog_.adopt_speeds(design / "projectile-speeds.json");
                spdlog::info("[Combat] Timing data loaded: {} abilities with an animation"
                             " ({} from the containers, {} only the client had, {} keys adopted,"
                             " {} speeds from the records)",
                             timing_catalog_.size(), read, added, keys, speeds);
            } catch (const std::exception& ex) {
                spdlog::warn("[Combat] Cannot read the ability timing data: {}", ex.what());
            }
        }
        return timing_catalog_;
}

const aoc::world::AlignmentCatalog& DesignLibrary::alignment_catalog(const std::filesystem::path& design) {
        if (!alignment_catalog_loaded_) {
            alignment_catalog_loaded_ = true;
            try {
                alignment_catalog_ = aoc::world::AlignmentCatalog::load(
                    design / "character-alignments.json");
                // A file that is not there loads as an empty catalog rather
                // than a throw, and an empty one is not quiet: the player is
                // sent no alignment, and every mob is drawn friendly and
                // cannot be attacked.
                if (alignment_catalog_.size() == 0)
                    spdlog::warn("[Alignment] No starting alignments in {}: every mob will be friendly",
                                 (design / "character-alignments.json").string());
                else
                    spdlog::info("[Alignment] Design data loaded: {} classes with starting alignments",
                                 alignment_catalog_.size());
            } catch (const std::exception& ex) {
                spdlog::warn("[Alignment] Starting alignments not loaded: {}", ex.what());
            }
        }
        return alignment_catalog_;
}

const aoc::world::RelationshipCatalog& DesignLibrary::relationship_catalog(const std::filesystem::path& design) {
        if (!relationship_catalog_loaded_) {
            relationship_catalog_loaded_ = true;
            try {
                relationship_catalog_ = aoc::world::RelationshipCatalog::load(
                    design / "character-relationships.json");
                relationship_catalog_.set_context_walk(relationship_context_walk_);
                spdlog::info("[Alignment] Relationships loaded: {} relationships between {} alignments, {} "
                             "alignment contexts ({})",
                             relationship_catalog_.relationships(), relationship_catalog_.alignments(),
                             relationship_catalog_.contexts(),
                             relationship_context_walk_ ? "each walked first" : "not walked: container order");
            } catch (const std::exception& ex) {
                spdlog::warn("[Alignment] Relationships not loaded: {}", ex.what());
            }
        }
        return relationship_catalog_;
}

const aoc::abilities::AbilityEffectCatalog& DesignLibrary::ability_effect_catalog(const std::filesystem::path& design) {
        if (!ability_effect_catalog_loaded_) {
            ability_effect_catalog_loaded_ = true;
            try {
                ability_effect_catalog_ = aoc::abilities::AbilityEffectCatalog::load(
                    design / "ability-effects.json");
                spdlog::info("[Abilities] Effect data loaded: {} abilities with effects", ability_effect_catalog_.size());
            } catch (const std::exception& ex) {
                spdlog::warn("[Abilities] Effect data not loaded: {}", ex.what());
            }
        }
        return ability_effect_catalog_;
}

const aoc::abilities::AbilityCatalog& DesignLibrary::ability_catalog(const std::filesystem::path& design) {
        if (!ability_catalog_loaded_) {
            ability_catalog_loaded_ = true;
            bool definitions_loaded = false;
            try {
                ability_catalog_ = aoc::abilities::AbilityCatalog::load(
                    design / "ability-definitions.json",
                    aoc::util::resolve_config_file("design-corrections.json", design.parent_path() / "config"));
                spdlog::info("[Abilities] Design data loaded: {} ability records", ability_catalog_.size());
                definitions_loaded = true;
            } catch (const std::exception& ex) {
                spdlog::warn("[Abilities] Cannot read ability-definitions.json: {}", ex.what());
            }
            // And which General actives retail's own grant table names
            // (design generator), so a character is no
            // longer given all eleven of them (docs/abilities.md, "Why
            // every jump said 'Can't use right now'"). Its own try/catch: a
            // malformed grants file must not be blamed on
            // ability-definitions.json, which may have loaded fine.
            if (definitions_loaded) {
                try {
                    const auto granted = ability_catalog_.adopt_grants(design / "ability-grants.json");
                    if (ability_catalog_.grants_read())
                        // `granted` is every id the table names or always
                        // grants, not what a character ends up with: only the
                        // ones of the `General` class reach `KnownAbilities`
                        // (`AbilityLoadout::shared_abilities`); the table's
                        // emotes and pet stances name no loadout source yet.
                        spdlog::info("[Abilities] Ability grants loaded: {} ids named by the grant table "
                                     "and the always-granted list; only the General class's own reach a "
                                     "character", granted);
                    else
                        spdlog::warn("[Abilities] ability-grants.json not read: every General active is sent, "
                                     "as before");
                } catch (const std::exception& ex) {
                    spdlog::warn("[Abilities] Cannot read ability-grants.json: {}", ex.what());
                }
                // And who may cancel a running use, and where a cast is
                // consumed (design generator; docs/abilities.md,
                // "Cancelling a cast"). Its own try/catch for the same reason.
                try {
                    const auto adopted = ability_catalog_.adopt_cancels(design / "ability-cancels.json");
                    const auto combo_windows =
                        ability_catalog_.adopt_weapon_combo_windows(design / "weapon-combo-anim-cancel.json");
                    if (combo_windows)
                        spdlog::info("[Abilities] Weapon-combo AnimCancel windows loaded: {} combos", combo_windows);
                    if (ability_catalog_.cancels_read())
                        spdlog::info("[Abilities] Cancel rules loaded: {} records cancel, resist a cancel or "
                                     "consume their use late", adopted);
                    else
                        spdlog::warn("[Abilities] ability-cancels.json not read: no use cancels another, and "
                                     "every use is consumed at its trigger");
                } catch (const std::exception& ex) {
                    spdlog::warn("[Abilities] Cannot read ability-cancels.json: {}", ex.what());
                }
                // Primary montage slot group per ability (design generator,
                // CL439850 UAnimMontage::GetGroupName protocol-ref) for CanUseAbility
                // montage-group isolation (EmoteGroup / SongGroup / DefaultGroup).
                try {
                    const auto grouped = ability_catalog_.adopt_montage_groups(
                        design / aoc::abilities::AbilityMontageGroupCatalog::kFile);
                    if (grouped)
                        spdlog::info("[Abilities] Montage groups adopted: {} abilities", grouped);
                    else
                        spdlog::warn("[Abilities] {} not read: montage-group isolation falls back to same-group",
                                     aoc::abilities::AbilityMontageGroupCatalog::kFile);
                } catch (const std::exception& ex) {
                    spdlog::warn("[Abilities] Cannot read {}: {}",
                                 aoc::abilities::AbilityMontageGroupCatalog::kFile, ex.what());
                }
            }
        }
        return ability_catalog_;
}

const aoc::abilities::WeaponAttackCatalog& DesignLibrary::weapon_attack_catalog(const std::filesystem::path& design) {
        if (!weapon_attack_catalog_loaded_) {
            weapon_attack_catalog_loaded_ = true;
            try {
                weapon_attack_catalog_ = aoc::abilities::WeaponAttackCatalog::load(
                    design / "weapon-attack-abilities.json");
                // Missing reads as empty, and empty means a character holds
                // its daggers and cannot swing them -- the state every login
                // was in while the file sat in docs/re/.
                if (weapon_attack_catalog_.size() == 0)
                    spdlog::warn("[Abilities] No weapon attacks in {}: no weapon will swing",
                                 (design / "weapon-attack-abilities.json").string());
                else
                    spdlog::info("[Abilities] Weapon attacks loaded: {} items with a basic attack",
                                 weapon_attack_catalog_.size());
            } catch (const std::exception& ex) {
                spdlog::warn("[Abilities] Weapon attacks not loaded: {}", ex.what());
            }
        }
        return weapon_attack_catalog_;
}

const aoc::world::HuntingInteractionCatalog& DesignLibrary::hunting_interactions(const std::filesystem::path& design) {
        if (!hunting_interactions_loaded_) {
            hunting_interactions_loaded_ = true;
            try {
                hunting_interactions_ = aoc::world::HuntingInteractionCatalog::load(
                    design / "hunting-interactions.json");
                spdlog::info("[Hunting] Design data loaded: {} archetypes with carcass interaction ids",
                             hunting_interactions_.size());
            } catch (const std::exception& ex) {
                spdlog::warn("[Hunting] Cannot read hunting-interactions.json: {}", ex.what());
            }
        }
        return hunting_interactions_;
}

const aoc::world::PopulationSnappingCatalog& DesignLibrary::population_snapping(const std::filesystem::path& design) {
    if (!population_snapping_loaded_) {
        population_snapping_loaded_ = true;
        try {
            population_snapping_ = aoc::world::PopulationSnappingCatalog::load(design / "population-snapping.json");
            spdlog::info("[Population] {} instances that do not snap to the ground", population_snapping_.size());
        } catch (const std::exception& ex) {
            spdlog::warn("[Population] Cannot read population-snapping.json: {}; every placement snaps", ex.what());
        }
    }
    return population_snapping_;
}

const aoc::world::MountCatalog& DesignLibrary::mount_catalog(const std::filesystem::path& design) {
    if (!mount_catalog_loaded_) {
        mount_catalog_loaded_ = true;
        try {
            mount_catalog_ = aoc::world::MountCatalog::load(design / "mount-classes.json");
            // Missing reads as empty, and then no mount can spawn. The
            // second count is the one a summon is refused by: a mount
            // whose Blueprint is not in the installed client is never
            // handed to it (world/mount_catalog.h, `in_client`).
            if (mount_catalog_.size() == 0)
                spdlog::warn("[Mount] No mount classes in {}",
                             (design / "mount-classes.json").string());
            else
                spdlog::info("[Mount] Design data loaded: {} mounts with an actor class, {} of them in the installed client",
                             mount_catalog_.size(), mount_catalog_.in_client());
        } catch (const std::exception& ex) {
            spdlog::warn("[Mount] Mount classes not loaded: {}", ex.what());
        }
        // What a worn mount cosmetic dresses a summoned mount as
        // (world/mount_catalog.h, `dress_mount`). Missing, every mount
        // summons plain, as it did before.
        try {
            mount_catalog_.load_cosmetics(design / "mount-cosmetics.json");
            if (mount_catalog_.cosmetics().empty())
                spdlog::warn("[Mount] No mount cosmetics in {}; every mount summons plain",
                             (design / "mount-cosmetics.json").string());
            else
                spdlog::info("[Mount] Mount cosmetics loaded: {}, and {} classes only a cosmetic names",
                             mount_catalog_.cosmetics().size(), mount_catalog_.cosmetic_classes().size());
        } catch (const std::exception& ex) {
            spdlog::warn("[Mount] Mount cosmetics not loaded: {}", ex.what());
        }
    }
    return mount_catalog_;
}

const aoc::world::CityNodeCatalog& DesignLibrary::city_nodes(const std::filesystem::path& design) {
        if (!city_node_catalog_loaded_) {
            city_node_catalog_loaded_ = true;
            try {
                city_node_catalog_ = aoc::world::CityNodeCatalog::load(design / "city-nodes.json");
                spdlog::info("[Nodes] Design data loaded: {} city nodes", city_node_catalog_.size());
            } catch (const std::exception& ex) {
                spdlog::warn("[Nodes] City nodes not loaded: {}", ex.what());
            }
        }
        return city_node_catalog_;
}

const aoc::world::NodeLayoutCatalog& DesignLibrary::node_layouts(const std::filesystem::path& design) {
        if (!node_layout_catalog_loaded_) {
            node_layout_catalog_loaded_ = true;
            try {
                node_layout_catalog_ = aoc::world::NodeLayoutCatalog::load(design);
                spdlog::info("[Nodes] Node layout design data loaded");
            } catch (const std::exception& ex) {
                spdlog::warn("[Nodes] Node layout design data not loaded: {}", ex.what());
            }
        }
        return node_layout_catalog_;
}

const aoc::world::CraftingRecipeCatalog& DesignLibrary::crafting_recipes(const std::filesystem::path& design) {
    using aoc::client_mod::RecipeCostPatches;
    if (!crafting_recipes_loaded_) {
        crafting_recipes_loaded_ = true;
        try {
            crafting_recipes_ = aoc::world::CraftingRecipeCatalog::load((design / "crafting-recipes.json").string());
            spdlog::info("[Crafting] Design data loaded: {} recipes", crafting_recipes_.size());
        } catch (const std::exception& ex) {
            spdlog::warn("[Crafting] Cannot read crafting-recipes.json: {}", ex.what());
            return crafting_recipes_;
        }
        // Apply server-owned null-item general cost patches atomically right after loading crafting-recipes.json so
        // StationCraft and `rcosts:` always reflect the exact same applied set (or strict retail on absence/error).
        const auto patch_path = recipe_cost_patches_path_.empty()
                                    ? aoc::util::resolve_config_file(RecipeCostPatches::kFile)
                                    : recipe_cost_patches_path_;
        try {
            std::optional<std::set<uint64_t>> known_items;
            const auto has_item = [&](uint64_t item_id) -> bool {
                if (!known_items) {
                    known_items.emplace();
                    const auto items_path = design / "item-definitions.json";
                    std::ifstream items_file(items_path);
                    if (!items_file) throw std::runtime_error("cannot open " + items_path.string());
                    const auto document = nlohmann::json::parse(items_file);
                    const auto items_it = document.find("items");
                    if (items_it == document.end() || !items_it->is_array()) {
                        throw std::runtime_error("item-definitions.json: missing \"items\" list");
                    }
                    for (const auto& entry : *items_it) {
                        const auto id_it = entry.find("item_id");
                        if (id_it != entry.end() && id_it->is_string()) {
                            known_items->insert(std::stoull(id_it->get_ref<const std::string&>(), nullptr, 16));
                        }
                    }
                }
                return known_items->contains(item_id);
            };
            auto loaded = RecipeCostPatches::load(patch_path, has_item);
            if (!loaded.empty()) {
                std::vector<aoc::world::GeneralCostPatch> general_patches;
                general_patches.reserve(loaded.patches().size());
                for (const auto& p : loaded.patches()) {
                    general_patches.push_back({p.name, p.recipe_id, p.general_slot, p.item_id, p.quantity});
                }
                const size_t applied = crafting_recipes_.apply_general_cost_patches(general_patches);
                recipe_cost_patches_ = std::move(loaded);
                std::string summary;
                for (const auto& p : recipe_cost_patches_.patches()) {
                    summary += (summary.empty() ? "" : ", ") + p.name + " slot " + std::to_string(p.general_slot);
                }
                spdlog::info("[Crafting] {}: applied {} recipe cost patch(es) ({})", RecipeCostPatches::kFile, applied, summary);
            }
        } catch (const std::exception& ex) {
            recipe_cost_patches_ = {};
            spdlog::warn("[Crafting] {}: not applied ({}); strict retail recipe costs stay active and rcosts:0 0 is sent",
                         RecipeCostPatches::kFile, ex.what());
        }
    }
    return crafting_recipes_;
}

const aoc::client_mod::RecipeCostPatches& DesignLibrary::recipe_cost_patches(const std::filesystem::path& design) {
    (void)crafting_recipes(design);
    return recipe_cost_patches_;
}

const aoc::world::StationQueueSizes& DesignLibrary::station_queue_sizes(const std::filesystem::path& design) {
    if (!station_queue_sizes_loaded_) {
        station_queue_sizes_loaded_ = true;
        try {
            station_queue_sizes_ = aoc::world::StationQueueSizes::load((design / "crafting-station-defs.json").string());
            spdlog::info("[Crafting] Station queue sizes loaded: {} definitions", station_queue_sizes_.size());
        } catch (const std::exception& ex) {
            spdlog::warn("[Crafting] Cannot read crafting-station-defs.json, plot processing queues are not capped: {}", ex.what());
        }
    }
    return station_queue_sizes_;
}

const aoc::world::PlotPopulationCatalog& DesignLibrary::plot_populations(const std::filesystem::path& design) {
    if (!plot_population_catalog_loaded_) {
        plot_population_catalog_loaded_ = true;
        try {
            plot_population_catalog_ = aoc::world::PlotPopulationCatalog::load(design);
            // A server choice beyond the client data (docs/marketplace.md): the Marketplace Manager stands at City and
            // Metropolis too, at his Town spot. Here, after the load and before anything composes a spawn.
            if (aoc::marketplace::lend_manager(plot_population_catalog_))
                spdlog::info("[Nodes] The Marketplace Manager stands at City and Metropolis (a server choice, not retail's data)");
        } catch (const std::exception& ex) {
            spdlog::warn("[Nodes] Plot population design data not loaded: {}", ex.what());
        }
    }
    return plot_population_catalog_;
}

const aoc::freeholds::FreeholdEstateCatalog& DesignLibrary::freehold_estates(const std::filesystem::path& design) {
    if (!freehold_estate_catalog_loaded_) {
        freehold_estate_catalog_loaded_ = true;
        try {
            freehold_estate_catalog_ =
                aoc::freeholds::FreeholdEstateCatalog::load(design / aoc::freeholds::FreeholdEstateCatalog::kFile);
            size_t suppressed = 0;
            if (!aoc::config::dev_settings::flag("AOC_FREEHOLD_HARBINGER_EXCLUSION_OFF")) {
                suppressed = freehold_estate_catalog_.clear_placements_in_harbinger_zones(design);
            }
            if (suppressed > 0) {
                spdlog::info("[Freeholds] Design data loaded: {} estates ({} placement(s) suppressed in Harbinger corrupted zones)",
                             freehold_estate_catalog_.size(), suppressed);
            } else {
                spdlog::info("[Freeholds] Design data loaded: {} estates", freehold_estate_catalog_.size());
            }
        } catch (const std::exception& ex) {
            spdlog::warn("[Freeholds] Freehold estates not loaded: {}", ex.what());
        }
    }
    return freehold_estate_catalog_;
}

const aoc::freeholds::FreeholdPlantCatalog& DesignLibrary::freehold_plantables(const std::filesystem::path& design) {
    if (!freehold_plant_catalog_loaded_) {
        freehold_plant_catalog_loaded_ = true;
        try {
            freehold_plant_catalog_ =
                aoc::freeholds::FreeholdPlantCatalog::load(design / aoc::freeholds::FreeholdPlantCatalog::kFile);
            spdlog::info("[Freeholds] Design data loaded: {} plantables", freehold_plant_catalog_.size());
        } catch (const std::exception& ex) {
            spdlog::warn("[Freeholds] Freehold plantables not loaded: {}", ex.what());
        }
    }
    return freehold_plant_catalog_;
}

const aoc::client_mod::ListAdditions& DesignLibrary::list_additions(const std::filesystem::path& design) {
    using aoc::client_mod::ListAdditions;
    if (list_additions_loaded_) return list_additions_;
    list_additions_loaded_ = true;
    try {
        const auto& recipes = crafting_recipes(design);
        const auto& vendors = vendor_catalog(design);
        list_additions_ = ListAdditions::load(
            design / ListAdditions::kFile, [&](uint64_t recipe) { return recipes.find(recipe) != nullptr; },
            [&](uint64_t inventory, size_t index) -> std::optional<uint64_t> {
                for (const auto& vendor : vendors.vendor_defs())
                    for (const auto& held : vendor.inventories)
                        if (held.id == inventory) {
                            if (index >= held.listings.size()) return std::nullopt;
                            return held.listings[index].item;
                        }
                return std::nullopt;
            });
    } catch (const std::exception& ex) {
        // ListAdditions' reason names its file, and the record at fault when there is one (list_additions.h). The set stays the empty one.
        spdlog::warn("[ClientMod] {}; the mod is sent nothing (lists:0 0)", ex.what());
        return list_additions_;
    }
    for (const auto& dropped : list_additions_.dropped())
        spdlog::warn("[ClientMod] {}: {} adds recipe {:#x}, which the server does not serve; it is left out", ListAdditions::kFile, dropped.record, dropped.recipe);
    std::string summary;  // "Farming_T1 6+18, ...": each list's retail count and what is added to it
    for (const auto& record : list_additions_.records())
        summary += (summary.empty() ? "" : ", ") + record.name + " " + std::to_string(record.base) + "+" + std::to_string(record.ids.size());
    if (summary.empty()) {
        spdlog::info("[ClientMod] {}: nothing to add; the mod is answered lists:0 0", ListAdditions::kFile);
    } else {
        spdlog::info("[ClientMod] {}: {} lists to add to ({})", ListAdditions::kFile, list_additions_.records().size(), summary);
    }
    return list_additions_;
}

const aoc::world::PetCatalog& DesignLibrary::pet_catalog(const std::filesystem::path& design) {
    if (!pet_catalog_loaded_) {
        pet_catalog_loaded_ = true;
        try {
            pet_catalog_ = aoc::world::PetCatalog::load(design / "pet-classes.json");
            if (pet_catalog_.size() == 0)
                spdlog::warn("[Pet] No pet classes in {}", (design / "pet-classes.json").string());
            else
                spdlog::info("[Pet] Design data loaded: {} pets with an actor class", pet_catalog_.size());
        } catch (const std::exception& ex) {
            spdlog::warn("[Pet] Pet classes not loaded: {}", ex.what());
        }
    }
    return pet_catalog_;
}

const aoc::world::TradeCatalog& DesignLibrary::trade_catalog(const std::filesystem::path& design) {
    if (!trade_catalog_loaded_) {
        trade_catalog_loaded_ = true;
        try {
            trade_catalog_ = aoc::world::TradeCatalog::load(design / "trade-routes.json");
            if (trade_catalog_.empty())
                spdlog::warn("[Trade] No trade routes in {}; the traders open no store",
                             (design / "trade-routes.json").string());
            else
                spdlog::info("[Trade] Design data loaded: {} outposts, the {} with {} inputs",
                             trade_catalog_.outposts().size(), trade_catalog_.vendor().display_name,
                             trade_catalog_.vendor().inputs.size());
        } catch (const std::exception& ex) {
            spdlog::warn("[Trade] Trade routes not loaded: {}", ex.what());
        }
    }
    return trade_catalog_;
}

const aoc::commodity_crates::CommodityCrateCatalog& DesignLibrary::commodity_crates(
    const std::filesystem::path& design) {
    if (!commodity_crate_catalog_loaded_) {
        commodity_crate_catalog_loaded_ = true;
        try {
            commodity_crate_catalog_ = aoc::commodity_crates::CommodityCrateCatalog::load(design / "commodity-crates.json");
            spdlog::info("[Trade] Design data loaded: {} commodity crate categories", commodity_crate_catalog_.categories().size());
        } catch (const std::exception& ex) {
            spdlog::warn("[Trade] Commodity crates not loaded: {}", ex.what());
        }
    }
    return commodity_crate_catalog_;
}

const aoc::world::DialogueCatalog& DesignLibrary::dialogue_catalog(const std::filesystem::path& design) {
    if (!dialogue_catalog_loaded_) {
        dialogue_catalog_loaded_ = true;
        try {
            dialogue_catalog_ = aoc::world::DialogueCatalog::load(design / "dialogues.json");
            if (dialogue_catalog_.empty())
                spdlog::warn("[Dialogue] No dialogues in {}; G opens nothing",
                             (design / "dialogues.json").string());
            else
                spdlog::info("[Dialogue] Design data loaded: {} dialogues, {} nodes",
                             dialogue_catalog_.root_count(), dialogue_catalog_.node_count());
        } catch (const std::exception& ex) {
            spdlog::warn("[Dialogue] Dialogues not loaded: {}", ex.what());
        }
    }
    return dialogue_catalog_;
}

const aoc::players::EmoteCommands& DesignLibrary::emote_commands(const std::filesystem::path& design) {
    if (!emote_commands_loaded_) {
        emote_commands_loaded_ = true;
        try {
            emote_commands_ = aoc::players::EmoteCommands::load(design / "emotes.json");
            spdlog::info("[Emote] Design data loaded: {} emote words", emote_commands_.size());
        } catch (const std::exception& ex) {
            spdlog::warn("[Emote] Emote words not loaded, /wave and the rest play nothing: {}", ex.what());
        }
    }
    return emote_commands_;
}

const aoc::world::ActionTeleportCatalog& DesignLibrary::action_teleports(const std::filesystem::path& design) {
    if (!action_teleports_loaded_) {
        action_teleports_loaded_ = true;
        try {
            action_teleports_ = aoc::world::ActionTeleportCatalog::load(design / "action-teleports.json");
            if (action_teleports_.empty())
                spdlog::warn("[Teleport] No teleport action responses in {}; the Elevator Attendants' \"Ok.\" and F "
                             "move nobody", (design / "action-teleports.json").string());
            else
                spdlog::info("[Teleport] Design data loaded: {} teleport action responses, {} PlayerInteractionDefs "
                             "that end in one", action_teleports_.size(), action_teleports_.pid_count());
        } catch (const std::exception& ex) {
            spdlog::warn("[Teleport] Teleport action responses not loaded: {}", ex.what());
        }
    }
    return action_teleports_;
}

const aoc::world::StarterNpcCatalog& DesignLibrary::starter_npc_catalog(const std::filesystem::path& design) {
    if (!starter_npc_catalog_loaded_) {
        starter_npc_catalog_loaded_ = true;
        try {
            starter_npc_catalog_ = aoc::world::StarterNpcCatalog::load(design / "starter-npcs.json");
            if (starter_npc_catalog_.empty()) {
                spdlog::warn("[StarterNpc] No characters in {}; the starting areas stand nameless and mute",
                             (design / "starter-npcs.json").string());
            } else {
                size_t talking = 0;
                for (const auto& npc : starter_npc_catalog_.npcs())
                    if (npc.dialogue_root && starter_npc_catalog_.dialogue_input(npc)) ++talking;
                spdlog::info("[StarterNpc] Design data loaded: {} characters in {} places, {} with a dialogue "
                             "behind F", starter_npc_catalog_.size(), starter_npc_catalog_.places().size(),
                             talking);
            }
        } catch (const std::exception& ex) {
            spdlog::warn("[StarterNpc] Starting-area characters not loaded: {}", ex.what());
        }
        // A failed supplement must never erase or partially change the valid base catalog. merge validates and
        // publishes atomically; the once flag above covers both files, including a diagnosed missing supplement.
        const auto supplement = design / "node-layout-npcs.json";
        try {
            const auto before = starter_npc_catalog_.size();
            starter_npc_catalog_.merge(supplement);
            spdlog::info("[StarterNpc] Loaded {} supplemental node-layout characters ({} total)",
                         starter_npc_catalog_.size() - before, starter_npc_catalog_.size());
        } catch (const std::exception& ex) {
            spdlog::warn("[StarterNpc] Supplement {} not loaded; {} base characters retained: {}",
                         supplement.string(), starter_npc_catalog_.size(), ex.what());
        }
    }
    return starter_npc_catalog_;
}

const aoc::world::StoryQuestCatalog& DesignLibrary::story_quest_catalog(const std::filesystem::path& design) {
    if (!story_quest_catalog_loaded_) {
        story_quest_catalog_loaded_ = true;
        try {
            story_quest_catalog_ = aoc::world::StoryQuestCatalog::load(design / "story-quests.json");
            if (story_quest_catalog_.empty()) {
                spdlog::warn("[Quest] No story quests in {}; no zone grants one and no character offers one",
                             (design / "story-quests.json").string());
            } else {
                size_t playable = 0, objectives = 0;
                std::string reachable;
                for (const auto* quest : story_quest_catalog_.quests()) {
                    playable += quest->playable;
                    objectives += quest->objectives.size();
                    if (quest->reachable)
                        reachable += fmt::format("{}{}", reachable.empty() ? "" : ", ", quest->title);
                }
                std::string grants;
                for (const auto& g : story_quest_catalog_.grants())
                    grants += fmt::format("{}{} grants {}", grants.empty() ? "" : "; ", g.zoi_name,
                                          g.quests.size());
                spdlog::info("[Quest] Design data loaded: {} story quests ({} playable here), {} objectives, "
                             "{} reward tables; {}; a player comes to {}", story_quest_catalog_.size(), playable,
                             objectives, story_quest_catalog_.reward_tables().size(), grants,
                             reachable.empty() ? std::string("none") : reachable);
            }
        } catch (const std::exception& ex) {
            spdlog::warn("[Quest] Story quests not loaded: {}", ex.what());
        }
    }
    return story_quest_catalog_;
}

const aoc::world::StartingZoneCatalog& DesignLibrary::starting_zones(const std::filesystem::path& design) {
    if (!starting_zones_loaded_) {
        starting_zones_loaded_ = true;
        const auto path = design / "starting-zones.json";
        try {
            // `load` returns by value: a file that throws leaves the member empty.
            starting_zones_ = aoc::world::StartingZoneCatalog::load(path);
            if (starting_zones_.empty())
                spdlog::warn("[Position] {} is missing: every character begins at the configured spawn", path.string());
            for (const auto& z : starting_zones_.zones())
                spdlog::info("[Position] Starting area {} (\"{}\"): {} starts of {}", z.name, z.tag, z.starts.size(),
                             z.player_starts_name);
        } catch (const std::exception& ex) {
            spdlog::warn("[Position] {} could not be read ({}): every character begins at the configured spawn",
                         path.string(), ex.what());
        }
    }
    return starting_zones_;
}

const aoc::world::VendorCatalog& DesignLibrary::vendor_catalog(const std::filesystem::path& design) {
    if (!vendor_catalog_loaded_) {
        vendor_catalog_loaded_ = true;
        try {
            vendor_catalog_ = aoc::world::VendorCatalog::load(design / "vendors.json");
            // The harbours' stores (docs/harbours.md 4.1): design/harbours.json's
            // "vendor_catalog", in vendors.json's own shape, merged in. A broken
            // or missing harbours file leaves the starting areas' vendors as
            // they are.
            try {
                std::ifstream harbours(design / "harbours.json");
                if (harbours) {
                    const auto document = nlohmann::json::parse(harbours);
                    if (document.contains("vendor_catalog")) {
                        auto part = aoc::world::VendorCatalog::from_json(document.at("vendor_catalog"));
                        const auto added = part.vendors().size();
                        vendor_catalog_.merge(std::move(part));
                        spdlog::info("[Harbour] {} harbour vendors and their stores merged into the vendor catalog",
                                     added);
                    }
                }
            } catch (const std::exception& ex) {
                spdlog::warn("[Harbour] The harbours' stores in {} are not merged: {}",
                             (design / "harbours.json").string(), ex.what());
            }
            if (vendor_catalog_.empty()) {
                spdlog::warn("[Vendor] No vendors in {}; the reagent and equipment vendors open no store",
                             (design / "vendors.json").string());
            } else {
                size_t listings = 0;
                for (const auto& vd : vendor_catalog_.vendor_defs()) listings += vd.listing_count();
                spdlog::info("[Vendor] Design data loaded: {} places, {} vendors, {} ICDs, {} VendorDefs "
                             "({} listings), what {} items sell for",
                             vendor_catalog_.places().size(), vendor_catalog_.vendors().size(),
                             vendor_catalog_.icd_count(), vendor_catalog_.vendor_defs().size(), listings,
                             vendor_catalog_.sell_value_count());
            }
        } catch (const std::exception& ex) {
            spdlog::warn("[Vendor] Vendors not loaded: {}", ex.what());
        }
    }
    return vendor_catalog_;
}

const aoc::world::CraftingCatalog& DesignLibrary::crafting_catalog(const std::filesystem::path& design) {
    if (!crafting_catalog_loaded_) {
        crafting_catalog_loaded_ = true;
        try {
            crafting_catalog_ = aoc::world::CraftingCatalog::load(design / "crafting-stations.json");
            if (crafting_catalog_.empty())
                spdlog::warn("[Craft] No crafting stations in {}; only the crate trade's stand",
                             (design / "crafting-stations.json").string());
            else
                spdlog::info("[Craft] Design data loaded: {} places, {} station definitions, {} stations",
                             crafting_catalog_.places().size(), crafting_catalog_.definitions().size(),
                             crafting_catalog_.stations().size());
        } catch (const std::exception& ex) {
            spdlog::warn("[Craft] Crafting stations not loaded: {}", ex.what());
        }
    }
    return crafting_catalog_;
}

// playtest's crafting_recipes(), renamed: develop's crafting_recipes() reads
// develop's raw crafting-recipes.json for the plot stations.
const aoc::world::CraftingRecipes& DesignLibrary::crafting_station_recipes(const std::filesystem::path& design) {
    if (!crafting_station_recipes_loaded_) {
        crafting_station_recipes_loaded_ = true;
        try {
            crafting_station_recipes_ =
                aoc::world::CraftingRecipes::load(design / "crafting-station-recipes.json");
            if (crafting_station_recipes_.empty())
                spdlog::warn("[Craft] No recipes in {}; the starting areas' profession stations make nothing",
                             (design / "crafting-station-recipes.json").string());
            else
                spdlog::info("[Craft] Design data loaded: {} recipes of {} station definitions",
                             crafting_station_recipes_.recipes().size(), crafting_station_recipes_.stations().size());
        } catch (const std::exception& ex) {
            spdlog::warn("[Craft] Crafting station recipes not loaded: {}", ex.what());
        }
    }
    return crafting_station_recipes_;
}

const aoc::world::RecipeItemCatalog& DesignLibrary::recipe_items(const std::filesystem::path& design) {
    if (!recipe_items_loaded_) {
        recipe_items_loaded_ = true;
        try {
            recipe_items_ = aoc::world::RecipeItemCatalog::load((design / aoc::world::RecipeItemCatalog::kFile).string());
            if (recipe_items_.size() == 0)
                spdlog::warn("[Recipes] No recipe items in {}; a recipe item teaches nothing",
                             (design / aoc::world::RecipeItemCatalog::kFile).string());
            else
                spdlog::info("[Recipes] Design data loaded: {} recipe items", recipe_items_.size());
        } catch (const std::exception& ex) {
            spdlog::warn("[Recipes] Recipe items not loaded: {}", ex.what());
        }
    }
    return recipe_items_;
}

const aoc::world::DeconstructionCatalog& DesignLibrary::deconstruction(const std::filesystem::path& design) {
    if (!deconstruction_loaded_) {
        deconstruction_loaded_ = true;
        try {
            deconstruction_ =
                aoc::world::DeconstructionCatalog::load((design / aoc::world::DeconstructionCatalog::kFile).string());
            if (deconstruction_.kit_count() == 0)
                spdlog::warn("[Deconstruction] No kits in {}; a Deconstruction Kit takes nothing apart",
                             (design / aoc::world::DeconstructionCatalog::kFile).string());
            else
                spdlog::info("[Deconstruction] Design data loaded: {} kits, {} deconstructable items, {} bonus tables",
                             deconstruction_.kit_count(), deconstruction_.item_count(), deconstruction_.tables().size());
        } catch (const std::exception& ex) {
            spdlog::warn("[Deconstruction] Deconstruction data not loaded: {}", ex.what());
        }
    }
    return deconstruction_;
}

const aoc::world::CommissionCatalog& DesignLibrary::commission_catalog(const std::filesystem::path& design) {
    if (!commission_catalog_loaded_) {
        commission_catalog_loaded_ = true;
        try {
            commission_catalog_ = aoc::world::CommissionCatalog::load(design / "commissions.json");
            if (commission_catalog_.empty())
                spdlog::warn("[Commission] No commission boards in {}; none stands",
                             (design / "commissions.json").string());
            else
                spdlog::info("[Commission] Design data loaded: {} boards, {} turn-in boxes, {} commissions",
                             commission_catalog_.boards().size(), commission_catalog_.boxes().size(),
                             commission_catalog_.commissions().size());
        } catch (const std::exception& ex) {
            spdlog::warn("[Commission] Commission boards not loaded: {}", ex.what());
        }
    }
    return commission_catalog_;
}

}  // namespace aoc::net
