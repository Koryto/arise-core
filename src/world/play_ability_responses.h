#pragma once
// The action responses that play an ability (EActionResponse::PlayAbility; design/play-ability-responses.json, written by
// design generator; docs/memorial-site-prayer.md). A dialogue choice that fires one makes its player
// play the ability the response names. The server plays the ones whose ability aims only at its player -- every targeting
// key Default_Self, at least one hit: the Memorial Site's prayer (Node_MemorialSite_Prayer, whose one hit puts on "Blessing
// of the Fallen"), and of the other 18 the two CSQ_0084 Fate of the Blade channels (SightedSurvey_Calibrate, whose hit's only
// magnitude is a Health damage `land` does not move, and HarrowersSpine, whose two hits carry nothing). A response whose
// ability reaches further or has no hit (the siege channels, a trap, Divine Flare, a quest's lantern) is left as before:
// logged, not played.
#include "abilities/ability_hit_catalog.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::world {

struct PlayAbilityResponse {
    uint64_t response = 0;
    std::string name;          // FActionResponseRecord's own name ("ActionResponse_6064630606463893507")
    uint64_t ability = 0;      // AbilityRecordId (0: the row names none)
    std::string ability_name;  // "Node_MemorialSite_Prayer"
};

class PlayAbilityResponseCatalog {
public:
    static PlayAbilityResponseCatalog load(const std::filesystem::path& path) {
        std::ifstream file(path);
        if (!file) throw std::runtime_error("cannot open " + path.string());
        return from_json(nlohmann::json::parse(file));
    }

    static PlayAbilityResponseCatalog from_json(const nlohmann::json& document) {
        PlayAbilityResponseCatalog out;
        for (const auto& [id, row] : document.at("responses").items()) {
            PlayAbilityResponse entry;
            entry.response = guid(id);
            entry.name = row.at("name").get<std::string>();
            entry.ability = std::stoull(row.at("ability").get<std::string>(), nullptr, 16);
            entry.ability_name = row.value("ability_name", std::string{});
            if (!out.rows_.emplace(entry.response, entry).second) throw std::runtime_error("play ability responses: " + id + " twice");
        }
        return out;
    }

    const PlayAbilityResponse* find(uint64_t response) const {
        const auto it = rows_.find(response);
        return it == rows_.end() ? nullptr : &it->second;
    }
    size_t size() const { return rows_.size(); }

private:
    static uint64_t guid(const std::string& text) {
        size_t used = 0;
        const auto id = std::stoull(text, &used, 16);
        if (used != text.size() || !id) throw std::runtime_error("play ability responses: not a record id: " + text);
        return id;
    }
    std::map<uint64_t, PlayAbilityResponse> rows_;
};

/// The hits playing `ability` lands on its player, in key order: every hit of an ability whose every targeting key is
/// Default_Self (design/ability-hits.json). None for an ability the catalog does not hold, one with no hit, or one that aims
/// at anything else -- which this server then does not play.
inline std::vector<uint64_t> self_hits(const aoc::abilities::AbilityHitCatalog& hits, uint64_t ability) {
    const auto* keys = hits.find(ability);
    if (!keys || keys->targeting.empty()) return {};
    for (const auto& [key, name] : keys->targeting)
        if (name != "Default_Self") return {};
    std::vector<uint64_t> out;
    for (const auto& [key, hit] : keys->hits)
        if (hit) out.push_back(hit);
    return out;
}

}  // namespace aoc::world
