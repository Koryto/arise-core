# bug_reports

The Escape menu's "Report Bug" window, filed to Postgres and posted to Discord. Wire format, the protocol observations and the
production chain: docs/bug-reports.md.

- data/bug_report.h — BugReport: what the window sends (texts, drop-downs, exploit, where, screenshot)
- net/sentry_envelope.{h,cpp} — the Sentry envelope the client really sends (event, attachments, user_report), parsed into a BugReport
- net/bug_report_ingest.{h,cpp} — BugReportIngest: POST .../api/<n>/envelope/ on AOC_BUG_REPORT_PORT; event + user_report merged on a worker thread, a budget per source, filed through the inbox
- net/bug_report_inbox.h — BugReportInbox::file: the row, the log line, and the notice on its own thread
- net/bug_report_notify.{h,cpp} — the Discord notice (AOC_BUG_REPORT_WEBHOOK): one embed with the screenshot attached, over net/webhook/webhook.h
- storage/bug_report_store.h — BugReportStore: one row per report in player.bug_reports (migrations 75, 76), screenshot as bytea

The client never sends the 443 RPC (docs/bug-reports.md "The RPC the client does not use"); a codec for it was built, live-tested and deleted.
