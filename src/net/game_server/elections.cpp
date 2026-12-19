// Out-of-line GameServer members split from elections.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "features/elections/wire/mayor_election_rpc_codec.h"

int64_t GameServer::MayorElectionRelay::now_unix() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

bool GameServer::MayorElectionRelay::levels_loaded() { return server.node_levels_.levels_loaded(); }

uint8_t GameServer::MayorElectionRelay::node_level(int64_t node) { return server.node_levels_.level_if_loaded(node); }

std::map<int64_t, int64_t> GameServer::MayorElectionRelay::level_since() { return server.node_level_store_.level_times(); }

uint32_t GameServer::MayorElectionRelay::citizen_count(int64_t node) { return server.node_levels_.citizens_if_loaded(node); }

std::map<int64_t, aoc::world::NodeMayor> GameServer::MayorElectionRelay::mayors() { return server.stored_.mayors(); }

std::optional<std::string> GameServer::MayorElectionRelay::seated_mayor(int64_t node) {
    const auto* mayor = server.node_levels_.mayor_if_loaded(node);
    return mayor ? std::optional<std::string>(mayor->name) : std::nullopt;
}

std::optional<aoc::elections::ElectionCharacter> GameServer::MayorElectionRelay::character(const std::string& key) {
    return server.election_character(key);
}

std::optional<int64_t> GameServer::MayorElectionRelay::citizen_node(const std::string& id) {
    try {
        return server.stored_.stored_citizen_node(id);
    } catch (const std::exception& ex) {
        spdlog::warn("[Elections] the citizen node of {} could not be read: {}", id, ex.what());
        return std::nullopt;
    }
}

std::vector<std::string> GameServer::MayorElectionRelay::online_citizens(int64_t node) {
    std::vector<std::string> keys;
    for (const auto& connection : aoc::net::citizens_of_node(
             server.clients_, [&](const ClientState& cs) { return server.stored_.node_roles(cs.char_id); }, node))
        if (!connection.client->bot && connection.client->phase >= ClientState::CONNECTED)
            keys.push_back(connection.client_key);
    return keys;
}

std::optional<std::string> GameServer::MayorElectionRelay::client_of(const std::string& id) {
    const auto connection = server.node_mayor_relay_.connection_of(id);
    return connection ? std::optional<std::string>(connection->client_key) : std::nullopt;
}

bool GameServer::MayorElectionRelay::send_window(const std::string& key) { return server.send_election_window(key); }

bool GameServer::MayorElectionRelay::send_callout(const std::string& key, const std::string& text) {
    return server.citizenship_send_callout(key, text);
}

bool GameServer::MayorElectionRelay::appoint(int64_t node, const std::string& id, const std::string& name) {
    const auto* record = server.city_node_catalog().record(node);
    if (!record) return false;
    const auto answer = server.node_mayors_.appoint({id, name}, record);
    if (answer.ok) spdlog::info("[Elections] {}", answer.lines.front());
    return answer.ok;
}

bool GameServer::MayorElectionRelay::vacate(int64_t node, const std::string& why) { return server.node_mayors_.vacate(node, why).ok; }

std::vector<int64_t> GameServer::MayorElectionRelay::banned_mayor_nodes() { return server.election_banned_mayor_nodes(); }

std::string GameServer::MayorElectionRelay::node_name(int64_t node) { return server.city_node_catalog().label(node); }


