// Where a mount's health is wired into the server, read out of the source
// (docs/mounts.md, "Health"; Kenways round 4, B2: "mounts are lacking health
// bars and do not die when attacked").
//
// The wiring lives in GameServer (game_server_inventory.cpp, npc_attacks.inl,
// game_server_combat.cpp, game_server.cpp), which no test builds, so it is the
// code itself that is pinned here, the way test_mount_channel_sends pins the
// mount's channel. The rules underneath are tested on their own: the sheet and
// the vitals in test_mount_vitals, the class data in tools/test_mount_stats.py.
//
// What each check holds the server to:
//   * a creature's single-target blow on a rider lands on the rider
//     (metalworking_construction_crates: the mount's Health never moves), so
//     the mount is noticed by nobody and only an area blow or a zone reaches it;
//   * the mount dies at nothing: the rider put back on their character, the
//     body dead for its DeathLifespan, the item locked (UMountComponent::
//     OnMountDeath, protocol-ref), and a summon inside the lock refused;
//   * the Summoner's pet, which borrows the mount's old sheet, is unchanged.
//
// CHECK aborts in every build.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#define CHECK(condition, message)                                             \
    do {                                                                      \
        if (!(condition)) {                                                   \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, message); \
            std::abort();                                                     \
        }                                                                     \
    } while (0)

