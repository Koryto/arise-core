#pragma once
// What the client's Report Bug window really sends: not an RPC to the game
// server, but a Sentry envelope from the Sentry plugin (sentry.native.unreal
// 0.7.6) to its DSN -- one POST with the event (the description as
// `message.formatted`, the drop-downs and the exploit box as tags, the
// character as `user.username`, node and position as tags, and
// `UserFeedbackType` as the tag that marks it a report), the screenshot and
// the client log as attachments, and a second POST with a `user_report` whose
// `comments` carry the second text box. Captured live 2026-10-07 against a
// listener of our own; docs/bug-reports.md "Where the client sends it".
//
// The envelope format (develop.sentry.dev/sdk/data-model/envelopes): a
// header line of JSON, then items, each a header line of JSON with a
// `type` and usually a `length`, followed by that many bytes (or one line
// when there is no length) and a newline.
#include "features/bug_reports/data/bug_report.h"

#include <optional>
#include <string>
#include <string_view>

namespace aoc::bug_reports {

struct SentryBugReport {
    std::string event_id;
    // The event, when it is a report (its tags carry UserFeedbackType), and who filed it.
    std::optional<BugReport> report;
    std::string who;           // user.username, the character's name
    std::string account_id;    // user.id, the account as the client names itself
    // An event that is not a report (anything else the plugin captures): noted, not filed.
    bool other_event = false;
    // A user_report envelope: the text under "Report:" in its comments.
    std::optional<std::string> comments;
};

// Empty when the body is not an envelope at all. An envelope without an
// event or a user_report (a session) comes back with neither.
std::optional<SentryBugReport> parse_sentry_envelope(std::string_view body);

}  // namespace aoc::bug_reports