/// Native mode, after the node levels are raised and loaded (start()): the rules, the service, the vacancy listener and the
/// rebuild. A file that cannot be read leaves the elections off with a warning; a store that cannot answer yet is tried
/// again from the tick.
void GameServer::mayor_elections_start() {
    const auto settings_path = aoc::util::resolve_runtime_directory("config") / "elections.json";
    aoc::elections::ElectionSettings settings;
    try {
        settings = aoc::elections::ElectionSettings::load(settings_path);
    } catch (const std::exception& ex) {
        spdlog::warn("[Elections] {} could not be read ({}); the elections are off", settings_path.string(), ex.what());
        return;
    }
    if (!settings.enabled) return spdlog::info("[Elections] off ({}: \"enabled\" is not true)", settings_path.string());
    // A private test server's whole cycle in minutes (docs/mayor-elections.md section 9). A stored row under a mayor keeps its
    // times until `!election <node> registration` moves it; one on an empty seat shrinks to these windows at the start.
    if (const auto seconds = aoc::config::dev_settings::uint("AOC_ELECTION_TEST_SECONDS")) {
        settings.test_cycle(seconds);
        spdlog::warn("[Elections] AOC_ELECTION_TEST_SECONDS={}: registration, voting and the term last {} s each and the "
                     "calendar is ignored; not for a live server", seconds, seconds);
    }
    try {
        mayor_election_rules_.emplace(
            aoc::elections::ElectionRules::load(config_.design_directory / "mayor-elections.json", settings));
    } catch (const std::exception& ex) {
        spdlog::warn("[Elections] design/mayor-elections.json could not be read ({}); the elections are off", ex.what());
        return;
    }
    mayor_elections_.emplace(*mayor_election_rules_, mayor_election_repository_, mayor_election_relay_);
    // One mayoral ballot per account (docs/mayor-elections.md section 4): the account's other characters are refused once
    // one of them has voted, unless AOC_MAYOR_BALLOT_PER_ACCOUNT=replace (a later ballot replaces the earlier, as before).
    const bool replace = aoc::config::dev_settings::choice("AOC_MAYOR_BALLOT_PER_ACCOUNT") == "replace";
    mayor_elections_->account_ballot(replace ? aoc::elections::MayorElections::AccountBallot::Replace
                                             : aoc::elections::MayorElections::AccountBallot::Refuse);
    spdlog::info("[Elections] one mayoral ballot per account: {}", replace
                     ? "a later character's ballot replaces the earlier one (AOC_MAYOR_BALLOT_PER_ACCOUNT=replace)"
                     : "the account's other characters are refused once one has voted");
    // A node that loses its mayor without gaining one (`!setmayor X off`, a mayor moved, a ban, a deleted mayor) calls an
    // unscheduled election (MayorElections::on_vacancy).
    node_mayors_.set_vacancy_listener([this](int64_t node) {
        if (mayor_elections_) mayor_elections_->on_vacancy(node);
    });
    // A character whose citizen node a committed row moved (a 778 renounce, `!setmayor` to another node or `off`):
    // its candidacy and ballot in the node it left go (MayorElections::citizenship_changed). The listener is GameServer::start's
    // (game_server.cpp), registered whether or not the elections are on; it reaches `mayor_elections_` through this.
    mayor_elections_->notification_timer(aoc::config::dev_settings::choice("AOC_ELECTION_TIMER") == "retail"
                                             ? aoc::elections::MayorElections::NotificationTimer::Retail
                                             : aoc::elections::MayorElections::NotificationTimer::TrueEnd);
    mayor_elections_->ballot_view(aoc::config::dev_settings::choice("AOC_ELECTION_BALLOTS") == "retail"
                                      ? aoc::elections::MayorElections::BallotView::Retail
                                      : aoc::elections::MayorElections::BallotView::Own);
    mayor_elections_->start();
    wire_mayor_renounce();
}


/// With the elections on, a mayor's 778 renounces like any citizen's (CitizenshipService::allow_mayor_renounce,
/// docs/mayor-elections.md section 4): the office went with the citizenship, so its connection is told the pair it holds
/// now, the node table's Mayor is cleared and an unscheduled election called (NodeMayorService::mayor_gone). Called by
/// whichever of the two services is built second.
void GameServer::wire_mayor_renounce() {
    if (!mayor_elections_ || !citizenship_service_) return;
    citizenship_service_->allow_mayor_renounce([this](const std::string& key, int64_t node) {
        node_mayors_.mayor_gone(node, citizenship_character_id(key));
    });
}


/// The character a connection plays, as the elections see it. The one-per-account key is the account
/// (ClientState::account); on the development account every tokenless client shares (AOC_AUTH=allow, docs/accounts.md),
/// whose connections carry "local" (net::kLocalAccount), it is the character (election_account_key), so a dev server's
/// test characters can each vote.
std::optional<aoc::elections::ElectionCharacter> GameServer::election_character(const std::string& key) {
    const auto state = character_states_.snapshot(key);
    auto* cs = clients_.find(key);
    if (!state || !cs || state->identity.id.empty()) return std::nullopt;
    aoc::elections::ElectionCharacter who;
    who.id = state->identity.id;
    who.name = state->identity.name;
    who.account = aoc::elections::election_account_key(cs->account, who.id);
    who.citizen = stored_.node_roles(who.id).citizen;
    return who;
}


