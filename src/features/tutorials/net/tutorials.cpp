#include "features/tutorials/net/tutorials.h"
#include <algorithm>
#include <stdexcept>
#include <spdlog/spdlog.h>

namespace aoc::tutorials {
namespace {
// Retry policy for our store, not a game rule. A failed COMMIT is read back before any acknowledgement is sent.
constexpr auto kStoreRetry = std::chrono::seconds(5);
}

std::vector<int64_t> completed_tutorials(const std::vector<int64_t>& before, const std::vector<int64_t>& reported) {
    std::vector<int64_t> out;
    const auto append = [&](const std::vector<int64_t>& source) {
        for (const auto id : source) {
            if (id <= 0 || std::find(out.begin(), out.end(), id) != out.end()) continue;
            if (out.size() == kMaxCompleted) throw std::length_error("completed tutorials exceed the server budget");
            out.push_back(id);
        }
    };
    append(before);
    append(reported);
    return out;
}

Tutorials::Tutorials(ITutorialSink& sink) : sink_(sink) {}
void Tutorials::forget(const std::string& key) { viewers_.erase(key); }
void Tutorials::reset_delivery(const std::string& key) {
    const auto found = viewers_.find(key);
    if (found == viewers_.end()) return;
    found->second.exported = false;
    found->second.sent.reset();
}

Tutorials::Viewer* Tutorials::restore(const std::string& key, const TutorialPlayer& player, Clock::time_point now) {
    auto& viewer = viewers_[key];
    if (viewer.character != player.character) {
        viewer = Viewer{};
        viewer.character = player.character;
    }
    if (!viewer.loaded && now >= viewer.retry_at) {
        try {
            auto held = completed_tutorials({}, sink_.load(player.character));
            viewer.completed = std::move(held);
            viewer.loaded = true;
        } catch (const std::exception& ex) {
            viewer.retry_at = now + kStoreRetry;
            spdlog::warn("[Tutorials] {} could not be read: {}; tried again in 5 seconds", player.character, ex.what());
        }
    }
    return viewer.loaded ? &viewer : nullptr;
}

void Tutorials::flush(Viewer& viewer, Clock::time_point now) {
    if (viewer.pending.empty() || now < viewer.retry_at) return;
    try {
        const auto candidate = completed_tutorials(viewer.completed, viewer.pending);
        if (candidate != viewer.completed) viewer.completed = sink_.complete(viewer.character, viewer.pending);
        viewer.pending.clear();
    } catch (const std::length_error&) {
        // A report queued while the store was unreadable may exceed the budget once the true list is read.
        viewer.pending.clear();
    } catch (const std::exception& ex) {
        // Preserve the old list and the pending report. COMMIT may have succeeded: reread before retrying its idempotent append.
        viewer.loaded = false;
        viewer.retry_at = now + kStoreRetry;
        spdlog::warn("[Tutorials] {} could not be stored: {}; read back before retrying", viewer.character, ex.what());
    }
}

void Tutorials::send(const std::string& key, const TutorialPlayer& player, Viewer& viewer) {
    if (!viewer.loaded) return;
    if (!viewer.exported) viewer.exported = sink_.export_component(key, TutorialCodec::exports(player.component, player.controller));
    if (!viewer.exported || (viewer.sent && *viewer.sent == viewer.completed)) return;
    if (sink_.send_component(key, TutorialCodec::block(player.component, viewer.completed))) viewer.sent = viewer.completed;
}

void Tutorials::tick(const std::string& key, Clock::time_point now) {
    const auto player = sink_.player(key);
    if (!player || player->character.empty()) return;
    auto* viewer = restore(key, *player, now);
    if (!viewer) return;
    flush(*viewer, now);
    send(key, *player, *viewer);
}

bool Tutorials::on_block(const std::string& key, const uint8_t* data, size_t bytes, size_t pos, size_t end,
                         Clock::time_point now) {
    const auto player = sink_.player(key);
    if (!player || player->character.empty()) return false;
    const auto call = TutorialCodec::read_call(data, bytes, pos, end, player->component, player->controller);
    if (!call.addressed) return false;
    if (!call.completed) return true;
    auto* viewer = restore(key, *player, now);
    if (!viewer) {
        auto& waiting = viewers_.at(key);
        if (call.by_path || waiting.exported) {
            try { waiting.pending = completed_tutorials(waiting.pending, *call.completed); }
            catch (const std::length_error&) { /* the whole report is refused */ }
        }
        return true;
    }
    if (!call.by_path && !viewer->exported) return true;
    try {
        const auto candidate = completed_tutorials(completed_tutorials(viewer->completed, viewer->pending), *call.completed);
        viewer->pending.assign(candidate.begin() + static_cast<std::ptrdiff_t>(viewer->completed.size()), candidate.end());
    } catch (const std::length_error&) {
        return true; // Refuse the whole oversized report; no prefix is acknowledged.
    }
    flush(*viewer, now);
    send(key, *player, *viewer);
    return true;
}
}
