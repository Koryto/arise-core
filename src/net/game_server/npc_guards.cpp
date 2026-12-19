// Out-of-line GameServer members split from npc_guards.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows

bool GameServer::guards_on() const { return creature_ai().guards.enabled; }


/// Whether `definition`'s class fights creatures (`guards.scope`): it
/// detects NPCs (bDetectNPCs), and under "guards" its relationship to a
/// plain player is one of the Guard_* ones -- Guard_GuardToPlayer for
/// the town guards, Guard_NodeWar for the node-war ones -- read from the
/// data, not a list of names. Said once per class.
bool GameServer::npc_class_in_combat_scope(const aoc::world::MonsterDefinition& definition,
                           const std::vector<uint64_t>& spawn_alignments) {
    std::string spawn_key;
    if (spawn_alignments.empty()) {
        if (const auto it = npc_class_combat_scope_.find(&definition);
            it != npc_class_combat_scope_.end() && it->second.class_path == definition.class_path)
            return it->second.fighter;
    } else {
        spawn_key = aoc::world::spawn_side_key(definition, spawn_alignments);
        if (const auto it = npc_spawn_combat_scope_.find(spawn_key); it != npc_spawn_combat_scope_.end()) return it->second;
    }
    bool fighter = false;
    std::string as;
    const auto& temper = definition.intelligence;
    if (temper.read && temper.detect_npcs && !definition.untouchable) {
        if (creature_ai().guards.scope == "all") {
            fighter = true;
            as = "scope all";
        } else {
            const auto& relationships = relationship_catalog();
            const auto player = aoc::world::player_side(alignment_catalog());
            if (!relationships.empty() && !player.alignments.empty()) {
                const auto answer =
                    relationships.resolve(aoc::world::spawn_side(definition, spawn_alignments), player);
                if (answer.defined() && answer.relationship->name.rfind("Guard_", 0) == 0) {
                    fighter = true;
                    as = answer.relationship->name + " to a player";
                }
            }
        }
    }
    if (fighter)
        spdlog::info("[Combat] {}{} fights creatures: it detects NPCs every {:.0f} s ({:.0f} s heightened) and is "
                     "{}{}", definition.archetype, spawn_key.empty() ? "" : " (its spawn's alignments)",
                     temper.npc_detection_interval_s, temper.heightened_npc_detection_interval_s, as,
                     temper.protect_friendly_players ? "; it protects friendly players" : "");
    if (spawn_key.empty())
        npc_class_combat_scope_[&definition] = {definition.class_path, fighter};
    else
        npc_spawn_combat_scope_.emplace(std::move(spawn_key), fighter);
    return fighter;
}


/// `npc_class_in_combat_scope`'s answer where it has been worked out already --
/// every fighter that fights has been asked -- and false otherwise; for a
/// const path (`plan_chase_stop`).
bool GameServer::npc_combat_scope_known(const aoc::world::NpcCombatant& npc) const {
    if (!npc.monster_definition) return false;
    const auto& definition = *npc.monster_definition;
    if (!npc.spawn_alignments.empty()) {
        const auto it = npc_spawn_combat_scope_.find(aoc::world::spawn_side_key(definition, npc.spawn_alignments));
        return it != npc_spawn_combat_scope_.end() && it->second;
    }
    const auto it = npc_class_combat_scope_.find(&definition);
    return it != npc_class_combat_scope_.end() && it->second.class_path == definition.class_path &&
           it->second.fighter;
}


/// Whether a creature could swing at anybody at all: a read temper, a
/// rotation or a plan, an ability component to show it on,
/// not a GM's passive spawn, not a training dummy, and no class of its
/// lineage kept `unarmed` by config/monsters/npc-attacks.json -- the
/// guards whose plans are not reviewed against a capture yet; the
/// soldier and the wizard are armed (their kills are in the capture).
bool GameServer::npc_armed(const aoc::world::NpcCombatant& npc) {
    const auto& definition = npc.monster_definition;
    if (!definition || !definition->intelligence.read || !npc.ability_guid || npc.dummy) return false;
    if (npc.behaviour == aoc::world::MobBehaviour::Passive) return false;
    if (npc_attacks().unarmed(definition->inheritance)) return false;
    return npc_rotation(*definition) != nullptr || npc_plan(npc) != nullptr;
}


/// Whether this creature fights creatures: guards on, its class a
/// fighter (`npc_class_in_combat_scope`), and armed.
bool GameServer::npc_can_fight_npcs(const aoc::world::NpcCombatant& npc) {
    return guards_on() && npc.monster_definition &&
           npc_class_in_combat_scope(*npc.monster_definition, npc.spawn_alignments) && npc_armed(npc);
}


/// IsEnemy (protocol-ref) between two spawns, `b` on `a`'s map or not --
/// (CombatPermissions & 3) == 1 -- through the context walk, worked out
/// once a pair of classes and their spawns' alignments (`spawn_side`).
/// False with no relationship data.
bool GameServer::npc_enemies(const aoc::world::NpcCombatant& a, const aoc::world::NpcCombatant& b, bool on_hate_map) {
    const auto& da = *a.monster_definition;
    const auto& db = *b.monster_definition;
    const bool plain_pair = a.spawn_alignments.empty() && b.spawn_alignments.empty();
    if (plain_pair) {
        if (const auto* cached = npc_class_enemies_.find(da, db))
            return on_hate_map ? cached->second : cached->first;
    }
    auto key = std::make_pair(aoc::world::spawn_side_key(da, a.spawn_alignments),
                              aoc::world::spawn_side_key(db, b.spawn_alignments));
    auto it = npc_enemies_.find(key);
    if (it == npc_enemies_.end()) {
        std::pair<bool, bool> found{false, false};
        const auto& relationships = relationship_catalog();
        if (!relationships.empty()) {
            const auto answer = relationships.resolve(aoc::world::spawn_side(da, a.spawn_alignments),
                                                      aoc::world::spawn_side(db, b.spawn_alignments));
            found = {aoc::world::is_enemy(answer.permits(false)), aoc::world::is_enemy(answer.permits(true))};
        }
        it = npc_enemies_.emplace(std::move(key), found).first;
    }
    if (plain_pair) npc_class_enemies_.put(da, db, it->second);
    return on_hate_map ? it->second.second : it->second.first;
}