/// A character by name, online or not, for the GM commands: its account read from the characters table and its citizen
/// node from the stored row. Nothing, with `out` refused, for no match or an ambiguous name.
std::optional<aoc::elections::ElectionCharacter> GameServer::election_character_named(const std::string& name,
                                                                          aoc::net::CommandAnswer& out) {
    const auto lookup = node_mayor_relay_.character_named(name);
    if (lookup.matches > 1) {
        out = aoc::net::CommandAnswer::refused("ambiguous", "More than one character is named \"" + name + "\"");
        return std::nullopt;
    }
    if (!lookup.found) {
        out = aoc::net::CommandAnswer::refused("not_found", "No character named \"" + name + "\"");
        return std::nullopt;
    }
    aoc::elections::ElectionCharacter who;
    who.id = lookup.found->id;
    who.name = lookup.found->name;
    try {
        const auto account = character_repository_.account_of(who.id).value_or("");
        who.account = aoc::elections::election_account_key(account, who.id);  // the table's 32-hex spelling
        who.citizen = stored_.stored_citizen_node(who.id);
    } catch (const std::exception& ex) {
        out = aoc::net::CommandAnswer::refused("failed", fmt::format("Could not read {}'s account or citizenship: {}", who.name, ex.what()));
        return std::nullopt;
    }
    return who;
}


/// What 862 answers a connection (game_server.cpp's dispatch): a mayor's own window or a citizen's dues window, with the
/// node's election filled in; nullopt for a character that is neither (its 862 stays unhandled).
std::optional<aoc::protocol::emit::EssentialCitizenshipWindowData> GameServer::citizenship_window_for(ClientState& cs,
                                                                                         const std::string& key) {
    const auto roles = stored_.node_roles(cs.char_id);
    const auto snapshot = character_states_.snapshot(key);
    // CitizenshipWindowCodec::own_mayor_window owns the mayor's decision (mayor == citizen != 0, the id-parse fallback).
    auto window = snapshot ? aoc::protocol::emit::CitizenshipWindowCodec::own_mayor_window(
                                 roles.mayor, roles.citizen, snapshot->identity.id, snapshot->identity.name)
                           : std::nullopt;
    // A citizen who is not a mayor: the dues window (citizenship.inl).
    if (!window) window = citizenship_window(key);
    if (window && mayor_elections_) mayor_elections_->fill(*window, roles.citizen, snapshot ? snapshot->identity.id : cs.char_id);
    return window;
}


/// The 209 pushed to a citizen when its node's election changes, and the answer of a 397 or a 763 (W2: retail answers a
/// vote with a 209 of its own beside the 862's).
bool GameServer::send_election_window(const std::string& key) {
    auto* cs = clients_.find(key);
    if (!cs) return false;
    const auto window = citizenship_window_for(*cs, key);
    return window && send_controller_rpc(*cs, cs->addr, key, aoc::protocol::emit::CitizenshipWindowCodec::kReplyField,
                                         aoc::protocol::emit::CitizenshipWindowCodec::encode(*window))
                         .has_value();
}


/// The nodes whose mayor's account is banned, in one statement through account.status_of (migration 88: the game role
/// may execute it, tools/db/roles.sql `v_server_account_optional`). A suspension is not a ban. Throws when the store
/// cannot answer -- told once, then quietly until it answers again.
std::vector<int64_t> GameServer::election_banned_mayor_nodes() {
    std::vector<int64_t> nodes;
    try {
        auto session = config_.require_database().session();
        const auto rows = session.exec(
            "select r.mayor_node from character_node_roles r join characters c on c.id = r.character_id"
            " where r.mayor_node <> 0 and account.status_of(c.account_id) = 'banned'");
        for (int row = 0; row < rows.rows(); ++row) nodes.push_back(static_cast<int64_t>(rows.identifier(row, 0)));
    } catch (const std::exception& ex) {
        if (!mayor_election_ban_check_failed_)
            spdlog::warn("[Elections] the mayors' accounts could not be read for a ban (does the game role have EXECUTE on "
                         "account.status_of, migration 88?): {}", ex.what());
        mayor_election_ban_check_failed_ = true;
        return {};
    }
    mayor_election_ban_check_failed_ = false;
    return nodes;
}


/// 397 / 763 from a client in native mode with the elections on.
void GameServer::handle_mayor_election_rpc(ClientState&, const std::string& key, uint32_t field, const uint8_t* data,
                               size_t bit_count, size_t pos) {
    using aoc::protocol::emit::MayorElectionRpcCodec;
    if (field == MayorElectionRpcCodec::kAddCandidate) {
        const bool ok = mayor_elections_->on_add_candidate(key);
        return spdlog::info("[Elections] {} registers as a candidate (397): {}", key, ok ? "registered" : "refused");
    }
    const auto guids = MayorElectionRpcCodec::read_ranked_vote(data, bit_count, pos);
    if (!guids) return spdlog::warn("[Elections] 763 from {} could not be read", key);
    const bool ok = mayor_elections_->on_ranked_vote(key, *guids);
    spdlog::info("[Elections] {} votes for {} candidate(s) (763): {}", key, guids->size(), ok ? "recorded" : "refused");
}
