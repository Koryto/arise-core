#pragma once
// The operator's notice of a filed bug report: a Discord webhook (or any
// endpoint that takes a multipart form with a `payload_json` field and
// `files[0]`), told after the report is stored. One embed with the texts and
// the screenshot attached, the way the signup notice tells of a new account
// (features/accounts/net/signup_notify.h). A webhook that is unreachable,
// slow or broken is a warning in the log, never a lost report. Never throws.
// docs/bug-reports.md "Discord notice".
#include "features/bug_reports/data/bug_report.h"

#include <functional>
#include <string>

namespace aoc::bug_reports {

// Sends one notice. True when the endpoint answered 2xx. Never throws; never blocks longer than its own timeouts.
using BugReportNotifier = std::function<bool(const std::string& who, const BugReport& report)>;

// The real notifier: one multipart POST with the webhook URL, five seconds at most per try. An empty URL means "no
// notice wanted", which is the default.
BugReportNotifier webhook_notifier(std::string url);

// The `payload_json` part, exposed for the test: one embed, every text cut at its bound on a character boundary and
// without control characters (line breaks stay), mentions switched off, the screenshot named as
// `attachment://screenshot.<ext>` when there is one.
std::string bug_report_notice_json(const std::string& who, const BugReport& report);

// What the attachment is called: by the bytes' own magic (PNG, JPEG), `screenshot.bin` otherwise; empty without one.
std::string screenshot_filename(const BugReport& report);

}  // namespace aoc::bug_reports