/// Whether `npc` may swing at creature `victim`: guards on, another
/// creature that is alive, attackable and no training dummy, and IsEnemy
/// with it on the swinger's map (a guard to a goblin Hostile, a goblin to
/// a guard Hostile; a Phoenix Sentinel to a goblin Ignore, never).
bool GameServer::npc_may_harm_npc(const aoc::world::NpcCombatant& npc, const aoc::world::NpcCombatant& victim) {
    if (!guards_on() || npc.actor_guid == victim.actor_guid) return false;
    if (!npc.monster_definition || !victim.monster_definition) return false;
    if (!victim.attackable() || victim.dummy) return false;
    return npc_enemies(npc, victim, true);
}


/// A creature as a contender on another's hate map: where it stands, its
/// floor its z less its standing height, grounded; alive while it is
/// attackable (retail's IsTargetable: a huntable animal or a dummy never
/// is); no trail, so a chase goes at it straight
/// (`trail_chase.straight_without_walked_way`).
aoc::world::Contender GameServer::npc_contender(const aoc::world::NpcCombatant& other) {
    aoc::world::Contender one;
    one.key = aoc::world::npc_hate_key(other.actor_guid);
    one.x_cm = other.x;
    one.y_cm = other.y;
    one.z_cm = other.z;
    one.alive = other.attackable() && !other.dummy;
    one.floor_cm = other.z - aoc::world::standing_height_of(other.monster_definition);
    one.floor_grounded = true;
    return one;
}


/// The creatures `actor`'s hate map names, as contenders, appended to
/// `out`; true when there was one. A creature that is gone is left out,
/// and `NpcAggro::choose` takes it off the map.
bool GameServer::add_npc_contenders(uint64_t actor, std::vector<aoc::world::Contender>& out) {
    const auto* fight = npc_aggro_.find(actor);
    if (!fight) return false;
    bool any = false;
    for (const auto& [key, entry] : fight->hate)
        if (const auto other = aoc::world::npc_of(key))
            if (const auto* victim = npc_combat().find(*other)) {
                out.push_back(npc_contender(*victim));
                any = true;
            }
    return any;
}


/// Whether some connection has this creature open (`watching`): a swing
/// at a creature is shown to whoever watches its swinger, and a fighter
/// runs only while somebody does (`guards.active` "open").
bool GameServer::npc_watched(const aoc::world::NpcCombatant& npc) {
    for (auto& [key, cs] : clients_)
        if (watching(cs, npc)) return true;
    return false;
}

bool GameServer::npc_watched_lately(const aoc::world::NpcCombatant& npc) {
    if (!population_actors_.count(npc.actor_guid)) return npc_watched(npc);
    if (const auto now = std::chrono::steady_clock::now(); now >= watched_population_due_) {
        watched_population_due_ = now + kWatchedPopulationFor;
        watched_population_.clear();
        for (auto& [key, cs] : clients_)
            for (const auto& [actor, view] : cs.population_views)
                if (view.opened && !watched_population_.count(actor))
                    if (const auto* open = npc_combat().find(actor); open && watching(cs, *open))
                        watched_population_.insert(actor);
    }
    return watched_population_.count(npc.actor_guid) != 0;
}


/// Whether a swing at `target` would be shown: the player's or companion
/// owner's connection watching the swinger, or a creature watched by anybody.
bool GameServer::swing_shown_to(const aoc::world::NpcCombatant& npc, const std::string& target) {
    if (aoc::world::is_npc_key(target)) return npc_watched(npc);
    const auto* aimed_at = hate_client(target);
    return aimed_at && watching(*aimed_at, npc);
}


/// Everything a creature knew of creatures, forgotten: a death, a
/// respawn, a despawn (`forget_creature_ai`).
void GameServer::forget_creature_guards(uint64_t actor) {
    npc_guard_detection_.forget(actor);
    npc_protected_.forget(actor);
    // Retail clears bInCombat with the death (bIsDead and it in one block, Lance Feb 7 Hawk pkt 1783; #385).
    if (npc_in_combat_.erase(actor))
        if (const auto* npc = npc_combat().find(actor)) send_npc_in_combat(*npc, false);
}


