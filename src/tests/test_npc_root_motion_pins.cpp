// A creature's movement updates carry RepRootMotion while its swing plays a root-motion montage (#1876 the Disease
// zombie's leap: "kinda fell over like leaped but didnt move in the x or y axis"). The client is read to put a
// creature's received place to no use while such a montage plays, unless the block comes with it
// (docs/creature-lunges.md, "Root motion on the wire"; not seen in a client yet).
//
// The feed itself (`NpcRootMotionFeed`: which update of a swing carries the montage's reference, per watcher) is driven in
// test_npc_root_motion_feed, and the block's bits in test_rep_root_motion_wire. GameServer needs a database, so what ties them
// to the server is pinned at its call sites, as test_gm_spawn_world_pins does: the feed begins where a swing is announced
// (three sites), ends where the use ends, is asked for each update's block where the update is built, and a moving update
// is never thinned away while it plays. The switch is `creature_ai().attacks.root_motion_wire`.
#include "source_pins.h"

#include <initializer_list>

namespace {

using namespace source_pins;

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto header = without_comments(read_source(root / "src/net/game_server/game_server.h"));
    const auto attacks = without_comments(read_source(root / "src/net/game_server/npc_attacks.cpp"));
    const auto movement = without_comments(read_source(root / "src/net/game_server/npc_movement.cpp"));
    const auto abilities = without_comments(read_source(root / "src/net/game_server/game_server_abilities.cpp"));
    const auto cmake = read_source(root / "CMakeLists.txt");
    constexpr auto npos = std::string_view::npos;

    // ---- The relay: the feed's montage, as one watcher's connection knows it ---------------------------------------
    const auto declared = squash(header);
    const auto relay_at = declared.find("struct NpcRootMotionRelay final : aoc::net::INpcRootMotionSink {");
    const auto instance_at = declared.find("NpcRootMotionRelay npc_root_motion_relay_{*this};");
    const auto feed_at = declared.find("aoc::net::NpcRootMotionFeed npc_root_motion_{npc_root_motion_relay_};");
    pin(relay_at != npos && instance_at != npos && feed_at != npos && relay_at < instance_at && instance_at < feed_at,
        "the feed is a member built on a relay that is declared before it", "NpcRootMotionRelay / npc_root_motion_");
    pin(has(declared, "void begin_npc_root_motion(const aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing, "
                      "std::chrono::steady_clock::time_point now, double over_seconds);"),
        "the helper that begins a swing's feed is declared", "void begin_npc_root_motion(");
    const auto montage_for = squash(between(abilities, "GameServer::NpcRootMotionRelay::montage_for(", "\n}\n",
                                            "NpcRootMotionRelay::montage_for"));
    pin(has(montage_for, "server.clients_.find(watcher)") && !has(montage_for, "client_mu_"),
        "the relay finds the watcher's connection by its key, without taking the lock every caller holds",
        "server.clients_.find(watcher)");
    pin(has(montage_for, "server.montage_reference(*viewer, viewer->addr, watcher, montage)"),
        "the watcher's reference is the one `montage_reference` exports once per connection",
        "server.montage_reference(*viewer, viewer->addr, watcher, montage)");
    pin(has(montage_for, "if (!viewer) return std::nullopt;") && has(montage_for, "if (reference.empty()) return std::nullopt;") &&
            has(montage_for, "FIntrepidNetworkGUID{reference.object_id, reference.server_id, reference.randomizer}"),
        "an unknown watcher or an empty reference gives the feed nothing, else the reference's three numbers",
        "return std::nullopt / FIntrepidNetworkGUID{reference.object_id");

    // ---- begin: the swing's montage, at the three places a swing is announced ----------------------------------------
    const auto helper = squash(between(attacks, "void GameServer::begin_npc_root_motion(", "\n}\n", "begin_npc_root_motion"));
    pin(has(helper, "if (!creature_ai().attacks.root_motion_wire || !swing.root_motion() || !swing.montage.exportable()) return;"),
        "a swing begins a feed only with the switch on, a root-motion swing and a montage that can be exported",
        "creature_ai().attacks.root_motion_wire / swing.root_motion() / swing.montage.exportable()");
    pin(has(helper, "npc_root_motion_.begin(npc.actor_guid, npc.ability_item - 1, swing.montage, now, over_seconds);"),
        "the feed begins with the use the announce just gave the swing, on the swing's clock",
        "npc_root_motion_.begin(npc.actor_guid, npc.ability_item - 1, swing.montage, now, over_seconds)");
    pin(!has(helper, "kAirMobileStraightBreathId") && !has(helper, "is_air_sweeping"),
        "AirMobileStraightBreath emits RepRootMotion like every other root-motion montage",
        "no AirMobileStraightBreath suppression in begin_npc_root_motion");
    pin(occurrences(attacks, "begin_npc_root_motion(") == 4 && occurrences(attacks, "npc_root_motion_.begin(") == 1,
        "the helper is called at the three swing sites and nowhere else; the feed begins only inside it",
        "begin_npc_root_motion(");
    // A swing is announced at three sites; each begins its feed right after the announce said it was shown, and not on
    // the branch that drops the swing.
    struct Site {
        const char* name;
        const char* first;
        const char* announce;
        const char* begin;
    };
    for (const Site& site : {Site{"tick_npc_attacks", "void GameServer::tick_npc_attacks() {",
                                  "if (announce_npc_attack(*npc, swing, *who, over_seconds)) {",
                                  "begin_npc_root_motion(*npc, swing, now, over_seconds);"},
                             Site{"fight_with_plan", "void GameServer::fight_with_plan(",
                                  "if (announce_npc_attack(npc, swing, at, over_seconds, closes_gap)) {",
                                  "begin_npc_root_motion(npc, swing, now, over_seconds);"},
                             Site{"npc_alert_tick", "bool GameServer::npc_alert_tick(",
                                  "thrown = announce_npc_attack(npc, it->second, who, over_seconds, false);",
                                  "begin_npc_root_motion(npc, it->second, now, over_seconds);"}}) {
        const auto body = squash(between(attacks, site.first, "\n}\n", site.name));
        const auto announce = body.find(site.announce);
        pin(announce != npos, std::string(site.name) + " announces the swing", site.announce);
        const auto begin = body.find(site.begin, announce);
        const auto dropped = body.find("npc_aggro_.drop_swing(", announce);
        pin(begin != npos && dropped != npos && begin < dropped,
            std::string(site.name) + " begins the swing's feed after the announce, before the branch that drops the swing",
            site.begin);
        pin(occurrences(body, "announce_npc_attack(") == 1 && occurrences(body, "begin_npc_root_motion(") == 1,
            std::string(site.name) + " announces one swing and begins one feed", "announce_npc_attack(");
    }
    const auto burst = between(attacks, "void GameServer::land_npc_death_burst(", "\n}\n", "land_npc_death_burst");
    pin(has(burst, "announce_npc_attack(") && !has(burst, "begin_npc_root_motion("),
        "a death burst is announced without a swing: no feed", "land_npc_death_burst");

