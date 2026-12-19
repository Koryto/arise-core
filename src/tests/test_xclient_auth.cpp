// Which account an XClient lobby stream belongs to (AOC_AUTH; docs/accounts.md "The game token"; plan 4.2): the game token the
// client puts into the `auth_token` tag of its messages' system_data is resolved once, by the first SessionRequest OPEN, and
// binds the stream for its lifetime. require: no valid token (none, garbage, a revoked session, an expired, a replaced token,
// a database that cannot answer) is ICS_STATUS_CODE_ERROR_AUTHENTICATION_FAILED and the end of the stream; a message before the
// bind is the same. allow: the development account, one warning per stream. Two streams of two accounts share nothing: each
// ticket carries its own account. The emulated ics_auth service refuses the same way in require. No token appears in a log
// line or in an echoed system_data.
//
// Also: a bound stream is verified again before caller-sensitive requests (a session revoked after the bind: 220 and the stream ends);
// a per-address gate stands before every database read (a counting lookup shows how few get through); the resolver never answers with
// the development account; `--proxy` with AOC_AUTH=require is refused; a secret tag is redacted in any case. The checks that need no
// database (pure_checks) run even without AOC_DATABASE_URL.
//
// Needs the operator's database for the rest: set AOC_DATABASE_URL to run it (the lobby reads its character list during Session OPEN). It
// works in a database of its own (aoc::test::OwnDatabase, pg_test_schema.h). Every check throws rather than assert()s, so a
// failed one still leaves through OwnDatabase's destructor, which drops the database.
#include "features/accounts/data/session_token.h"
#include "features/accounts/net/game_token_resolver.h"
#include "features/accounts/storage/account_store.h"
#include "services/auth/auth_service.h"
#include "services/xclient/xclient_service.h"
#include "storage/postgres/schema.h"
#include "tests/pg_test_schema.h"

#include <spdlog/sinks/ostream_sink.h>

#include <chrono>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using aoc::accounts::GameTokenResolver;
using aoc::net::EntryTickets;
using aoc::storage::pg::Database;
using Wrapper = ics_common::MessageWrapper;

namespace {

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

constexpr const char* kWorld = "aoc-dev-minikube-minikube";   // the lobby's default world (a create must name an advertised one)

// ---- the lobby behind a real gRPC server ----

struct Rig {
    XClientServiceImpl service;
    std::unique_ptr<grpc::Server> server;
    std::unique_ptr<ics_xclient::XClientService::Stub> stub;
    Rig(Database& database, const GameTokenResolver* resolver, bool require) : service({}, database) {
        service.set_account_binding(resolver, require);
        grpc::ServerBuilder builder;
        int port = 0;
        builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &port);
        builder.RegisterService(&service);
        server = builder.BuildAndStart();
        check(server && port, "the lobby server did not start");
        stub = ics_xclient::XClientService::NewStub(
            grpc::CreateChannel("127.0.0.1:" + std::to_string(port), grpc::InsecureChannelCredentials()));
    }
    ~Rig() {
        server->Shutdown();
        server->Wait();
    }
};

// One stream. Every message carries the token (if any) in system_data.tags["auth_token"], as the retail client does.
struct Conv {
    grpc::ClientContext context;
    std::unique_ptr<grpc::ClientReaderWriter<Wrapper, Wrapper>> stream;
    bool finished = false;
    explicit Conv(Rig& rig) {
        context.set_deadline(std::chrono::system_clock::now() + std::chrono::seconds(60));
        stream = rig.stub->ProcessXClientMessage(&context);
    }
    ~Conv() {
        if (!finished) context.TryCancel();
    }
    void send(const std::string& type, const google::protobuf::Message& message, const std::string& token) {
        Wrapper w;
        w.set_message_type_name(type);
        w.set_message_data(message.SerializeAsString());
        auto* tags = w.mutable_system_data()->mutable_tags();
        (*tags)["client_id"] = "test-client";
        if (!token.empty()) (*tags)["auth_token"] = token;
        check(stream->Write(w), "write to the lobby stream failed");
    }
    void open(const std::string& token) {
        ics_common::SessionRequest request;
        request.set_request_type(ics_common::SESSION_REQUEST_TYPE_OPEN);
        (*request.mutable_tags())["client_device_id"] = "device";
        send("ics_common.SessionRequest", request, token);
    }
    Wrapper read() {
        Wrapper reply;
        check(stream->Read(&reply), "the lobby stream ended where a reply was expected");
        return reply;
    }
    grpc::Status finish() {
        stream->WritesDone();
        Wrapper rest;
        while (stream->Read(&rest)) {
        }
        finished = true;
        return stream->Finish();
    }
};

bool carries_no_token(const Wrapper& reply) {
    for (const auto& kv : reply.system_data().tags())
        if (kv.first.find("token") != std::string::npos) return false;
    return true;
}

// The stream is refused: one reply with status 220, no token echoed, and the stream ends UNAUTHENTICATED.
void expect_refused(Rig& rig, const std::string& what, const std::string& type, const google::protobuf::Message& message,
                    const std::string& token) {
    Conv conv(rig);
    conv.send(type, message, token);
    const auto reply = conv.read();
    check(reply.status_code() == ics_common::ICS_STATUS_CODE_ERROR_AUTHENTICATION_FAILED, what + ": status 220");
    check(carries_no_token(reply), what + ": no token echoed");
    if (type == "ics_common.SessionRequest") {
        ics_common::SessionReply session;
        check(reply.message_type_name() == "ics_common.SessionReply" && session.ParseFromString(reply.message_data()) &&
                  session.result_code() == ics_common::ICS_STATUS_CODE_ERROR_AUTHENTICATION_FAILED,
              what + ": a SessionReply that says 220");
    } else if (type.size() > 7 && type.compare(type.size() - 7, 7, "Request") == 0) {
        const auto expected = type.substr(0, type.size() - 7) + "Reply";
        check(reply.message_type_name() == expected, what + ": refusal type is " + expected + ", got " + reply.message_type_name());
    }
    Wrapper extra;
    check(!conv.stream->Read(&extra), what + ": nothing after the refusal");
    conv.finished = true;
    check(conv.stream->Finish().error_code() == grpc::StatusCode::UNAUTHENTICATED, what + ": UNAUTHENTICATED");
}