/// One creature's NPC gather and notice, on a scanning pass (retail's
/// tick protocol-ref; world/npc_guards.h). A fighter gathers every creature
/// within max(sight, hearing) + its interval x 10 cm that it is IsEnemy
/// of; a creature that starts fights and detects NPCs
/// (`guards.creatures_notice_guards`) gathers the fighters near it. Each
/// one its own notice test passes -- the adjusted radius, heard or seen
/// with its real facing, in sight -- goes on its map at threat 10, and it
/// is heightened for DetectedHostileCooldown. Nobody new while it fights
/// (`notice.not_while_fighting`), nor on its way home.
void GameServer::notice_npcs(aoc::world::NpcCombatant& npc, const aoc::world::NpcIntelligence& intelligence,
                     std::chrono::steady_clock::time_point now) {
    const auto& rule = creature_ai().guards;
    if (!rule.enabled || !rule.notice_creatures || !npc.monster_definition) return;
    const auto& temper = npc.monster_definition->intelligence;
    if (!temper.read || !temper.detect_npcs) return;
    const bool fighter = npc_can_fight_npcs(npc);
    if (!fighter && !(rule.creatures_notice_guards && intelligence.aggressive())) return;
    const auto actor = npc.actor_guid;
    if (npc_leash_.leashing(actor)) return;
    if (!fighter) {
        // Nothing to gather where no fighter stands.
        ensure_npc_scan_grid(now);
        if (npc_scan_grid_.fighters.empty()) return;
    }
    const auto* held = npc_aggro_.find(actor);
    const bool fighting = held && !held->hate.empty();
    if (!npc_guard_detection_.due(actor, temper, fighting, now, !rule.npc_detection_intervals)) return;
    if ((fighting && creature_ai().notice.not_while_fighting) || (held && held->calming)) return;
    if (!fighter && !npc_armed(npc)) return;
    const bool heightened = npc_guard_detection_.heightened(actor, temper, fighting, now);
    const double interval = aoc::world::NpcGuardDetection::interval_s(temper, heightened);
    const double gather = aoc::world::NpcGuardDetection::gather_radius_cm(temper, interval);
    // The ordinary test, its own senses and its adjusted radius (a guard's
    // 10000 cm, no curve); bDetectNPCs was its gate, not bDetectPlayers.
    auto senses = intelligence;
    senses.detect_players = true;
    const double adjusted = npc_notice_radius(npc, intelligence).radius_cm;
    const aoc::world::NpcPose pose{npc.x, npc.y, npc.z, npc_facing(npc)};
    const auto& sight = creature_ai().sight;
    const bool in_sight_asked = sight.asks(sight.notice) && npc_sight().has_data();
    const float threat = creature_ai().targeting.soft_claim
                             ? static_cast<float>(creature_ai_records().constants().initial_threat)
                             : 0.0f;
    const double gather_sq = gather * gather;
    const auto consider = [&](uint64_t other_actor) {
        if (other_actor == actor) return;
        // A quest creature one character owns is that character's and their pet's to fight alone (our rule, #46
        // round 6): no guard or wild creature goes after it, nor it after theirs.
        if (!quest_spawn_actors_.same_owner(actor, other_actor)) return;
        const auto* other = npc_combat().find(other_actor);
        if (!other || !other->attackable() || other->dummy || !other->monster_definition) return;
        const double dx = other->x - npc.x, dy = other->y - npc.y, dz = other->z - npc.z;
        const double dist_sq = dx * dx + dy * dy + dz * dz;
        if (dist_sq > gather_sq) return;
        if (!fighter && !npc_can_fight_npcs(*other)) return;
        if (!npc_enemies(npc, *other, false)) return;
        // Check senses before allocating the hate-map key string: `perceives_unprovoked` reads position & alive only.
        aoc::world::Contender probe;
        probe.x_cm = other->x;
        probe.y_cm = other->y;
        probe.z_cm = other->z;
        probe.alive = true;
        const auto sense = aoc::world::perceives_unprovoked(senses, adjusted, pose, probe);
        if (sense == aoc::world::NpcSense::None) return;
        const auto key = aoc::world::npc_hate_key(other_actor);
        if (const auto* now_held = npc_aggro_.find(actor); now_held && now_held->hate.count(key)) return;
        if (in_sight_asked && !npc_sees_npc(npc, *other, now)) return;
        npc_aggro_.add_hate(actor, key, 0.0f, threat, now);
        npc_guard_detection_.spotted(actor, now);
        spdlog::info("[Combat] {} notices {} ({}) at {:.1f} m ({}{}, NPC gather every {:.0f} s{})", npc.id, key,
                     other->id, std::sqrt(dist_sq) / 100.0, aoc::world::describe_sense(sense),
                     in_sight_asked ? ", in sight" : "", interval, heightened ? ", heightened" : "");
    };
    if (fighter) {
        npcs_near(npc.x, npc.y, gather, consider);
    } else {
        nearby_npc_combatants(npc.x, npc.y, gather, consider);
    }
}


/// Current relationship to this connected player, not the class's answer to a plain player. The existing
/// flagged adapter keeps per-guard tier policy and spawn/dialogue alignments; undefined flagged pairs use
/// the existing plain fallback. Neither undefined nor merely non-hostile means FRIENDLY.
bool GameServer::npc_protects_player(const aoc::world::NpcCombatant& npc, const std::string& player) {
    if (!npc.monster_definition) return false;
    const auto* cs = clients_.find(player);
    if (!cs || cs->phase < ClientState::CONNECTED) return false;
    const auto& definition = *npc.monster_definition;
    const auto flagged = flagged_relationship(npc, definition, *cs);
    return aoc::world::protection_eligible(flagged ? *flagged : player_relationship_of(npc, definition));
}


/// bProtectFriendlyPlayers (protocol-ref; world/npc_guards.h): a fighter binds each currently FRIENDLY player
/// its own notice test passes on a scanning pass. Every UpdateProtectedPlayersInterval it lets go of whoever
/// is gone, dead, no longer FRIENDLY to this protector, or outside its gather.
void GameServer::protect_noticed_players(const aoc::world::NpcCombatant& npc, const std::vector<aoc::world::Contender>& world,
                                 const std::function<bool(const aoc::world::Contender&)>& noticed,
                                 std::chrono::steady_clock::time_point now) {
    const auto& rule = creature_ai().guards;
    if (!rule.enabled || !rule.protect_players || !npc.monster_definition) return;
    const auto& temper = npc.monster_definition->intelligence;
    if (!temper.protect_friendly_players || !npc_can_fight_npcs(npc)) return;
    for (const auto& who : world) {
        if (!who.alive || !noticed(who) || !npc_protects_player(npc, who.key)) continue;
        // Debug: each town guard binds only the players currently FRIENDLY to it.
        if (!npc_protected_.protects(npc.actor_guid, who.key))
            spdlog::debug("[Combat] {} protects {} (bProtectFriendlyPlayers): an enemy hit on them puts its "
                          "instigator on its map", npc.id, who.key);
        npc_protected_.protect(npc.actor_guid, who.key, now);
    }
    const double reach = aoc::world::NpcDetection::gather_radius_cm(temper);
    const auto still_near = [&](const std::string& key) {
        const auto who = std::find_if(world.begin(), world.end(), [&](const auto& one) { return one.key == key; });
        if (who == world.end() || !who->alive || !npc_protects_player(npc, key)) return false;
        const double dx = who->x_cm - npc.x, dy = who->y_cm - npc.y, dz = who->z_cm - npc.z;
        return dx * dx + dy * dy + dz * dz <= reach * reach;
    };
    for (const auto& key :
         npc_protected_.renew(npc.actor_guid, temper.update_protected_players_interval_s, now, still_near))
        spdlog::debug("[Combat] {} no longer protects {}: gone, dead, no longer friendly or beyond {:.0f} cm "
                      "at its renewal", npc.id, key, reach);
}