namespace {

std::string read_source(const char* relative) {
    std::ifstream input(std::filesystem::path(AOC_REPO_ROOT) / relative, std::ios::binary);
    CHECK(static_cast<bool>(input), "the source file opens");
    std::ostringstream contents;
    contents << input.rdbuf();
    std::string text = contents.str();
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    return text;
}

std::string between(const std::string& source, const std::string& first, const std::string& last) {
    const auto begin = source.find(first);
    CHECK(begin != std::string::npos, "the start marker is in the source");
    const auto end = source.find(last, begin + first.size());
    CHECK(end != std::string::npos, "the end marker follows it");
    return source.substr(begin, end - begin);
}

bool has(const std::string& text, const std::string& what) { return text.find(what) != std::string::npos; }

const char* kInventory = "src/features/inventory/net/game_server_inventory.cpp";
const char* kAttacks = "src/net/game_server/npc_attacks.cpp";
const char* kCombat = "src/features/combat/net/game_server_combat.cpp";
const char* kServer = "src/net/game_server/game_server.cpp";

void the_mount_is_in_the_creatures_world_but_noticed_by_nobody() {
    const auto attacks = read_source(kAttacks);
    const auto tick = between(attacks, "void GameServer::tick_npc_attacks() {", "// Who is worth looking at this pass.");
    // develop's quest-spawn narrowing named the shared list `everyone` (each creature's own `world` is drawn from it).
    CHECK(has(tick, "everyone.push_back(mount_contender(cs, client_key, everyone[owner_at]));"),
          "tick_npc_attacks puts the mount into the world beside its owner");
    CHECK(has(tick, "mount_switches.area_hits || mount_switches.target_standing_mounts"), "behind its switches");
    const auto inventory = read_source(kInventory);
    const auto contender = between(inventory, "aoc::world::Contender GameServer::mount_contender(",
                                   "GameServer::pet_part(");
    CHECK(has(contender, "aoc::world::mount_hate_key(owner_key)"), "under a key of its own");
    CHECK(has(contender, "one.unnoticeable = mount.ridden || !mount_stats_catalog().switches().target_standing_mounts;"),
          "noticed by nobody: a creature aims at the rider, and a standing mount only with the switch on");
    CHECK(has(contender, "mount_strikable(mount)"), "alive only while a blow can land on it");
    // A GM spawn keeps only the contenders of the connection that opened it; the mount is asked through its owner's.
    const auto spawner = between(attacks, "std::vector<aoc::world::Contender> spawner;",
                                 "const std::vector<aoc::world::Contender>* listed");
    CHECK(has(spawner, "if (const auto* client = hate_client(one.key); client && opened_here(*client, *npc))") &&
              has(spawner, "spawner.push_back(one);"),
          "a !mob's contenders keep only their owning connection's open");
    const auto connection = between(attacks, "ClientState* GameServer::hate_client(", "/// Whom a creature's shot homes on:");
    CHECK(has(connection, "return clients_.find(aoc::world::hate_connection(key));"),
          "hate keys resolve through the shared owner mapping");
    const auto keys = read_source("src/world/pet_hate.h");
    const auto mapping = between(keys, "inline std::string hate_connection(", "/// What a blow on the pet leaves");
    CHECK(has(mapping, "if (auto owner = mount_hate_owner(key)) return *owner;") &&
              has(mapping, "return std::string(key);"),
          "the shared mapping keeps mount owners and ordinary player keys");
    // A mount whose class has no sheet from the data is out of reach and does not regenerate, as before.
    const auto strikable = between(inventory, "bool GameServer::mount_strikable(", "aoc::world::CharacterSnapshot GameServer::mount_target(");
    CHECK(has(strikable, "mount.sheet && mount.sheet->from_data"), "only a mount with its class's sheet is struck");
}

void an_area_blow_reaches_it_and_a_single_target_one_does_not() {
    const auto attacks = read_source(kAttacks);
    const auto standers = between(attacks, "const auto bystanders = [&]()", "// A landing's hit caps");
    CHECK(has(standers, "aoc::world::mount_hate_owner(one.key)"), "bystanders admits the mount");
    CHECK(has(standers, "hate_client(one.key)"), "watched through its owner's connection");
    CHECK(has(standers, "clients_.find(one.key)"), "and every other key as before, so the pet stays out");
    const auto land = between(attacks, "void GameServer::land_npc_attack(aoc::world::NpcCombatant& npc,",
                              "auto* const client = clients_.find(target);");
    CHECK(has(land, "aoc::world::mount_hate_owner(target)") && has(land, "land_npc_attack_on_mount("),
          "land_npc_attack sends the mount's key to its own landing");
    const auto on_mount = between(attacks, "void GameServer::land_npc_attack_on_mount(", "/// A landing that deals no damage on a player");
    CHECK(has(on_mount, "npc_damage(npc, landing, mount_target(*cs.active_mount), false, 0, true, false,"),
          "reckoned against the mount's own sheet, with no block");
    CHECK(has(on_mount, "cs.active_mount->actor.ObjectId);"), "the target identity is the mount's own actor");
    CHECK(has(on_mount, "land_blow_on_mount(cs, owner_key, npc, blow.amount"), "and landed by land_blow_on_mount");
    // The rider's own landing is untouched: a single-target swing at a rider still lands on the rider alone.
    const auto player = between(attacks, "auto* const client = clients_.find(target);", "ClientState* GameServer::hate_client(");
    CHECK(!has(player, "active_mount"), "a blow on a player does not reach the mount under them");
    const auto admits = between(attacks, "bool GameServer::creature_hit_admits(", "\n}");
    CHECK(has(admits, "if (const auto owner = aoc::world::mount_hate_owner(target)) {") &&
              has(admits, "use->target_at = std::array<double, 3>{mount.where[0], mount.where[1], mount.where[2]};") &&
              has(admits, "use->target_facing_deg = mount.facing;") && has(admits, "asked_of = *owner;") &&
              has(admits, "character_actor(asked_of)"),
          "a hit's requirement is asked of a mount as of its owner, at the mount's place and facing");
    CHECK(!has(admits, "is_npc_key(target) || aoc::world::mount_hate_owner(target)) return true;"),
          "a mount no longer skips it");
}

// A hit whose ApplicableTypes is not 0 is for players, creatures or vehicles alone, and a mount is none of them
// (retail's gather, protocol-ref): refused on a swing before anything else is asked of it, and on a zone's tick.
void a_typed_hit_does_not_reach_it() {
    const auto attacks = read_source(kAttacks);
    const auto takes = between(attacks, "bool GameServer::mount_takes_hit(", "\n}");
    CHECK(has(takes, "if (!catalog.switches().applicable_types) return true;"), "behind applicable_types");
    CHECK(has(takes, "aoc::world::hit_applies_to_mount(types)") && has(takes, "catalog.applicable_types(hit_id)"),
          "asked of the hit's mask from config/mount-stats.json");
    CHECK(has(takes, "mount_typed_hits_said_.insert(hit_id).second"), "said once per hit");
    const auto admits = between(attacks, "bool GameServer::creature_hit_admits(", "\n}");
    const auto asked = admits.find("!mount_takes_hit(npc, swing, landing.hit_id, *rider)");
    const auto requirement = admits.find("effect_records().hit_by_id(");
    CHECK(asked != std::string::npos && requirement != std::string::npos && asked < requirement,
          "creature_hit_admits refuses a typed hit on a mount first, before its requirement");
    const auto attacks_deliver = between(attacks, "const auto deliver = [&](size_t index,", "land_npc_attack(*npc, swing, landing, index, who.key, ask);");
    CHECK(attacks_deliver.find("creature_hit_admits(") < attacks_deliver.find("npc_aggro_.count_use_hit("),
          "and so before the landing counts against MaxTargetsPerHit");
    const auto on_mount = between(attacks, "void GameServer::land_npc_attack_on_mount(", "/// A landing that deals no damage on a player");
    const auto refused = on_mount.find("if (!mount_takes_hit(npc, swing, landing.hit_id, owner_key)) return;");
    const auto zones = on_mount.find("leave_creature_zones(");
    CHECK(refused != std::string::npos && zones != std::string::npos && refused < zones,
          "a landing on a mount asks it too, before it leaves any zone");
    const auto combat = read_source(kCombat);
    const auto zone = between(combat, "void GameServer::land_creature_zone_tick(", "void GameServer::confirm_hit(");
    const auto reached = zone.find("aoc::world::hit_is_for(record->targets, *record->applicable_types, *record->life_states,");
    const auto typed = zone.find("!aoc::world::hit_applies_to_mount(*record->applicable_types)");
    CHECK(reached != std::string::npos && typed != std::string::npos && reached < typed &&
              has(zone, "mount_owner_of(actor) && mount_stats_catalog().switches().applicable_types"),
          "a zone's typed hit skips the mount standing in it");
}

void a_zone_reaches_it() {
    const auto combat = read_source(kCombat);
    const auto zone = between(combat, "void GameServer::land_creature_zone_tick(", "void GameServer::confirm_hit(");
    const auto pet = zone.find("for (const auto& pet : zone_pets())");
    const auto mount = zone.find("for (const auto& mount : zone_companions())");
    CHECK(pet != std::string::npos && mount != std::string::npos && pet < mount,
          "land_creature_zone_tick strikes the mount standing in it, after the pet");
    const auto attacks = read_source(kAttacks);
    const auto damage = between(attacks, "bool GameServer::land_creature_damage(", "\nvoid GameServer::land_creature_tick(");
    CHECK(has(zone, "land_creature_damage(source_actor, actor,") &&
              has(damage, "land_blow_on_mount(*cs, *owner, *npc, blow.amount") &&
              has(damage, "mount_target(*cs->active_mount)"),
          "reckoned against the mount's sheet");
    CHECK(has(zone, "player_candidate(mount.actor, mount.key, false)"), "harmed as its owner is: it carries its owner's alignments");
    CHECK(has(zone, "if (mount_stats_catalog().switches().area_hits)"), "behind area_hits");
}

void a_blow_and_a_death() {
    const auto inventory = read_source(kInventory);
    const auto blow = between(inventory, "GameServer::land_blow_on_mount(", "void GameServer::mount_dies(");
    CHECK(has(blow, "living.vitals.take(amount)") && has(blow, "send_mount_vitals(cs, owner_key, living)"),
          "a blow comes off its health and the client is told");
    CHECK(has(blow, "if (living.vitals.at_nothing()) {") && has(blow, "mount_dies(cs, owner_key, npc.id);"),
          "at nothing it dies");
    const auto dies = between(inventory, "void GameServer::mount_dies(", "void GameServer::regenerate_mount(");
    const auto locked = dies.find("mount.vitals.die(unix_seconds());");
    const auto off = dies.find("dismount_mount(cs, client_key, \"its mount died\");");
    const auto dead = dies.find("creature_combat(\n");
    const auto body = dies.find("mount.dissolving_until = ");
    CHECK(locked != std::string::npos && off != std::string::npos && dead != std::string::npos &&
              body != std::string::npos,
          "mount_dies locks the item, takes the rider off, says bIsDead and gives the body its lifespan");
    CHECK(locked < off && off < dead && dead < body, "in OnMountDeath's order: off first, then the body's time");
    CHECK(has(dies, "true, false, false, 0)"), "bIsDead 1 on its CombatInfo");
    CHECK(has(dies, "show_mount_in_combat(cs, client_key, mount, false);"), "and out of combat");
    const auto settle = between(inventory, "void GameServer::settle_mount_effects(",
                                "GameServer::mount_component_reference(");
    const auto run_off = between(settle, "if (now < *mount.dissolving_until) {", "// Dissolved:");
    CHECK(has(run_off, "if (mount.vitals.dead) return;"), "a dead mount's body lies still, it does not run off");
}

// Cleric heals use the same real body for selection, sight and overlap.
// The capsule values are checked against the mount class data separately
// in test_mount_healing; this holds the server's selection wiring.
void cleric_heals_reach_the_mounts_own_body() {
    const auto combat = read_source(kCombat);
    const auto selected = between(combat, "std::optional<GameServer::ZonePlayer> GameServer::selected_friendly_target(",
                                   "std::optional<GameServer::ZonePlayer> GameServer::hostile_selected_player(");
    const auto companion = between(selected, "for (const auto& pet : zone_companions()) {", "return std::nullopt;\n}");
    const auto capsule = companion.find("const auto capsule = mount_capsule(pet.actor);");
    const auto actor = companion.find("at.actor_guid = pet.actor;");
    const auto radius = companion.find("at.body_radius_cm = (*capsule)[0];");
    const auto reach = companion.find("if (!check_range || target_in_reach(cs, ability_id, at)) return pet;");
    CHECK(capsule != std::string::npos && actor != std::string::npos && radius != std::string::npos
              && reach != std::string::npos && capsule < actor && actor < reach && radius < reach,
          "the selected mount supplies its identity and capsule radius before heal range is checked");
    CHECK(has(companion, "if (!capsule) return std::nullopt;"), "unknown mount geometry does not borrow an NPC body");

    const auto range = between(combat, "bool GameServer::target_in_reach(", "bool GameServer::sweep_projectiles(");
    const auto mount = range.find("mount_owner_of(npc.actor_guid)");
    const auto height = range.find("standing_height = (*capsule)[1] + aoc::world::kGroundClearanceCm;");
    const auto gap = range.find("aoc::anticheat::floor_gap_cm(");
    CHECK(mount != std::string::npos && height != std::string::npos && gap != std::string::npos
              && mount < height && height < gap,
          "every ability compares floors using the mount's actual half-height");
    CHECK(has(range, "double standing_height = aoc::world::standing_height_of(npc.monster_definition);"),
          "other bodies retain their own standing height");
}

void cleric_mount_effects_follow_the_mounts_lifetime() {
    const auto inventory = read_source(kInventory);
    const auto summon = between(inventory, "void GameServer::summon_mount(", "void GameServer::set_mount_speed(");
    CHECK(summon.find("cs.active_mount = std::move(out);") < summon.find("mount_effects_.bind(cs.active_mount->actor.ObjectId);"),
          "the installed mount gets its own effect generation");
    CHECK(has(summon, "mount_effects_.bind(cs.active_mount->actor.ObjectId);"), "a new mount is bound to its effect adapter");
    const auto settle = between(inventory, "void GameServer::settle_mount_effects(", "GameServer::mount_component_reference(");
    const auto unbind = settle.find("mount_effects_.unbind(mount.actor.ObjectId);");
    const auto reset = settle.find("cs.active_mount.reset();");
    CHECK(unbind != std::string::npos && reset != std::string::npos && unbind < reset,
          "desummoning drops the effect generation before the mount goes away");
    const auto server = read_source(kServer);
    const auto departure = between(server, "aoc::net::Departure GameServer::forget_connection_locked(", "party_service_.forget(key);");
    CHECK(has(departure, "if (leaving_cs->active_mount) mount_effects_.unbind(leaving_cs->active_mount->actor.ObjectId);"),
          "disconnect and client restart also drop that mount's effects");

    const auto blow = between(inventory, "GameServer::land_blow_on_mount(", "void GameServer::mount_dies(");
    const auto defense = blow.find("aoc::net::apply_companion_effect_defenses(mount_effects_, effects(), mount.vitals.health,");
    const auto direct = blow.find("receipt.health_damage = living.vitals.take(amount)");
    CHECK(defense != std::string::npos && direct != std::string::npos && defense < direct,
          "Cleric shields and rescue change the real mount pool before the ordinary damage fallback");
}

void a_dead_mount_is_not_summoned_inside_its_lock() {
    const auto inventory = read_source(kInventory);
    const auto summon = between(inventory, "void GameServer::summon_mount(", "void GameServer::set_mount_speed(");
    const auto asked = summon.find("if (mount_summon_refused(cs, client_key, vitals_key,");
    const auto put_away = summon.find("desummon_mount(cs, client_key, \"another mount was summoned\");");
    CHECK(asked != std::string::npos && put_away != std::string::npos && asked < put_away,
          "summon_mount asks the lock before anything is put away or spawned");
    CHECK(has(summon, "aoc::world::summoned_vitals("), "and starts from the health the item kept");
    CHECK(has(summon, "open.stats = aoc::world::mount_open_stats(*sheet, vitals.health, cargo_speed_mult * rarity_speed);"),
          "the open carries that health and the class's sheet");
    CHECK(has(summon, "const auto sheet = mount_sheet_of(*mount);"), "the item's own class, dressed or not");
    const auto refused = between(inventory, "bool GameServer::mount_summon_refused(", "void GameServer::store_mount_vitals(");
    CHECK(has(refused, "send_expiring_callout(cs, cs.addr, client_key, text);"), "said as a callout");
    CHECK(has(refused, "aoc::world::mount_dead_text("), "in the client's own words");
    CHECK(has(refused, "cs.mount_summon_locked = true;"), "and the trigger is flagged to be ended");
    const auto server = read_source(kServer);
    const auto trigger = between(server, "if (trigger->ability_id == kSummonMountAbility", "use_ability(cs, addr, client_key, state, std::move(trigger));");
    CHECK(has(trigger, "if (std::exchange(cs.mount_summon_locked, false)) {") &&
              has(trigger, "end_refused_trigger(cs, addr, client_key, trigger->client_instance_id);"),
          "a refused Summon_Mount is ended, not confirmed");
}

// Retail shows a dead mount on its item: LockExpiration = the death + 600 s and SynchronizedTimestamp = the death
// (InterServerReceivePersistedMountData, protocol-ref-protocol-ref; the dead Wolf, tank 0203 pkt 219), which the bag
// draws as "Reviving" (UItemIcon, protocol-ref). The store and the stamp are tested in test_item_instance_codec; this
// pins where the server sets, sends and clears it.
void a_dead_mount_shows_on_its_item() {
    const auto inventory = read_source(kInventory);
    const auto dies = between(inventory, "void GameServer::mount_dies(", "void GameServer::regenerate_mount(");
    const auto locked = dies.find("mount.vitals.die(unix_seconds());");
    const auto set = dies.find("aoc::items::ItemLocks::instance().set(mount.summon->item_instance,");
    const auto dead = dies.find("creature_combat(\n");
    const auto resent = dies.find("resend_backpack(cs, client_key, \"MountDeath\")");
    CHECK(locked != std::string::npos && set != std::string::npos && resent != std::string::npos && locked < set,
          "mount_dies puts the lock on its item after the death");
    CHECK(dead < resent, "and sends the backpack again after bIsDead");
    CHECK(has(dies, "{mount.vitals.lock_expiration, mount.vitals.died_at}"),
          "LockExpiration the lock's end, SynchronizedTimestamp the death");
    CHECK(has(dies, "switches().item_lock"), "behind item_lock");
    CHECK(!has(dies, "equipment_restore_sent"), "never by a re-delivery of everything, which refills the vitals");
    const auto resend = between(inventory, "bool GameServer::resend_backpack(", "void GameServer::probe_empty_equipment_snapshot(");
    CHECK(has(resend, "if (!cs.equipment_restore_sent) {"), "only once the login's delivery exported the backpack");
    CHECK(has(resend, "send_storage_payload(") && has(resend, "kBackpackStorage.index + 1"),
          "the backpack's payload alone, to its component");
    {
        // The storage codec throws for a payload it refuses; the send is caught, so mount_dies goes on to the body's
        // lifespan and the mule's cargo (restore_equipment catches the same send).
        const auto tried = resend.find("try {\n        if (!send_storage_payload(");
        const auto caught = resend.find("} catch (const std::exception& ex) {", tried);
        CHECK(tried != std::string::npos && caught != std::string::npos &&
                  resend.find("return false;", caught) < resend.find("return true;", caught),
              "the payload's send is caught, and the resend says false");
        const auto dies_resent = dies.find("resend_backpack(cs, client_key, \"MountDeath\")");
        CHECK(dies_resent < dies.find("mount.dissolving_until =") &&
                  dies_resent < dies.find("drop_despawning_mule_cargo(cs, client_key, \"its mule died\");"),
              "and the death goes on after it to the body's lifespan and the cargo");
    }
    CHECK(has(resend, "emit::ItemInstanceCodec::from_owned(item)"), "each item through from_owned, which stamps it");
    CHECK(!has(resend, "restore_equipment(") && !has(resend, "fill_vitals") &&
              !has(resend, "equipment_restore_sent = false"),
          "and nothing that refills the rider");
    const auto summon = between(inventory, "void GameServer::summon_mount(", "void GameServer::set_mount_speed(");
    CHECK(has(summon, "if (revived) aoc::items::ItemLocks::instance().clear(instance);"), "a revive takes the lock off");
    const auto codec = read_source("src/protocol/emit/item_instance_codec.cpp");
    const auto owned = between(codec, "PlainItemWireState ItemInstanceCodec::from_owned(", "BunchWriter ItemInstanceCodec::encode_plain(");
    CHECK(has(owned, "locks.running(*words,now)") && has(owned, "wire.lock_expiration=lock->expiration;"),
          "every delivery of the item carries its lock while it runs");
}

// A ridden mount's own landing is priced on its own sheet (UMountComponent::TickComponent runs the fall tick on the
// mount, protocol-ref; ApplyFallDamage makes the mount the formula's owner, protocol-ref): the rider takes nothing, and
// a fall does not put the mount in combat.
void a_ridden_mount_falls_on_its_own_sheet() {
    const auto inventory = read_source(kInventory);
    const auto fall = between(inventory, "void GameServer::land_mount_fall(", "GameServer::land_blow_on_mount(");
    CHECK(has(fall, "aoc::world::evaluate_fall_damage(*stat_design_, aoc::world::mount_sheet_input(*mount.sheet),"),
          "FallDamage on the mount's own sheet");
    CHECK(has(fall, "mount.vitals.take(price.value)") && has(fall, "send_mount_vitals(cs, key, mount);"),
          "taken raw off its health, and the client told");
    CHECK(has(fall, "if (mount.vitals.at_nothing()) mount_dies(cs, key, \"the fall\");"), "a lethal fall kills it");
    CHECK(has(fall, "mount_strikable(mount)"), "only a mount a blow could land on");
    CHECK(!has(fall, "character_states_.damage(") && !has(fall, "struck_until") && !has(fall, "show_mount_in_combat("),
          "the rider takes nothing, and the mount is not put in combat");
}

// What feeds it: the ridden mount's own moves on its ride's channel, taken in the receive path from an in-order
// packet after the rider's own fall, and reset wherever something else moved the mount.
void a_ridden_mount_follows_its_own_fall() {
    const auto inbound = read_source("src/net/game_server/game_server_inbound.cpp");
    const auto ride = between(inbound, "if (it && it->active_mount && it->active_mount->channel == ch_idx) {",
                              "} else if (it && it->active_boat");
    CHECK(has(ride, "if (ridden_moves && it->active_mount->ridden) ridden_moves->push_back(*move);"),
          "the ride's own moves are kept for its fall, only while ridden");
    const auto based = between(inbound, "} else if (mount_move_channel && client_key) {",
                               "} else if (ch_idx == kPawnChannel && client_key) {");
    CHECK(has(based, "read_based_character_move(") && has(based, "if (based && accept_movement)") &&
              has(based, "it->active_mount->fall.reset();"),
          "an accepted ridden move on a movement base drops the mount's fall");
    const auto receive = read_source("src/net/game_server/game_server_receive.cpp");
    const auto rider = receive.find("feed_fall(cs, key, own_moves(), teleport, teleport_held, !elevator_rides.empty(), position_in_order);");
    const auto mounted = receive.find("feed_mount_fall(cs, key, ridden_moves, teleport, teleport_held, position_in_order);");
    const auto drained = receive.find("drain_pending_hits(cs, client_addr, key);");
    CHECK(rider != std::string::npos && mounted != std::string::npos && rider < mounted && mounted < drained,
          "the mount's fall is fed after the rider's, before the pending hits");
    CHECK(has(receive, "&packet_closed, &sm_channel, &elevator_rides, &ridden_moves, accept_movement);"),
          "from the parser's accepted ridden moves");
    const auto feed = between(receive, "void GameServer::feed_mount_fall(", "void GameServer::feed_fall(");
    for (const char* road : {"if (!in_order || !cs.active_mount) return;", "AOC_FALL_DAMAGE_OFF",
                             "switches().falls", "cs.bot", "!mount.ridden", "teleport_held", "cs.teleport.has_value()",
                             "!teleport.corrections.empty()", "cs.invulnerable", "cs.player_death.shown_dead()",
                             "!mount_strikable(mount)", "mount.fall.reset();",
                             "aoc::net::valid_character_position(move.location)",
                             "land_mount_fall(cs, key, *landing);"})
        CHECK(has(feed, road), road);
    const auto inventory = read_source(kInventory);
    const auto on = between(inventory, "void GameServer::ride_mount(", "void GameServer::send_camera_mode(");
    const auto off = between(inventory, "void GameServer::dismount_mount(", "void GameServer::desummon_mount(");
    CHECK(has(on, "mount.fall.reset();") && has(off, "mount.fall.reset();"), "getting on and off starts it afresh");
}

void it_regenerates_and_the_pet_is_unchanged() {
    const auto server = read_source(kServer);
    const auto regen = between(server, "void GameServer::regenerate_character(", "GameServer::resource_stats()");
    CHECK(has(regen, "regenerate_mount(cs, client_key, seconds);"), "the mount regenerates on the character's clock");
    const auto inventory = read_source(kInventory);
    const auto mount_regen = between(inventory, "void GameServer::regenerate_mount(", "aoc::world::Contender GameServer::mount_contender(");
    CHECK(has(mount_regen, "regen_in_combat : mount.sheet->regen_out_of_combat"), "at its in- or out-of-combat rate");
    // Its combat is its own (a92f2367 ch 7 pkts 5955-7207): in combat only while a blow on it is fresh, its owner's
    // fight counting only under the switch that keeps the old rule.
    CHECK(has(mount_regen, "const bool fighting = struck ||"), "in combat while a blow on it is fresh");
    CHECK(has(mount_regen, "switches().combat_with_owner && npc_aggro_.hated_by_any(client_key)"),
          "its owner's fight only under combat_with_owner");
    CHECK(has(mount_regen, "!mount.sheet->from_data"), "never on the old sheet, which has no rate");
    const auto pet = between(inventory, "void GameServer::summon_pet(", "bool GameServer::send_pet_array(");
    CHECK(has(pet, "mount_stats()") && !has(pet, "mount_open_stats(") && !has(pet, "mount_sheet_of("),
          "the Summoner's pet keeps the old sheet");
}

}  // namespace

