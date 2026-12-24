// What a killed player's death does to their bags, at the places the server's source calls it (docs/player-death-ashes.md, stage H; the project owner's
// rules: "a killed player lies dead on other screens as in ashe pile", "25% of the players mats are destroy and the other 25% are let in
// the pile of ashes. They keep the other 50% when they respawn", Glint matches mats by default: 25% destroyed via AOC_GLINT_DEATH_DESTROY_PERCENT,
// 25% dropped into the ash pile via AOC_GLINT_DEATH_DROP_PERCENT, and 50% kept in bags, a corrupted player's items dropped). PlayerAshes itself
// is driven with a recording sink in test_player_ashes; GameServer needs a database, so its call sites are pinned by reading the source (the way
// test_class_pass_pins.cpp pins its guards):
//   - settle_player_death asks for the ashes once per pass while dead, BEFORE the Corruption comes off (its first ask latches the tier) and for every
//     connection, a bot's included; revive_player asks once more, the last chance, before it stands the character up;
//   - the native batch road reaches it, through settle_player_death, and so do the keepalive step and the strike paths: no road to a death skips it;
//   - the relay stores the stacks and the pile's rows in ONE transaction (the pile is the companion of the inventory save), puts the pile in the world
//     for what is left of the Player lifetime, and tells the dead player's client the Removes with no toast, the character as the instigator;
//   - the relay answers the component's questions about an unknown outcome from the stores (nothing_committed, a resync, the pile's row) and reads the
//     Glint destroy percentage from AOC_GLINT_DEATH_DESTROY_PERCENT; the pile tick retries the piles that could not be put in the world;
//   - the relay's tier read does not throw (a Corruption it cannot turn into a tier is tier 0, said in the log, so a broken design never holds the Corruption on);
//   - the death's pile is INSERTED, never saved over an id: a try made over an earlier try's late COMMIT meets the row and is settled from it (LootPileExists);
//   - an unknown outcome is read back by a per-second pass beside the registrations (read_back_unknown), not only by the ask of a character who is dead.
//   - a death that costs nothing is made by GM's kill (player.kill) alone through GameServer::exempt_death_from_ashes (`PlayerAshes::exempt`), called after the kill
//     and before the first ask; General_Unstuck's hit (settle_unstuck) is never exempt and calls GameServer::mark_unstuck_death_for_ashes (`PlayerAshes::mark_drop_all_materials`)
//     so 100% of crafting materials drop into the ash pile alongside normal Glint and R5 drops; a real kill never exempts or marks drop-all, and settle_player_death itself knows nothing of either.
#include "tests/source_pins.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

