#include "features/chat_ignore/net/chat_ignore.h"
#include "features/chat_ignore/wire/chat_ignore_codec.h"

#include <exception>
#include <utility>
#include <spdlog/spdlog.h>

namespace aoc::chat_ignore {
namespace {
// Server resource/retry budgets, not retail character-name or ignore-list rules.
constexpr size_t kMaxNameBytes = 128;
constexpr auto kStoreRetry = std::chrono::seconds(5);

bool accepted_name(const std::string& name) {
    if (name.empty() || name.size() > kMaxNameBytes) return false;
    for (const unsigned char c : name)
        if (c < 0x20 || c == 0x7f) return false;
    return true;
}
}

ChatIgnore::ChatIgnore(IChatIgnoreSink& sink) : sink_(sink) {}
void ChatIgnore::forget(const std::string& key) { viewers_.erase(key); }
void ChatIgnore::reset_delivery(const std::string& key) {
    const auto found = viewers_.find(key);
    if (found != viewers_.end()) found->second.sent.reset();
}

ChatIgnore::Viewer* ChatIgnore::restore(const std::string& key, const std::string& character, Clock::time_point now) {
    auto& viewer = viewers_[key];
    if (viewer.character != character) {
        viewer = Viewer{};
        viewer.character = character;
    }
    if (!viewer.loaded && now >= viewer.retry_at) {
        try {
            auto names = sink_.load(character);
            viewer.names = std::move(names);
            viewer.loaded = true;
        } catch (const std::exception& ex) {
            viewer.retry_at = now + kStoreRetry;
            spdlog::warn("[ChatIgnore] Character {} could not be read: {}", character, ex.what());
        }
    }
    return viewer.loaded ? &viewer : nullptr;
}

void ChatIgnore::send(const std::string& key, Viewer& viewer) {
    if (!viewer.sent || *viewer.sent != viewer.names) {
        if (!sink_.send_list(key, viewer.names)) return;
        viewer.sent = viewer.names;
    }
    if (viewer.response) {
        const auto& response = *viewer.response;
        if (!sink_.send_response(key, response.ignored, response.name)) return;
        viewer.response.reset();
    }
}

void ChatIgnore::tick(const std::string& key, Clock::time_point now) {
    const auto character = sink_.character(key);
    if (!character || character->empty()) return;
    if (auto* viewer = restore(key, *character, now)) send(key, *viewer);
}

bool ChatIgnore::on_rpc(const std::string& key, uint32_t field, const uint8_t* data, size_t bytes,
                       size_t position, size_t end, Clock::time_point now) {
    if (!ChatIgnoreCodec::handles(field)) return false;
    const auto request = ChatIgnoreCodec::read_request(field, data, bytes, end, position);
    if (!request || !accepted_name(request->name)) return true;
    const auto character = sink_.character(key);
    if (!character || character->empty()) return true;
    auto* viewer = restore(key, *character, now);
    if (!viewer) return true;
    const bool ignored = request->action == Action::Add;
    try {
        auto names = sink_.set_ignored(*character, request->name, ignored);
        if (names != viewer->names) {
            viewer->names = std::move(names);
            viewer->response = Response{ignored, request->name};
        }
    } catch (const std::exception& ex) {
        // A doubtful COMMIT is read back before any new publication. Do not
        // invent an unobserved retail error response or acknowledge a failed write.
        viewer->loaded = false;
        viewer->response.reset();
        viewer->retry_at = now + kStoreRetry;
        spdlog::warn("[ChatIgnore] Character {} could not be stored: {}", *character, ex.what());
        return true;
    }
    send(key, *viewer);
    return true;
}

}  // namespace aoc::chat_ignore
