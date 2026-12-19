#pragma once
// A bug report as the client's Report Bug window sends it (net/sentry_envelope.h,
// docs/bug-reports.md): the texts of the window, the drop-downs, the exploit
// box, where the player stood, and the screenshot the client took.
#include <cstdint>
#include <string>
#include <vector>

namespace aoc::bug_reports {

struct BugReport {
    std::string description;       // the window's text boxes, joined
    std::string category, sub_category, severity;
    bool is_exploit = false;
    std::string where;             // node and position from the event's tags
    std::vector<uint8_t> screenshot; // PNG from the client, empty without the checkbox
    bool operator==(const BugReport&) const = default;
};

}  // namespace aoc::bug_reports