int main() {
    using namespace source_pins;
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto server_raw = read_source(root / "src/net/game_server/game_server.cpp");
    const auto server = without_comments(server_raw);
    const auto callers = [&](std::string_view needle) { return source_pins::callers(root, needle); };

    // ---- settle_player_death: the ask, before the Corruption comes off ----
    const auto settle = squash(between(server, "void GameServer::settle_player_death(", "bool GameServer::revive_player(", "settle_player_death"));
    pin(occurrences(settle, "settle_player_ashes(") == 1 && has(settle, "if (state->dead) settle_player_ashes(cs, client_key);"),
        "settle_player_death asks for the ashes once, when the character is dead, with nothing else in the condition (a bot's death settles as a player's does), and holds nothing back on the answer",
        "the ask is not `if (state->dead) settle_player_ashes(cs, client_key);`");
    pin(has(settle, "if (cs.corruption_lost_death != state->died_at &&") &&
            has(settle, "cs.corruption_lost_death = state->died_at; pvp_flags_.died(client_key, cs.char_id, state->identity.name);"),
        "the Corruption comes off once a death whatever the ask said (the relay's tier read does not fail: a design without the curve is tier 0, and must not keep the Corruption on); the Combatant is taken off either way",
        "corruption_lost is not `if (cs.corruption_lost_death != state->died_at &&`, or pvp_flags_.died( is");
    pin(in_order(settle, "settle_player_ashes(cs, client_key);", "pvp_flags_.corruption_lost("),
        "the ashes are asked BEFORE the death takes the Corruption off: the first ask latches the tier the death found",
        "pvp_flags_.corruption_lost( comes before settle_player_ashes( in settle_player_death");
    pin(in_order(settle, "settle_player_ashes(cs, client_key);", "pvp_flags_.died(") && in_order(settle, "settle_player_ashes(cs, client_key);", "settle_death_crate(cs, client_key);"),
        "the ashes come before the Combatant is taken off and before the crate is laid down",
        "settle_player_ashes( is not the first of the death's settlements");

    // ---- revive_player: the last chance ----
    const auto revive = squash(between(server, "bool GameServer::revive_player(", "void GameServer::settle_player_ashes(", "revive_player"));
    pin(occurrences(revive, "settle_player_ashes(") == 1 &&
            has(revive, "if (state->dead) if (auto* cs = clients_.find(client_key)) settle_player_ashes(*cs, client_key, true, where != \"in place\");"),
        "revive_player asks once more for the ashes, as the last chance of a death, wherever the character is stood up",
        "the ask in revive_player is gone or is not `settle_player_ashes(*cs, client_key, true, where != \"in place\")` for a dead character");
    pin(in_order(revive, "settle_player_ashes(*cs, client_key, true,", "character_states_.revive("),
        "the last ask comes before the character is stood up (a living character has nothing to settle)",
        "character_states_.revive( comes before settle_player_ashes( in revive_player");

    // ---- the ask: what the component is told ----
    const auto ask = squash(between(server, "void GameServer::settle_player_ashes(",
                                    "std::optional<aoc::items::InventorySnapshot> GameServer::PlayerAshesRelay::inventory_of(", "settle_player_ashes"));
    pin(has(ask, "death.died_at = state->died_at;") &&
            has(ask, "const auto where = cs.position_current ? cs.position_current : cs.position_last_saved;") &&
            has(ask, "if (where && !body_moved) death.body = *where;") && has(ask, "death.yaw_deg = cs.facing_deg;") &&
            has(ask, "player_ashes_.settle(death, std::chrono::steady_clock::now(), reviving);"),
        "the ask names the death by died_at, the body as the death crate has it (the last move, else the last saved place) and the heading; a moved corpse is not offered",
        "settle_player_ashes does not hand PlayerAshes::settle the death, the body and the heading as the pins read them");
    pin(occurrences(server, "settle_player_ashes(") == 3,
        "settle_player_ashes( stands at three places in game_server.cpp: its definition, settle_player_death and revive_player",
        "the number of settle_player_ashes( in game_server.cpp changed: a new road to the ashes, or one lost");

    // ---- every road to a death reaches settle_player_death ----
    const auto native = without_comments(read_source(root / "src/features/combat/net/game_server_native_player_death.cpp"));
    pin(has(squash(native), "sink.actor_transitioned = [this, recipient_of](const auto& lease) {") &&
            in_order(squash(native), "replicate_character_state(*client, client->addr, recipient->key);",
                     "settle_player_death(*client, client->addr, recipient->key);"),
        "the native player-death batch settles the death through settle_player_death, after the stats went out: its deaths reach the ashes",
        "native_player_death_batch's actor_transitioned no longer calls settle_player_death");
    pin(!has(native, "settle_player_ashes("), "the native road does not call the ashes by a road of its own (a second ask would be a second settlement)",
        "game_server_native_player_death.cpp calls settle_player_ashes");
    pin(has(server, "step(\"settle_player_death\", [&] { settle_player_death(cs, addr, client_key); });"),
        "the keepalive's step settles every connection's death, so a death no strike path settled is asked within a keepalive",
        "the keepalive step settle_player_death is gone");
    // No file of the tree but GameServer asks for the ashes: every road goes through settle_player_death.
    pin(callers("settle_player_ashes(") == std::vector<std::string>{"net/game_server/game_server.cpp", "net/game_server/game_server.h"},
        "no other file asks for the ashes: every road goes through settle_player_death", "a file under src/ other than game_server.cpp and game_server.h calls settle_player_ashes(");

    // ---- the relay ----
    const auto header = squash(without_comments(read_source(root / "src/net/game_server/game_server.h")));
    pin(has(header, "aoc::net::PlayerAshes player_ashes_{player_ashes_relay_, aoc::util::random_seed64()};"),
        "the dice of a corrupted death are seeded from random_seed64, not std::random_device alone", "player_ashes_ is not seeded from random_seed64 in game_server.h");

    // ---- General_Unstuck drops 100% of crafting materials into the ash pile; only a GM's kill (player.kill) costs nothing ----
    const auto unstuck = squash(between(server, "void GameServer::settle_unstuck(", "void GameServer::settle_player_death(", "settle_unstuck"));
    pin(in_order(unstuck, "character_states_.set_current(state->identity.id, aoc::world::Vital::Health, 0.0f);", "mark_unstuck_death_for_ashes(client_key);") &&
            in_order(unstuck, "mark_unstuck_death_for_ashes(client_key);", "settle_player_death(cs, addr, client_key);") &&
            occurrences(unstuck, "mark_unstuck_death_for_ashes(") == 1 && !has(unstuck, "exempt_death_from_ashes("),
        "General_Unstuck's hit marks the death drop-all-materials once health hits 0 and before settle_player_death asks for the ashes, and never exempts it",
        "settle_unstuck does not call mark_unstuck_death_for_ashes(client_key) between Health=0 and settle_player_death, or still calls exempt_death_from_ashes");
    const auto dev_api = without_comments(read_source(root / "src/features/gm_tools/net/gm_dev_api.inl"));
    const auto gm_kill = squash(between(dev_api, "api.add({\"player.kill\"", "api.add({\"player.gm_status\"", "player.kill"));
    pin(in_order(gm_kill, "\"operation\", \"set_health\"", "exempt_death_from_ashes(*key);") && in_order(gm_kill, "exempt_death_from_ashes(*key);", "settle_player_death(*cs, cs->addr, *key);") &&
            occurrences(gm_kill, "exempt_death_from_ashes(") == 1,
        "a GM's kill (player.kill) is exempt once the health is at nothing and before settle_player_death asks, so a test plan keeps its bags",
        "player.kill does not call exempt_death_from_ashes(*key) between set_health and settle_player_death");
    pin(occurrences(dev_api, "exempt_death_from_ashes(") == 1 && !has(dev_api, "player_ashes_.exempt("),
        "no other dev-API road exempts: player.damage, which can kill, is a real kill, and nothing there reaches the component by a road of its own",
        "gm_dev_api.inl calls exempt_death_from_ashes( more than once, or player_ashes_.exempt(");
    pin(occurrences(server, "exempt_death_from_ashes(") == 1 && occurrences(server, "player_ashes_.exempt(") == 1,
        "exempt_death_from_ashes( stands only at its definition in game_server.cpp, and PlayerAshes::exempt is called from it alone",
        "the number of exempt_death_from_ashes( or player_ashes_.exempt( in game_server.cpp changed: a new road that costs nothing, or one lost");
    pin(occurrences(server, "mark_unstuck_death_for_ashes(") == 2 && occurrences(server, "player_ashes_.mark_drop_all_materials(") == 1,
        "mark_unstuck_death_for_ashes( stands at two places in game_server.cpp, its definition and settle_unstuck, and PlayerAshes::mark_drop_all_materials is called from it alone",
        "the number of mark_unstuck_death_for_ashes( or player_ashes_.mark_drop_all_materials( in game_server.cpp changed");
    pin(!has(settle, "exempt") && !has(revive, "exempt") && !has(settle, "mark_drop_all_materials") && !has(revive, "mark_drop_all_materials"),
        "settle_player_death and revive_player know nothing of exemption or drop-all: a death asks the ashes, and the component remembers the mode it was given",
        "settle_player_death or revive_player mentions an exemption or drop-all");
    const auto exempting = squash(between(server, "void GameServer::exempt_death_from_ashes(", "void GameServer::mark_unstuck_death_for_ashes(",
                                          "exempt_death_from_ashes"));
    pin(has(exempting, "if (!state || !state->dead) {") &&
            has(exempting, "return; } player_ashes_.exempt(state->identity.id, state->identity.name, state->died_at)"),
        "the exemption is of the death the character lies in now (its died_at), made once they are dead",
        "exempt_death_from_ashes does not hand PlayerAshes::exempt the dead character's id, name and died_at");
    const auto marking = squash(between(server, "void GameServer::mark_unstuck_death_for_ashes(",
                                        "std::optional<aoc::items::InventorySnapshot> GameServer::PlayerAshesRelay::inventory_of(",
                                        "mark_unstuck_death_for_ashes"));
    pin(has(marking, "if (!state || !state->dead) {") &&
            has(marking, "return; } player_ashes_.mark_drop_all_materials(state->identity.id, state->identity.name, state->died_at)"),
        "the unstuck drop-all mark is of the death the character lies in now (its died_at), made once they are dead",
        "mark_unstuck_death_for_ashes does not hand PlayerAshes::mark_drop_all_materials the dead character's id, name and died_at");
    // Only GM player.kill makes a death cost nothing; only General_Unstuck marks drop-all-materials; a real kill is charged standard R3-R5.
    pin(callers("exempt_death_from_ashes(") == std::vector<std::string>{"features/gm_tools/net/gm_dev_api.inl", "net/game_server/game_server.cpp", "net/game_server/game_server.h"} &&
            callers("player_ashes_.exempt(") == std::vector<std::string>{"net/game_server/game_server.cpp"} &&
            callers("mark_unstuck_death_for_ashes(") == std::vector<std::string>{"net/game_server/game_server.cpp", "net/game_server/game_server.h"} &&
            callers("player_ashes_.mark_drop_all_materials(") == std::vector<std::string>{"net/game_server/game_server.cpp"},
        "only player.kill exempts a death and only General_Unstuck marks drop-all-materials",
        "unexpected caller of exempt_death_from_ashes, mark_unstuck_death_for_ashes, player_ashes_.exempt, or player_ashes_.mark_drop_all_materials");
    const auto store = squash(between(server, "aoc::items::InventorySnapshot GameServer::PlayerAshesRelay::store(", "void GameServer::PlayerAshesRelay::sync_inventory(",
                                      "PlayerAshesRelay::store"));
    pin(has(store, "server.postgres_inventory().with_companion(") &&
            has(store, "aoc::storage::pg::LootPileStore::insert_new(session, pile.id, pile.pile, pile.x_cm, pile.y_cm, pile.z_cm,") &&
            has(store, "GameServer::loot_pile_lifetime_seconds(pile.pile.kind()), pile.yaw_deg);") &&
            in_order(store, "LootPileStore::insert_new(session,", "take_and_give_up);") && !has(store, "LootPileStore::save("),
        "the pile's rows are the companion of the inventory save: the stacks leave the bags and the pile is INSERTED in ONE transaction, or neither -- never saved over an id, which a try made "
        "over an earlier try's late COMMIT would overwrite (the first pile wiped, the stacks taken twice)",
        "PlayerAshesRelay::store does not insert the pile as the companion of the craft_items save");
    pin(has(store, "craft_items(write.char_id, write.class_name, write.backpack_capacity, write.takes, change,") &&
            has(store, "write.given_up)") && has(store, "aoc::net::craft_outputs_of(write.change)") && has(store, "if (!write.pile) return;"),
        "the stacks taken, the worn items given up and the Glint change made are one craft_items store, with no pile row when the pile has no items",
        "PlayerAshesRelay::store does not go through craft_items with the takes, given_up and the Glint change");
    pin(in_order(store, "server.postgres_inventory().with_companion(", "PostgresInventoryRepository::lock_commit(session, write.char_id);") &&
            in_order(store, "PostgresInventoryRepository::lock_commit(session, write.char_id);", "if (!write.pile) return;") &&
            !has(store, "if (!write.pile) { take_and_give_up();"),
        "every death item write uses an explicit transaction and takes its commit gate before COMMIT, even without a pile row",
        "a Glint-only death write bypasses the explicit transaction or the commit gate");
    const auto world = squash(between(server, "bool GameServer::PlayerAshesRelay::register_pile(", "void GameServer::PlayerAshesRelay::tell_removed(", "register_pile"));
    pin(has(world, "server.register_loot_pile(pile.id, pile.pile, pile.x_cm, pile.y_cm, pile.z_cm, remaining_seconds, pile.yaw_deg,") &&
            has(world, "aoc::net::PlayerPile::stored(pile.pile)).has_value()"),
        "the pile is put in the world at the place stored, for the time that is left of its lifetime (not a fresh one: a late retry does not outlive the row) and its heading; "
        "an open-only pile (no row) is registered as not stored, so a take does not look for its rows",
        "register_pile does not call register_loot_pile with the pile's place, the remaining seconds, its heading and whether it is stored");
    const auto retire = squash(between(server, "void GameServer::PlayerAshesRelay::retire_earlier_piles(", "void GameServer::PlayerAshesRelay::tell_removed(", "retire_earlier_piles"));
    pin(has(retire, "entry.pile.kind() == aoc::world::LootPileKind::Player && entry.pile.owner_character_id() == char_id && entry.id != keep_id") &&
            has(retire, "server.destroy_loot_pile(actor, found->second);") && has(retire, "server.loot_pile_store_.remove_player_piles_except(char_id, keep_id);"),
        "a new death's pile despawns the dead character's other Player piles only (destroy_loot_pile closes them on every connection, forgets them and deletes the row), and "
        "removes the rows of one that was never in the world",
        "retire_earlier_piles does not despawn the character's own other Player piles through destroy_loot_pile");
    const auto lifetime = squash(between(server, "double GameServer::PlayerAshesRelay::pile_lifetime_seconds(", "aoc::items::InventorySnapshot GameServer::PlayerAshesRelay::store(",
                                         "pile_lifetime_seconds"));
    pin(has(lifetime, "GameServer::loot_pile_lifetime_seconds(aoc::world::LootPileKind::Player)"),
        "the lifetime the component counts the remaining seconds from is the Player pile's (AOC_PLAYER_PILE_SECONDS)",
        "pile_lifetime_seconds does not ask loot_pile_lifetime_seconds for the Player kind");
    const auto glint_pct = squash(between(server, "uint32_t GameServer::PlayerAshesRelay::glint_destroy_percent(",
                                          "aoc::players::DeathItemTraits GameServer::PlayerAshesRelay::traits_of(", "glint_destroy_percent"));
    pin(has(glint_pct, "aoc::config::dev_settings::uint(\"AOC_GLINT_DEATH_DESTROY_PERCENT\")") &&
            has(glint_pct, "aoc::config::dev_settings::uint(\"AOC_GLINT_DEATH_DROP_PERCENT\")"),
        "the Glint death destroy and drop percentages are read from the dev-settings registry (AOC_GLINT_DEATH_DESTROY_PERCENT, AOC_GLINT_DEATH_DROP_PERCENT)",
        "PlayerAshesRelay does not read both AOC_GLINT_DEATH_DESTROY_PERCENT and AOC_GLINT_DEATH_DROP_PERCENT");

    // ---- the unknown outcome: the relay answers from the stores ----
    const auto answers = squash(between(server, "bool GameServer::PlayerAshesRelay::change_fits(", "double GameServer::PlayerAshesRelay::pile_lifetime_seconds(", "change_fits"));
    pin(has(answers, "return !server.equipment_service().craft_items_refusal(write.char_id, write.class_name, write.backpack_capacity, write.takes,") &&
            has(answers, "aoc::net::craft_outputs_of(write.change), write.given_up);"),
        "whether the Glint change fits is the dry run of the store's own craft (craft_items_refusal: the same staging), with the same takes, change and hand-overs",
        "change_fits is not craft_items_refusal over the write's takes, change and given_up");
    pin(has(answers, "return aoc::net::CharacterPersistence::nothing_committed(error);") && has(answers, "server.postgres_inventory().resync_after_commit(char_id)") &&
            has(answers, "server.loot_pile_store_.find(id)") &&
            has(answers, "return dynamic_cast<const aoc::storage::pg::LootPileExists*>(&error) != nullptr;"),
        "a failure of the store is judged by CharacterPersistence::nothing_committed (the verdict every other unknown-outcome road uses), the bags are read again with resync "
        "after its commit gate is free, and the pile's row is looked for in the pile store",
        "the relay's nothing_committed, resync_inventory or stored_pile is not the persistence verdict, postgres_inventory().resync_after_commit or loot_pile_store_.find, or pile_already_stored is not "
        "the LootPileExists of the pile insert");

    // ---- the pile tick retries the piles that could not be put in the world, and reads back the stores whose outcome is not known ----
    const auto piles = squash(without_comments(read_source(root / "src/net/game_server/loot_piles.cpp")));
    pin(in_order(piles, "void GameServer::tick_loot_piles() {", "player_ashes_.retry_registrations(now);") &&
            in_order(piles, "loot_piles_next_tick_ = now + std::chrono::milliseconds(population_tick_ms_);", "player_ashes_.retry_registrations(now);"),
        "tick_loot_piles tries the committed piles that are not in the world again, once the tick is due",
        "tick_loot_piles does not call player_ashes_.retry_registrations(now) after its throttle");
    pin(in_order(piles, "loot_piles_next_tick_ = now + std::chrono::milliseconds(population_tick_ms_);", "player_ashes_.read_back_unknown(now);") &&
            in_order(piles, "player_ashes_.read_back_unknown(now);", "player_ashes_.retry_registrations(now);"),
        "tick_loot_piles reads back the stores whose outcome is not known, whoever is dead or online, before it registers the piles (a pile found committed stands at once)",
        "tick_loot_piles does not call player_ashes_.read_back_unknown(now) after its throttle and before retry_registrations");
    const auto told = squash(between(server, "void GameServer::PlayerAshesRelay::tell_removed(", "bool GameServer::refused_while_dead(", "tell_removed"));
    pin(has(told, "server.send_storage_change(*cs, cs->addr, *key, before, after, char_id, \"Ashes\")") && !has(told, "true"),
        "the dead player's client is told the Removes through send_storage_change with no toast, the character as the instigator (docs/gathering-wire.md:694-700)",
        "tell_removed does not send the change with the character as instigator and no toast");
    const auto tier = squash(between(server, "uint8_t GameServer::PlayerAshesRelay::corruption_tier(", "const std::vector<aoc::items::GlintTier>& GameServer::PlayerAshesRelay::glint_tiers(",
                                    "corruption_tier"));
    pin(has(tier, "server.pvp_flags_.held(char_id).corruption") && has(tier, "aoc::pvp::corruption_rules::corruption_tier(*server.stat_design_, held)") &&
            has(tier, "if (!tier) {") && has(tier, "return 0;") && !has(tier, "throw"),
        "the tier is the one the Corruption held maps to (corruption_rules::corruption_tier), the same reading the damage dampening makes; a design without the curve is said and "
        "is tier 0 -- the read never fails, so a broken design cannot keep the Corruption from coming off",
        "PlayerAshesRelay::corruption_tier does not read pvp_flags_.held(...).corruption through corruption_rules::corruption_tier");

    const auto drop = squash(between(server, "aoc::pvp::corruption_rules::ItemDropRange GameServer::PlayerAshesRelay::corrupted_drop(",
                                     "const std::vector<aoc::items::GlintTier>& GameServer::PlayerAshesRelay::glint_tiers(", "corrupted_drop"));
    pin(has(drop, "aoc::pvp::corruption_rules::item_drop_range(*server.stat_design_, corruption_tier)") && has(drop, "if (!range) {") && !has(drop, "throw") &&
            has(drop, "if (corruption_tier == 0) return {};"),
        "the entries a corrupted death drops are the loaded design's curves at the latched tier (corruption_rules::item_drop_range), not a copy of them; a design without the curves "
        "drops none and says so -- the read never fails",
        "PlayerAshesRelay::corrupted_drop does not read corruption_rules::item_drop_range from stat_design_, or throws");

    std::printf("test_player_ashes_pins: ok\n");
    return 0;
}