ics_xclient::GetWorldsRequest worlds_request() { return {}; }

// An OPEN that must be refused.
void expect_open_refused(Rig& rig, const std::string& what, const std::string& token) {
    ics_common::SessionRequest request;
    request.set_request_type(ics_common::SESSION_REQUEST_TYPE_OPEN);
    expect_refused(rig, what, "ics_common.SessionRequest", request, token);
}

void expect_bound_refused(Conv& conv, const std::string& what, const std::string& expected_reply_type = {}) {
    const auto reply = conv.read();
    check(reply.status_code() == ics_common::ICS_STATUS_CODE_ERROR_AUTHENTICATION_FAILED && carries_no_token(reply),
          what + ": status 220 with no echoed token");
    if (!expected_reply_type.empty())
        check(reply.message_type_name() == expected_reply_type,
              what + ": refusal type is " + expected_reply_type + ", got " + reply.message_type_name());
    Wrapper extra;
    check(!conv.stream->Read(&extra), what + ": no reply after the refusal");
    conv.finished = true;
    check(conv.stream->Finish().error_code() == grpc::StatusCode::UNAUTHENTICATED, what + ": UNAUTHENTICATED");
}

std::string create_character(Conv& conv, const std::string& name) {
    ics_xclient::CreateCharacterRequest request;
    request.set_character_name(name);
    request.set_world_id(kWorld);
    conv.send("ics_xclient.CreateCharacterRequest", request, "");
    const auto reply = conv.read();
    ics_xclient::CreateCharacterReply created;
    check(reply.status_code() == ics_common::ICS_STATUS_CODE_SUCCESS && created.ParseFromString(reply.message_data()) &&
              !created.character_id().empty(),
          "a character is created on a bound stream");
    return created.character_id();
}

void send_delete(Conv& conv, const std::string& character) {
    ics_xclient::DeleteCharacterRequest request;
    request.set_character_id(character);
    conv.send("ics_xclient.DeleteCharacterRequest", request, "");
}

void send_play(Conv& conv, const std::string& character_id) {
    ics_xclient::PlayRequest request;
    request.set_character_id(character_id);
    request.set_world_id(kWorld);
    conv.send("ics_xclient.PlayRequest", request, "");
}

// The three replies of a Play; the entry token of the last.
aoc::net::EntryTickets::Token play_token(Conv& conv) {
    conv.read();  // ACKNOWLEDGED
    conv.read();  // PlayRequestStatusReport
    const auto last = conv.read();
    ics_xclient::PlayReply granted;
    check(last.status_code() == ics_common::ICS_STATUS_CODE_SUCCESS && granted.ParseFromString(last.message_data()), "PlayReply");
    const auto token = aoc::net::parse_token(granted.game_connection_token());
    check(token.has_value(), "PlayReply carries a ticket token");
    return *token;
}

// ---- accounts and game tokens, through the same AccountStore the resolver uses ----

struct Launch {
    std::string account;  // uuid text
    std::string username;
    aoc::accounts::SessionToken session, access;
};

Launch open_launch(Database& database, aoc::accounts::AccountStore& store, const std::string& username) {
    Launch l;
    l.username = username;
    l.account = database.session().exec("select account.register($1, 'pwhash-marker', null, '203.0.113.7'::inet, 'open')", {username}).text(0, 0);
    l.session = aoc::accounts::mint_token();
    l.access = aoc::accounts::with_new_secret(l.session);
    check(store.open_session(l.account, "launcher", aoc::accounts::session_uuid(l.session),
                             aoc::accounts::secret_hash_bytea(l.session), aoc::accounts::secret_hash_bytea(l.access),
                             "203.0.113.7", "pwhash-marker") == aoc::accounts::OpenResult::Ok,
          "a launcher session opens");
    return l;
}

// A new game token for the session (replacing any earlier one), in its JWT shape.
std::string issue_game_token(aoc::accounts::AccountStore& store, const Launch& l, int ttl_seconds = 3600) {
    const auto game = aoc::accounts::with_new_secret(l.session);
    const auto who = store.issue_game_token(aoc::accounts::session_uuid(l.session), aoc::accounts::secret_hash_bytea(l.access),
                                            aoc::accounts::secret_hash_bytea(game), ttl_seconds);
    check(who.has_value(), "a game token is issued");
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    return aoc::accounts::make_game_token(game, l.username, aoc::accounts::canonical_account_id(l.account), now, now + ttl_seconds);
}

// ---- a captured log ----

struct LogCapture {
    std::ostringstream text;
    std::shared_ptr<spdlog::logger> previous = spdlog::default_logger();
    LogCapture() {
        auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(text);
        sink->set_pattern("%l|%v");
        auto logger = std::make_shared<spdlog::logger>("capture", sink);
        logger->set_level(spdlog::level::trace);
        spdlog::set_default_logger(logger);
        spdlog::set_level(spdlog::level::trace);
    }
    ~LogCapture() { spdlog::set_default_logger(previous); }
    size_t lines_with(const std::string& needle, const std::string& level_prefix = "") const {
        std::istringstream in(text.str());
        size_t n = 0;
        for (std::string line; std::getline(in, line);)
            if (line.rfind(level_prefix, 0) == 0 && line.find(needle) != std::string::npos) ++n;
        return n;
    }
};

// ---- the emulated ics_auth service ----

struct AuthRig {
    AuthServiceImpl service;
    std::unique_ptr<grpc::Server> server;
    std::unique_ptr<ics_auth::AuthService::Stub> stub;
    AuthRig(const GameTokenResolver* resolver, bool require) {
        service.set_account_binding(resolver, require);
        grpc::ServerBuilder builder;
        int port = 0;
        builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &port);
        builder.RegisterService(&service);
        server = builder.BuildAndStart();
        check(server && port, "the auth server did not start");
        stub = ics_auth::AuthService::NewStub(
            grpc::CreateChannel("127.0.0.1:" + std::to_string(port), grpc::InsecureChannelCredentials()));
    }
    ~AuthRig() {
        server->Shutdown();
        server->Wait();
    }
    template <class Reply, class Call>
    Reply call(Call&& rpc, const google::protobuf::Message& request) {
        grpc::ClientContext context;
        context.set_deadline(std::chrono::system_clock::now() + std::chrono::seconds(30));
        Reply reply;
        const auto status = rpc(*stub, &context, request, &reply);
        check(status.ok(), "the auth call itself succeeds (the refusal is the result code)");
        return reply;
    }
};

