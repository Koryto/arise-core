// Out-of-line GameServer members split from mob_loot.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "items/creature_gear_gate.h"
#include "world/party_quest_loot.h"
#include "world/corpse_reach.h"


// The corpse lifecycle (docs/mob-drops.md "How long it stays";
// `aoc::world::CorpseTimes`, world/population_slots.h): APOCConstantsBP's
// GameConstants -- [153] 4 s after the loot is emptied, [184] public at 60 s,
// [185] destroyed at 120 s, and a boss's [154] 20 s, [192] 120 s, [193]
// 240 s -- and ABaseCharacter's DeathLifespan, 15 s, for a corpse with no
// loot. The captures agree where they reach: taken away 3974-4030 ms after
// its last item went, 15.0 s after a death that dropped nothing, public at
// 60.045 s; the longest window, 95 s, never saw unlooted loot go.
aoc::world::CorpseTimes GameServer::corpse_times(const MobCorpse& corpse) const {
    return corpse.boss && creature_ai().respawn.boss_corpse_times ? aoc::world::CorpseTimes::for_boss()
                                                                    : aoc::world::CorpseTimes{};
}

/// A take is for a corpse within reach: the container id alone names any corpse in the world (docs/anticheat.md, "Reach"). Retail answers a
/// take with PLAYER_TOO_FAR and has no "not open" answer (ELootTransactionResponseType, protocol notes), and the
/// window is a courtesy (world/corpse_reach.h): this server keeps one corpse window per connection, so a second corpse's F, the last
/// item's take or a close racing a take on the wire forgot a window the client still had, and 58 of 250 accounts a week (live,
/// 2026-11-08 to 15) had takes refused that way. The fisher whose catch it is keeps the reach from anywhere the corpse says
/// (`killer_reaches_anywhere`); a landed fish's crate is public after 60 s, and from then on anyone within reach may take it. Off with
/// reach.enabled. True: refused and reported. Used by the creature corpses (below) and the sport fish's (sport_fishing.inl).
bool GameServer::corpse_take_refused(const ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                         const MobCorpse& corpse) {
    if (!anticheat_tuning_.reach.enabled) return false;
    if (aoc::world::corpse_in_reach(corpse_distance(cs, npc_combat().find(corpse.actor)), kCorpseReachCm,
                                    corpse.killer_id == state.identity.id, corpse.killer_reaches_anywhere))
        return false;
    aoc::anticheat::report(aoc::anticheat::Kind::reach, client_key,
                           fmt::format("takes from {}'s corpse {:#x} from out of reach", corpse.creature, corpse.actor));
    return true;
}

/// How far (horizontally, cm) the player stands from a corpse's body; infinity when either place is not known.
double GameServer::corpse_distance(const ClientState& cs, const aoc::world::NpcCombatant* npc) {
    if (!npc || !cs.position_current) return std::numeric_limits<double>::infinity();
    return std::hypot(npc->x - (*cs.position_current)[0], npc->y - (*cs.position_current)[1]);
}

// ClientReceiveLootStoragePayload (224), the loot window, is loot_piles.inl's
// kClientReceiveLootStoragePayload, read off net/rpc/net_function_table.inc.

/// design/creature-loot.json and design/creature-zones.json, read once (the
/// first spawn asks). Without the first, creatures drop nothing; without the
/// second, every creature is in no zone and rolls only its own tables.
const aoc::items::CreatureLootCatalog& GameServer::creature_loot() {
    std::call_once(creature_loot_once_, [this] {
        const auto path = config_.design_directory / "creature-loot.json";
        try {
            std::ifstream in(path);
            if (!in) {
                spdlog::warn("[Loot] {} is missing: creatures drop nothing", path.string());
                return;
            }
            creature_loot_ = aoc::items::CreatureLootCatalog::from_json(nlohmann::json::parse(in));
            spdlog::info("[Loot] {} creature classes, {} reward tables, {} ZOIs and {} POIs read from {}",
                         creature_loot_.class_count(), creature_loot_.tables().size(), creature_loot_.zoi_count(),
                         creature_loot_.poi_count(), path.string());
            design_catalogs();   // loads disabled_creature_loot_tables_ and linked_creature_loot_tables_ with them
            if (!disabled_creature_loot_tables_.empty())
                spdlog::info("[Loot] {} creature loot table(s) off by tuning (deviates from retail)",
                             creature_loot_.disable_tables(disabled_creature_loot_tables_));
            if (!custom_creature_loot_tables_.empty()) {
                const auto added = creature_loot_.add_custom_tables(custom_creature_loot_tables_);
                spdlog::info("[Loot] {} custom creature loot table(s) added by tuning (deviates from retail)", added);
                if (added != custom_creature_loot_tables_.size())
                    spdlog::warn("[Loot] {} custom loot table(s) did not take (duplicate ID or invalid JSON)",
                                 custom_creature_loot_tables_.size() - added);
            }
            if (!pruned_empty_reward_tables_.empty()) {
                const auto pruned = creature_loot_.prune_empty_rewards(pruned_empty_reward_tables_);
                spdlog::info("[Loot] {} broken retail loot table(s) pruned of empty slots by tuning", pruned);
                if (pruned != pruned_empty_reward_tables_.size())
                    spdlog::warn("[Loot] {} pruned loot table(s) did not take (missing or mismatched weights in {})",
                                 pruned_empty_reward_tables_.size() - pruned, path.string());
            }
            if (!replaced_creature_loot_subtables_.empty()) {
                const auto replaced = creature_loot_.replace_subtables(replaced_creature_loot_subtables_);
                spdlog::info("[Loot] {} creature loot subtable link(s) replaced by tuning (deviates from retail)", replaced);
                if (replaced != replaced_creature_loot_subtables_.size())
                    spdlog::warn("[Loot] {} subtable replacement(s) did not take (table or target missing in {})",
                                 replaced_creature_loot_subtables_.size() - replaced, path.string());
            }
            if (!appended_creature_loot_items_.empty()) {
                const auto appended = creature_loot_.append_items(appended_creature_loot_items_);
                spdlog::info("[Loot] {} missing retail loot item(s) appended by tuning (deviates from retail)", appended);
                if (appended != appended_creature_loot_items_.size())
                    spdlog::warn("[Loot] {} appended loot item(s) did not take (table, container, or variation missing in {})",
                                 appended_creature_loot_items_.size() - appended, path.string());
            }
            if (!linked_creature_loot_tables_.empty()) {
                const auto linked = creature_loot_.link_tables(linked_creature_loot_tables_);
                spdlog::info("[Loot] {} creature loot table(s) linked by tuning (deviates from retail)", linked);
                if (linked != linked_creature_loot_tables_.size())
                    spdlog::warn("[Loot] {} linked loot table(s) did not take (table, class, or variation not in {}): not rolled",
                                 linked_creature_loot_tables_.size() - linked, path.string());
            }
        } catch (const std::exception& ex) {
            spdlog::error("[Loot] {} could not be read: {}", path.string(), ex.what());
            return;
        }
        const auto zones = config_.design_directory / "creature-zones.json";
        try {
            std::ifstream in(zones);
            if (!in) {
                spdlog::warn("[Loot] {} is missing: no creature rolls a zone's tables", zones.string());
                return;
            }
            creature_loot_.read_zone_maps(nlohmann::json::parse(in));
            spdlog::info("[Loot] The ZOI and POI area maps read from {}", zones.string());
        } catch (const std::exception& ex) {
            spdlog::error("[Loot] {} could not be read: {}; no creature rolls a zone's tables", zones.string(),
                          ex.what());
        }
    });
    return creature_loot_;
}

const aoc::items::CreatureLootCatalog& GameServer::rolled_creature_loot() {
    const auto& retail = creature_loot();
    return creature_loot_overridden_ ? *creature_loot_overridden_ : retail;
}

std::pair<aoc::items::RewardTableCatalog*, aoc::stats::StatDesignData*> GameServer::loot_override_copies(
    const std::vector<aoc::live_rates::DesignOverride>& wanted) {
    const auto holds = [&](std::string_view a, std::string_view b = {}) {
        return std::any_of(wanted.begin(), wanted.end(), [&](const auto& row) { return row.catalog == a || row.catalog == b; });
    };
    if (!creature_loot_overridden_ && holds("loot") && !creature_loot().empty()) creature_loot_overridden_ = creature_loot();
    if (!loot_stat_design_ && holds("curve", "equation")) {
        ensure_stat_design();
        if (stat_design_) loot_stat_design_ = *stat_design_;
    }
    return {creature_loot_overridden_ ? &creature_loot_overridden_->mutable_tables() : nullptr,
            loot_stat_design_ ? &*loot_stat_design_ : nullptr};
}


/// A creature's zone, settled once where it spawns: the ZOI and the POI its
/// spawn point is painted in (retail's ANPCCharacter protocol-ref, from
/// SpawnAssets), none of their tables for a quest.interactable.prop. Called
/// wherever a creature is stood up -- the population's load and reroll, a
/// GM's or the roster's spawn -- with the placement it was stood up from.
void GameServer::settle_creature_zone(uint64_t actor, const aoc::world::NpcPlacement& placement) {
    const auto& catalog = creature_loot();
    if (catalog.empty()) return;
    const std::string_view class_name = placement.monster_definition ? placement.monster_definition->class_path
                                                                      : std::string_view(placement.archetype);
    creature_zones_[actor] = catalog.spawn_zone(class_name, placement.x_cm, placement.y_cm, placement.z_cm);
}


std::string GameServer::corpse_items_said(const std::vector<aoc::items::RolledItem>& items,
                                     const std::function<std::string(uint64_t)>& name) {
    std::string said;
    for (const auto& item : items)
        said += (said.empty() ? "" : ", ") + fmt::format("{} x{} (q{})", name(item.item_id), item.quantity, item.quality);
    return said;
}


/// A dead creature as its loot tables see it, and `looter` as the player they roll for: the context
/// `roll_creature_loot` asks its predicates and formulas of. From `drop_mob_loot` (the corpse's roll) and
/// `roll_party_quest_loot` (a party member's share).
/// A player's Luck as a loot table reads it (`GetPlayerLootAvgLuck`): the `Luck` stat off their sheet, the `Luck` curve
/// over their LuckRating (design/stat-definitions.json 0x5429e60c37c20091). Nothing on the sheet reads 0, no luck.
float GameServer::loot_luck(const aoc::world::CharacterSnapshot& player) {
    static constexpr uint64_t kLuckStat = 0x5429e60c37c20091ULL;
    try {
        const auto use = effects().use_of(player, 1.0f, true);
        if (use.caster_stat)
            if (const auto luck = use.caster_stat(kLuckStat); luck && std::isfinite(*luck)) return *luck;
    } catch (const std::exception& error) {
        spdlog::debug("[Loot] {}'s Luck cannot be read; their loot rolls without it: {}", player.identity.name, error.what());
    }
    return 0.0f;
}


