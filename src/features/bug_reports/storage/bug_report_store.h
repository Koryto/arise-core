#pragma once
// Where a filed bug report ends up: one row in player.bug_reports (schema.h
// migrations 75 and 76), the texts as columns and the screenshot as bytea.
// Nothing reads it back on the server; the admin tool does (docs/bug-reports.md).
#include "features/bug_reports/data/bug_report.h"
#include "storage/postgres/connection.h"

#include <string>

namespace aoc::storage::pg {

class BugReportStore {
public:
    explicit BugReportStore(Database& database) : database_(database) {}

    // `account_id` and `who` are what the client's event says about itself (user.id, user.username); empty: NULL / ''.
    void save(const std::string& account_id, const std::string& who, const aoc::bug_reports::BugReport& report) {
        static constexpr char kHex[] = "0123456789abcdef";
        Parameter screenshot;
        if (!report.screenshot.empty()) {
            std::string hex = "\\x";
            hex.reserve(2 + report.screenshot.size() * 2);
            for (const auto byte : report.screenshot) { hex += kHex[byte >> 4]; hex += kHex[byte & 15]; }
            screenshot = std::move(hex);
        }
        database_.session().exec(
            "select player.bug_report_insert($1::text, $2::text, $3::text, $4::text, $5::text, $6::text, $7::boolean, $8::text, $9::bytea)",  // migration 179
            {account_id.empty() ? Parameter{} : Parameter{account_id}, who, report.category, report.sub_category,
             report.severity, report.description, report.is_exploit ? "t" : "f",
             report.where.empty() ? Parameter{} : Parameter{report.where}, screenshot});
    }

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
