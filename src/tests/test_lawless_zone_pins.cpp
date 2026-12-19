// GameServer needs a live database, so these checks pin where it calls the lawless zones (docs/lawless-zones.md section 5.3) at the call sites,
// the way test_class_pass_pins.cpp does for the class passes: the catalog is loaded from LawlessZoneCatalog::kFile, the pass ticks in the combat
// loop under client_mu_, it is told of a departing connection on the logout path, and the sink's zone is the voxel map's (zone_at), never a box.
// test_lawless_zone_sink covers the sink's rules, test_lawless_zone_pass the pass's.
#undef NDEBUG
#include <cassert>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>

namespace {

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    assert(input);
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

std::string_view between(std::string_view source, std::string_view first, std::string_view last) {
    const auto begin = source.find(first);
    assert(begin != std::string_view::npos);
    const auto end = source.find(last, begin);
    assert(end != std::string_view::npos);
    return source.substr(begin, end - begin);
}

bool has(std::string_view source, std::string_view text) { return source.find(text) != std::string_view::npos; }

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto server = read_source(root / "src/net/game_server/game_server.cpp");
    const auto header = read_source(root / "src/net/game_server/game_server.h");
    const auto sink = read_source(root / "src/features/lawless/net/lawless_zone_sink.cpp");
    const auto attacks = read_source(root / "src/net/game_server/npc_attacks.cpp");
    const auto commissions = read_source(root / "src/net/game_server/commissions.cpp");

    // The catalog is loaded from the design directory by the file name the catalog itself names, and a file that does not load is logged and leaves
    // the catalog empty (an empty catalog fires nothing), instead of stopping the server or leaving the pass without a catalog to read.
    const auto start = between(server, "bool GameServer::start() {", "buy_orders_start();");
    const auto loading = between(start, "lawless_catalog_.emplace(aoc::lawless::LawlessZoneCatalog::load(", "lawless_sink_.emplace(");
    assert(has(loading, "config_.design_directory / aoc::lawless::LawlessZoneCatalog::kFile"));
    assert(has(loading, "catch (const std::runtime_error& ex) {"));
    assert(has(loading, "lawless_catalog_.emplace();"));
    assert(has(loading, "spdlog::error(\"[Lawless]"));
    // The pass is built over the catalog and the sink, both members declared before it (so both outlive it: members are destroyed in reverse).
    // LawlessTuning (config/lawless.json) is loaded beside the catalog before the sink hooks run.
    assert(has(start, "lawless_tuning_ = aoc::lawless::LawlessTuning::load(aoc::util::resolve_config_file(aoc::lawless::LawlessTuning::kFile));"));
    assert(has(start, "lawless_zones_.emplace(*lawless_catalog_, *lawless_sink_);"));
    const auto tuning_member = header.find("aoc::lawless::LawlessTuning lawless_tuning_;");
    const auto catalog_member = header.find("std::optional<aoc::lawless::LawlessZoneCatalog> lawless_catalog_;");
    const auto sink_member = header.find("std::optional<aoc::lawless::LawlessZoneSink> lawless_sink_;");
    const auto zones_member = header.find("std::optional<aoc::lawless::LawlessZones> lawless_zones_;");
    const auto zoi_helper = header.find("uint64_t lawless_zoi_at(double x, double y, double z);");
    assert(tuning_member != std::string::npos && catalog_member != std::string::npos && sink_member != std::string::npos &&
           zones_member != std::string::npos && zoi_helper != std::string::npos);
    assert(tuning_member < catalog_member && catalog_member < sink_member && sink_member < zones_member);

    // Every character is listed, the dead too (zone_players() skips them, and a body in a zone is still held and still wears what the zone puts on
    // it), and the ZOI is resolved by lawless_zoi_at (the retail voxel map first, with optional config/lawless.json open-ocean fallback when
    // unpainted — never a ZOI's bounding box).
    const auto hooks = between(start, "aoc::lawless::LawlessZoneSink::Hooks hooks;", "lawless_sink_.emplace(");
    const auto characters = between(hooks, "hooks.characters = ", "hooks.zoi_at = ");
    assert(has(characters, "c.dead()"));
    assert(!has(characters, "zone_players("));
    assert(has(characters, "cs.position_current"));
    assert(has(characters, "cs.world_bootstrap_complete"));
    assert(has(characters, "cs.alignments_sent"));
    assert(has(hooks, "hooks.zoi_at = [this](double x, double y, double z) { return lawless_zoi_at(x, y, z); };"));
    const auto resolver = between(server, "uint64_t GameServer::lawless_zoi_at(double x, double y, double z) {", "void GameServer::stop() {");
    assert(has(resolver, "if (!loot.has_zone_maps()) return 0;"));
    assert(has(resolver, "const uint64_t painted = loot.zone_at(x, y, z).zoi_id;"));
    assert(has(resolver, "if (painted != 0 || !lawless_tuning_.extend_open_ocean) return painted;"));
    assert(has(resolver, "water_volumes()"));
    assert(has(resolver, "water_ground_for(&terrain(), &node_platforms(), x, y, z)"));
    assert(has(resolver, "water->open_ocean_at(x, y, z, window,"));
    assert(has(resolver, "lawless_tuning_.resolve_zoi(painted, in_open_ocean)"));
    for (const std::string_view box : {"bounding", "bounds", "extent", "contains(", "Box"}) {
        assert(!has(hooks, box));
        assert(!has(sink, box));
        assert(!has(resolver, box));
    }
    // The sink asks that one hook for each character's position as the character list gave it, and nothing else decides a zone.
    assert(has(sink, "presence.zoi_id = hooks_.zoi_at(who.x, who.y, who.z);"));