aoc::items::MobLootContext GameServer::creature_loot_context(const aoc::world::NpcCombatant& npc,
                                                 const aoc::world::NpcPlacement* placement,
                                                 const aoc::items::CreatureZone& zone,
                                                 const aoc::world::CharacterSnapshot& killer,
                                                 const std::vector<std::string>& sharing) {
    const auto& catalog = creature_loot();
    const auto& definition = *npc.monster_definition;
    // The creature as its tables see it.
    aoc::items::CreatureLootSubject subject;
    subject.level = npc.level;
    subject.elite_rank = npc.elite_rank;
    subject.max_health = static_cast<float>(npc.max_health);
    // Captured synchronously in `award_kill` before `tick_population_slots` calls `attached_characters_.deaths(...)`:
    // Tumok's 15x Tree Bark bonus table gates on `GetHealthPercentage(GetAttachedCharacter()) > 0.0`.
    subject.attached_health_fraction = attached_characters_.health_fraction_of_attached(
        npc.actor_guid, [this](uint64_t child_actor) {
            const auto* child = npc_combat_.find(child_actor);
            return child && child->alive() && child->max_health > 0
                ? static_cast<double>(child->health) / static_cast<double>(child->max_health)
                : 0.0;
        });
    if (const auto* loot = catalog.creature(definition.class_path)) subject.tags = loot->tags;
    // And the rare-spawn tag its spawn records gave it (`NpcCombatant::rare_spawn`; docs/monster-population.md, "The
    // rare-spawn tag"): no class carries it, so the glint's reward multiplier and a table's DoesNPCContainTag would never
    // see it. Outside the `if`: a class with no loot entry of its own still carries what its spawn gave it.
    subject.tags = aoc::world::with_rare_spawn_tag(std::move(subject.tags), npc.rare_spawn);
    if (placement) subject.biome = catalog.biome_of(placement->region);
    if (!subject.biome) subject.biome = zone.biome();
    ensure_stat_design();
    if (stat_design_) {
        if (auto sheet = npc_stats().sheet(*stat_design_, npc.archetype, static_cast<uint32_t>(npc.level),
                                           npc.elite_rank, &definition.weights, definition.stat_scaling)) {
            auto shared = std::make_shared<aoc::stats::StatSheet>(std::move(*sheet));
            subject.stat = [shared](uint64_t stat) -> std::optional<float> { return shared->value(stat); };
        }
    }
    aoc::items::CreatureLooter looter;
    // GetPlayerLootMaxLevel and GetPlayerLootAvgLuck are over the players the loot goes to (items/creature_loot.h
    // `CreatureLooter`): the highest level, which `Loot_Falloff` measures the creature against, and the average Luck,
    // the `(1 + luck)` of 251 tables. The killer, and the party sharing the corpse (`sharing`, kill_party_). Every
    // other ask (`Player_HasItem`, a quest objective) is the killer's own.
    looter.level = static_cast<int32_t>(killer.identity.level);
    float luck = loot_luck(killer);
    size_t lucky = 1;
    for (const auto& id : sharing) {
        if (id == killer.identity.id) continue;
        const auto member = character_states_.find(id);
        if (!member) continue;
        looter.level = std::max(looter.level, static_cast<int32_t>(member->identity.level));
        luck += loot_luck(*member);
        ++lucky;
    }
    looter.average_luck = luck / static_cast<float>(lucky);
    looter.has_item = [this, id = killer.identity.id](std::string_view name) {
        try {
            const auto inventory = inventory_repository().load(id);
            if (!inventory) return false;
            const auto& definitions = design_catalogs().definitions;
            const auto named = [&](const aoc::items::ItemInstance& item) {
                try { return definitions.at(item.variant.item_id).name == name; }
                catch (const std::exception&) { return false; }
            };
            // A quest drop "while not held" looks where a quest item is: the quest storage (for_each_carried).
            bool held = false;
            inventory->for_each_carried([&](const aoc::items::ItemInstance& item) { held = held || named(item); });
            if (held) return true;
        } catch (const std::exception&) {}
        return false;
    };
    // The killer's quest, for a drop that is only for a player at an objective (items/loot_objective_state.h):
    // Active only, from the story quests the killer has running (world/loot_quest_state.h). Quests off, or the
    // killer's not read: no objective is Active. test_mob_loot pins this line ahead of the roll.
    looter.objective_state_equals = [this, id = killer.identity.id](std::string_view objective,
                                                                    std::string_view asked) -> std::optional<bool> {
        if (story_catalog().empty() || !story_settings().story_quests) return false;
        const auto book = story_books_.find(id);
        if (book == story_books_.end()) return false;
        return aoc::world::LootQuestState(story_catalog(), book->second).objective_state_equals(objective, asked);
    };
    looter.has_item_equipped = [this, id = killer.identity.id](uint64_t item) {
        try {
            const auto inventory = inventory_repository().load(id);
            if (!inventory) return false;
            for (const auto& [slot, inst] : inventory->equipment)
                if (inst.variant.item_id == item) return true;
        } catch (const std::exception&) {}
        return false;
    };
    looter.relic_instances_available = [this](uint64_t relic) -> int32_t {
        return relic_instances_available(std::to_string(relic));
    };
    // The stat data the tables' formulas and curves read: the operator's overridden copy, if any (loot_override_copies).
    aoc::items::MobLootContext context(mob_loot_dice_, loot_stat_design_ ? &*loot_stat_design_ : stat_design_.get(), std::move(subject),
                                       std::move(looter));
    // The operator's live drop-chance factor (features/live_rates loot_chance; 1 = retail).
    context.chance_factor = aoc::live_rates::factor(aoc::live_rates::Rate::LootChance);
    return context;
}


/// A party member's share of the quest items a creature's own loot tables drop (#452, docs/mob-drops.md
/// "Party quest loot"). The corpse was rolled once, for the loot owner (`drop_mob_loot`); `member`, credited the kill
/// beside them (award_kill, `roll_loot` false), rolls only those of the creature's tables that grant nothing but items
/// one of THEIR open Collect objectives still needs (`party_quest_loot_tables`), and the rolled items wait in
/// `pending_quest_drops_` for `settle_quest_drops`, which award_kill runs for this member next, into their bags.
/// Ours, not retail's. Nothing it does reaches the corpse or the loot owner's entry: the loop in credit_kill pays
/// the members one after the other, and each award_kill settles (erases) its own entry before the next begins.
void GameServer::roll_party_quest_loot(ClientState& cs, const aoc::world::CharacterSnapshot& member, uint64_t actor) {
    const auto& settings = story_settings();
    if (!settings.story_quests || !settings.quest_drops || !settings.party_quest_loot || story_catalog().empty()) return;
    // Somebody rolled the corpse; the owner of it is not the member (their own roll is the corpse's).
    const auto corpse = mob_corpses_.find(actor);
    if (corpse == mob_corpses_.end() || corpse->second.killer_id == member.identity.id) return;
    // A creature another character's quest stood is no kill of this one's (credit_story_kill).
    if (const auto* owner = quest_spawn_actors_.owner_of(actor); owner && *owner != member.identity.id) return;
    const auto* npc = npc_combat().find(actor);
    if (!npc || !npc->monster_definition) return;
    auto* book = story_book(cs, member);
    if (!book || book->active().empty()) return;
    const auto& catalog = creature_loot();
    if (catalog.empty()) return;
    const auto population = population_actors_.find(actor);
    const aoc::world::NpcPlacement* placement = population != population_actors_.end()
                                                    ? &population->second.placement : nullptr;
    const auto& definition = *npc->monster_definition;
    const auto picked = aoc::world::party_quest_loot_tables(
        catalog.tables(),
        catalog.tables_for(definition.class_path, placement ? placement->spawn_record : 0,
                           placement ? placement->definition_guid : 0),
        [&](uint64_t item) { return book->wants_item(story_catalog(), item); });
    if (picked.empty()) return;
    aoc::items::CreatureZone zone;
    if (const auto settled = creature_zones_.find(actor); settled != creature_zones_.end()) zone = settled->second;
    else if (placement) zone = catalog.spawn_zone(definition.class_path, placement->x_cm, placement->y_cm, placement->z_cm);
    auto context = creature_loot_context(*npc, placement, zone, member);
    const auto& definitions = design_catalogs().definitions;
    const std::string creature = placement && !aoc::world::npc_display_name(*placement).empty()
                                     ? aoc::world::npc_display_name(*placement) : npc->id;
    for (const auto table : picked) {
        const auto roll = aoc::items::roll_creature_loot(rolled_creature_loot(), &definitions, {table}, {}, context);
        for (const auto& note : roll.notes) spdlog::warn("[Loot] {}: {}", creature, note);
        if (roll.items.empty()) continue;
        const auto* record = catalog.tables().find(table);
        const std::string table_name = record ? record->name : fmt::format("{:#x}", table);
        auto& pending = pending_quest_drops_[actor];
        // The entry is this member's own (credit_story_kill) or new; another character's would be the loot owner's,
        // which the corpse took and erased already. Not reachable; kept from overwriting if that ever changes.
        if (!pending.killer.empty() && pending.killer != member.identity.id) {
            spdlog::warn("[Quest] {}'s party quest loot from {} is dropped: the pending drops are {}'s", member.identity.name,
                         creature, pending.killer);
            continue;
        }
        pending.killer = member.identity.id;
        for (const auto& item : roll.items) pending.items.push_back(item);
        if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::PartyQuestLoot, member.identity.id, table_name, creature, aoc::drop_log::items_of(roll.items));
        const std::string said = corpse_items_said(roll.items, [&](uint64_t id) {
            try { return definitions.at(id).name; } catch (const std::exception&) { return fmt::format("{:#x}", id); }
        });
        pending.what += (pending.what.empty() ? "" : ", ") + said + " from " + table_name + " (party quest loot)";
        spdlog::info("[Quest] {} shares {}'s kill of {}: {} from {} (party quest loot)", member.identity.name,
                     corpse->second.killer_name, creature, said, table_name);
    }
}