/// A creature's hit landed on a protected player (HandleProtectedPlayerHit,
/// protocol-ref): each live protector still FRIENDLY to that player puts the creature on its
/// map at threat 10, at any distance, unless it hates it already, is
/// leashing, or the hit is not an Enemy hit (ApplicableTargets 2).
void GameServer::protect_struck_player(const std::string& player, const aoc::world::NpcCombatant& attacker, uint64_t hit_id,
                               std::chrono::steady_clock::time_point now) {
    const auto& rule = creature_ai().guards;
    if (!rule.enabled || !rule.protect_players) return;
    const auto protectors = npc_protected_.protectors(player);
    if (protectors.empty()) return;
    const auto* hit = hit_id ? effect_records().hit_by_id(hit_id) : nullptr;
    const uint8_t targets = hit ? hit->targets : 0;
    const auto key = aoc::world::npc_hate_key(attacker.actor_guid);
    const float threat = creature_ai().targeting.soft_claim
                             ? static_cast<float>(creature_ai_records().constants().initial_threat)
                             : 0.0f;
    for (const auto guard : protectors) {
        const auto* protector = npc_combat().find(guard);
        if (!protector || !protector->alive() || guard == attacker.actor_guid) continue;
        if (!npc_protects_player(*protector, player)) continue;
        // The owner's own quest creature hits the owner: only the owner's pet may answer it (same rule as notice_npcs).
        if (!quest_spawn_actors_.same_owner(guard, attacker.actor_guid)) continue;
        const auto* held = npc_aggro_.find(guard);
        if (!aoc::world::protect_adds(targets, npc_leash_.leashing(guard), held && held->hate.count(key)))
            continue;
        npc_aggro_.add_hate(guard, key, 0.0f, threat, now);
        npc_guard_detection_.spotted(guard, now);
        spdlog::info("[Combat] {} protects {}: {}'s {} on them puts {} on its map ({:.1f} m away)", protector->id,
                     player, attacker.id, hit ? hit->name : fmt::format("{:#x}", hit_id), key,
                     std::sqrt((attacker.x - protector->x) * (attacker.x - protector->x) +
                               (attacker.y - protector->y) * (attacker.y - protector->y)) / 100.0);
    }
}

/// A player's landed Enemy hit on a protected player (HandleProtectedPlayerHit,
/// protocol-ref, no player/NPC test on the instigator). Same map add as
/// protect_struck_player, keyed by the attacker's connection key. Gated by
/// guards.protect_from_players (default false). Does not swing. Effect and
/// zone landings are not callers: the dump skips two unnamed source types and
/// hit flag 0x20 (INFERRED).
void GameServer::protect_struck_player_by_player(const std::string& player, const std::string& attacker,
                                                 uint64_t hit_id, std::chrono::steady_clock::time_point now) {
    const auto& rule = creature_ai().guards;
    if (!rule.enabled || !rule.protect_players || !rule.protect_from_players) return;
    if (player.empty() || attacker.empty() || player == attacker || aoc::world::is_npc_key(attacker)) return;
    // Guards do not intervene in sanctioned PvP: active duels, node wars, or caravan events.
    const auto* victim_cs = clients_.find(player);
    const auto* attacker_cs = clients_.find(attacker);
    if (victim_cs && attacker_cs && !victim_cs->char_id.empty() && !attacker_cs->char_id.empty()) {
        if (duels_.fighting(attacker_cs->char_id, victim_cs->char_id)) return;
        if (node_wars_ && node_wars_->opponents(attacker, player).has_value()) return;
        namespace rules = aoc::pvp::corruption_rules;
        if (rules::event_opponents(pawn_alignments(attacker), pawn_alignments(player),
                                   pvp_relay_.alignment_named(rules::kEventAttackerAlignment),
                                   pvp_relay_.alignment_named(rules::kEventDefenderAlignment)))
            return;
    }
    const auto protectors = npc_protected_.protectors(player);
    if (protectors.empty()) return;
    const auto* hit = hit_id ? effect_records().hit_by_id(hit_id) : nullptr;
    const uint8_t targets = hit ? hit->targets : 0;
    const float threat = creature_ai().targeting.soft_claim
                             ? static_cast<float>(creature_ai_records().constants().initial_threat)
                             : 0.0f;
    for (const auto guard : protectors) {
        const auto* protector = npc_combat().find(guard);
        if (!protector || !protector->alive()) continue;
        if (!npc_protects_player(*protector, player)) continue;
        const auto* held = npc_aggro_.find(guard);
        if (!aoc::world::player_protect_adds(rule.protect_from_players, targets, npc_leash_.leashing(guard),
                                             held && held->hate.count(attacker), player, attacker))
            continue;
        npc_aggro_.add_hate(guard, attacker, 0.0f, threat, now);
        npc_guard_detection_.spotted(guard, now);
        spdlog::info("[Combat] {} protects {}: {}'s {} on them puts {} on its map", protector->id, player, attacker,
                     hit ? hit->name : fmt::format("{:#x}", hit_id), attacker);
    }
}


/// What one landing of a creature's swing takes off another creature:
/// retail's DamageMod (abilities/npc_damage.h) with the swinger's sheet
/// on one side -- a guard's Overtuned list, x10 on its combat ratings --
/// and the struck creature's own sheet on the other, its mitigation with
/// what stands on it folded in (`DamageMath::target_mitigation`), and
/// both NPC level penalties (`npc_versus_npc_penalty`). Rolled like any
/// creature's blow. A level 3 guard's crit Bandit_Raider_Strike_01 on a
/// level 1 Sickly Goblin is 2361.573, the capture's Value to the
/// thousandth (test_npc_damage).
GameServer::NpcBlow GameServer::npc_damage_on_npc(const aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwingLanding& landing,
                              const aoc::world::NpcCombatant& victim) {
    namespace ab = aoc::abilities;
    NpcBlow blow;
    const auto coefficient = ab::NpcAttackCatalog::coefficient_at(
        landing, npc.elite_rank,
        landing.rolls ? std::uniform_real_distribution<double>(0.0, 1.0)(npc_rolls_)
                      : ab::NpcAttackCatalog::kMiddleRoll,
        0.0, {&npc.status.effects, &victim.status.effects, aoc::world::EffectClock::now()});
    if (!coefficient) {
        blow.unread = true;
        return blow;
    }
    ensure_stat_design();
    if (!stat_design_) return blow;
    NpcAttackerSheet live_sheet;
    const auto* sheet = npc_live_attacker_sheet(npc, live_sheet);
    if (!sheet) return blow;
    return sheet_blow_on_npc(*sheet, npc.level, *coefficient, landing.damage_hit(), victim, true);
}

