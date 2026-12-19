#pragma once
// What one GM command did, for a caller that reads more than the chat lines:
// the console's dev API (devtools/console/dev_api.h) answers a request with
// {"ok", "error": {"code", "message"}, "data"} from it, and the typed "!..."
// command replies its `lines` as before. The command's own function fills it,
// so the API and the chat command cannot disagree about what happened.
#include <nlohmann/json.hpp>

#include <string>
#include <utility>
#include <vector>

namespace aoc::net {

struct CommandAnswer {
    bool ok = true;
    /// Why not, when !ok: one of the dev API's error codes (docs/chat-commands.md, "Dev API"):
    /// bad_params, not_found, ambiguous, unavailable, refused, failed, and listings_stand (a fall to Wilderness refused while marketplace
    /// listings stand at the node and the market would act on the fall: NodeLevelService::level).
    std::string code;
    /// What the command said, in order: the chat command's replies.
    std::vector<std::string> lines;
    /// What a tool reads instead of the lines (the node's level, the ids spawned, ...).
    nlohmann::json data = nlohmann::json::object();

    void say(std::string line) { lines.push_back(std::move(line)); }
    /// A refusal: `line` is what the chat command answers.
    void refuse(std::string why, std::string line) {
        ok = false;
        code = std::move(why);
        say(std::move(line));
    }
    static CommandAnswer refused(std::string why, std::string line) {
        CommandAnswer answer;
        answer.refuse(std::move(why), std::move(line));
        return answer;
    }
    /// Every line, one per row: the chat command's single reply.
    std::string text() const {
        std::string out;
        for (const auto& line : lines) out += (out.empty() ? "" : "\n") + line;
        return out;
    }
};

}  // namespace aoc::net