/// The kill's roll, for its killer: the corpse's contents, kept until it is
/// emptied or taken away. A creature with no Blueprint of its own (a
/// captured roster NPC) drops nothing and leaves no corpse record.
void GameServer::drop_mob_loot(const std::string& killer_key, const aoc::world::CharacterSnapshot& killer, uint64_t actor) {
    namespace emit = aoc::protocol::emit;
    const auto* npc = npc_combat().find(actor);
    if (!npc || npc->alive() || !npc->monster_definition || mob_corpses_.count(actor)) return;
    const auto& catalog = creature_loot();
    if (catalog.empty()) return;
    const auto& definition = *npc->monster_definition;
    const auto population = population_actors_.find(actor);
    const aoc::world::NpcPlacement* placement = population != population_actors_.end()
                                                    ? &population->second.placement : nullptr;
    // Its name is the one its nameplate shows, or its id where it has none.
    const std::string& shown = placement ? aoc::world::npc_display_name(*placement) : definition.display_name;
    const std::string& creature = !shown.empty() ? shown : npc->id;
    // A huntable creature's body is its carcass (develop-sync D3, retail's
    // bInvulnerable Hunting_Base_C): F harvests it through the carcass
    // interactable at actor + 24 (game_server_gathering.inl), which a corpse
    // record would claim, and the 15 s "dropped nothing" sweep below would
    // take the carcass away before anyone harvested it. Such a creature
    // leaves no corpse record; its creature-loot.json combat drops do not
    // roll.
    if (placement && placement->hunting_interactable_component_def) {
        spdlog::info("[Loot] {} is a carcass to harvest (F), not a corpse to loot; no combat drops", creature);
        return;
    }
    MobCorpse corpse;
    corpse.actor = actor;
    corpse.creature = creature;
    corpse.killer_id = killer.identity.id;
    corpse.killer_name = killer.identity.name;
    corpse.died_at = std::chrono::steady_clock::now();
    corpse.population = placement != nullptr;
    corpse.boss = placement && placement->boss;

    // The zone it settled on when it spawned. Every spawn settles one; a
    // creature without one was stood up before the catalog could be read,
    // and takes its spawn point's now.
    aoc::items::CreatureZone zone;
    if (const auto settled = creature_zones_.find(actor); settled != creature_zones_.end()) zone = settled->second;
    else if (placement) zone = catalog.spawn_zone(definition.class_path, placement->x_cm, placement->y_cm, placement->z_cm);

    // The party that shares the corpse (credit_kill sets it before the owner's award_kill), the owner first.
    const auto shared = kill_party_.find(actor);
    const bool party_kill = shared != kill_party_.end() && shared->second.size() > 1 &&
                            shared->second.front() == killer.identity.id;
    auto context = creature_loot_context(*npc, placement, zone, killer,
                                         party_kill ? shared->second : std::vector<std::string>{});
    // The generic gear and recipe branches (BaseLoot_*_Gear, BaseLoot_*_Recipe)
    // roll only for humanoids, undead, arcana, ancients, bandits, cultists,
    // goblins, bosses and named rare spawns: a project rule on top of retail's
    // data (items/creature_gear_gate.h). A beast keeps its own tables plus
    // BaseLoot_*_Reagent (Biome Essences and Emblems, #1755).
    const auto* class_loot = catalog.creature(definition.class_path);
    // Retail's tables for it, ahead of the gate: what the drop log's expected rate is worked out from.
    const auto retail_tables = catalog.tables_for(definition.class_path, placement ? placement->spawn_record : 0,
                                                  placement ? placement->definition_guid : 0);
    const auto gear_skip = aoc::items::generic_gear_skip(
        aoc::items::drops_generic_gear(class_loot ? class_loot->tags : std::vector<std::string>{},
                                       definition.class_path, corpse.boss));
    const auto& definitions = design_catalogs().definitions;
    // Rolled on the operator's overridden tables, if any; the drop log below is handed the retail ones, so its expected stays retail's.
    auto roll = aoc::items::roll_creature_loot(rolled_creature_loot(), &definitions, retail_tables, zone.rolled(),
                                               context, gear_skip);
    for (const auto& note : roll.notes) spdlog::warn("[Loot] {}: {}", corpse.creature, note);
    // The operator's live loot_glint factor (features/live_rates) on the summed glint, before loot_amount below.
    if (const double glint = aoc::live_rates::factor(aoc::live_rates::Rate::LootGlint); glint != 1.0)
        aoc::items::scale_glint(roll, catalog.glint_tiers(), glint, std::uniform_real_distribution<double>(0.0, 1.0)(mob_loot_dice_));
    // The operator's live loot_amount factor (features/live_rates), before corpse_stacks splits what is over a stack's size. Only
    // stackable goods (MaxStackSize over 1) that are not quest items: a weapon or a quest drop is one thing, not a count.
    for (auto& item : roll.items) {
        try {
            const auto& definition = definitions.at(item.item_id);
            if (definition.max_stack_size > 1 && !definition.quest_item)
                item.quantity = aoc::live_rates::scaled_count(item.quantity, aoc::live_rates::Rate::LootAmount);
        } catch (const std::exception&) {}   // an item the catalog does not know is left as rolled
    }
    // Whom it rolled for, for the log line below: read here, because `context` is not read once the drop log has it.
    const int32_t looters_level = context.looter().level;
    const float looters_luck = context.looter().average_luck;
    // The drop log sees the final quantities, after the live amount factor and before stack splitting.
    if (drop_log_.running()) drop_log_.creature(killer.identity.id, corpse.creature, aoc::drop_log::items_of(roll.items), {&catalog, &definitions, stat_design_.get(), definition.class_path, retail_tables, zone.rolled(), context.subject(), looters_level});
    // High-end bosses have a very low bonus chance to drop any cosmetic from config/shop-catalog.json.
    if (const auto cosmetic = roll_boss_cosmetic_drop(corpse.boss, npc->elite_rank, npc->level, corpse.creature, killer.identity.name))
        roll.items.push_back(*cosmetic);
    const auto stacks = aoc::items::corpse_stacks(roll.items, definitions);

    // Its slots: each stack an item instance of its own, created at the death.
    const auto created = fdatetime_now_ticks();
    const aoc::items::ItemCreationRules rules(definitions);
    // A party's corpse holds a quest item (flag from design/quest-items.json) for its owner alone. An item a story
    // Collect objective names is kept only while the owner's own objective still wants it (below): the other members'
    // copies are `roll_party_quest_loot`'s, which hands out nothing else.
    const auto quest_item_of = [&](uint64_t item) {
        try { return definitions.at(item).quest_item; }
        catch (const std::exception&) { return false; }   // an item the catalog does not know is rolled as any other
    };
    const auto& quest_settings = story_settings();
    const bool story_quests_on = quest_settings.story_quests && !story_catalog().empty();
    const bool members_share_quest_loot = story_quests_on && quest_settings.quest_drops && quest_settings.party_quest_loot;
    // Whether any story quest's Collect objective counts `item` by inventory, the objectives `wants_item` asks.
    const auto collect_named = [&](uint64_t item) {
        for (const auto* quest : story_catalog().quests())
            for (const auto& o : quest->objectives)
                if (o.type == "Collect" && o.collect_type == "InventoryUpdate" &&
                    std::find(o.collect_items.begin(), o.collect_items.end(), item) != o.collect_items.end())
                    return true;
        return false;
    };
    const auto owner_wants = [&](uint64_t item) {
        auto* owner_client = clients_.find(killer_key);
        auto* book = owner_client ? story_book(*owner_client, killer) : nullptr;
        return book && book->wants_item(story_catalog(), item);
    };
    for (const auto& stack : stacks) {
        if (relic_world_spawns_.rules().enabled && node_relics_) {
            if (const auto* relic = node_relics_->catalog().by_item_id(stack.item_id)) {
                if (node_relics_->available() && relic_instances_available(relic->name) > 0) {
                    for (uint32_t n = 0; n < std::max(1u, stack.quantity); ++n) {
                        if (relic_instances_available(relic->name) <= 0) break;
                        start_relic_world_rally(*relic, stack.quality, npc->x, npc->y, npc->z, 0.0, corpse.creature, zone);
                    }
                } else {
                    spdlog::info("[Loot] {} rolled relic {} ({:#x}), skipped: world quantity limit reached or unavailable",
                                 corpse.creature, relic->name, stack.item_id);
                }
                continue;
            }
        }
        std::optional<aoc::items::ItemCreationState> creation;
        try { creation = rules.create(stack.item_id, created, stack.quality); }
        catch (const std::exception& ex) {
            spdlog::warn("[Loot] {} rolled {:#x}, which cannot be made: {}", corpse.creature, stack.item_id, ex.what());
            continue;
        }
        if (!creation) continue;
        MobCorpse::Slot slot;
        slot.item = aoc::items::ItemInstance{random_item_instance_id(), {stack.item_id, 0}, creation, stack.quantity};
        slot.killer_only = catalog.glint_tier_of(stack.item_id).has_value();
        // A quest item of a party's corpse is never rolled for (#963): a roll would give it to one member, while
        // each member whose quest wants it is rolled their own copy (`roll_party_quest_loot`, into their bags). The owner's
        // roll holds it for the owner alone, as their story-quest drops below do. A Collect item stays only while the
        // owner's own quest wants it: one who has no such quest gets nothing, as the other members do. A quest item no
        // Collect objective names (a quest starter such as the Poorly Written Note) no member is given, so the owner keeps it.
        // A solo kill keeps the same rule for a Collect item: the killer gets it only while their own quest still wants it
        // (INFERRED, as #963's party rule; 2026-11-25). Retail's creature tables carry such items with no predicate -- the
        // Aela goblins' refuse in RVR_Aela_GoblinTrash_Levels_1_to_5_Extra and _Camp4 -- and unguarded one player held
        // 1,862 pieces and handed the repeatable "Riddance to Rubbish" in every 4 s.
        if (quest_item_of(stack.item_id)) {
            if (collect_named(stack.item_id) && !owner_wants(stack.item_id) &&
                (party_kill ? members_share_quest_loot : story_quests_on))
                continue;
            if (party_kill) slot.killer_only = slot.quest_only = true;
        }
        const auto index = static_cast<uint32_t>(corpse.slots.size());
        corpse.slots.emplace(index, std::move(slot));
    }
    // The killer's story-quest drops (story_quests.inl `credit_story_kill`,
    // FQuestItemReward): on the corpse beside the rest, the killer's alone --
    // 1034's Gold-Etched Gears on an automaton, 1099's evidence on the Seer.
    if (const auto quest = pending_quest_drops_.find(actor);
        quest != pending_quest_drops_.end() && quest->second.killer == killer.identity.id) {
        for (const auto& stack : aoc::items::corpse_stacks(quest->second.items, definitions)) {
            std::optional<aoc::items::ItemCreationState> creation;
            try { creation = rules.create(stack.item_id, created, stack.quality); }
            catch (const std::exception& ex) {
                spdlog::warn("[Loot] {}'s quest drop {:#x} cannot be made: {}", corpse.creature, stack.item_id, ex.what());
                continue;
            }
            if (!creation) continue;
            MobCorpse::Slot slot;
            slot.item = aoc::items::ItemInstance{random_item_instance_id(), {stack.item_id, 0}, creation, stack.quantity};
            slot.killer_only = true;
            slot.quest_only = true;
            const auto index = static_cast<uint32_t>(corpse.slots.size());
            corpse.slots.emplace(index, std::move(slot));
        }
        spdlog::info("[Loot] {}'s story-quest drops go on the corpse, {}'s alone: {}", corpse.creature,
                     killer.identity.name, quest->second.what);
        pending_quest_drops_.erase(quest);
    }
    corpse.capacity = static_cast<uint32_t>(corpse.slots.size());
    corpse.dropped = !corpse.slots.empty();
    // A party's kill (credit_kill, kill_party_): the members share it by the party's rules. The glint and the quest drops
    // keep their owner; every other item goes by its rarity's method (SEEN, Liffy: the glint whole to the round-robin owner,
    // the Waterlogged Hide NeedGreed).
    if (party_kill) {
        corpse.party = shared->second;
        const auto settings = party_service_.loot_settings_of(killer.identity.id);
        corpse.methods = {settings.default_method, settings.rarity_method};
        std::string rolled;
        for (auto& [index, slot] : corpse.slots) {
            if (slot.killer_only) continue;
            uint8_t rarity = 0;
            try { rarity = definitions.rarity(slot.item.variant.item_id, slot.item.creation->quality); }
            catch (const std::exception&) {}
            slot.method = aoc::world::allocation_for(corpse.methods.rarity_method, rarity);
            if (aoc::world::allocation_rolls(slot.method))
                rolled += (rolled.empty() ? "" : ", ") + item_display_name(slot.item.variant.item_id);
        }
        spdlog::info("[Loot] {}'s loot is {} member(s)' to share, {} the owner ({}); rolled for: {}", corpse.creature,
                     corpse.party.size(), killer.identity.name,
                     corpse.methods.default_method == 1 ? "free for all" : "round robin", rolled.empty() ? "nothing" : rolled);
    }

    // Its wire identity: the loot sub-objects at fresh GUIDs clear of the
    // creature's own components, the creature's identity as OwnerGuid.
    const uint32_t serial = corpse_serial_[actor]++;
    auto& wire = corpse.wire;
    wire.interact_info = {actor + aoc::net::NpcEmitter::component_offset(1), npc->server_id, npc->randomizer};
    wire.guids = emit::MobCorpseGuids::at(actor + 32 + 6 * (serial % 20), npc->server_id, npc->randomizer);
    wire.owner = {static_cast<uint32_t>(actor), static_cast<uint32_t>(actor >> 32), npc->server_id, npc->randomizer};
    if (const auto guid = emit::CharacterGuidCodec::parse(killer.identity.id)) wire.killer = *guid;
    std::vector<aoc::items::RolledItem> held;
    for (const auto& [index, slot] : corpse.slots)
        held.push_back({slot.item.variant.item_id, slot.item.quantity, slot.item.creation->quality});
    wire.top_rarity = aoc::items::top_rarity(held, definitions);
    for (const auto& item : held) wire.has_equipment = wire.has_equipment || definitions.is_gear(item.item_id);

    std::string names;
    for (const auto& name : roll.tables) names += (names.empty() ? "" : ", ") + name;
    if (corpse.dropped)
        spdlog::info("[Loot] {} drops {} for {} (level {} rank {}; looters' level {} luck {:.3f}; {}; {})", corpse.creature,
                     corpse_items_said(held, [this](uint64_t id) { return item_display_name(id); }), killer.identity.name,
                     npc->level, npc->elite_rank, looters_level, looters_luck, zone.said(),
                     names.empty() ? "no tables" : names);
    else
        spdlog::info("[Loot] {} drops nothing for {} (level {} rank {}; looters' level {} luck {:.3f}; {}; rolled {})",
                     corpse.creature, killer.identity.name, npc->level, npc->elite_rank, looters_level, looters_luck,
                     zone.said(), names.empty() ? "no tables" : names);
    (void)killer_key;
    // A corpse that dropped nothing is kept only to be taken away on time,
    // which only a population creature is.
    if (!corpse.dropped && !corpse.population) return;
    mob_corpses_.emplace(actor, std::move(corpse));
}


GameServer::MobCorpse* GameServer::corpse_by_interactable(const aoc::protocol::emit::FIntrepidNetworkGUID& guid) {
    for (auto& [actor, corpse] : mob_corpses_)
        if (corpse.dropped && corpse.wire.guids.interactable.ObjectId == guid.ObjectId) return &corpse;
    return nullptr;
}

GameServer::MobCorpse* GameServer::corpse_by_container(uint64_t container) {
    for (auto& [actor, corpse] : mob_corpses_)
        if (corpse.dropped && corpse.wire.guids.container.ObjectId == container) return &corpse;
    return nullptr;
}

bool GameServer::corpse_public(const MobCorpse& corpse) { return corpse.wire.public_loot; }


