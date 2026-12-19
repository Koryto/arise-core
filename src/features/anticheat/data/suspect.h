#pragma once
// The server's one report of a client that did something an honest client does not: a counter per kind that /metrics states as
// arise_suspect_events_total{kind=...} (features/metrics/data/metrics_text.cpp), and the report handed to whoever takes it (g_suspect_sink). Header-only so that
// the lobby (xclient_service.h), the bug-report ingest and the metrics renderer can use it without linking anything.
//
// What is made of a report -- the [Suspect] log line, the account it belongs to, the game telemetry's row -- is the detection module's
// (modules/anticheat/data/suspect_log.h, installed by module.h `start`). Without the module a report is counted and nothing else.
//
// escape_log_text (util/log_text.h) is the one rule for client-supplied text in a log line.
#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>

#include "util/log_text.h"

namespace aoc::anticheat {

// unknown_instance is not a client's misbehaviour but the server's missing data failing closed: a 945 for an instance whose place
// design/foliage-instances.json does not have (4.2% of the placed components). The live counter says whether honest players meet it.
// sale is a crate sale request an honest client does not make (features/commodity_crates/net/crate_sale.cpp): a 685 whose cart names another crate than
// the back's or another VendorDef than the window it was sent.
// player_trade is a player-trade RPC an honest client does not send (features/player_trade/net/trade_service.cpp): a 1010 or 1011 from a connection in no trade or
// with a trade guid that is zero or not its own, a 1011 whose partner guid is zero or not the other member's, an invalid 1010, an 813 that fits no pending request
// (a zero requester too). An honest client can race an ending or a timeout and send one of these, so the count is no proof of a cheat (docs/player-trade.md:3495-3506).
// device is an NMT_Login from a real account whose UniqueId carries no machine id the device ban can use (features/accounts/wire/nmt_login.h,
// docs/anticheat.md entry 20): the retail client always sends one, a patched client may not. A Login split over two bunches is not reassembled
// either (game_server_inbound.cpp), so the count is a hint, not proof.
enum class Kind : uint8_t { malformed, flood, reach, foliage_state, ability, revive, skill, movement, unknown_instance, combo, sale, player_trade, device };
inline constexpr size_t kKindCount = 13;

inline const char* kind_name(Kind kind) {
    switch (kind) {
        case Kind::malformed: return "malformed";
        case Kind::flood: return "flood";
        case Kind::reach: return "reach";
        case Kind::foliage_state: return "foliage_state";
        case Kind::ability: return "ability";
        case Kind::revive: return "revive";
        case Kind::skill: return "skill";
        case Kind::movement: return "movement";
        case Kind::unknown_instance: return "unknown_instance";
        case Kind::combo: return "combo";
        case Kind::sale: return "sale";
        case Kind::player_trade: return "player_trade";
        case Kind::device: return "device";
    }
    return "unknown";
}

using aoc::util::escape_log_text;  // the one rule for client text in a log line (util/log_text.h); kept under this name for the call sites

/// One counter per Kind: every report counts, whether or not its line was written.
inline std::array<std::atomic<uint64_t>, kKindCount> g_suspect_events{};

/// 32 lowercase hex digits: the form ClientState::account has (canonical_account_id) and account.note_suspects takes.
inline bool is_account_id(std::string_view text) {
    if (text.size() != 32) return false;
    for (const char c : text)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

/// One account's events of one kind since the last take (module.h `take_account_counts`).
struct AccountCount {
    std::string account;
    Kind kind;
    uint64_t events;
};

/// Who takes every report after it is counted: one function, set by the detection module when the server starts (module.h `start`) and cleared when it stops. `who` and
/// `detail` are exactly as the caller gave them (the taker escapes them; nothing is copied or allocated here). `account` is null for a report made under what `who` was
/// bound to, and otherwise the account the caller gave, checked by no one yet. `summary` is true for a line that closes or sums up an episode of findings. With no taker a
/// report costs one atomic read more.
using SuspectSink = void (*)(Kind kind, std::string_view who, std::string_view detail, const std::string_view* account, bool summary);
inline std::atomic<SuspectSink> g_suspect_sink{nullptr};

/// Counts the event and hands it to the taker, for a caller that reports under something that is not bound (a character's name) and knows the account (empty: none).
/// `who` and `detail` are passed raw. `summary`: the report closes or sums up an episode.
inline void report(Kind kind, std::string_view who, std::string_view detail, std::string_view account, bool summary = false) {
    g_suspect_events[static_cast<size_t>(kind)].fetch_add(1, std::memory_order_relaxed);
    if (const SuspectSink sink = g_suspect_sink.load(std::memory_order_acquire)) sink(kind, who, detail, &account, summary);
}

/// The same, for the account `who` was bound to (module.h `bind_account`). Every report() call site of the server uses this one.
inline void report(Kind kind, std::string_view who, std::string_view detail) {
    g_suspect_events[static_cast<size_t>(kind)].fetch_add(1, std::memory_order_relaxed);
    if (const SuspectSink sink = g_suspect_sink.load(std::memory_order_acquire)) sink(kind, who, detail, nullptr, false);
}

}  // namespace aoc::anticheat