/// The same blow from any attacker whose two schools' stats are `sheet`
/// and whose level is `level`, at a coefficient already read: a creature's
/// (`npc_damage_on_npc`) and the Summoner's pet's swing, the pet being a
/// creature at its owner's level (`pet_blow_on_npc`). `rolls` false
/// rolls no miss, crit or block.
GameServer::NpcBlow GameServer::sheet_blow_on_npc(const NpcAttackerSheet& sheet, int32_t level, double coefficient, uint64_t damage_hit,
                              const aoc::world::NpcCombatant& victim, bool rolls) {
    namespace ab = aoc::abilities;
    NpcBlow blow;
    ensure_stat_design();
    if (!stat_design_) return blow;
    const auto victim_sheet = npc_effect_sheet(victim);
    if (!victim_sheet) return blow;
    const auto& rule = creature_ai().damage;
    if (rule.school_by_element) {
        const auto* hit = effect_records().hit_by_id(damage_hit);
        static const std::vector<std::string> kNoTags;
        blow.school = ab::npc_hit_school(hit ? hit->tags : kNoTags, sheet.physical.power, sheet.magical.power);
    } else {
        const auto larger = sheet.magical.power >= sheet.physical.power ? ab::NpcSchool::Magical
                                                                        : ab::NpcSchool::Physical;
        blow.school.power = blow.school.defence = larger;
    }
    auto& in = blow.inputs;
    in.coefficient = coefficient;
    in.attacker = blow.school.power == ab::NpcSchool::Magical ? sheet.magical : sheet.physical;
    in.target = ab::npc_target_stats(
        [&](std::string_view name) -> std::optional<double> {
            const auto id = stat_id_named(name);
            if (!id) return std::nullopt;
            return static_cast<double>(victim_sheet->value(id));
        },
        blow.school.defence);
    blow.magical = blow.school.defence == ab::NpcSchool::Magical;
    in.target.mitigation = damage_math().target_mitigation(stat_design_.get(), &victim, blow.magical);
    if (in.attacker.penetration < 1.0)
        in.target.mitigation = ab::DamageMath::contested_mitigation(
            stat_design_.get(), in.target.mitigation, std::clamp(in.attacker.penetration, 0.001, 1.0));
    in.level_penalty = aoc::world::npc_versus_npc_penalty(stat_design_->curve(kNpcLevelPenaltyDmgCurve),
                                                          stat_design_->curve(kNpcLevelPenaltyMitCurve),
                                                          level, victim.level);
    in.multipliers = rule.power_mult;
    if (!(in.attacker.power > 0)) return blow;
    if (rule.rolls && rolls) {
        blow.chances = ab::npc_hit_chances(in.attacker, in.target);
        blow.roll = ab::roll_npc_hit(blow.chances, true, npc_rolls_);
    }
    in.miss = blow.roll.miss;
    in.crit = blow.roll.crit;
    in.block = blow.roll.block;
    blow.amount = ab::npc_blow(in);
    return blow;
}