/// Whether this character may loot this corpse at all: its killer, or
/// anyone once it is public.
bool GameServer::killer_party_free_for_all(const MobCorpse& corpse, const std::string& character_id) const {
    if (character_id.empty()) return false;
    const auto members = killer_free_for_all_party(corpse);
    return std::find(members.begin(), members.end(), character_id) != members.end();
}

/// The killer's party as it stands now, when its loot is free-for-all now (each of them may loot the corpse); empty otherwise.
std::vector<std::string> GameServer::killer_free_for_all_party(const MobCorpse& corpse) const {
    if (corpse.killer_reaches_anywhere || corpse.killer_id.empty()) return {};
    if (party_service_.loot_settings_of(corpse.killer_id).default_method != 1) return {};
    auto members = party_service_.member_ids(corpse.killer_id);
    return members ? std::move(*members) : std::vector<std::string>{};
}

bool GameServer::may_loot(const MobCorpse& corpse, const aoc::world::CharacterSnapshot& state) const {
    return corpse_public(corpse) || state.identity.id == corpse.killer_id || killer_party_free_for_all(corpse, state.identity.id) ||
           party_member_of(corpse, state.identity.id);
}

   // 129

/// The group roll is on: native mode, and AOC_PARTY_LOOT_ROLLS_OFF not set.
bool GameServer::party_loot_rolls_on() const {
    return config_.native_mode && !is_relay_mode() && !aoc::config::dev_settings::flag("AOC_PARTY_LOOT_ROLLS_OFF");
}

bool GameServer::party_corpse(const MobCorpse& corpse) { return corpse.party.size() > 1; }

bool GameServer::party_member_of(const MobCorpse& corpse, const std::string& character_id) {
    return party_corpse(corpse) && !character_id.empty() &&
           std::find(corpse.party.begin(), corpse.party.end(), character_id) != corpse.party.end();
}

bool GameServer::group_roll_runs_on(uint64_t actor, uint32_t slot) const {
    return std::any_of(group_rolls_.begin(), group_rolls_.end(),
                       [&](const auto& entry) { return entry.second.actor == actor && entry.second.slot == slot; });
}

/// The corpse as world/group_loot_roll.h's rules read it: the death's party and methods, and the killer's party as it stands now
/// when its loot is free-for-all now (a member not credited with the kill opens the corpse through killer_party_free_for_all,
/// as before the party roll, and takes what free-for-all leaves to any member).
aoc::world::PartyCorpseView GameServer::party_view(const MobCorpse& corpse) const {
    return {corpse.killer_id, corpse.party, corpse.methods.default_method == 1, corpse_public(corpse),
            killer_free_for_all_party(corpse)};
}

aoc::world::PartySlotView GameServer::party_slot_view(const MobCorpse& corpse, uint32_t index, const MobCorpse::Slot& slot) const {
    aoc::world::PartySlotView out;
    out.quest_only = slot.quest_only;
    out.glint = slot.killer_only && !slot.quest_only;
    out.method = slot.method;
    out.winner = slot.winner;
    out.roll_done = slot.roll_done;
    out.roll_pending = group_roll_runs_on(corpse.actor, index);
    return out;
}

/// Whether `character_id` may take this slot now: a party's corpse by world/group_loot_roll.h's rule, any other as it always was
/// (the glint the killer's until the loot is public, a quest drop the killer's for good).
bool GameServer::slot_takeable(const MobCorpse& corpse, uint32_t index, const MobCorpse::Slot& slot, const std::string& character_id) const {
    if (party_corpse(corpse))
        return aoc::world::party_slot_takeable(party_view(corpse), party_slot_view(corpse, index, slot), character_id);
    return !slot.for_killer_alone(corpse_public(corpse) || killer_party_free_for_all(corpse, character_id)) ||
           character_id == corpse.killer_id;
}

/// Whom the loot window names for this slot as `viewer_id` is shown it (bCheckItemLootPermission and its one GUID); none: anyone
/// shown it may click it.
std::optional<std::array<uint32_t, 4>> GameServer::slot_permission(const MobCorpse& corpse, uint32_t index, const MobCorpse::Slot& slot,
                                                       const std::string& viewer_id) const {
    if (party_corpse(corpse)) {
        const auto who = aoc::world::party_slot_permission_for(party_view(corpse), party_slot_view(corpse, index, slot), viewer_id);
        if (who.empty()) return std::nullopt;
        if (who == corpse.killer_id) return corpse.wire.killer;
        return aoc::protocol::emit::CharacterGuidCodec::parse(who);
    }
    const bool open_to_all = corpse_public(corpse) || killer_party_free_for_all(corpse, viewer_id);
    if (slot.for_killer_alone(open_to_all)) return corpse.wire.killer;
    return std::nullopt;
}

/// The loot window's allocation rules as `viewer_id` is shown them: a member of the party its party's (SEEN, Liffy's 224:
/// round robin, NeedGreed from Uncommon), anyone else free-for-all as every solo corpse's.
aoc::protocol::emit::FLootAllocationMethods GameServer::window_methods(const MobCorpse& corpse, const std::string& viewer_id) const {
    if (party_member_of(corpse, viewer_id)) return corpse.methods;
    return {1, {}};
}

/// Whether this corpse's death bunch and maps name `character_id` as its looter (input 0 of its interactable): a party's
/// free-for-all, as before, and every member of a party's kill, so each may open it (INFERRED: Liffy's own player opened the
/// window although another member was the owner).
bool GameServer::corpse_opens_for(const MobCorpse& corpse, const std::string& character_id) const {
    return killer_party_free_for_all(corpse, character_id) || party_member_of(corpse, character_id);
}

bool GameServer::corpse_has_loot_for(const MobCorpse& corpse, const std::string& character_id) const {
    if (character_id.empty() || corpse.slots.empty()) return false;
    const bool party = party_corpse(corpse);
    if (!party && !corpse_public(corpse) && character_id != corpse.killer_id &&
        !killer_party_free_for_all(corpse, character_id))
        return false;
    const bool rolls = party && party_loot_rolls_on();
    for (const auto& [index, slot] : corpse.slots) {
        if (slot_takeable(corpse, index, slot, character_id)) return true;
        if (rolls && aoc::world::party_slot_rollable(party_view(corpse), party_slot_view(corpse, index, slot), character_id))
            return true;
    }
    return false;
}


/// The death on this connection when the corpse holds loot for its character: one reliable
/// bunch on the creature's channel with the secondary info, optional bIsDead (`with_death`), and the
/// three loot sub-objects -- the loot classes exported first on the
/// connection's first corpse -- then the interactable's maps. True when it
/// went out (and carried the death when `with_death` is set); false leaves the plain
/// bIsDead to the caller (kill_npc).
bool GameServer::send_corpse_loot(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                      const aoc::world::NpcCombatant& npc, uint32_t channel, bool with_death) {
    namespace emit = aoc::protocol::emit;
    const auto it = mob_corpses_.find(npc.actor_guid);
    if (it == mob_corpses_.end() || it->second.slots.empty() || cs.corpse_loot_sent.count(npc.actor_guid)) return false;
    auto& corpse = it->second;
    if (!corpse_has_loot_for(corpse, cs.char_id)) return false;
    std::optional<emit::BunchWriter> dead;
    if (with_death) dead.emplace(emit::NpcCombatCodec::is_dead(npc.combat_guid, npc.server_id, npc.randomizer, true));
    std::vector<emit::ExportEntry> exports;
    if (!cs.mob_loot_classes_exported) exports = emit::MobLootCodec::class_exports(true);
    size_t exports_end = 0;
    const bool viewer_is_looter = !cs.char_id.empty() && (corpse_opens_for(corpse, cs.char_id) || corpse.wire.public_loot);
    const auto viewer_guid = viewer_is_looter
                                 ? emit::CharacterGuidCodec::parse(cs.char_id).value_or(corpse.wire.killer)
                                 : corpse.wire.killer;
    const auto bunch = emit::MobLootCodec::death_bunch([&] {
        auto wire = corpse.wire;
        if (viewer_is_looter) wire.killer = viewer_guid;
        return wire;
    }(), dead ? &*dead : nullptr, exports.empty() ? nullptr : &exports,
                                                       &exports_end);
    if (!send_reliable_blocks_with_exports(cs, addr, client_key, channel, bunch, exports.empty() ? 0 : exports_end)) {
        spdlog::warn("[Loot] {}'s loot could not be sent to {}", corpse.creature, client_key);
        return false;
    }
    if (!exports.empty()) cs.mob_loot_classes_exported = true;
    cs.corpse_loot_sent.insert(npc.actor_guid);
    corpse.top_rarity_sent[client_key] = corpse.wire.top_rarity;
    corpse.has_equipment_sent[client_key] = corpse.wire.has_equipment;
    if (!send_reliable_blocks(cs, addr, client_key, channel,
                              emit::MobLootCodec::interactable_maps(corpse.wire.guids, viewer_guid)))
        spdlog::warn("[Loot] {}'s loot maps could not be sent to {}", corpse.creature, client_key);
    spdlog::debug("[Loot] {}'s corpse sent to {} on ch {}: loot {:#x}, {} bits{}", corpse.creature, client_key, channel,
                  corpse.wire.guids.loot.ObjectId, bunch.bit_pos(), exports.empty() ? "" : ", with the loot classes");
    return true;
}


void GameServer::hide_unentitled_corpse_viewers(MobCorpse& corpse) {
    namespace emit = aoc::protocol::emit;
    if (corpse.slots.empty()) return;
    const auto* npc = npc_combat().find(corpse.actor);
    const auto emptied = emit::MobLootCodec::emptied(corpse.wire.guids);
    for (auto& [key, cs] : clients_) {
        if (!cs.corpse_loot_sent.count(corpse.actor)) continue;
        if (corpse_has_loot_for(corpse, cs.char_id)) continue;
        if (npc) {
            if (const auto channel = watching(cs, *npc)) {
                if (!send_reliable_blocks(cs, cs.addr, key, channel, emptied))
                    spdlog::warn("[Loot] The emptied update for {:#x} could not be sent to {}", corpse.actor, key);
            }
        }
        cs.corpse_loot_sent.erase(corpse.actor);
        corpse.top_rarity_sent.erase(key);
        corpse.has_equipment_sent.erase(key);
    }
}


// Retry a changed highest rarity for every connection holding this corpse's
// loot, even without an open loot window. A failed send advances no shadow.
void GameServer::refresh_corpse_rarity(MobCorpse& corpse) {
    if (!config_.native_mode || is_relay_mode() || corpse.slots.empty()) return;
    const auto* npc = npc_combat().find(corpse.actor);
    if (!npc) return;
    for (auto& [key, sent] : corpse.top_rarity_sent) {
        auto& sent_gear = corpse.has_equipment_sent[key];
        const bool gear_changed = sent_gear != corpse.wire.has_equipment;
        if (sent == corpse.wire.top_rarity && !gear_changed) continue;
        auto* cs = clients_.find(key);
        if (!cs || !cs->corpse_loot_sent.count(corpse.actor) || !cs->world_traffic_ready(key)) continue;
        const auto channel = watching(*cs, *npc);
        if (channel && send_reliable_blocks(*cs, cs->addr, key, channel,
            aoc::protocol::emit::LootPileCodec::rarity_update(
                corpse.wire.guids.loot, corpse.wire.top_rarity,
                gear_changed ? std::optional<bool>(corpse.wire.has_equipment) : std::nullopt))) {
            sent = corpse.wire.top_rarity;
            sent_gear = corpse.wire.has_equipment;
        }
    }
}


/// The same update to every connection holding this corpse's loot.
void GameServer::send_to_corpse_viewers(uint64_t actor, const aoc::protocol::emit::BunchWriter& blocks, const char* what) {
    const auto* npc = npc_combat().find(actor);
    if (!npc) return;
    for (auto& [key, cs] : clients_) {
        if (!cs.corpse_loot_sent.count(actor)) continue;
        const auto channel = watching(cs, *npc);
        if (!channel) continue;
        if (!send_reliable_blocks(cs, cs.addr, key, channel, blocks))
            spdlog::warn("[Loot] {} for {:#x} could not be sent to {}", what, actor, key);
    }
}