    // ---- end: the use is over -------------------------------------------------------------------------------------------
    const auto ending = between(attacks, "void GameServer::end_npc_attack(", "\n}\n", "end_npc_attack");
    pin(has(ending, "npc_root_motion_.end(npc.actor_guid);"), "the feed ends with the use", "npc_root_motion_.end(npc.actor_guid)");
    pin(occurrences(attacks, "npc_root_motion_.end(") == 1 && callers(root, "npc_root_motion_.end(").size() == 1,
        "nothing else ends it: not the aggro's drop_swing, not its forget; it is over by itself after the swing's seconds",
        "npc_root_motion_.end(");

    // ---- attach: each update's block, where the update is built ----------------------------------------------------------
    const auto send = squash(between(movement, "bool GameServer::send_npc_movement(", "\n}\n", "send_npc_movement"));
    const auto tried = send.find("try {");
    const auto attached = send.find("root_motion = npc_root_motion_.attach(npc.actor_guid, client_key, "
                                    "std::chrono::steady_clock::now(), npc.x, npc.y, npc.z, yaw_deg, vx, vy, how.vz);");
    const auto built = send.find("block = aoc::net::NpcEmitter::movement_update(");
    pin(tried != npos && attached != npos && built != npos && tried < attached && attached < built,
        "the block is asked for inside the try, before the update is built, at the clock of the send",
        "root_motion = npc_root_motion_.attach(npc.actor_guid, client_key, std::chrono::steady_clock::now(), ..., how.vz)");
    pin(has(send, "std::optional<aoc::protocol::emit::RepRootMotion> root_motion;") &&
            send.find("std::optional<aoc::protocol::emit::RepRootMotion> root_motion;") < tried,
        "the block outlives the try, for the send's own choice below", "std::optional<aoc::protocol::emit::RepRootMotion> root_motion;");
    pin(has(send, "stamp, how.movement_input_override.value_or(movement_input), nullptr, how.replicated_mode, root_motion ? &*root_motion : nullptr);"),
        "the update is built with the block as the emitter's last argument and threads movement_input_override and replicated_mode",
        "movement_update(..., how.movement_input_override.value_or(movement_input), nullptr, how.replicated_mode, root_motion ? &*root_motion : nullptr)");
    pin(has(send, "const bool reliable = how.reliable || (root_motion && root_motion->animation.has_value());") &&
            has(send, "return reliable ? send_reliable_blocks(") && !has(send, "how.reliable ?"),
        "an update that carries the montage's reference goes reliable whatever the walk says: it is not resent otherwise",
        "const bool reliable = how.reliable || (root_motion && root_motion->animation.has_value())");

    // ---- no thinning while the montage plays --------------------------------------------------------------------------------
    const auto walkers = squash(between(movement, "void GameServer::tick_npc_movement() {", "\n}\n", "tick_npc_movement"));
    pin(has(walkers, "} else if (!config_.combat.move_thin || npc_root_motion_.active(actor, now) || "
                     "aoc::world::move_update_needed(walker.sent_move, npc->x, npc->y, vx, vy, now_s)) {"),
        "a moving update is sent, not thinned, while the creature's feed is active (a lunge's walker is this loop's)",
        "!config_.combat.move_thin || npc_root_motion_.active(actor, now) || move_update_needed(");
    pin(occurrences(movement, "move_update_needed(") == 1 && occurrences(movement, "npc_root_motion_.attach(") == 1,
        "this is the one place a moving update is thinned, and the one place a block is asked for", "move_update_needed(");

    // It is part of the build.
    pin(has(cmake, "add_executable(test_npc_root_motion_pins src/tests/test_npc_root_motion_pins.cpp)"),
        "the pins are built", "test_npc_root_motion_pins");
    std::printf("test_npc_root_motion_pins: ok\n");
    return 0;
}