/// A creature's blow on another creature (`land_npc_attack`'s twin for a
/// creature target; docs/creature-ai.md, "Guards"). The blow
/// (`npc_damage_on_npc`), with `guards.lethal`'s floor for a fighter's
/// blow on a creature that is no fighter, struck in whole points; its
/// health to everyone who has it open; the confirmation to every player
/// within `guards.third_party_radius_cm` of the swinger; and then the
/// creature fights back (`npc_fights_back`) or dies (`npc_killed_by_npc`).
/// A landing that only applies effects lands nothing on a creature
/// (INFERRED: creature-on-creature effects are not modelled).
///
/// A zone shot's (`NpcSwingLanding::zone`, `attacks.zone_shots`) is the
/// exception: a goblin shaman's Oozing Bomb thrown at a guard. Its ground
/// stands where it falls, at the struck creature, for whoever stands in it
/// (`leave_creature_zones`, as on a player), and its arrival hit is the
/// blow (`NpcAttackCatalog::zone_arrival`: GoblinShaman_OozingBomb_Damage,
/// 1.6x power), because a creature's zone ticks strike players, pets and
/// mounts only (`land_creature_zone_tick`). Before the shamans threw it,
/// their legacy Bludgeon struck a guard; a bare landing would strike
/// nothing.
void GameServer::land_npc_on_npc(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                         const aoc::abilities::NpcSwingLanding& shot, size_t landing_index, uint64_t victim_actor) {
    auto* victim = npc_combat().mutable_find(victim_actor);
    if (!victim || !victim->attackable() || victim->dummy) return;
    if (!npc_may_harm_npc(npc, *victim)) return;
    const auto now = std::chrono::steady_clock::now();
    std::optional<aoc::abilities::NpcSwingLanding> arrival;
    if (!shot.zone.empty()) {
        leave_creature_zones(npc, swing, shot, landing_index, {victim->x, victim->y, victim->z}, {},
                             aoc::world::standing_height_of(victim->monster_definition));
        arrival = aoc::abilities::NpcAttackCatalog::zone_arrival(shot, lingering_catalog(), effect_records());
        if (!arrival)
            spdlog::warn("[Combat] {}'s {} on {}: its ground {} has no blow that reads", npc.id, swing.ability,
                         victim->id, shot.zone);
    }
    const auto& landing = arrival ? *arrival : shot;
    if (!landing.deals_damage()) {
        spdlog::debug("[Combat] {}'s {} lands no damage on {}: a creature's effects on a creature are not "
                      "modelled", npc.id, swing.ability, victim->id);
        return;
    }
    const auto blow = npc_damage_on_npc(npc, landing, *victim);
    if (!blow.roll.miss && !(blow.amount > 0)) {
        spdlog::warn("[Combat] {}'s {} on {} came to nothing: {}", npc.id, swing.ability, victim->id,
                     blow.unread ? "its magnitude does not read at its rank" : "it has no power to swing with");
        return;
    }
    const auto& rule = creature_ai().guards;
    mark_npc_in_combat(npc, now);
    if (blow.roll.miss) {
        spdlog::info("[Combat] {} misses {} with {} ({:.1f}% to miss)", npc.id, victim->id, swing.ability,
                     blow.chances.miss * 100.0);
        confirm_npc_on_npc(npc, *victim, swing, landing, blow.roll, false, 0.0, 0.0);
        aoc::world::ReactionEvent miss;
        miss.hit_record = landing.damage_hit();
        miss.source_record = miss.landing_ability = swing.ability_id;
        miss.source_type = aoc::abilities::kAbilityRecordType;
        miss.hit_flags = aoc::protocol::emit::kHitMiss;
        if (const auto* record = effect_records().hit_by_id(miss.hit_record)) {
            miss.hit_name = record->name;
            miss.tags = record->tags;
        }
        const auto source = aoc::world::npc_owner_key(npc.actor_guid);
        effects().owner_hits(source, npc.actor_guid, miss, {victim_actor});
        effects().applying_hit_reactions(source, npc.actor_guid, miss, {victim_actor});
        effects().owner_evaded(victim_actor);
        return;
    }
    const bool npc_combatant_on_creature = npc_can_fight_npcs(npc) && !npc_can_fight_npcs(*victim);
    const int32_t had = victim->health;
    const bool guard_floor = rule.lethal && npc_combatant_on_creature;
    aoc::world::ReactionEvent event;
    event.hit_record = landing.damage_hit();
    event.source_record = event.landing_ability = swing.ability_id;
    event.source_type = aoc::abilities::kAbilityRecordType;
    event.hit_flags = aoc::abilities::npc_hit_flags(blow.roll, false);
    if (const auto* record = effect_records().hit_by_id(event.hit_record)) {
        event.hit_name = record->name;
        event.tags = record->tags;
    }
    const auto source_actor = npc.actor_guid;
    const auto defended = aoc::net::apply_npc_effect_defenses(npc_combat(), effects(), victim_actor,
        blow.amount, guard_floor, source_actor, event, now);
    // Without a held shield or Defiant (apply_npc_effect_defenses), keep
    // the original guard floor and strike exactly.
    const auto legacy = aoc::world::lethal_floor(blow.amount, static_cast<double>(had), guard_floor);
    const double amount = defended ? defended->computed : legacy.first;
    const bool floored = defended ? defended->floored : legacy.second;
    const auto strike = defended ? defended->strike
        : npc_combat().strike(victim_actor, aoc::world::npc_blow_points(amount));
    if (!strike.hit) return;
    event.stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(amount)}};
    event.effective_stat_mods = {{aoc::world::kHealthStat, -static_cast<float>(strike.damage)}};
    event.hit_flags = aoc::abilities::npc_hit_flags(blow.roll, defended ? defended->would_kill : strike.killed);
    if (!defended || !defended->incoming_notified)
        effects().owner_is_hit(aoc::world::npc_owner_key(victim_actor), victim_actor, event, source_actor);
    event.target_views = {effect_world_.view(victim_actor)};
    const auto source = aoc::world::npc_owner_key(source_actor);
    effects().owner_hits(source, source_actor, event, {victim_actor});
    effects().applying_hit_reactions(source, source_actor, event, {victim_actor});
    effects().settled_body_and_spirit_reactions(source, source_actor, victim_actor, event);
    victim = npc_combat().mutable_find(victim_actor);
    const auto* source_npc = npc_combat().find(source_actor);
    if (!victim || !source_npc) return;
    const auto& striker = *source_npc;
    const char* rolled = blow.roll.crit && blow.roll.block ? " (crit, blocked)"
                       : blow.roll.crit                    ? " (crit)"
                       : blow.roll.block                   ? " (blocked)"
                                                           : "";
    spdlog::info("[Combat] {} hits {} with {} for {:.3f}{} (lands {} of {}, {} of its {} off health, {} left){}",
                 striker.id, victim->id, swing.ability, amount, rolled, landing_index + 1, swing.landings.size(),
                 strike.damage, had, strike.remaining, floored ? " (lethal floor)" : "");
    log_npc_blow_on_npc(striker, *victim, swing, blow);
    // Its health to everyone who has it open, not to one owner: nobody's
    // hit this is.
    for (auto& [client_key, cs] : clients_)
        if (watching(cs, *victim)) replicate_npc_health(cs, cs.addr, client_key, victim_actor);
    confirm_npc_on_npc(striker, *victim, swing, landing, blow.roll, strike.killed, amount,
                       static_cast<double>(strike.damage));
    if (strike.killed) {
        effects().owner_dies(aoc::world::npc_owner_key(victim_actor), victim_actor, source_actor);
        victim = npc_combat().mutable_find(victim_actor);
        source_npc = npc_combat().find(source_actor);
        if (!victim || !source_npc) return;
        npc_killed_by_npc(*victim, *source_npc, strike, swing);
        return;
    }
    mark_npc_in_combat(*victim, now);
    npc_fights_back(*victim, striker, strike.damage, now);
}


/// Every term of a creature's blow on another creature, at info: the
/// check against the capture's -2361.573 is read off this line.
void GameServer::log_npc_blow_on_npc(const aoc::world::NpcCombatant& npc, const aoc::world::NpcCombatant& victim,
                             const aoc::abilities::NpcSwing& swing, const NpcBlow& blow) {
    const auto& in = blow.inputs;
    const auto& a = in.attacker;
    std::string terms = fmt::format("{:.3f} x {}Power {:.3f}", in.coefficient,
                                    blow.school.power == aoc::abilities::NpcSchool::Magical ? "Magical" : "Physical",
                                    a.power);
    if (in.multipliers) terms += fmt::format(" x multipliers {:.4f}", aoc::abilities::npc_blow_multiplier(a));
    terms += fmt::format(" x NPCLvPenalty {:.3f} (L{} on L{}) x {} mitigation {:.5f}", in.level_penalty, npc.level,
                         victim.level, aoc::abilities::school_name(blow.school.defence), in.target.mitigation);
    if (in.crit)
        terms += fmt::format(" x CriticalPower {:.4f} x CriticalMitigation {:.5f}", a.crit_power,
                             in.target.crit_mitigation);
    if (in.block) terms += fmt::format(" x BlockMitigation {:.4f}", in.target.block_mitigation);
    spdlog::info("[Combat]   {}'s {} on {}: {} = {:.3f}; miss {:.1f}%, crit {:.1f}%, block {:.1f}%", npc.id,
                 swing.ability, victim.id, terms, blow.amount, blow.chances.miss * 100.0,
                 blow.chances.crit * 100.0, blow.chances.block * 100.0);
}