// The summon is of the copy the player used (ServerItemUsed names its slot): retail writes the lock on the item found by
// its GUID (protocol-ref) and ServerSummonMount reads the lock of the item it is handed (protocol-ref), so with two items
// of one mount class each has its own health, lock and Reviving overlay. A use that names no copy takes the first.
void the_summoned_copy_is_the_one_used() {
    const auto inventory = read_source(kInventory);
    const auto used = between(inventory, "void GameServer::handle_item_used(", "void GameServer::settle_pending_mount_use(");
    CHECK(has(used, "std::chrono::steady_clock::now(), used->id};"), "the use remembers the copy it named");
    const auto settle = between(inventory, "void GameServer::settle_pending_mount_use(", "void GameServer::summon_from_trigger(");
    CHECK(has(settle, "const auto used_instance = cs.pending_mount_use->instance;") &&
              has(settle, "fmt::format(\"{:#x}\", item_id), used_instance);"),
          "a use alone summons the copy it named");
    const auto trigger = between(inventory, "void GameServer::summon_from_trigger(", "aoc::world::MountDress GameServer::mount_dress(");
    const auto taken = trigger.find("cs.pending_mount_use->item_id == *item");
    const auto reset = trigger.find("cs.pending_mount_use.reset();");
    CHECK(taken != std::string::npos && taken < reset && has(trigger, "used_instance = cs.pending_mount_use->instance;") &&
              has(trigger, "fmt::format(\"{:#x}\", *item), used_instance);"),
          "Summon_Mount summons the copy the use beside it named, when it is the same item");
    const auto summon = between(inventory, "void GameServer::summon_mount(", "void GameServer::set_mount_speed(");
    CHECK(has(summon, "const auto instance = item_instance_guid(state.identity.id, item_id, used_instance);"),
          "the summon's instance, and so its vitals key and its lock, is that copy's");
    const auto guid = between(inventory, "std::array<uint32_t, 4> GameServer::item_instance_guid(",
                              "std::vector<aoc::wire::StatArrayItem> GameServer::mount_stats(");
    const auto named = guid.find("held.variant.item_id == item_id && held.id == used_instance");
    const auto first = guid.find("// Otherwise the first in the bag");
    CHECK(named != std::string::npos && first != std::string::npos && named < first,
          "the named copy first, the first in the bag only when none is named");
}

