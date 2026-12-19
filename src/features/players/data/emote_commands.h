#pragma once
// The emote words a player types after the slash and the ability each plays: design/emotes.json, written from the
// client's CacheDB table 104 (FEmotesLookupRecord EmotesLookup 0x5429e80792f70000) by design generator
// (docs/emotes.md). The client sends the word as ServerPlayEmote(FString EmoteName)
// (client type layout); several words share one ability (wave and hi).
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <nlohmann/json.hpp>

namespace aoc::players {

class EmoteCommands {
public:
    static EmoteCommands load(const std::filesystem::path& path) {
        std::ifstream in(path);
        if (!in) throw std::runtime_error("cannot open " + path.string());
        const auto document = nlohmann::json::parse(in);
        EmoteCommands out;
        for (const auto& row : document.at("emotes"))
            out.abilities_[lower(row.at("command").get<std::string>())] =
                std::stoull(row.at("ability").get<std::string>(), nullptr, 16);
        return out;
    }

    /// The ability `command` plays. The table spells some words capitalised ("Bow", "WipeBrow"); the match ignores
    /// case.
    std::optional<uint64_t> ability_of(const std::string& command) const {
        const auto it = abilities_.find(lower(command));
        return it == abilities_.end() ? std::nullopt : std::optional<uint64_t>(it->second);
    }
    size_t size() const { return abilities_.size(); }

private:
    static std::string lower(std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::tolower(c); });
        return text;
    }
    std::map<std::string, uint64_t> abilities_;
};

}  // namespace aoc::players