/// The blow told to every player within `guards.third_party_radius_cm`
/// of its swinger who watches it (ClientHitConfirmations, field 170 by
/// default; the capture's player got the three kills 2.3-9.8 m away and
/// none of the nine 22-109 m away): Instigator and Source the swinger,
/// the struck component the victim's actor where it stands, the damage
/// record's stat mod -- Value the blow, EffectiveValue the health it took
/// -- and the rolls' flags with Lethal on the blow that kills
/// (`abilities::npc_on_npc_hit`).
void GameServer::confirm_npc_on_npc(const aoc::world::NpcCombatant& npc, const aoc::world::NpcCombatant& victim,
                            const aoc::abilities::NpcSwing& swing, const aoc::abilities::NpcSwingLanding& landing,
                            const aoc::abilities::NpcHitRoll& roll, bool lethal, double computed, double taken) {
    namespace emit = aoc::protocol::emit;
    const auto& rule = creature_ai().guards;
    if (!rule.third_party_hits) return;
    const double radius = std::max(0.0, rule.third_party_radius_cm);
    const auto field = static_cast<uint32_t>(rule.third_party_field);
    std::optional<emit::HitInstance> instance;
    size_t told = 0;
    for (auto& [client_key, cs] : clients_) {
        if (cs.phase < ClientState::CONNECTED || !cs.position_current || !watching(cs, npc)) continue;
        const auto& at = *cs.position_current;
        const double dx = at[0] - npc.x, dy = at[1] - npc.y, dz = at[2] - npc.z;
        if (dx * dx + dy * dy + dz * dz > radius * radius) continue;
        if (!instance)
            instance = aoc::abilities::npc_on_npc_hit(
                emit::HitConfirmationCodec::instance_id(static_cast<uint32_t>(++hit_instance_counter_)),
                landing.hit_id, emit::AbilityComponentCodec::kAbilityTypeId, swing.ability_id,
                {npc.actor_guid, npc.server_id, npc.randomizer},
                {victim.actor_guid, victim.server_id, victim.randomizer}, victim.x, victim.y, victim.z, roll, lethal,
                landing.damage_id, computed, taken,
                aoc::abilities::impact_normal(victim.x, victim.y, victim.z, npc.x, npc.y, npc.z));
        try {
            const auto payload = emit::HitConfirmationCodec::batch(std::vector<emit::HitInstance>{*instance});
            if (send_controller_rpc(cs, cs.addr, client_key, field, payload)) ++told;
            else spdlog::warn("[Combat] {}'s hit on {} could not be confirmed to {}", npc.id, victim.id, client_key);
        } catch (const std::exception& ex) {
            spdlog::warn("[Combat] {}'s hit on {} was not built for {}: {}", npc.id, victim.id, client_key,
                         ex.what());
        }
    }
    if (told)
        spdlog::debug("[Combat] {}'s hit on {} confirmed to {} player(s) within {:.0f} cm (field {})", npc.id,
                      victim.id, told, radius, field);
}


/// A creature hit by another and left standing fights back
/// (`guards.fight_back`): the swinger goes on its map with the blow's
/// damage, its threat the damage (a creature's ThreatMod is one), unless
/// it is leashing (retail's TryAddHate refuses, protocol-ref), may not harm
/// the swinger, or could never swing at all. New on its map, it is spread
/// to its idle friends within its link radius (`tick_npc_social`).
void GameServer::npc_fights_back(aoc::world::NpcCombatant& victim, const aoc::world::NpcCombatant& npc, int32_t damage,
                         std::chrono::steady_clock::time_point now) {
    if (!creature_ai().guards.fight_back || damage <= 0) return;
    if (npc_leash_.leashing(victim.actor_guid) || !npc_may_harm_npc(victim, npc) || !npc_armed(victim)) return;
    const auto key = aoc::world::npc_hate_key(npc.actor_guid);
    const auto* held = npc_aggro_.find(victim.actor_guid);
    const bool fresh = !held || !held->hate.count(key);
    npc_aggro_.add_hate(victim.actor_guid, key, static_cast<float>(damage),
                        aoc::world::NpcAggro::hit_threat(static_cast<float>(damage), 1.0,
                                                         creature_ai().targeting.soft_claim),
                        now);
    if (fresh) spdlog::info("[Combat] {} fights back against {} ({})", victim.id, key, npc.id);
}


/// The death to everyone who has it open: Health 0 went out with the
/// blow, bIsDead a pass later (`flush_deaths`), as a player's kill.
void GameServer::queue_world_death(const aoc::world::NpcCombatant& npc) {
    const bool population = population_actors_.count(npc.actor_guid) != 0;
    if (population) log_population_state(npc.actor_guid, "killed");
    for (auto& [key, cs] : clients_) {
        if (cs.phase < ClientState::CONNECTED) continue;
        const bool sees = population ? npc_observed(cs, npc.actor_guid) : watching(cs, npc) != 0;
        if (sees) cs.deaths_to_send.push_back(npc.actor_guid);
    }
}


/// A creature another killed: its death to everyone who has it open
/// (`queue_world_death`), its corpse on its own clock -- a population
/// creature's comes from its death being noted on its point
/// (`note_population_death`: 15 s with nothing on it) -- and the kill's
/// experience to the player who hurt it most (`credit_guard_kill`).
void GameServer::npc_killed_by_npc(aoc::world::NpcCombatant& victim, const aoc::world::NpcCombatant& npc,
                           const aoc::world::NpcStrike& strike, const aoc::abilities::NpcSwing& swing) {
    spdlog::info("[Combat] {} dies to {}'s {}", victim.id, npc.id, swing.ability);
    queue_world_death(victim);
    credit_guard_kill(victim, npc, strike);
}


