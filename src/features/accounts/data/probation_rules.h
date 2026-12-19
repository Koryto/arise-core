#pragma once
// Probation (docs/accounts.md "Probation"): a new account, or one linked to a banned account, may play but not trade with players, buy or sell on the
// settlement marketplace, or move goods into or out of a guild's bank or storage. This is the rule, pure: the facts come from account.probation_of
// (migration 116), the game server asks SessionWatch (features/accounts/net/session_watch.h), and each refusal site (the trade, the marketplace, the guild bank
// and storage services) asks it with the account of its connection.
//
// Decided with the project's owner 2026-10-28:
//   - an account is free after `hours` played AND `age_hours` since it registered (defaults 10 and 24: AOC_PROBATION_HOURS, AOC_PROBATION_AGE_HOURS);
//   - an account LINKED to a ban (one of its devices is under an active device ban, or is shared with a banned account) or UNTRUSTED (the TPM gate is on
//     enforce and the newest TPM check did not verify: account.probation_of's `untrusted`, migration 121, docs/accounts.md "The TPM check"; false until then)
//     stays on probation until a moderator clears it (AOC_PROBATION_DEVICE_HOURS 0; above 0 it is that many hours played instead of `hours`).
//     A clear given BEFORE the link was made does not cover it: the link wins when it is newer than the clear;
//   - staff and GMs are exempt; so is an account a moderator has cleared, and one a moderator has held stays on probation until cleared;
//   - `hours` 0 turns probation off;
//   - while the facts are not known (the lookup is pending, or the last one is too old) the account is restricted: it fails closed.
// Played time is idle-inclusive (the heartbeats of player.play_sessions): a character standing in a town counts.
#include "features/accounts/net/game_token_resolver.h"   // kDevAccountId

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace aoc::accounts {

/// The settings in force: the settings row's, else the process's AOC_PROBATION_* (the SQL function merges them).
struct ProbationSettings {
    uint32_t hours = 10;          ///< played hours that end the trial; 0 = probation is off
    uint32_t age_hours = 24;      ///< hours since registration that must also have passed
    uint32_t device_hours = 0;    ///< played hours that end the review of a linked or untrusted account; 0 = until a moderator clears it
};

/// A moderator's override on one account (account.accounts.probation).
enum class ProbationOverride { None, Cleared, Held };

/// What account.probation_of says about one account, at the time it was read.
struct ProbationFacts {
    int64_t played_seconds = 0;
    int64_t age_seconds = 0;
    bool exempt = false;      ///< staff or a GM
    bool linked = false;      ///< a device under an active ban, or shared with a banned account
    bool untrusted = false;   ///< no verified TPM (the TPM stage, migration 117; false until that exists)
    /// Seconds since the newest link was made and since the override was set, as of the read; -1 = none. Both advance together, so only their order matters.
    int64_t link_age_seconds = -1, clear_age_seconds = -1;
    ProbationOverride override_ = ProbationOverride::None;
    ProbationSettings settings;
};

/// Why an account may or may not do the restricted things.
enum class ProbationState {
    Free,      ///< no restriction
    Trial,     ///< a new account: free after the played and the age hours
    Review,    ///< linked, untrusted or held: free when a moderator clears it
    Pending,   ///< the facts are not known yet
};

/// The state of `account` (ClientState::account: 32 hex digits) from facts read `elapsed` ago; `facts` nullopt = no facts. Played time and age both advance by `elapsed`
/// (the player has been connected since). Empty accounts (a bot, a replay stream) and the development account are never restricted.
inline ProbationState probation_state(std::string_view account, const std::optional<ProbationFacts>& facts, std::chrono::seconds elapsed) {
    if (account.empty() || account == kDevAccountId) return ProbationState::Free;
    if (!facts) return ProbationState::Pending;
    const ProbationSettings& settings = facts->settings;
    if (settings.hours == 0 || facts->exempt) return ProbationState::Free;
    if (facts->override_ == ProbationOverride::Cleared) {
        // A clear covers a link only when it is newer (a moderator who cleared a player and then banned its machine has not cleared the ban): an older clear
        // falls through to the rules of a linked account.
        const bool relinked = facts->linked && facts->link_age_seconds >= 0 && (facts->clear_age_seconds < 0 || facts->link_age_seconds < facts->clear_age_seconds);
        if (!relinked) return ProbationState::Free;
    }
    if (facts->override_ == ProbationOverride::Held) return ProbationState::Review;
    const int64_t gone = elapsed.count() < 0 ? 0 : elapsed.count();
    const bool aged = facts->age_seconds + gone >= static_cast<int64_t>(settings.age_hours) * 3600;
    const auto played_enough = [&](uint32_t hours) { return facts->played_seconds + gone >= static_cast<int64_t>(hours) * 3600; };
    if (facts->linked || facts->untrusted) {
        if (settings.device_hours == 0) return ProbationState::Review;
        return aged && played_enough(settings.device_hours) ? ProbationState::Free : ProbationState::Review;
    }
    return aged && played_enough(settings.hours) ? ProbationState::Free : ProbationState::Trial;
}

/// What the player is told when `activity` ("trade", "use the marketplace", "use the guild bank", "use the guild storage") is refused. A callout line in the
/// client's own voice: no number the player could game, but the two thresholds of a trial, which are public rules. Nothing for Free.
inline std::string probation_text(ProbationState state, const ProbationSettings& settings, std::string_view activity) {
    switch (state) {
        case ProbationState::Free: return {};
        case ProbationState::Trial:
            return "Your account is new and cannot " + std::string(activity) + " yet. It unlocks after " + std::to_string(settings.hours) + " hours played" +
                   (settings.age_hours > 0 ? " and " + std::to_string(settings.age_hours) + " hours since you registered." : ".");
        case ProbationState::Review:
            return "Your account is under review and cannot " + std::string(activity) + " until a moderator has cleared it.";
        case ProbationState::Pending:
            return "Your account is still being checked. Please try to " + std::string(activity) + " again in a moment.";
    }
    return {};
}

}  // namespace aoc::accounts
