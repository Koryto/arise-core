#pragma once
// One outbound webhook POST, the way the signup notice has sent it since
// docs/accounts.md "Signup notice": the URL taken apart once, then a JSON
// body or a multipart form posted with short timeouts. Never throws; an
// endpoint that is unreachable, slow or broken is a warning in the log and a
// status of 0 for the caller. Shared by features/accounts (signup) and
// features/bug_reports (the Discord notice of a report).
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

struct WebhookTarget {
    std::string host;
    int port = 443;
    std::string path = "/";
    bool tls = true;
};

// `https://host[:port]/path` or `http://...` (a test on 127.0.0.1); empty
// when the URL names no host. Discord keeps the path with the URL it issued.
std::optional<WebhookTarget> parse_webhook_url(const std::string& url);

// One part of a multipart form: a text field when `filename` is empty.
struct WebhookPart {
    std::string name, content, filename, content_type;
};

// The status the endpoint answered, or 0 when it did not answer at all.
int post_webhook(const WebhookTarget& target, const std::string& json_body);
int post_webhook(const WebhookTarget& target, const std::vector<WebhookPart>& parts);

}  // namespace aoc::net