/// What a corpse's loot window holds as `viewer_id` is shown it: every slot, each with its permission (slot_permission), for
/// the 224 and the 237 alike.
aoc::protocol::emit::PlainStorageWireState GameServer::corpse_window_storage(const MobCorpse& corpse, const std::string& viewer_id) const {
    namespace emit = aoc::protocol::emit;
    emit::PlainStorageWireState storage{static_cast<uint16_t>(std::max<uint32_t>(1, corpse.capacity)), {}};
    for (const auto& [index, slot] : corpse.slots) {
        storage.occupied_slots.emplace(index, emit::ItemInstanceCodec::from_owned(slot.item));
        if (const auto permission = slot_permission(corpse, index, slot, viewer_id))
            storage.slot_loot_permission[index] = *permission;
    }
    storage.client_retrieve_only = true;
    return storage;
}


/// A party's corpse changed under the loot windows open on it (a take, a roll decided): each connection with its window open,
/// but those in `told`, is sent its window again -- the 237 (ClientReceiveStoragePayload of the corpse's container) that
/// retail sends an open window after a roll (SEEN, Liffy pkt4119) -- or, when nothing is left in it, has it closed (241,
/// close_corpse_window). INFERRED that retail updates another member's window after a take: no capture holds two windows on
/// one corpse. Without it, a member whose window showed the item another took had a click that the take ignored.
void GameServer::refresh_corpse_windows(const MobCorpse& corpse, const std::set<std::string>& told, const char* why) {
    namespace emit = aoc::protocol::emit;
    if (!party_corpse(corpse)) return;
    for (auto& [key, client] : clients_) {
        if (client.corpse_window != corpse.actor || told.count(key)) continue;
        if (corpse.slots.empty()) {
            close_corpse_window(client, key, corpse, why);
            continue;
        }
        bool sent = false;
        try {
            sent = send_controller_rpc(client, client.addr, key, kClientReceiveStoragePayload,
                                       emit::ItemStorageCodec::parameters(corpse.wire.guids.container,
                                                                          corpse_window_storage(corpse, client.char_id),
                                                                          emit::ItemStorageCodec::VectorFormat::Float64))
                       .has_value();
        } catch (const std::exception& ex) {
            spdlog::warn("[Loot] {}'s window of {}'s corpse could not be built ({}): {}", key, corpse.creature, why, ex.what());
        }
        spdlog::info("[Loot] {}'s window of {}'s corpse is sent again (ClientReceiveStoragePayload 237; {}), {} stack(s){}", key,
                     corpse.creature, why, corpse.slots.size(), sent ? "" : "; it could not be sent");
    }
}


/// F on a corpse (pawn 78 naming its interactable): the loot window, then
/// the interactable naming the looter. True when the 78 named a corpse,
/// whatever came of it.
bool GameServer::handle_corpse_interact(ClientState& cs, const std::string& client_key,
                            const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    namespace emit = aoc::protocol::emit;
    auto* corpse = corpse_by_interactable(request.interactable);
    if (!corpse) return false;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return true;
    if (corpse->slots.empty()) {
        spdlog::info("[Loot] {} opens {}'s corpse, which is empty", state->identity.name, corpse->creature);
        return true;
    }
    if (!may_loot(*corpse, *state)) {
        spdlog::info("[Loot] {} tries {}'s corpse, which is {}'s to loot; refused", state->identity.name,
                     corpse->creature, corpse->killer_name);
        return true;
    }
    const auto* npc = npc_combat().find(corpse->actor);
    // Fail closed: a corpse whose body is gone from the combat world, or a player whose place is not known, is out of reach for
    // everyone but a killer who reaches it from anywhere (docs/anticheat.md, "Reach"). It used to be skipped, which opened the
    // window; with reach.enabled off it is skipped again.
    if (anticheat_tuning_.reach.enabled || (npc && cs.position_current)) {
        const double distance = corpse_distance(cs, npc);
        if (!aoc::world::corpse_in_reach(distance, kCorpseReachCm, corpse->killer_id == state->identity.id,
                                         corpse->killer_reaches_anywhere)) {
            spdlog::info("[Loot] {} tries {}'s corpse from {:.0f} cm, past {:.0f}; refused", state->identity.name,
                         corpse->creature, distance, kCorpseReachCm);
            return true;
        }
    }
    emit::PlainStorageWireState storage{static_cast<uint16_t>(std::max<uint32_t>(1, corpse->capacity)), {}};
    std::string listed;
    try {
        storage = corpse_window_storage(*corpse, state->identity.id);
        for (const auto& [index, slot] : corpse->slots)
            listed += (listed.empty() ? "" : ", ") + fmt::format("{} x{}{}", item_display_name(slot.item.variant.item_id),
                                                                 slot.item.quantity,
                                                                 aoc::world::allocation_rolls(slot.method) && !slot.roll_done
                                                                     ? " (rolled for)" : "");
        const emit::FIntrepidNetworkGUID loot_actor{corpse->actor, corpse->wire.guids.loot.ServerId,
                                                     corpse->wire.guids.loot.Randomizer};
        const auto parameters = emit::ItemStorageCodec::storage_payload(
            loot_actor, storage, emit::ItemStorageCodec::VectorFormat::Float64, window_methods(*corpse, state->identity.id));
        if (!send_controller_rpc(cs, cs.addr, client_key, kClientReceiveLootStoragePayload, parameters)) {
            spdlog::warn("[Loot] {}'s loot window for {} could not be sent", corpse->creature, state->identity.name);
            return true;
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Loot] {}'s loot window could not be built: {}", corpse->creature, ex.what());
        return true;
    }
    if (npc) {
        if (const auto channel = watching(cs, *npc))
            send_reliable_blocks(cs, cs.addr, client_key, channel,
                                 emit::MobLootCodec::interacted(corpse->wire.guids,
                                                                player_guid(allocate_player_block(client_key).pawn)));
    }
    cs.corpse_window = corpse->actor;
    spdlog::info("[Loot] {} opens {}'s corpse (ClientReceiveLootStoragePayload 224): {}", state->identity.name,
                 corpse->creature, listed);
    return true;
}


/// The online connection of a character: its key, or empty. Seated, past its world bootstrap, not a bot.
std::string GameServer::connection_of_character(const std::string& character_id) {
    for (auto& [key, client] : clients_)
        if (client.char_id == character_id && client.phase >= ClientState::CONNECTED && client.world_bootstrap_complete && !client.bot)
            return key;
    return {};
}

/// A character's name as the party knows it (its seated snapshot), its id when it has none.
std::string GameServer::character_name_of(const std::string& character_id) {
    const auto key = connection_of_character(character_id);
    if (!key.empty())
        if (auto name = character_states_.name_of(key)) return std::move(*name);
    return character_id;
}

/// One 129 to every eligible member online.
void GameServer::send_group_roll_callout(const PendingGroupRoll& pending, const MobCorpse& corpse, const MobCorpse::Slot& slot,
                             const aoc::protocol::emit::PlayerRollCallout& callout) {
    namespace emit = aoc::protocol::emit;
    (void)corpse;
    auto out = callout;
    out.item = emit::ItemInstanceCodec::from_owned(slot.item);
    const auto parameters = emit::GroupLootRollCodec::callout(out);
    for (const auto& member : pending.roll.eligible()) {
        const auto key = connection_of_character(member);
        auto* client = key.empty() ? nullptr : clients_.find(key);
        if (!client || !send_controller_rpc(*client, client->addr, key, kClientCalloutPlayerRollMessage, parameters))
            spdlog::warn("[Loot] the roll callout for {} could not be sent to {}", item_display_name(slot.item.variant.item_id), member);
    }
}

/// The 250 to one member who has not chosen yet.
void GameServer::send_group_roll_request(const PendingGroupRoll& pending, const MobCorpse& corpse, const MobCorpse::Slot& slot,
                             const std::string& member) {
    namespace emit = aoc::protocol::emit;
    const auto key = connection_of_character(member);
    auto* client = key.empty() ? nullptr : clients_.find(key);
    if (!client) return;
    emit::LootItemRollData roll;
    roll.transaction = pending.transaction;
    roll.item = emit::ItemInstanceCodec::from_owned(slot.item);
    roll.default_method = corpse.methods.default_method;
    roll.allocation_method = static_cast<uint8_t>(slot.method);
    roll.start_time = pending.start_time;
    roll.lifetime = aoc::world::GroupLootRoll::kLifetimeSeconds;
    if (!send_controller_rpc(*client, client->addr, key, kClientRequestRollOnGroupItem, emit::GroupLootRollCodec::request_roll(roll)))
        spdlog::warn("[Loot] the roll on {} could not be offered to {}", item_display_name(slot.item.variant.item_id), member);
}


/// ServerStartGroupRollForLoot (944): a member of a party's kill, the corpse's window open, asks for the roll on one item of it
/// -- the take-all of a window whose item waits for its roll sends it beside an empty 797 (SEEN, Liffy pkt3901). The first
/// asks begins the roll and offers it to every member online (250; INFERRED that all are offered it at once, the capture shows
/// its own player's); a later ask is offered it again if it has not chosen.
void GameServer::handle_group_roll_start(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos,
                             uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    emit::GroupRollStart start;
    try {
        start = emit::GroupLootRollCodec::decode_start(data, std::min(data_len * 8, pos + static_cast<size_t>(payload_bits)), pos);
    } catch (const std::exception& ex) {
        spdlog::info("[Loot] {}'s roll request (944) could not be read: {}", state->identity.name, ex.what());
        return;
    }
    MobCorpse* corpse = nullptr;
    for (auto& [actor, held] : mob_corpses_)
        if (held.dropped && held.wire.guids.loot.ObjectId == start.loot_component.ObjectId) corpse = &held;
    const auto item_id = emit::GroupLootRollCodec::hex(start.item);
    if (!corpse) {
        spdlog::info("[Loot] {} asks for a roll on loot {:#x}, which is no corpse's; ignored", state->identity.name,
                     start.loot_component.ObjectId);
        return;
    }
    if (!party_loot_rolls_on() || !party_corpse(*corpse)) {
        spdlog::info("[Loot] {} asks for a roll on {}'s corpse, which is not a party's to roll on{}; ignored", state->identity.name,
                     corpse->creature, party_loot_rolls_on() ? "" : " (AOC_PARTY_LOOT_ROLLS_OFF)");
        return;
    }
    if (cs.corpse_window != corpse->actor) {
        spdlog::info("[Loot] {} asks for a roll on {}'s corpse without its window open; ignored", state->identity.name, corpse->creature);
        return;
    }
    const auto held = start.slot >= 0 ? corpse->slots.find(static_cast<uint32_t>(start.slot)) : corpse->slots.end();
    if (held == corpse->slots.end() || held->second.item.id != item_id) {
        spdlog::info("[Loot] {} asks for a roll on slot {} of {}'s corpse, which does not hold {}; ignored", state->identity.name,
                     start.slot, corpse->creature, item_id);
        return;
    }
    const auto index = held->first;
    auto& slot = held->second;
    for (auto& [transaction, pending] : group_rolls_) {
        if (pending.actor != corpse->actor || pending.slot != index) continue;
        if (pending.roll.may_roll(state->identity.id)) send_group_roll_request(pending, *corpse, slot, state->identity.id);
        spdlog::info("[Loot] {} asks for the roll on {} from {}'s corpse, which runs already{}", state->identity.name,
                     item_display_name(slot.item.variant.item_id), corpse->creature,
                     pending.roll.may_roll(state->identity.id) ? "; offered again" : "");
        return;
    }
    if (!aoc::world::party_slot_rollable(party_view(*corpse), party_slot_view(*corpse, index, slot), state->identity.id)) {
        spdlog::info("[Loot] {} asks for a roll on {} from {}'s corpse, which is not rolled for; ignored", state->identity.name,
                     item_display_name(slot.item.variant.item_id), corpse->creature);
        return;
    }
    // Who rolls: the members credited with the kill who are online now (INFERRED: one who is not would hold the roll its 30 s).
    std::vector<std::string> eligible;
    for (const auto& member : corpse->party)
        if (!connection_of_character(member).empty()) eligible.push_back(member);
    PendingGroupRoll pending;
    pending.actor = corpse->actor;
    pending.slot = index;
    pending.item_id = item_id;
    if (const auto words = emit::CharacterGuidCodec::parse(random_item_instance_id())) pending.transaction = *words;
    pending.roll = aoc::world::GroupLootRoll(eligible, std::chrono::steady_clock::now());
    pending.start_time = synchronized_seconds();
    for (const auto& member : eligible) pending.names[member] = character_name_of(member);
    const auto key = emit::GroupLootRollCodec::hex(pending.transaction);
    auto& running = group_rolls_[key] = std::move(pending);
    for (const auto& member : running.roll.eligible()) send_group_roll_request(running, *corpse, slot, member);
    std::string names;
    for (const auto& member : running.roll.eligible()) names += (names.empty() ? "" : ", ") + running.name_of(member);
    spdlog::info("[Loot] {} begins the roll on {} from {}'s corpse (ClientRequestRollOnGroupItem 250, {} s): {}", state->identity.name,
                 item_display_name(slot.item.variant.item_id), corpse->creature, aoc::world::GroupLootRoll::kLifetime.count(), names);
}