// A stun or root on a ridden mount (`ride_holds`, run by test_combat_delivery's mount_effects witness) holds the ride:
// the inbound parser turns the held mount but does not carry it, and the receive path answers its moves with the hold's
// correction on the mount's channel instead of the ack, with nothing following the corrected moves.
void a_held_ride_is_corrected_on_the_mount_channel() {
    const auto inbound = read_source("src/net/game_server/game_server_inbound.cpp");
    const auto held = between(inbound, "ride_held = ride_holds(*it->active_mount,",
                              "} else if (it && it->active_mount && it->active_mount->channel == ch_idx) {");
    CHECK(has(held, "&& *ride_held) {") && has(held, "it->active_mount->facing = move->yaw_deg;") &&
              has(held, "footing.observe(aoc::world::MountFooting::kWalking") &&
              !has(held, "it->active_mount->where = ") && !has(held, "moves.take(") && !has(held, "follow_move("),
          "a held ride turns the mount, keeps it on its floor and does not move it");
    const auto receive = read_source("src/net/game_server/game_server_receive.cpp");
    CHECK(has(receive, "cs.active_mount->ride_hold.answer(ridden_moves, ride_holds(*cs.active_mount,") &&
              has(receive, "if (!ride_answer.corrections.empty()) ridden_moves.clear();"),
          "the receive path asks the ride's hold and follows none of its corrected moves");
    const auto answer = between(receive, "const auto ride_correction = ride_answer.corrections.find(",
                                "aoc::protocol::emit::MountMoveAckCodec::block(");
    CHECK(has(answer, "MoveResponseCodec::response(held_answer.correction)") &&
              has(answer, "MountMoveAckCodec::kFieldMax") && has(answer, "continue;"),
          "a held ride's move is corrected on the mount's channel in place of its ack");
    const auto holds = read_source("src/features/combat/net/game_server_mount_effects.cpp");
    CHECK(has(between(holds, "bool GameServer::ride_holds(", "void GameServer::sync_mount_effects("),
              "grounded_movement_mode(mount.footing.movement_mode)"),
          "only a mount on its floor is held");
}

int main() {
    the_mount_is_in_the_creatures_world_but_noticed_by_nobody();
    an_area_blow_reaches_it_and_a_single_target_one_does_not();
    a_typed_hit_does_not_reach_it();
    a_zone_reaches_it();
    a_blow_and_a_death();
    cleric_heals_reach_the_mounts_own_body();
    cleric_mount_effects_follow_the_mounts_lifetime();
    a_dead_mount_is_not_summoned_inside_its_lock();
    a_dead_mount_shows_on_its_item();
    the_summoned_copy_is_the_one_used();
    a_ridden_mount_falls_on_its_own_sheet();
    a_ridden_mount_follows_its_own_fall();
    a_held_ride_is_corrected_on_the_mount_channel();
    it_regenerates_and_the_pet_is_unchanged();
    std::puts("test_mount_health_pins: all passed");
    return 0;
}