// A resolver for the stream tests: every test stream comes from 127.0.0.1, so the per-address gate must not be what they measure.
aoc::accounts::RateConfig no_limit() {
    aoc::accounts::RateConfig config;
    config.bind_per_ip_per_min = 1000000;
    config.bind_burst = 1000000;
    return config;
}

aoc::accounts::RateConfig tight(uint32_t burst) {
    aoc::accounts::RateConfig config;
    config.bind_per_ip_per_min = 1;   // no refill worth the name inside a test
    config.bind_burst = burst;
    return config;
}

// What needs no database: the Lookup seam stands in for it.
void pure_checks() {
    using aoc::accounts::Caller;
    // The world list the lobby advertises: the client-configured id, one world, and a name that tells it from a
    // developer's own "Local Server".
    {
        const auto worlds = make_default_worlds();
        check(worlds.size() == 1 && worlds[0].world_id == kWorld && worlds[0].available,
              "(p0) one world, under the id the client is configured with");
        check(worlds[0].world_display_name.find("Local") == std::string::npos &&
                  worlds[0].world_display_name.find("Project Arise") != std::string::npos,
              "(p0) and a name that is not 'Local Server'");
    }
    // A secret tag is redacted in any case (is_secret_tag).
    check(is_secret_tag("auth_token") && is_secret_tag("Auth_TOKEN") && is_secret_tag("RefreshToken") && !is_secret_tag("client_id"),
          "(p1) secret tags are recognised whatever their case");
    check(tag_for_log("Auth_TOKEN", "abcdef") == "<6 chars>" && tag_for_log("client_id", "x") == "x", "(p1) and logged by length only");

    // proxy + require is refused at startup, nothing else is.
    check(!aoc::accounts::auth_startup_error(true, true).empty() && aoc::accounts::auth_startup_error(true, false).empty() &&
              aoc::accounts::auth_startup_error(false, true).empty() && aoc::accounts::auth_startup_error(false, false).empty(),
          "(p2) --proxy with AOC_AUTH=require is refused, every other combination starts");
    check(aoc::accounts::is_loopback_host("127.0.0.1") && aoc::accounts::is_loopback_host("localhost") && aoc::accounts::is_loopback_host("::1") &&
              !aoc::accounts::is_loopback_host("203.0.113.10") && !aoc::accounts::is_loopback_host("0.0.0.0") && !aoc::accounts::is_loopback_host(""),
          "(p2) loopback is 127.x, localhost and ::1");

    // The host of a gRPC peer string.
    check(aoc::accounts::peer_host("ipv4:192.0.2.1:5555") == "192.0.2.1" && aoc::accounts::peer_host("ipv6:[2001:db8::1]:5") == "2001:db8::1" &&
              aoc::accounts::peer_host("ipv6:%5B::1%5D:443") == "::1" && aoc::accounts::peer_host("unix:/run/x") == "unix:/run/x",
          "(p3) peer_host");

    const auto session = aoc::accounts::mint_token();
    const auto game = aoc::accounts::with_new_secret(session);
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const std::string account_hex = "0123456789abcdef0123456789abcdef";
    const std::string token = aoc::accounts::make_game_token(game, "Pure_User", account_hex, now, now + 3600);

    // The development account is never the answer, whatever the lookup says.
    {
        const GameTokenResolver dev_row([&](const std::string& sid, const std::string&) -> std::optional<Caller> {
            return Caller{std::string(aoc::accounts::kDevAccountId), "emu_player", sid};
        });
        const GameTokenResolver dashed([&](const std::string& sid, const std::string&) -> std::optional<Caller> {
            return Caller{"00000000-0000-0000-0000-000000000001", "emu_player", sid};
        });
        check(!dev_row.resolve(token) && !dashed.resolve(token), "(p4) a session row of the development account resolves to nothing");
    }

    // The gate: no database read (here: no lookup) past the allowance of one peer address.
    {
        int lookups = 0;
        const GameTokenResolver limited([&](const std::string& sid, const std::string&) -> std::optional<Caller> {
            ++lookups;
            return Caller{account_hex, "Pure_User", sid};
        }, tight(3));
        int admitted = 0;
        for (int i = 0; i < 20; ++i) admitted += limited.resolve(token, "ipv4:192.0.2.1:1000").has_value();
        check(admitted == lookups && lookups >= 3 && lookups <= 4, "(p5) one peer address gets its burst of lookups and no more (20 attempts, " + std::to_string(lookups) + " lookups)");
        const int after_burst = lookups;
        check(!limited.resolve(token, "ipv4:192.0.2.1:2222") && lookups == after_burst, "(p5) the port is not part of the key, and a refusal costs no lookup");
        check(limited.resolve(token, "ipv4:192.0.2.2:1000") && limited.resolve(token, "ipv6:[2001:db8::1]:1000") && lookups == after_burst + 2,
              "(p5) another address has its own allowance");
        for (int i = 0; i < 10; ++i) check(limited.resolve(token).has_value(), "(p5) a call without a peer is not limited");
        // A token that does not parse costs no allowance and no lookup.
        const int before_garbage = lookups;
        for (int i = 0; i < 50; ++i) check(!limited.resolve("garbage", "ipv4:192.0.2.9:1"), "(p5) garbage is refused");
        check(lookups == before_garbage && limited.resolve(token, "ipv4:192.0.2.9:1"), "(p5) and spends none of the address's allowance");
    }
    std::cout << "  [ok] (p) secret tags, the startup rule, peer_host, the development account, the bind gate: no database needed\n";
}

}  // namespace