    // The hold is PvpFlags', both ways, and "held" is the zone's own hold (the PvP flag's timed form is not a zone).
    assert(has(hooks, "hooks.held = [this](const std::string& char_id) { return pvp_flags_.state(char_id).zone.has_value(); };"));
    assert(has(hooks, "pvp_flags_.zone_enter(key, char_id, name, instance);"));
    assert(has(hooks, "pvp_flags_.zone_leave(key, char_id, name);"));
    // The effect is put on endless (no duration: the record's own, which Lawless_Buff makes infinite) by the connection's key, and taken off by the
    // same key through release, which only takes off what that key put on.
    assert(has(hooks, "effects().put_on_caster(key, actor, 0, effect, \"\", std::chrono::steady_clock::now())"));
    assert(has(hooks, "effects().release(actor, effect, key, std::chrono::steady_clock::now())"));
    // A guid from the server's random FGuid source, never a counter or a constant, and never all zero (PvpFlags::zone_enter refuses that): the
    // source draws again while the four words are zero.
    assert(has(hooks, "hooks.fresh_guid = [] { return new_commission_guid(); };"));
    const auto guid_source = between(commissions, "aoc::world::CommissionGuid GameServer::new_commission_guid() {", "return out;");
    assert(has(guid_source, "aoc::util::random_seed64()"));
    assert(has(guid_source, "} while (!(out[0] | out[1] | out[2] | out[3]));"));

    // The pass ticks in the combat loop, after the lock that guards the client table is taken (PvpFlags and the effect engine are written
    // under it), with the seconds that really passed since it was last told.
    const auto loop = between(server, "void GameServer::combat_loop() {", "void GameServer::settle_unstuck(");
    const auto told_at = loop.find("auto lawless_told_at = std::chrono::steady_clock::now();");
    const auto lock = loop.find("std::lock_guard<std::mutex> lk(client_mu_);");
    const auto tick = loop.find("lawless_zones_->tick(std::chrono::duration<double>(tick_started - lawless_told_at).count());");
    assert(told_at != std::string_view::npos && lock != std::string_view::npos && tick != std::string_view::npos);
    assert(told_at < loop.find("while (running_) {"));
    assert(lock < tick);
    assert(has(loop, "if (lawless_zones_) {"));
    assert(has(loop, "lawless_told_at = tick_started;"));

    // A departing connection (logout, a restarted client, the idle reap: forget_connection_locked is the one path of all of them) tells the pass
    // before its session is dropped, so a relog finds nothing owned and puts the zone's effects on again (the engine keeps none across a relog).
    const auto logout = between(server, "aoc::net::Departure GameServer::forget_connection_locked(const std::string& key, bool erase) {",
                                "auto leaving = aoc::net::forget_connection(");
    assert(has(logout, "if (lawless_zones_) lawless_zones_->disconnected(key);"));
    assert(has(logout, "pvp_flags_.clear_zone_on_disconnect("));

    // A character held by a zone reads Combatant to the guards (docs/lawless-zones.md section 5.3, question 2; INFERRED): PvpFlags reports the
    // tier Combatant while held, and the three readers go by the tier, not by the PvP flag's own timer or by the zone.
    const auto side = between(attacks, "aoc::world::RelationshipSide GameServer::player_side_now(const ClientState& cs) {", "/// What `npc` is to the player");
    assert(has(side, "pvp_flags_.state(cs.char_id).tier"));
    assert(!has(side, ".zone"));
    const auto flagged = between(attacks, "std::optional<GameServer::PlayerRelationship> GameServer::flagged_relationship(", "/// `flagged_relationship` for a hate-map key");
    assert(has(flagged, "pvp_flags_.state(cs.char_id).tier"));
    assert(!has(flagged, ".zone"));
    assert(has(attacks, "if (pvp_flags_.state(cs.char_id).tier != aoc::pvp::PvpTier::NonCombatant) flagged.emplace(client_key, &cs);"));

    return 0;
}