/// ServerRollForItem (827): one member's Need, Greed or Pass. The server draws the number (1..100, INFERRED) and calls the
/// choice out to the party (129, bVictory 0; SEEN, Liffy pkt4030); the last choice decides the roll (finish_group_roll).
void GameServer::handle_group_roll_choice(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos,
                              uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    (void)cs;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    emit::ItemRollChoice choice;
    try {
        choice = emit::GroupLootRollCodec::decode_roll(data, std::min(data_len * 8, pos + static_cast<size_t>(payload_bits)), pos);
    } catch (const std::exception& ex) {
        spdlog::info("[Loot] {}'s roll (827) could not be read: {}", state->identity.name, ex.what());
        return;
    }
    const auto running = group_rolls_.find(emit::GroupLootRollCodec::hex(choice.transaction));
    if (running == group_rolls_.end() || running->second.item_id != emit::GroupLootRollCodec::hex(choice.item)) {
        spdlog::info("[Loot] {} rolls on a roll that does not run (transaction {}); ignored", state->identity.name,
                     emit::GroupLootRollCodec::hex(choice.transaction));
        return;
    }
    auto& pending = running->second;
    const auto corpse = mob_corpses_.find(pending.actor);
    if (corpse == mob_corpses_.end() || !corpse->second.slots.count(pending.slot)) {
        group_rolls_.erase(running);
        return;
    }
    const auto held = corpse->second.slots.find(pending.slot);
    const auto roll = static_cast<aoc::world::LootRoll>(choice.roll_type);
    const int32_t drawn = std::uniform_int_distribution<int32_t>(aoc::world::GroupLootRoll::kLowest,
                                                                 aoc::world::GroupLootRoll::kHighest)(mob_loot_dice_);
    const auto made = pending.roll.choose(state->identity.id, roll, drawn);
    if (!made) {
        spdlog::info("[Loot] {} rolls on {} from {}'s corpse, which is not theirs to roll on (or was rolled already); ignored",
                     state->identity.name, item_display_name(held->second.item.variant.item_id), corpse->second.creature);
        return;
    }
    pending.names[state->identity.id] = state->identity.name;
    emit::PlayerRollCallout callout;
    if (const auto words = emit::CharacterGuidCodec::parse(state->identity.id)) callout.player = *words;
    callout.name = state->identity.name;
    callout.roll_type = choice.roll_type;
    callout.value = made->value;
    send_group_roll_callout(pending, corpse->second, held->second, callout);
    static constexpr const char* kRolls[] = {"Need", "Greed", "Pass"};
    spdlog::info("[Loot] {} rolls {}{} for {} from {}'s corpse ({} of {} chosen)", state->identity.name,
                 kRolls[static_cast<uint8_t>(roll)], roll == aoc::world::LootRoll::Pass ? "" : fmt::format(" {}", made->value),
                 item_display_name(held->second.item.variant.item_id), corpse->second.creature, pending.roll.choices().size(),
                 pending.roll.eligible().size());
    if (pending.roll.complete()) {
        const std::string transaction = running->first;   // finish_group_roll erases the entry
        finish_group_roll(transaction, "everyone chose");
    }
}


/// The roll decided: the winner called out to the party (129 bVictory 1) and the item theirs alone, the window of every member
/// offered the roll who has it open sent again with it (237, in the same bunch as the 129; SEEN, Liffy pkt4119), and every
/// other window open on the corpse sent again alone (refresh_corpse_windows). Everyone passed: the client's "Everyone passed"
/// (a 129 with no player and Pass, SEEN in its handler) and the item any member's (INFERRED). The winner is named as it was
/// seated at the roll (PendingGroupRoll::names), even when it is gone by the end.
void GameServer::finish_group_roll(const std::string& transaction, const char* why) {
    namespace emit = aoc::protocol::emit;
    const auto running = group_rolls_.find(transaction);
    if (running == group_rolls_.end()) return;
    const PendingGroupRoll pending = std::move(running->second);
    group_rolls_.erase(running);
    const auto corpse = mob_corpses_.find(pending.actor);
    if (corpse == mob_corpses_.end()) return;
    const auto held = corpse->second.slots.find(pending.slot);
    if (held == corpse->second.slots.end()) return;
    auto& slot = held->second;
    const auto won = pending.roll.winner();
    slot.roll_done = true;
    emit::PlayerRollCallout callout;
    callout.item = emit::ItemInstanceCodec::from_owned(slot.item);
    if (won) {
        slot.winner = won->character_id;
        if (const auto words = emit::CharacterGuidCodec::parse(won->character_id)) callout.player = *words;
        callout.name = pending.name_of(won->character_id);
        callout.roll_type = static_cast<emit::LootRollType>(won->roll);
        callout.value = won->value;
        callout.victory = true;
    } else {
        callout.roll_type = emit::LootRollType::Pass;
    }
    const auto victory = emit::GroupLootRollCodec::callout(callout);
    const emit::FIntrepidNetworkGUID container = corpse->second.wire.guids.container;
    std::set<std::string> told;   // the connections sent the 129 and the 237 together
    for (const auto& member : pending.roll.eligible()) {
        const auto key = connection_of_character(member);
        auto* client = key.empty() ? nullptr : clients_.find(key);
        if (!client) continue;
        bool sent = false;
        if (client->corpse_window == pending.actor) {
            told.insert(key);
            try {
                emit::BunchWriter blocks;
                const auto append = [&](uint32_t field, const emit::BunchWriter& parameters) {
                    const auto block = controller_rpc_block(field, parameters);
                    blocks.write_bit_range(block.data(), 0, block.bit_pos());
                };
                append(kClientCalloutPlayerRollMessage, victory);
                append(kClientReceiveStoragePayload,
                       emit::ItemStorageCodec::parameters(container, corpse_window_storage(corpse->second, member),
                                                          emit::ItemStorageCodec::VectorFormat::Float64));
                sent = send_reliable_blocks(*client, client->addr, key, 3, blocks);
            } catch (const std::exception& ex) {
                spdlog::warn("[Loot] {}'s window of {}'s corpse could not be built after the roll: {}", member,
                             corpse->second.creature, ex.what());
            }
        } else {
            sent = send_controller_rpc(*client, client->addr, key, kClientCalloutPlayerRollMessage, victory).has_value();
        }
        if (!sent) spdlog::warn("[Loot] the roll's outcome could not be sent to {}", member);
    }
    refresh_corpse_windows(corpse->second, told, "a roll on it decided");
    hide_unentitled_corpse_viewers(corpse->second);
    std::string silent;
    for (const auto& member : pending.roll.silent()) silent += (silent.empty() ? "" : ", ") + pending.name_of(member);
    if (won)
        spdlog::info("[Loot] {} wins {} from {}'s corpse ({} {}; {}{})", callout.name, item_display_name(slot.item.variant.item_id),
                     corpse->second.creature, won->roll == aoc::world::LootRoll::Need ? "Need" : "Greed", won->value, why,
                     silent.empty() ? "" : "; did not choose: " + silent);
    else
        spdlog::info("[Loot] everyone passed on {} from {}'s corpse ({}{}); any member may take it", item_display_name(slot.item.variant.item_id),
                     corpse->second.creature, why, silent.empty() ? "" : "; did not choose: " + silent);
}


/// Once a combat pass (tick_mob_corpses): a roll whose Lifetime ran out is decided, who had not chosen passing (INFERRED).
void GameServer::tick_group_rolls(std::chrono::steady_clock::time_point now) {
    std::vector<std::string> over;
    for (const auto& [transaction, pending] : group_rolls_)
        if (pending.roll.over(now)) over.push_back(transaction);
    for (const auto& transaction : over) finish_group_roll(transaction, "its 30 s ran out");
}


/// The Add of one placement: the looted item under the instance of the
/// stack it went into, the amount moved, the "Acquired" toast -- retail's
/// Adds onto a stack and into a cell (captured_mobloot_add_236_*).
aoc::protocol::emit::ItemStorageEventWire GameServer::loot_add_event(ClientState& cs, const std::string& client_key,
                                                         const aoc::items::ItemInstance& looted,
                                                         const aoc::items::EquipmentService::LootPlacement& placement,
                                                         const std::string& instigator) {
    namespace emit = aoc::protocol::emit;
    emit::ItemStorageEventWire add;
    add.event_type = static_cast<uint8_t>(emit::ItemStorageEventCodec::EventType::Add);
    auto item = looted;
    item.id = placement.instance_id;
    item.quantity = placement.quantity;
    add.item = emit::ItemInstanceCodec::from_owned(item);
    add.loot = loot_toast(*add.item, emit::LootCalloutWire::kLoot);
    add.instigating_client = instigator;
    emit::StorageEventContainerWire target;
    // The container the placement names, as every other 236 names it (StorageEventReplies' bindings): the backpack,
    // a worn resource bag, or the quest storage (pawn + 6) for a quest drop -- never a bag's container for one.
    target.storage = storage_event_replies(cs, client_key).storage_of(placement.where);
    target.slots.push_back({placement.slot, placement.quantity, placement.instance_id});
    add.targets.push_back(std::move(target));
    return add;
}


