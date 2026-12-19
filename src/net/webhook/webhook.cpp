#include "net/webhook/webhook.h"

#include <httplib.h>
#include <spdlog/spdlog.h>

#include <exception>

namespace aoc::net {
namespace {

template <typename Client, typename Send>
int post_with(Client& client, Send&& send) {
    client.set_connection_timeout(3, 0);
    client.set_read_timeout(5, 0);
    client.set_write_timeout(5, 0);
    const auto answer = send(client);
    if (!answer) {
        spdlog::warn("[Notify] the webhook is unreachable: {}", httplib::to_string(answer.error()));
        return 0;
    }
    return answer->status;
}

template <typename Send>
int post(const WebhookTarget& target, Send&& send) {
    if (target.tls) {
        httplib::SSLClient client(target.host, target.port);
        return post_with(client, send);
    }
    httplib::Client client(target.host, target.port);
    return post_with(client, send);
}

}  // namespace

std::optional<WebhookTarget> parse_webhook_url(const std::string& url) {
    WebhookTarget target;
    std::string rest = url;
    if (rest.rfind("https://", 0) == 0) {
        rest.erase(0, 8);
    } else if (rest.rfind("http://", 0) == 0) {
        rest.erase(0, 7);
        target.tls = false;
        target.port = 80;
    }
    if (const auto slash = rest.find('/'); slash != std::string::npos) {
        target.path = rest.substr(slash);
        rest.erase(slash);
    }
    if (const auto colon = rest.rfind(':'); colon != std::string::npos && rest.find(']') == std::string::npos) {
        try {
            target.port = std::stoi(rest.substr(colon + 1));
            rest.erase(colon);
        } catch (const std::exception&) {
            // a port that is not a number is not one: keep the host whole and let the connection fail
        }
    }
    if (rest.empty() || target.port <= 0 || target.port > 65535) return std::nullopt;
    target.host = std::move(rest);
    return target;
}

int post_webhook(const WebhookTarget& target, const std::string& json_body) {
    return post(target, [&](auto& client) { return client.Post(target.path, json_body, "application/json"); });
}

int post_webhook(const WebhookTarget& target, const std::vector<WebhookPart>& parts) {
    httplib::UploadFormDataItems items;
    for (const auto& part : parts) items.push_back({part.name, part.content, part.filename, part.content_type});
    return post(target, [&](auto& client) { return client.Post(target.path, items); });
}

}  // namespace aoc::net