/// Who a creature's kill by another creature pays (`guards.kill_credit`;
/// world/npc_guards.h `kill_credit`): by default the player with the
/// most damage on its hate map, its kill experience on both clocks --
/// the capture's player, who had dealt 46.4 of its 72.99, was paid 30 ms
/// after the guard's blow -- and nobody when no player hurt it. The loot
/// and the quests' and commissions' kill credit only with
/// `guards.credit_loot` and `guards.credit_quests` (off: a guard's kill is
/// not a player's).
void GameServer::credit_guard_kill(const aoc::world::NpcCombatant& victim, const aoc::world::NpcCombatant& npc,
                           const aoc::world::NpcStrike& strike) {
    const auto& rule = creature_ai().guards;
    const auto* fight = npc_aggro_.find(victim.actor_guid);
    const bool self_kill = victim.actor_guid == npc.actor_guid;
    if (self_kill) {
        // A creature that died to its own self-hit (e.g. death detonation) was fought by players, not a guard:
        // preserve full player kill credit (loot, quests, commissions, party XP) via credit_kill().
        std::string lead_key;
        if (const auto credited = damage_ledger_.credited(victim.actor_guid, victim.max_health, 0.0); !credited.empty()) {
            for (const auto& candidate : credited) {
                const auto* cs = clients_.find(candidate);
                const auto alive = character_states_.read(candidate, [](const auto& c) { return !c.dead(); }).value_or(false);
                if (cs && alive) { lead_key = candidate; break; }
            }
        }
        if (lead_key.empty() && fight) {
            float best_dmg = -1.0f;
            for (const auto& [entry_key, entry] : fight->hate) {
                const std::string owner = aoc::world::hate_connection(entry_key);
                if (aoc::world::is_npc_key(owner)) continue;
                const auto* cs = clients_.find(owner);
                const auto alive = character_states_.read(owner, [](const auto& c) { return !c.dead(); }).value_or(false);
                if (cs && alive && entry.damage > best_dmg) {
                    best_dmg = entry.damage;
                    lead_key = owner;
                }
            }
        }
        if (!lead_key.empty()) {
            if (auto* cs = clients_.find(lead_key)) {
                if (const auto state = character_states_.snapshot(lead_key); state && !state->dead) {
                    credit_kill(*cs, cs->addr, lead_key, *state, strike, victim.actor_guid);
                    return;
                }
            }
        }
        damage_ledger_.erase(victim.actor_guid);
        kill_party_.erase(victim.actor_guid);
        return;
    }
    const auto paid = fight ? aoc::world::kill_credit(fight->hate, rule.kill_credit,
                                                      aoc::world::npc_hate_key(npc.actor_guid),
                                                      static_cast<float>(strike.damage))
                            : std::vector<std::string>{};
    if (paid.empty()) {
        spdlog::info("[Combat] {}'s kill by {} pays nobody ({})", victim.id, npc.id,
                     rule.kill_credit == "none" ? "kill credit none"
                                                : "no player out-damaged the creatures that fought it");
        return;
    }
    // The credited characters online and alive: they share the kill's node experience as credit_kill's payees do,
    // Loot_PartyMult(n) x one kill in all, never a whole kill each (#1803, owner decision 2026-12-05).
    struct Payee { ClientState* cs; const std::string& key; aoc::world::CharacterSnapshot state; };
    std::vector<Payee> payees;
    for (const auto& key : paid) {
        auto* cs = clients_.find(key);
        auto state = character_states_.snapshot(key);
        if (cs && state && !state->dead) payees.push_back({cs, key, std::move(*state)});
    }
    const auto node_payees = static_cast<int64_t>(payees.size());
    for (auto& [cs, key, state] : payees) {
        const auto entry = fight->hate.find(key);
        const auto experience = kill_experience(strike, state.identity.level);
        spdlog::info("[Combat] {} is credited with {}'s kill by {} ({:.3f} of its damage was theirs): {} "
                     "experience{}{}", state.identity.name, victim.id, npc.id,
                     entry == fight->hate.end() ? 0.0f : entry->second.damage, experience,
                     rule.credit_loot ? ", its loot" : "", rule.credit_quests ? ", its quest credit" : "");
        award_kill(*cs, cs->addr, key, state, experience, victim.actor_guid, rule.credit_loot,
                   rule.credit_quests, node_payees);
    }
}


/// `guards.combat_info`: bInCombat (handle 16) on a creature in a fight
/// with a creature (with a player: `guards.combat_info_players`,
/// `tick_npc_attacks`), set the first time it strikes or is struck and
/// cleared InCombatTimer after its last, once its map is empty
/// (`tick_npc_combat_info`).
/// `versus_player`: a creature fighting a player (`guards.combat_info_players`, #385) rather than a creature.
void GameServer::mark_npc_in_combat(const aoc::world::NpcCombatant& npc, std::chrono::steady_clock::time_point now,
                            bool versus_player) {
    const auto& guards = creature_ai().guards;
    if (!(versus_player ? guards.combat_info_players : guards.combat_info) || !npc.combat_guid) return;
    const bool fresh = !npc_in_combat_.count(npc.actor_guid);
    npc_in_combat_[npc.actor_guid] = now;
    if (fresh) send_npc_in_combat(npc, true);
}

void GameServer::send_npc_in_combat(const aoc::world::NpcCombatant& npc, bool in_combat) {
    namespace emit = aoc::protocol::emit;
    const auto block = emit::NpcCombatCodec::in_combat(npc.combat_guid, npc.server_id, npc.randomizer, in_combat);
    for (auto& [client_key, cs] : clients_) {
        const auto channel = watching(cs, npc);
        if (!channel) continue;
        if (!send_reliable_blocks(cs, cs.addr, client_key, channel, block))
            spdlog::warn("[Combat] bInCombat of {} could not be sent to {}", npc.id, client_key);
    }
    spdlog::debug("[Combat] {} bInCombat {}", npc.id, in_combat ? 1 : 0);
}

void GameServer::tick_npc_combat_info(std::chrono::steady_clock::time_point now) {
    if (npc_in_combat_.empty()) return;
    for (auto it = npc_in_combat_.begin(); it != npc_in_combat_.end();) {
        const auto* npc = npc_combat().find(it->first);
        if (!npc || !npc->alive()) {
            it = npc_in_combat_.erase(it);
            continue;
        }
        const auto* fight = npc_aggro_.find(it->first);
        if ((fight && !fight->hate.empty()) ||
            std::chrono::duration<double>(now - it->second).count() < kNpcInCombatSeconds) {
            ++it;
            continue;
        }
        send_npc_in_combat(*npc, false);
        it = npc_in_combat_.erase(it);
    }
}