/// ServerRequestLootStorageEvents (797, every item -- retail's own take is
/// always all) or ServerRequestLootStorageEvent (796, one): what fits goes
/// into the bags in one stored step, and the corpse answers as retail's
/// does. What does not fit stays on the corpse and the player is told.
void GameServer::handle_corpse_take(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                        size_t pos, uint64_t payload_bits, bool single) {
    namespace emit = aoc::protocol::emit;
    // A caught sport fish's corpse: its crate goes onto the back, not into the bags (sport_fishing.inl).
    if (sport_fishing_corpse_take(cs, client_key, data, data_len, pos, payload_bits, single)) return;
    // A cracked crate's LootStorage: the crowbar's loot (crate_drop.cpp, docs/trading.md "Breaking a crate open with a crowbar").
    if (crate_loot_take(cs, client_key, data, data_len, pos, payload_bits, single)) return;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    const size_t end = std::min(data_len * 8, pos + static_cast<size_t>(payload_bits));
    std::vector<emit::ItemStorageEventWire> events;
    // A take this server cannot read (2026-10-01: a quest item's 797 came 376
    // bits longer than any other and stopped on a slot count) is logged whole
    // and answered from the window the client has open: 797 is retail's
    // take-all, and 796's one stack is taken when the window holds just one
    // the player may take. The server places what is taken itself either way.
    bool unread = false;
    try {
        if (single) events.push_back(emit::ItemStorageEventCodec::decode(data, end, pos));
        else events = emit::ItemStorageEventCodec::decode_loot_request(data, end, pos);
    } catch (const std::exception& ex) {
        std::string hex;
        const size_t dump_end = std::min(end, pos + size_t{8192});
        for (size_t at = pos; at < dump_end; at += 8) {
            unsigned value = 0;
            for (size_t b = 0; b < 8 && at + b < dump_end; ++b)
                value |= static_cast<unsigned>((data[(at + b) >> 3] >> ((at + b) & 7)) & 1u) << b;
            hex += fmt::format("{:02x}", value);
        }
        spdlog::warn("[Loot] {}'s take ({}) could not be read: {}; {} bits from bit {}: {}", state->identity.name,
                     single ? 796 : 797, ex.what(), end - pos, pos, hex);
        unread = true;
    }
    MobCorpse* corpse = nullptr;
    if (unread) {
        if (cs.corpse_window) {
            const auto it = mob_corpses_.find(*cs.corpse_window);
            if (it != mob_corpses_.end()) corpse = &it->second;
        }
        if (!corpse) {
            spdlog::info("[Loot] {}'s unread take: no corpse's window is open; ignored", state->identity.name);
            return;
        }
    } else {
        if (events.empty()) {
            spdlog::info("[Loot] {} takes nothing (797 with no events: full bags, or a roll pending)", state->identity.name);
            return;
        }
        corpse = corpse_by_container(events.front().source.storage.ObjectId);
        if (!corpse) {
            spdlog::info("[Loot] {} takes from container {:#x}, which is no corpse's; ignored", state->identity.name,
                         events.front().source.storage.ObjectId);
            return;
        }
    }
    if (!may_loot(*corpse, *state)) {
        spdlog::info("[Loot] {} takes from {}'s corpse, which is {}'s; refused", state->identity.name, corpse->creature,
                     corpse->killer_name);
        return;
    }
    if (refused_while_dead(cs, client_key, "loot")) return;
    if (corpse_take_refused(cs, client_key, *state, *corpse)) return;
    // What was asked for, each checked against what the corpse holds.
    struct Asked { uint32_t slot; uint32_t quantity; };
    std::vector<Asked> asked;
    std::vector<aoc::items::ItemInstance> offered;
    // The ledger's tag of this take: a partial take's new instance is booked as made from the corpse's stack it was split off.
    aoc::storage::pg::ItemTag take_tag{aoc::storage::pg::ItemReason::CorpseTake};
    if (unread) {
        for (const auto& [index, slot] : corpse->slots) {
            if (!slot_takeable(*corpse, index, slot, state->identity.id)) continue;
            asked.push_back({index, slot.item.quantity});
            offered.push_back(slot.item);
        }
        if (single && asked.size() != 1) {
            spdlog::info("[Loot] {}'s unread take (796) names one of {} stacks on {}'s corpse; which is unknown, so "
                         "nothing is taken", state->identity.name, asked.size(), corpse->creature);
            return;
        }
        spdlog::info("[Loot] {}'s unread take ({}) is answered from {}'s open window: {} stack(s)", state->identity.name,
                     single ? 796 : 797, corpse->creature, asked.size());
    }
    for (const auto& event : events) {
        if (event.source.storage.ObjectId != corpse->wire.guids.container.ObjectId) continue;
        for (const auto& reference : event.source.slots) {
            const auto held = corpse->slots.find(reference.slot);
            if (held == corpse->slots.end() || held->second.item.id != reference.instance_id || !reference.quantity ||
                reference.quantity > held->second.item.quantity) {
                spdlog::info("[Loot] {} asks {}'s corpse for slot {} x{}, which is not what it holds; ignored",
                             state->identity.name, corpse->creature, reference.slot, reference.quantity);
                continue;
            }
            if (!slot_takeable(*corpse, held->first, held->second, state->identity.id)) {
                spdlog::info("[Loot] {} asks {}'s corpse for slot {}, which is not theirs to take{}", state->identity.name,
                             corpse->creature, reference.slot,
                             party_corpse(*corpse) && aoc::world::allocation_rolls(held->second.method) && !held->second.roll_done
                                 ? " (it waits for its roll)" : "");
                continue;
            }
            if (std::any_of(asked.begin(), asked.end(), [&](const Asked& a) { return a.slot == reference.slot; })) continue;
            asked.push_back({reference.slot, reference.quantity});
            auto item = held->second.item;
            // A partial take leaves the remainder in the corpse under its id, so the taken part needs its own:
            // instance ids are unique across all inventories (migration 29), and the next looter's stack would
            // otherwise carry the same one.
            if (reference.quantity < item.quantity) {
                item.id = random_item_instance_id();
                take_tag.from.emplace(item.id, held->second.item.id);
            }
            item.quantity = reference.quantity;
            offered.push_back(std::move(item));
        }
    }
    if (asked.empty()) return;
    std::vector<aoc::items::ItemInstance> normal_offered = offered;
    std::vector<bool> on_back(offered.size(), false);
    for (size_t i = 0; i < offered.size(); ++i) {
        if (item_goes_on_back(offered[i].variant.item_id)) {
            on_back[i] = true;
            normal_offered[i].quantity = 0;
        }
    }
    aoc::items::EquipmentService::LootResult result;
    try {
        postgres_inventory().with_reason(take_tag, [&] {
            result = equipment_service().loot_items(state->identity.id, state->identity.class_name, kBackpackStorage.capacity,
                                                    normal_offered, &GameServer::random_item_instance_id);
        });
    } catch (const std::exception& ex) {
        spdlog::warn("[Loot] {} could not take from {}'s corpse: {}", state->identity.name, corpse->creature, ex.what());
        return;
    }
    std::vector<bool> placed_on_back(offered.size(), false);
    bool cargo_refused = false;
    for (size_t i = 0; i < offered.size(); ++i) {
        if (!on_back[i]) continue;
        if (result.inventory.equipment.contains(aoc::items::EquipSlot::CargoHold)) {
            cargo_refused = true;
            continue;
        }
        const auto* relic = node_relics_ ? node_relics_->catalog().by_item_id(offered[i].variant.item_id) : nullptr;
        const bool bounded_relic = relic && relic->quantity_limit > 0;
        try {
            if (bounded_relic && (!node_relics_->available() ||
                (transient_inventories_ && transient_inventories_->holds(state->identity.id))))
                throw std::runtime_error("Durable node relic inventory is not available");
            if (!offered[i].crate) offered[i].crate = story_crate_origin();
            const auto place = [&] {
                postgres_inventory().with_reason(take_tag, [&] {
                    auto grant = equipment_service().place_equipped(state->identity.id, state->identity.class_name,
                                                                    kBackpackStorage.capacity, offered[i],
                                                                    aoc::items::EquipSlot::CargoHold);
                    result.inventory = std::move(grant.inventory);
                });
            };
            if (bounded_relic)
                postgres_inventory().with_companion(
                    [&](aoc::storage::pg::Session& session) {
                        const uint64_t runtime = runtime_relic_item_count(relic->item_id);
                        if (runtime < offered[i].quantity)
                            throw std::runtime_error("The offered relic is no longer in this corpse");
                        aoc::storage::pg::NodeRelicStore::check_quantity(
                            session, relic->relic_id, relic->item_id, relic->quantity_limit,
                            runtime - offered[i].quantity);
                    },
                    place);
            else
                place();
            placed_on_back[i] = true;
        } catch (const std::exception& ex) {
            if (bounded_relic) {
                // A lost COMMIT reply can still have saved this exact corpse
                // instance. Adopt that outcome once, rather than leave it in both places.
                if (const auto fresh = reconcile_relic_inventory(cs, client_key, *state)) {
                    result.inventory = *fresh;
                    const auto back = fresh->equipment.find(aoc::items::EquipSlot::CargoHold);
                    if (back != fresh->equipment.end() && back->second.id == offered[i].id) {
                        placed_on_back[i] = true;
                        continue;
                    }
                }
            }
            spdlog::warn("[Loot] {} could not place {} onto the back from {}'s corpse: {}", state->identity.name,
                         item_display_name(offered[i].variant.item_id), corpse->creature, ex.what());
            cargo_refused = true;
        }
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(state->identity.id,
                                                                                                result.inventory);
    // What left the corpse.
    std::vector<size_t> taken;
    std::vector<aoc::items::ItemInstance> as_held;   // each taken stack as the corpse held it
    for (size_t i = 0; i < asked.size(); ++i) {
        if (!placed_on_back[i]) {
            if (result.placed[i].empty()) continue;
        }
        auto& slot = corpse->slots.at(asked[i].slot);
        as_held.push_back(slot.item);
        taken.push_back(i);
        slot.item.quantity -= asked[i].quantity;
        if (!slot.item.quantity) corpse->slots.erase(asked[i].slot);
    }
    const bool emptied = corpse->slots.empty();
    const std::string instigator = emit::CharacterGuidCodec::parse(state->identity.id) ? state->identity.id : "";
    const emit::FIntrepidNetworkGUID loot_actor{corpse->actor, corpse->wire.guids.loot.ServerId,
                                                 corpse->wire.guids.loot.Randomizer};
    try {
        for (size_t k = 0; k < taken.size(); ++k) {
            const auto i = taken[k];
            const bool last = emptied && k + 1 == taken.size();
            emit::BunchWriter blocks;
            const auto append = [&](uint32_t field, const emit::BunchWriter& parameters) {
                const auto block = controller_rpc_block(field, parameters);
                blocks.write_bit_range(block.data(), 0, block.bit_pos());
            };
            if (last) {
                // The window's last item: 241 in place of its Remove, in the
                // bunch that carries its first Add.
                append(emit::ItemStorageEventCodec::kClientRemoveListenerFromStorage,
                       emit::ItemStorageEventCodec::encode_remove_listener(loot_actor));
                if (cs.corpse_window == corpse->actor) cs.corpse_window.reset();   // the 241 closed it
            } else {
                emit::ItemStorageEventWire remove;
                remove.event_type = static_cast<uint8_t>(emit::ItemStorageEventCodec::EventType::Remove);
                remove.item = emit::ItemInstanceCodec::from_owned(as_held[k]);
                remove.instigating_client = instigator;
                emit::StorageEventContainerWire source;
                source.storage = corpse->wire.guids.container;
                source.slots.push_back({asked[i].slot, asked[i].quantity, as_held[k].id});
                remove.targets.push_back(std::move(source));
                if (!send_controller_rpc(cs, cs.addr, client_key, kClientReceiveStorageEvent,
                                         emit::ItemStorageEventCodec::encode(remove)))
                    cs.equipment_restore_sent = false;
            }
            auto looted = as_held[k];
            looted.quantity = asked[i].quantity;
            if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::CorpseTake, state->identity.id, corpse->creature, corpse->creature, aoc::drop_log::items_of(looted));
            if (placed_on_back[i]) {
                if (!looted.crate) looted.crate = offered[i].crate;
                auto add_wire = emit::StorageEventReplies::event(
                    emit::ItemStorageEventCodec::EventType::Add,
                    storage_event_replies(cs, client_key).equipment_storage(),
                    static_cast<uint32_t>(aoc::items::EquipSlot::CargoHold), looted, looted.quantity, instigator);
                if (add_wire.item) add_wire.loot = loot_toast(*add_wire.item, emit::LootCalloutWire::kLoot);
                const auto add = emit::ItemStorageEventCodec::encode(add_wire);
                const auto send_add = [&] {
                    if (last) {
                        append(kClientReceiveStorageEvent, add);
                        return send_reliable_blocks(cs, cs.addr, client_key, 3, blocks);
                    }
                    return send_controller_rpc(cs, cs.addr, client_key, kClientReceiveStorageEvent, add).has_value();
                };
                if (!bracket_crate_add(cs, cs.addr, client_key, state->identity.id, send_add).added)
                    cs.equipment_restore_sent = false;
                sync_trader_sell_crate(cs, client_key, trader_back_of(result.inventory));
                spdlog::info("[Loot] {} takes {} x{} (q{}) from {}'s corpse onto the back", state->identity.name,
                             item_display_name(looted.variant.item_id), looted.quantity, looted.creation->quality,
                             corpse->creature);
                continue;
            }
            bool first = true;
            for (const auto& placement : result.placed[i]) {
                const auto add = emit::ItemStorageEventCodec::encode(loot_add_event(cs, client_key, looted, placement,
                                                                                    instigator));
                if (last && first) {
                    append(kClientReceiveStorageEvent, add);
                    if (!send_reliable_blocks(cs, cs.addr, client_key, 3, blocks)) cs.equipment_restore_sent = false;
                } else if (!send_controller_rpc(cs, cs.addr, client_key, kClientReceiveStorageEvent, add)) {
                    cs.equipment_restore_sent = false;
                }
                first = false;
            }
            std::string where;
            for (const auto& placement : result.placed[i])
                where += (where.empty() ? "" : ", ") +
                         fmt::format("{} {} x{}{}", placement.where.kind == aoc::items::ContainerKind::Backpack ? "backpack"
                                                    : placement.where.kind == aoc::items::ContainerKind::Quest
                                                        ? "quest storage" : "resource bag",
                                     placement.slot, placement.quantity, placement.merged ? " (onto a stack)" : "");
            spdlog::info("[Loot] {} takes {} x{} (q{}) from {}'s corpse into {}", state->identity.name,
                         item_display_name(looted.variant.item_id), looted.quantity, looted.creation->quality,
                         corpse->creature, where);
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Loot] {}'s take from {} could not be described: {}", state->identity.name, corpse->creature,
                     ex.what());
        cs.equipment_restore_sent = false;
    }
    const size_t left_behind = asked.size() - taken.size();
    if (left_behind) {
        if (cargo_refused && left_behind == 1)
            send_trade_callout(cs, client_key, "Cannot pickup crate.  Only one crate may be carried.");
        else
            send_trade_callout(cs, client_key, "Your inventory is full.");
        spdlog::info("[Loot] {} has no room for {} of what {}'s corpse holds; it stays there", state->identity.name,
                     left_behind, corpse->creature);
    }
    refresh_item_casts(cs, cs.addr, client_key);
    // A quest item taken moves its Collect objective now, not at the next
    // three-second look, and a material is a MaterialItemAcquisition
    // (story_quests.inl).
    if (!taken.empty()) {
        std::vector<uint64_t> looted_items;
        for (const auto& held : as_held) looted_items.push_back(held.variant.item_id);
        story_items_changed(cs, client_key, "loot taken", looted_items);
        destinies_.on_event(client_key, aoc::destinies::event::notify("LootItem", static_cast<int32_t>(looted_items.size())));   // the Destinies' loot task
        // Every other window open on a party's corpse: what is left in it, or closed when nothing is (the taker's own window
        // had its Remove or 241 above).
        refresh_corpse_windows(*corpse, {client_key}, "another took from it");
        if (!emptied) {
            hide_unentitled_corpse_viewers(*corpse);
            std::vector<aoc::items::RolledItem> remaining;
            bool remaining_gear = false;
            for (const auto& [index, slot] : corpse->slots) {
                remaining.push_back({slot.item.variant.item_id, slot.item.quantity, slot.item.creation->quality});
                if (design_catalogs().definitions.is_gear(slot.item.variant.item_id)) remaining_gear = true;
            }
            // Keep the canonical open state current for later observers too (CL439850
            // ULootComponent::UpdateCosmeticData protocol-ref updates both h9 and h10).
            corpse->wire.top_rarity = aoc::items::top_rarity(remaining, design_catalogs().definitions);
            corpse->wire.has_equipment = remaining_gear;
            refresh_corpse_rarity(*corpse);
        }
    }
    if (emptied) {
        corpse->emptied_at = std::chrono::steady_clock::now();
        send_to_corpse_viewers(corpse->actor, emit::MobLootCodec::emptied(corpse->wire.guids), "The emptied update");
        spdlog::info("[Loot] {}'s corpse is empty; it goes in {} ms", corpse->creature,
                     corpse_times(*corpse).after_emptied.count());
    }
}