int main() {
    try {
        pure_checks();
    } catch (const std::exception& error) {
        std::cout << "test_xclient_auth: FAILED: " << error.what() << "\n";
        return 1;
    }
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_xclient_auth: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_xclient_auth");
        Database database(owned.url());
        aoc::storage::pg::apply_schema(database);
        aoc::accounts::AccountStore store(database);
        const GameTokenResolver resolver(database, no_limit());

        const auto alice = open_launch(database, store, "Alice_Auth");
        const auto bob = open_launch(database, store, "Bob_Auth");
        const std::string alice_hex = aoc::accounts::canonical_account_id(alice.account);
        const std::string bob_hex = aoc::accounts::canonical_account_id(bob.account);
        check(alice_hex.size() == 32 && alice_hex != bob_hex, "two accounts, 32 hex digits each");
        const std::string alice_token = issue_game_token(store, alice);
        const std::string bob_token = issue_game_token(store, bob);

        // ---- (a) the resolver ----
        {
            const auto who = resolver.resolve(alice_token);
            check(who && who->account_id == alice_hex && who->username == "Alice_Auth" &&
                      who->session_id == aoc::accounts::session_uuid(alice.session),
                  "(a) a valid token resolves to its account, its name and its session");
            check(!resolver.resolve("") && !resolver.resolve("garbage") && !resolver.resolve(alice_token.substr(0, 60)),
                  "(a) nothing, garbage and a token cut short resolve to nothing (the signature is not checked, the row is)");
            const GameTokenResolver failing([](const std::string&, const std::string&) -> std::optional<aoc::accounts::Caller> {
                throw aoc::storage::pg::DatabaseError("the database went away", "08006");
            });
            check(!failing.resolve(alice_token), "(a) a database that cannot answer is a refusal, not a pass");
            std::cout << "  [ok] (a) the resolver\n";
        }

        // ---- (b) require ----
        {
            Rig rig(database, &resolver, true);
            expect_open_refused(rig, "(b) no token", "");
            expect_open_refused(rig, "(b) garbage token", "garbage");
            // A well-formed JWT whose session does not exist.
            const auto stranger = aoc::accounts::mint_token();
            const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
            expect_open_refused(rig, "(b) an unknown session", aoc::accounts::make_game_token(stranger, "Nobody", "0123456789abcdef0123456789abcdef", now, now + 3600));
            // The session's other secrets are not game tokens: the access token wrapped as one.
            expect_open_refused(rig, "(b) the access token as a game token", aoc::accounts::make_game_token(alice.access, "Alice_Auth", alice_hex, now, now + 3600));
            // A message before the bind is 220, even with a valid token; so is a session CLOSE.
            expect_refused(rig, "(b) a non-session message first", "ics_xclient.GetWorldsRequest", worlds_request(), alice_token);
            {
                ics_common::SessionRequest close;
                close.set_request_type(ics_common::SESSION_REQUEST_TYPE_CLOSE);
                expect_refused(rig, "(b) a CLOSE first", "ics_common.SessionRequest", close, "");
            }
            std::cout << "  [ok] (b) require: no token, garbage, an unknown session, the access token, a message before the bind\n";
        }

        // ---- (c) require: a token that stopped being good ----
        {
            Rig rig(database, &resolver, true);
            const auto carol = open_launch(database, store, "Carol_Auth");
            const auto first = issue_game_token(store, carol);
            {
                Conv conv(rig);
                conv.open(first);
                check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS, "(c) the first token binds");
                check(conv.finish().ok(), "(c) and the stream ends cleanly");
            }
            const auto second = issue_game_token(store, carol);
            expect_open_refused(rig, "(c) a replaced token", first);
            {
                Conv conv(rig);
                conv.open(second);
                check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS, "(c) the replacing token binds");
                conv.finish();
            }
            database.session().exec("update account.sessions set game_expires_at = now() - interval '1 second' where id = $1::uuid",
                                    {aoc::accounts::session_uuid(carol.session)});
            expect_open_refused(rig, "(c) an expired token", second);
            const auto third = issue_game_token(store, carol);
            check(store.revoke_session(aoc::accounts::session_uuid(carol.session), "test"), "(c) the session is revoked");
            expect_open_refused(rig, "(c) a token of a revoked session", third);
            const GameTokenResolver failing([](const std::string&, const std::string&) -> std::optional<aoc::accounts::Caller> {
                throw aoc::storage::pg::DatabaseError("the database went away", "08006");
            });
            Rig broken(database, &failing, true);
            expect_open_refused(broken, "(c) a database that cannot answer", alice_token);
            Rig unconfigured(database, nullptr, true);
            expect_open_refused(unconfigured, "(c) require without a resolver", alice_token);
            std::cout << "  [ok] (c) require: replaced, expired, revoked, a failing database, no resolver: 220 and UNAUTHENTICATED\n";
        }

        // ---- (d) require: a valid token binds, and two streams share nothing ----
        {
            Rig rig(database, &resolver, true);
            Conv a(rig), b(rig);
            a.open(alice_token);
            b.open(bob_token);
            const auto opened_a = a.read(), opened_b = b.read();
            check(opened_a.status_code() == ics_common::ICS_STATUS_CODE_SUCCESS && opened_b.status_code() == ics_common::ICS_STATUS_CODE_SUCCESS,
                  "(d) both streams bind");
            check(carries_no_token(opened_a) && carries_no_token(opened_b), "(d) the echoed system_data drops the token");
            check(opened_a.system_data().tags().at("server_session_id") != opened_b.system_data().tags().at("server_session_id"),
                  "(d) each stream has its own server_session_id");
            const auto character_a = create_character(a, "AliceBard");
            const auto character_b = create_character(b, "BobBard");
            // Both Plays in flight at once, each on its own stream.
            send_play(a, character_a);
            send_play(b, character_b);
            const auto ticket_a = play_token(a), ticket_b = play_token(b);
            auto& tickets = rig.service.entry_tickets();
            check(tickets.challenge(ticket_a, character_a, alice_hex) == EntryTickets::Check::Ok, "(d) Alice's ticket names Alice");
            check(tickets.challenge(ticket_b, character_b, bob_hex) == EntryTickets::Check::Ok, "(d) Bob's ticket names Bob");
            check(tickets.challenge(ticket_a, character_a, bob_hex) == EntryTickets::Check::WrongAccount, "(d) Alice's ticket is not Bob's");
            check(tickets.challenge(ticket_b, character_b, alice_hex) == EntryTickets::Check::WrongAccount, "(d) Bob's ticket is not Alice's");
            check(tickets.challenge(ticket_a, character_a, aoc::net::kLocalAccount) == EntryTickets::Check::WrongAccount,
                  "(d) a real account's ticket is not the local account's");
            // AuthRefresh echoes the tokens and rotates nothing.
            ics_xclient::AuthRefreshRequest refresh;
            refresh.set_auth_token(alice_token);
            refresh.set_refresh_token("launcher-managed");
            a.send("ics_xclient.AuthRefreshRequest", refresh, alice_token);
            const auto refreshed = a.read();
            ics_xclient::AuthRefreshReply echoed;
            check(echoed.ParseFromString(refreshed.message_data()) && echoed.auth_token() == alice_token && echoed.refresh_token() == "launcher-managed" &&
                      carries_no_token(refreshed),
                  "(d) AuthRefresh echoes the request's tokens, and the system_data none");
            check(a.finish().ok() && b.finish().ok(), "(d) both streams end cleanly");
            std::cout << "  [ok] (d) require: a valid token binds; two accounts' streams do not share state; AuthRefresh echoes\n";
        }

        // ---- (e) allow ----
        {
            const LogCapture log;
            Rig rig(database, &resolver, false);
            {
                Conv conv(rig);   // no token at all: the development account, and the first message need not be an OPEN
                conv.open("");
                check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS, "(e) allow: no token opens");
                const auto character = create_character(conv, "DevBard");
                send_play(conv, character);
                const auto ticket = play_token(conv);
                check(rig.service.entry_tickets().challenge(ticket, character, aoc::net::kLocalAccount) == EntryTickets::Check::Ok,
                      "(e) allow: the development account's ticket is the local account's, as the handshake expects");
                conv.send("ics_xclient.GetWorldsRequest", worlds_request(), "");
                check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS, "(e) allow: the stream goes on");
                check(conv.finish().ok(), "(e) allow: and ends cleanly");
            }
            check(log.lines_with("development account", "warning|") == 1, "(e) allow: one warning for the stream, however many messages");
            {
                Conv conv(rig);   // a garbage token is no token
                conv.open("garbage");
                check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS, "(e) allow: a garbage token opens as the development account");
                conv.finish();
            }
            check(log.lines_with("development account", "warning|") == 2, "(e) allow: one warning per stream");
            {
                Conv conv(rig);   // a valid token binds its account even in allow
                conv.open(alice_token);
                check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS, "(e) allow: a valid token opens");
                const auto character = create_character(conv, "AliceDev");
                send_play(conv, character);
                const auto ticket = play_token(conv);
                check(rig.service.entry_tickets().challenge(ticket, character, alice_hex) == EntryTickets::Check::Ok,
                      "(e) allow: a valid token binds its own account");
                conv.finish();
            }
            check(log.lines_with("development account", "warning|") == 2, "(e) allow: a valid token warns of nothing");
            std::cout << "  [ok] (e) allow: the development account with one warning per stream; a valid token still binds its account\n";
        }

        // ---- (f) no token in any log line, in a whole exchange ----
        {
            const std::string secret_part = alice_token.substr(alice_token.find('.') + 1);   // payload.signature
            const std::string payload = secret_part.substr(0, secret_part.find('.'));
            const std::string signature = secret_part.substr(secret_part.find('.') + 1);
            const std::string refresh_secret = "refresh-secret-for-the-log-test";
            std::string captured;
            {
                const LogCapture log;
                {
                    Rig rig(database, &resolver, true);
                    Conv conv(rig);
                    conv.open(alice_token);
                    check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS, "(f) bound");
                    ics_xclient::AuthRefreshRequest refresh;
                    refresh.set_auth_token(alice_token);
                    refresh.set_refresh_token(refresh_secret);
                    conv.send("ics_xclient.AuthRefreshRequest", refresh, alice_token);
                    conv.read();
                    conv.send("ics_xclient.GetWorldsRequest", worlds_request(), alice_token);
                    conv.read();
                    const auto character = create_character(conv, "LogBard");
                    send_play(conv, character);
                    play_token(conv);
                    conv.finish();
                    expect_open_refused(rig, "(f) a refused stream", alice_token.substr(0, 40));
                }
                captured = log.text.str();
                check(log.lines_with("<") > 0 && captured.find("auth_token:<" + std::to_string(alice_token.size()) + " chars>") != std::string::npos,
                      "(f) the exchange was logged, with the token by its length");
            }
            check(captured.find(alice_token) == std::string::npos && captured.find(payload) == std::string::npos &&
                      captured.find(signature) == std::string::npos && captured.find(refresh_secret) == std::string::npos,
                  "(f) no token, and no part of one, appears in any log line");
            std::cout << "  [ok] (f) a full exchange logs no token\n";
        }

        // ---- (g) the emulated ics_auth service ----
        {
            const auto begin_rpc = [](ics_auth::AuthService::Stub& stub, grpc::ClientContext* c, const google::protobuf::Message& m, ics_auth::UnaryAuthBeginReply* r) {
                return stub.ProcessUnaryAuthBeginRequest(c, static_cast<const ics_auth::UnaryAuthBeginRequest&>(m), r);
            };
            const auto steam = [](ics_auth::AuthService::Stub& stub, grpc::ClientContext* c, const google::protobuf::Message& m, ics_auth::UnaryAuthBeginSteamReply* r) {
                return stub.ProcessUnaryAuthBeginSteamRequest(c, static_cast<const ics_auth::UnaryAuthBeginSteamRequest&>(m), r);
            };
            const auto refresh = [](ics_auth::AuthService::Stub& stub, grpc::ClientContext* c, const google::protobuf::Message& m, ics_auth::UnaryAuthRefreshReply* r) {
                return stub.ProcessUnaryAuthRefreshRequest(c, static_cast<const ics_auth::UnaryAuthRefreshRequest&>(m), r);
            };
            constexpr auto kRefused = ics_auth::AUTH_RESULT_CODE_ERROR_AUTHENTICATION_FAILED;
            {
                AuthRig rig(&resolver, true);
                ics_auth::UnaryAuthBeginRequest begin_request;
                begin_request.set_username("anyone");
                check(rig.call<ics_auth::UnaryAuthBeginReply>(begin_rpc, begin_request).result_code() == kRefused, "(g) require: begin without a token");
                (*begin_request.mutable_system_data()->mutable_tags())["auth_token"] = "garbage";
                check(rig.call<ics_auth::UnaryAuthBeginReply>(begin_rpc, begin_request).result_code() == kRefused, "(g) require: begin with a garbage token");
                (*begin_request.mutable_system_data()->mutable_tags())["auth_token"] = alice_token;
                const auto granted = rig.call<ics_auth::UnaryAuthBeginReply>(begin_rpc, begin_request);
                check(granted.result_code() == ics_auth::AUTH_RESULT_CODE_SUCCESS && !granted.auth_token().empty(), "(g) require: begin with a valid token");
                ics_auth::UnaryAuthBeginSteamRequest steam_request;
                steam_request.set_steam_ticket("ticket");
                check(rig.call<ics_auth::UnaryAuthBeginSteamReply>(steam, steam_request).result_code() == kRefused, "(g) require: steam without a token");
                ics_auth::UnaryAuthRefreshRequest refresh_request;
                refresh_request.set_auth_token("garbage");
                check(rig.call<ics_auth::UnaryAuthRefreshReply>(refresh, refresh_request).result_code() == kRefused, "(g) require: refresh with a garbage token");
                refresh_request.set_auth_token(alice_token);
                refresh_request.set_refresh_token("launcher-managed");
                const auto refreshed = rig.call<ics_auth::UnaryAuthRefreshReply>(refresh, refresh_request);
                check(refreshed.result_code() == ics_auth::AUTH_RESULT_CODE_SUCCESS && refreshed.auth_token() == alice_token &&
                          refreshed.refresh_token() == "launcher-managed",
                      "(g) require: refresh with a valid token echoes it");
                // The stream.
                {
                    grpc::ClientContext context;
                    context.set_deadline(std::chrono::system_clock::now() + std::chrono::seconds(30));
                    auto stream = rig.stub->ProcessAuthMessage(&context);
                    Wrapper open;
                    open.set_message_type_name("ics_common.SessionRequest");
                    ics_common::SessionRequest request;
                    request.set_request_type(ics_common::SESSION_REQUEST_TYPE_OPEN);
                    open.set_message_data(request.SerializeAsString());
                    check(stream->Write(open), "(g) write");
                    Wrapper reply;
                    check(stream->Read(&reply) && reply.status_code() == ics_common::ICS_STATUS_CODE_ERROR_AUTHENTICATION_FAILED,
                          "(g) require: the auth stream without a token is 220");
                    check(!stream->Read(&reply) && stream->Finish().error_code() == grpc::StatusCode::UNAUTHENTICATED, "(g) and ends UNAUTHENTICATED");
                }
                {
                    grpc::ClientContext context;
                    context.set_deadline(std::chrono::system_clock::now() + std::chrono::seconds(30));
                    auto stream = rig.stub->ProcessAuthMessage(&context);
                    Wrapper open;
                    open.set_message_type_name("ics_common.SessionRequest");
                    (*open.mutable_system_data()->mutable_tags())["auth_token"] = alice_token;
                    ics_common::SessionRequest request;
                    request.set_request_type(ics_common::SESSION_REQUEST_TYPE_OPEN);
                    open.set_message_data(request.SerializeAsString());
                    check(stream->Write(open), "(g) write");
                    Wrapper reply;
                    check(stream->Read(&reply) && reply.status_code() == ics_common::ICS_STATUS_CODE_SUCCESS, "(g) require: the auth stream with a valid token");
                    stream->WritesDone();
                    check(!stream->Read(&reply) && stream->Finish().ok(), "(g) and ends cleanly");
                }
            }
            {
                AuthRig rig(&resolver, false);   // allow: as before
                ics_auth::UnaryAuthBeginRequest begin_request;
                begin_request.set_username("anyone");
                check(rig.call<ics_auth::UnaryAuthBeginReply>(begin_rpc, begin_request).result_code() == ics_auth::AUTH_RESULT_CODE_SUCCESS,
                      "(g) allow: begin without a token succeeds, as before");
            }
            std::cout << "  [ok] (g) the ics_auth emulation refuses without a valid token in require and is unchanged in allow\n";
        }

        // ---- (h) a bound stream is checked again at Play ----
        {
            Rig rig(database, &resolver, true);
            const auto dora = open_launch(database, store, "Dora_Auth");
            const auto token = issue_game_token(store, dora);
            Conv conv(rig);
            conv.open(token);
            check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS, "(h) the stream binds");
            const auto character = create_character(conv, "DoraBard");
            send_play(conv, character);
            play_token(conv);   // the session is still good: the re-check passes
            check(rig.service.entry_tickets().size() == 1, "(h) a Play of a good session issues its ticket");
            check(store.revoke_session(aoc::accounts::session_uuid(dora.session), "test"), "(h) the session is revoked after the bind");
            conv.send("ics_common.KeepAliveMessage", ics_common::KeepAliveMessage{}, "");
            check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS, "(h) keepalive does not spend a lookup");
            send_play(conv, character);
            const auto refused = conv.read();
            check(refused.status_code() == ics_common::ICS_STATUS_CODE_ERROR_AUTHENTICATION_FAILED &&
                      refused.message_type_name() == "ics_xclient.PlayReply" && carries_no_token(refused),
                  "(h) the next Play after the revoke is 220 with PlayReply");
            Wrapper extra;
            check(!conv.stream->Read(&extra), "(h) and the stream ends");
            conv.finished = true;
            check(conv.stream->Finish().error_code() == grpc::StatusCode::UNAUTHENTICATED, "(h) UNAUTHENTICATED");
            check(rig.service.entry_tickets().size() == 1, "(h) no second ticket was issued");
            std::cout << "  [ok] (h) revoke after bind: the next Play is 220 and ends the stream\n";
        }

        // ---- (i) the gate before the database, over real streams and the ics_auth calls ----
        {
            int lookups = 0;
            const auto lookup = [&](const std::string&, const std::string&) -> std::optional<aoc::accounts::Caller> {
                ++lookups;
                return aoc::accounts::Caller{alice_hex, "Alice_Auth", aoc::accounts::session_uuid(alice.session)};
            };
            const GameTokenResolver limited(lookup, tight(3));
            Rig rig(database, &limited, true);
            for (int i = 0; i < 3; ++i) {
                Conv conv(rig);
                conv.open(alice_token);
                check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS, "(i) a bind inside the allowance");
                conv.finish();
            }
            for (int i = 0; i < 5; ++i) expect_open_refused(rig, "(i) a bind over the allowance", alice_token);
            check(lookups >= 3 && lookups <= 4, "(i) five more attempts reached no lookup (" + std::to_string(lookups) + " lookups in all)");
            // allow mode: over the allowance a token is no token: the development account, still without a lookup.
            const int before_allow = lookups;
            {
                Rig allow(database, &limited, false);
                Conv conv(allow);
                conv.open(alice_token);
                check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS && lookups == before_allow, "(i) allow: over the allowance, the development account, no lookup");
                conv.finish();
            }
            int auth_lookups = 0;
            const GameTokenResolver auth_limited([&](const std::string&, const std::string&) -> std::optional<aoc::accounts::Caller> {
                ++auth_lookups;
                return aoc::accounts::Caller{alice_hex, "Alice_Auth", aoc::accounts::session_uuid(alice.session)};
            }, tight(2));
            AuthRig auth(&auth_limited, true);
            const auto begin_rpc = [](ics_auth::AuthService::Stub& stub, grpc::ClientContext* c, const google::protobuf::Message& m, ics_auth::UnaryAuthBeginReply* r) {
                return stub.ProcessUnaryAuthBeginRequest(c, static_cast<const ics_auth::UnaryAuthBeginRequest&>(m), r);
            };
            ics_auth::UnaryAuthBeginRequest begin_request;
            begin_request.set_username("anyone");
            (*begin_request.mutable_system_data()->mutable_tags())["auth_token"] = alice_token;
            int granted = 0;
            for (int i = 0; i < 6; ++i)
                granted += auth.call<ics_auth::UnaryAuthBeginReply>(begin_rpc, begin_request).result_code() == ics_auth::AUTH_RESULT_CODE_SUCCESS;
            check(granted == auth_lookups && auth_lookups >= 2 && auth_lookups <= 3, "(i) the ics_auth calls pass the same gate (" + std::to_string(auth_lookups) + " lookups for 6 calls)");
            std::cout << "  [ok] (i) the gate: streams and ics_auth calls over the allowance are refused like a bad token, with no lookup\n";
        }

        // ---- (j) AUTH-01: revoke after OPEN, then Create/Delete without Play ----
        {
            using Invalidate = std::function<void(const Launch&)>;
            const std::vector<std::pair<std::string, Invalidate>> invalidations = {
                {"logout", [&](const Launch& l) {
                    check(store.revoke_session(aoc::accounts::session_uuid(l.session), "logout"), "(j) logout");
                }},
                {"revoke-all", [&](const Launch& l) {
                    check(store.revoke_all(l.account, std::nullopt, "test") == 1, "(j) revoke all sessions");
                }},
                {"password reset", [&](const Launch& l) {
                    const auto email = l.username + "@example.com";
                    const auto reset = "reset-" + l.username;
                    database.session().exec("update account.accounts set email = $2, email_verified_at = now() where id = $1::uuid",
                                            {l.account, email});
                    store.password_reset_request(email, reset);
                    check(database.session().exec("select account.password_reset_confirm(sha256(convert_to($1, 'UTF8')), 'new-pwhash-marker')",
                                                  {reset}).text(0, 0) == "ok", "(j) password reset confirms");
                }},
                {"ban", [&](const Launch& l) {
                    database.session().exec("select account.set_status($1::uuid, 'banned', null, 'test', 'test')", {l.account});
                }},
                {"suspension", [&](const Launch& l) {
                    database.session().exec("select account.set_status($1::uuid, 'suspended', now() + interval '1 hour', 'test', 'test')", {l.account});
                }},
                {"token replacement", [&](const Launch& l) { (void)issue_game_token(store, l); }},
                {"token expiry", [&](const Launch& l) {
                    database.session().exec("update account.sessions set game_expires_at = now() - interval '1 second' where id = $1::uuid",
                                            {aoc::accounts::session_uuid(l.session)});
                }},
            };
            aoc::storage::pg::CharacterStore characters(database);
            int serial = 0;
            for (const bool require : {true, false}) {
                Rig rig(database, &resolver, require);
                std::atomic<int> deleting{0}, deleted{0};
                rig.service.set_character_deleting_hook([&](const std::string&) {
                    ++deleting;
                    return [&] { ++deleted; };
                });
                for (const auto& [reason, invalidate] : invalidations) {
                    for (const bool erase : {true, false}) {
                        const auto suffix = std::to_string(++serial);
                        const auto launch = open_launch(database, store, "AuditLobby" + suffix);
                        const auto account = aoc::accounts::canonical_account_id(launch.account);
                        const auto token = issue_game_token(store, launch);
                        Conv conv(rig);
                        conv.open(token);
                        check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS, "(j) valid OPEN");
                        const auto victim = create_character(conv, "AuditVictim" + suffix);
                        const auto removable = create_character(conv, "AuditRemove" + suffix);
                        send_delete(conv, removable);
                        check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS && !characters.owned(removable, account),
                              "(j) a valid bound caller can delete");
                        const auto deleting_before = deleting.load(), deleted_before = deleted.load();
                        const auto dev_count = characters.list_for(std::string(aoc::accounts::kDevAccountId)).size();
                        invalidate(launch);
                        check(!resolver.resolve(token), "(j) backing authority is invalid: " + reason);
                        if (erase) send_delete(conv, victim);
                        else {
                            ics_xclient::CreateCharacterRequest request;
                            request.set_character_name("AuditNew" + suffix);
                            request.set_world_id(kWorld);
                            conv.send("ics_xclient.CreateCharacterRequest", request, token);
                        }
                        const auto what = "(j) " + reason + (require ? " require " : " allow ") + (erase ? "Delete" : "Create");
                        expect_bound_refused(conv, what, erase ? "ics_xclient.DeleteCharacterReply" : "ics_xclient.CreateCharacterReply");
                        check(characters.owned(victim, account).has_value() && characters.list_for(account).size() == 1,
                              what + ": account rows unchanged");
                        check(characters.list_for(std::string(aoc::accounts::kDevAccountId)).size() == dev_count,
                              what + ": no development-account fallback");
                        check(deleting.load() == deleting_before && deleted.load() == deleted_before,
                              what + ": deletion hooks were not called");
                    }
                }
            }
            std::cout << "  [ok] (j) revoked Create/Delete: 28 streams refuse before rows or hooks, in require and allow\n";
        }

        // ---- (k) name entry and public traffic leave the bind/recheck budget alone ----
        {
            std::atomic<int> lookups{0};
            const GameTokenResolver limited([&](const std::string& sid, const std::string&) -> std::optional<aoc::accounts::Caller> {
                ++lookups;
                return aoc::accounts::Caller{alice_hex, "Alice_Auth", sid};
            }, tight(3));
            Rig rig(database, &limited, true);
            Conv conv(rig);
            conv.open(alice_token);
            check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS && lookups == 1,
                  "(k) OPEN spends one lookup, without a duplicate recheck");
            for (int i = 0; i < 30; ++i) {
                ics_xclient::CheckCharacterNameRequest request;
                request.set_character_name("NameCheckBard");
                request.set_world_id(kWorld);
                conv.send("ics_xclient.CheckCharacterNameRequest", request, alice_token);
                check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS, "(k) repeated name check");
            }
            for (const auto* type : {"ics_common.KeepAliveMessage", "ics_xclient.CheckGameVersionRequest", "unknown.Request"}) {
                conv.send(type, ics_common::KeepAliveMessage{}, alice_token);
                check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS, "(k) public or unknown request");
            }
            check(lookups == 1, "(k) public and unknown requests spend no authentication lookups");
            const auto character = create_character(conv, "BudgetBard");
            check(lookups == 2, "(k) Create rechecks once after name entry");
            send_delete(conv, character);
            check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS && lookups == 3,
                  "(k) valid Delete uses the remaining lookup");
            check(conv.finish().ok(), "(k) valid stream ends cleanly");
            std::cout << "  [ok] (k) repeated name entry/public messages preserve the lookup budget; valid Create/Delete still work\n";
        }
        // ---- (l) AUTH-02: a successful authority read cannot issue across a consumed revocation ----
        {
            aoc::net::EntryTickets* tickets = nullptr;
            std::atomic<bool> revoke_during_lookup{false};
            const GameTokenResolver racing([&](const std::string& sid, const std::string&) -> std::optional<aoc::accounts::Caller> {
                if (revoke_during_lookup) tickets->revoke_session(sid);
                return aoc::accounts::Caller{alice_hex, "Alice_Auth", sid};
            }, no_limit());
            Rig rig(database, &racing, true);
            tickets = &rig.service.entry_tickets();
            Conv conv(rig);
            conv.open(alice_token);
            check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS, "(l) valid OPEN");
            const auto character = create_character(conv, "RevokedTicketBard");
            revoke_during_lookup = true;
            send_play(conv, character);
            check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_ERROR_REQUEST_FAILED && tickets->size() == 0,
                  "(l) a positive authority read delayed across revocation issues no ticket");
            revoke_during_lookup = false;
            send_play(conv, character);
            play_token(conv);
            check(tickets->size() == 1, "(l) a fresh authority check after the event can issue normally");
            check(conv.finish().ok(), "(l) the retryable refusal keeps the lobby stream usable");
        }
        // ---- (m) #1401: bound-stream lobby clicks never hit bind_burst; revocations still fail with *Reply ----
        {
            std::atomic<int> lookups{0};
            std::atomic<bool> active{true};
            const GameTokenResolver limited([&](const std::string& sid, const std::string&) -> std::optional<aoc::accounts::Caller> {
                ++lookups;
                if (!active.load()) return std::nullopt;
                return aoc::accounts::Caller{alice_hex, "Alice_Auth", sid};
            }, tight(2));
            Rig rig(database, &limited, true);
            Conv conv(rig);
            conv.open(alice_token);
            check(conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS && lookups == 1,
                  "(m) initial bind succeeds with bind_burst=2");
            const auto character = create_character(conv, "SelectClickBard");
            check(lookups == 2, "(m) CreateCharacter rechecks authority");
            for (int i = 0; i < 15; ++i) {
                ics_xclient::SelectCharacterRequest select;
                select.set_character_id(character);
                conv.send("ics_xclient.SelectCharacterRequest", select, alice_token);
                const auto reply = conv.read();
                check(reply.status_code() == ics_common::ICS_STATUS_CODE_SUCCESS &&
                          reply.message_type_name() == "ics_xclient.SelectCharacterReply",
                      "(m) repeated SelectCharacter clicks on a bound stream succeed past bind_burst");
            }
            {
                ics_xclient::GetCharactersRequest chars;
                chars.set_world_id(kWorld);
                conv.send("ics_xclient.GetCharactersRequest", chars, alice_token);
                const auto reply = conv.read();
                check(reply.status_code() == ics_common::ICS_STATUS_CODE_SUCCESS &&
                          reply.message_type_name() == "ics_xclient.GetCharactersReply",
                      "(m) GetCharacters on a bound stream succeeds past bind_burst");
            }
            check(lookups == 18, "(m) every caller-sensitive request still checked authority against the store");
            active = false;
            ics_xclient::SelectCharacterRequest revoked_select;
            revoked_select.set_character_id(character);
            conv.send("ics_xclient.SelectCharacterRequest", revoked_select, alice_token);
            expect_bound_refused(conv, "(m) revoked SelectCharacter", "ics_xclient.SelectCharacterReply");
            // Also verify GetCharactersRequest refusal on a real revoked session uses GetCharactersReply, not *Request.
            const auto erin = open_launch(database, store, "Erin_Auth");
            const auto erin_token = issue_game_token(store, erin);
            Rig db_rig(database, &resolver, true);
            Conv db_conv(db_rig);
            db_conv.open(erin_token);
            check(db_conv.read().status_code() == ics_common::ICS_STATUS_CODE_SUCCESS, "(m) Erin stream binds");
            check(store.revoke_session(aoc::accounts::session_uuid(erin.session), "test"), "(m) Erin session revoked");
            ics_xclient::GetCharactersRequest revoked_chars;
            revoked_chars.set_world_id(kWorld);
            db_conv.send("ics_xclient.GetCharactersRequest", revoked_chars, erin_token);
            expect_bound_refused(db_conv, "(m) revoked GetCharacters", "ics_xclient.GetCharactersReply");
            std::cout << "  [ok] (m) #1401: 15+ bound lobby clicks bypass bind_burst while revocations refuse with *Reply\n";
        }
    } catch (const std::exception& error) {
        std::cout << "test_xclient_auth: FAILED: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_xclient_auth: ok\n";
    return 0;
}