/// ServerCloseLoot (439): the window closed with items left in it.
void GameServer::handle_close_loot(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos,
                       uint64_t payload_bits) {
    std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> container;
    try {
        container = aoc::protocol::emit::ItemStorageEventCodec::decode_close_loot(
            data, std::min(data_len * 8, pos + static_cast<size_t>(payload_bits)), pos);
    } catch (const std::exception&) {}
    const auto* corpse = container ? corpse_by_container(container->ObjectId) : nullptr;
    // The client shut its panel itself, so there is nothing to close -- whichever corpse the 439 names, or none it can read.
    if (!container || (corpse && cs.corpse_window == corpse->actor)) cs.corpse_window.reset();
    spdlog::info("[Loot] {} closes the loot window{}", client_key,
                 corpse ? fmt::format(" of {}'s corpse, {} stack(s) left in it", corpse->creature, corpse->slots.size())
                        : std::string());
}


/// Shuts the loot window this connection has open on `corpse`: ClientRemoveListenerFromStorage (241) names the corpse's loot actor
/// and closes the HUD loot panel whatever is left in it (docs/mob-drops.md, "Walked or taken away"). The window is forgotten whether
/// or not the send went, so a failing send is not repeated every pass.
void GameServer::close_corpse_window(ClientState& cs, const std::string& client_key, const MobCorpse& corpse, const char* why) {
    namespace emit = aoc::protocol::emit;
    cs.corpse_window.reset();
    const emit::FIntrepidNetworkGUID loot_actor{corpse.actor, corpse.wire.guids.loot.ServerId, corpse.wire.guids.loot.Randomizer};
    const bool sent = send_controller_rpc(cs, cs.addr, client_key, emit::ItemStorageEventCodec::kClientRemoveListenerFromStorage,
                                          emit::ItemStorageEventCodec::encode_remove_listener(loot_actor))
                          .has_value();   // an engaged send's bunch, as `if (!send_controller_rpc(...))` reads it elsewhere
    spdlog::info("[Loot] {}'s loot window of {}'s corpse is closed ({}){}", client_key, corpse.creature, why,
                 sent ? "" : "; the close could not be sent");
}


/// `close_corpse_window` on every connection that has `corpse`'s window open: a corpse taken away, let go of or stood up from.
void GameServer::close_corpse_windows_on(const MobCorpse& corpse, const char* why) {
    for (auto& [key, cs] : clients_)
        if (cs.corpse_window == corpse.actor) close_corpse_window(cs, key, corpse, why);
}


/// Once a combat pass, per player: the loot window stays open only while its corpse is there and within reach
/// (`aoc::world::corpse_window_closes`). A record that is gone had its windows closed with it (close_corpse_windows_on); one left here
/// is a window whose record went some other way, forgotten without a word.
void GameServer::close_corpse_window_if_left(ClientState& cs, const std::string& client_key) {
    if (!cs.corpse_window) return;
    const auto it = mob_corpses_.find(*cs.corpse_window);
    if (it == mob_corpses_.end()) { cs.corpse_window.reset(); return; }
    const MobCorpse& corpse = it->second;
    const auto* npc = npc_combat().find(corpse.actor);
    bool is_killer = false;
    if (corpse.killer_reaches_anywhere) {
        const auto who = character_states_.read(client_key, [](const auto& c) { return c.identity(); });
        is_killer = who && who->id == corpse.killer_id;
    }
    if (aoc::world::corpse_window_closes(npc && cs.position_current, corpse_distance(cs, npc), kCorpseReachCm, is_killer,
                                         corpse.killer_reaches_anywhere))
        close_corpse_window(cs, client_key, corpse, "walked out of reach");
}


/// Every population death whose point stands a new actor has a corpse record
/// (round 2, stage 4): its clock is what takes the corpse away, and without
/// one the dead actor would lie for good beside its successor. A kill a
/// player made rolled one already (`drop_mob_loot`); anything else -- a
/// creature with no Blueprint, an empty loot catalog, a GM's, a field's or a
/// pet's kill -- gets one with nothing on it, which goes 15 s after the death
/// (DeathLifespan).
void GameServer::ensure_population_corpse(uint64_t actor, std::chrono::steady_clock::time_point died_at) {
    if (mob_corpses_.count(actor)) return;
    const auto population = population_actors_.find(actor);
    if (population == population_actors_.end()) return;
    const auto& placement = population->second.placement;
    MobCorpse corpse;
    corpse.actor = actor;
    const std::string& shown = aoc::world::npc_display_name(placement);
    corpse.creature = !shown.empty() ? shown : placement.id;
    corpse.died_at = died_at;
    corpse.population = true;
    corpse.boss = placement.boss;
    spdlog::info("[Loot] {} ({}) leaves a corpse with nothing on it (no kill of a player's rolled one); it goes "
                 "{} s after its death", corpse.creature, placement.id,
                 std::chrono::duration_cast<std::chrono::seconds>(corpse_times(corpse).without_loot).count());
    mob_corpses_.emplace(actor, std::move(corpse));
}


/// A corpse taken away: a population creature is closed on every connection
/// -- with `respawn.independent_of_corpse`, retired whole, its point's new
/// creature standing on its own clock; without, not opened again until it
/// stands up -- and any other keeps standing as before, its loot grey.
void GameServer::take_corpse_away(MobCorpse& corpse, const char* why) {
    namespace emit = aoc::protocol::emit;
    close_corpse_windows_on(corpse, why);   // whoever has its window open is told before the actor closes under them
    if (!corpse.slots.empty())
        send_to_corpse_viewers(corpse.actor, emit::MobLootCodec::emptied(corpse.wire.guids), "The expired update");
    if (corpse.population && creature_ai().respawn.independent_of_corpse && population_respawns_anew(corpse.actor)) {
        spdlog::info("[Loot] {}'s corpse is taken away ({}){}", corpse.creature, why,
                     corpse.slots.empty() ? "" : fmt::format(", {} stack(s) unlooted", corpse.slots.size()));
        // Its death is on its point already (every pass notes them); this
        // only makes sure, before the actor goes, that its point waits.
        note_population_death(corpse.actor);
        retire_population_corpse(corpse.actor, why);
        return;
    }
    if (corpse.population) {
        for (auto& [key, cs] : clients_) {
            cs.corpse_loot_sent.erase(corpse.actor);
            let_go_of_population_view(cs, key, corpse.actor);
        }
        corpses_gone_.insert(corpse.actor);
    } else {
        for (auto& [key, cs] : clients_) cs.corpse_loot_sent.erase(corpse.actor);
    }
    spdlog::info("[Loot] {}'s corpse is taken away ({}){}", corpse.creature, why,
                 corpse.slots.empty() ? "" : fmt::format(", {} stack(s) unlooted", corpse.slots.size()));
}


/// The corpses' clocks, once a combat pass: public at 60 s, taken away 4 s
/// after the last item, 15 s after a death that dropped nothing, or at the
/// end of the loot's lifetime -- a boss's 120, 20 and 240 s
/// (`aoc::world::corpse_step`).
void GameServer::tick_mob_corpses() {
    if (mob_corpses_.empty()) return;
    namespace emit = aoc::protocol::emit;
    const auto now = std::chrono::steady_clock::now();
    tick_group_rolls(now);
    std::vector<uint64_t> gone;
    for (auto& [actor, corpse] : mob_corpses_) {
        const auto* npc = npc_combat().find(actor);
        if (!npc || npc->alive()) {   // stood up or went some other way
            close_corpse_windows_on(corpse, "its creature stood up or went");
            gone.push_back(actor);
            continue;
        }
        refresh_corpse_rarity(corpse);
        aoc::world::CorpseClock clock;
        clock.died_at = corpse.died_at;
        clock.emptied_at = corpse.emptied_at;
        clock.dropped = corpse.dropped;
        clock.emptied = corpse.slots.empty();
        clock.public_loot = corpse.wire.public_loot;
        const auto verdict = aoc::world::corpse_step(clock, now, corpse_times(corpse));
        if (verdict.step == aoc::world::CorpseStep::TurnsPublic) {
            corpse.wire.public_loot = true;
            const uint64_t corpse_actor = actor;
            const bool any_public = std::any_of(corpse.slots.begin(), corpse.slots.end(), [this, corpse_actor](const auto& entry) {
                return !entry.second.quest_only && entry.second.winner.empty() && !group_roll_runs_on(corpse_actor, entry.first);
            });
            if (any_public) {
                send_to_corpse_viewers(actor, emit::MobLootCodec::made_public(corpse.wire.guids), "The public switch");
                for (auto& [key, cs] : clients_) {
                    if (cs.corpse_loot_sent.count(actor)) continue;
                    const auto channel = watching(cs, *npc);
                    if (!channel) continue;
                    send_corpse_loot(cs, cs.addr, key, *npc, channel, /*with_death=*/false);
                }
                spdlog::info("[Loot] {}'s loot is public now: anyone may take it", corpse.creature);
            } else {
                spdlog::info("[Loot] {}'s loot reached its public timer with no publicly takeable items left", corpse.creature);
            }
            continue;
        }
        if (verdict.step != aoc::world::CorpseStep::Goes) continue;
        take_corpse_away(corpse, verdict.why);
        gone.push_back(actor);
    }
    for (const auto actor : gone) {
        for (auto it = group_rolls_.begin(); it != group_rolls_.end();) {
            if (it->second.actor != actor) { ++it; continue; }
            spdlog::info("[Loot] the roll on slot {} of a corpse taken away is dropped", it->second.slot);
            it = group_rolls_.erase(it);
        }
        mob_corpses_.erase(actor);
    }
}


/// Whether a creature may stand up: not while its corpse is still there.
bool GameServer::corpse_still_there(uint64_t actor) const { return mob_corpses_.count(actor) != 0; }

