#pragma once
// Where a new character begins (docs/starter-quests.md "Where a character
// begins"): the starting area the player picked in the character creator, and
// that area's player starts, from design/starting-zones.json (written by
// design generator out of CacheDB t293 and t225).
//
// The pick is CreateCharacterRequest's create_character_info_raw field 5, a
// string, which the lobby stores with the rest of the blob as the
// character's create_info_hex: "Riverlands" in the one capture, the t225
// records' gameplay tag. The Anvils' is inferred to be its tag, "Anvils";
// `find` takes the tag, the t293 record's name ("Anvils_AncientDunzenkel")
// or that name's first word, ignoring case.
//
// A character with no checkpoint yet stands at one of its area's starts,
// the same one each time (by its id), until its first move saves one. The
// zone it stands in then grants its Welcome to Verra (1400 at the Aela
// Gateway, Verra_RVR_StartingArea_RuinsOfAela; 1401 in the Divine Gate hall,
// Verra_ANV_StartingArea_DivineGate): LocationQuests, as retail's.
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::world {

struct StartPoint {
    double x = 0, y = 0, z = 0;  // world cm
    double yaw = 0;              // degrees
};

struct StartingZone {
    uint64_t guid = 0;               // t293
    std::string name;                // Riverlands_Sanctus, Anvils_AncientDunzenkel
    std::string tag;                 // the player starts' gameplay tag: Riverlands, Anvils
    uint64_t player_starts = 0;      // t225
    std::string player_starts_name;  // "Anvils Player Starts"
    std::vector<StartPoint> starts;
};

namespace detail {
inline std::string lowered(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return std::tolower(c); });
    return out;
}
}  // namespace detail

class StartingZoneCatalog {
public:
    static StartingZoneCatalog from_json(const nlohmann::json& document) {
        StartingZoneCatalog c;
        for (const auto& row : document.at("zones")) {
            StartingZone z;
            z.guid = std::stoull(row.at("guid").get<std::string>(), nullptr, 0);
            z.name = row.at("name").get<std::string>();
            z.tag = row.at("tag").get<std::string>();
            z.player_starts = std::stoull(row.at("player_starts").get<std::string>(), nullptr, 0);
            z.player_starts_name = row.value("player_starts_name", std::string{});
            for (const auto& p : row.at("starts")) {
                if (p.size() < 3) throw std::runtime_error(z.name + ": a start point with no z");
                z.starts.push_back({p[0].get<double>(), p[1].get<double>(), p[2].get<double>(),
                                    p.size() > 3 ? p[3].get<double>() : 0.0});
            }
            if (z.starts.empty()) throw std::runtime_error(z.name + ": no start points");
            c.zones_.push_back(std::move(z));
        }
        return c;
    }
    static StartingZoneCatalog load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return {};
        return from_json(nlohmann::json::parse(input));
    }

    bool empty() const { return zones_.empty(); }
    const std::vector<StartingZone>& zones() const { return zones_; }

    /// The zone the character creator's pick names: its tag, its t293 name or
    /// that name's first word ("Anvils" of Anvils_AncientDunzenkel).
    const StartingZone* find(std::string_view picked) const {
        const auto want = detail::lowered(picked);
        if (want.empty()) return nullptr;
        for (const auto& z : zones_) {
            const auto name = detail::lowered(z.name);
            if (detail::lowered(z.tag) == want || name == want || name.substr(0, name.find('_')) == want) return &z;
        }
        return nullptr;
    }

    /// True when a start point sits inside impassable static geometry (e.g.
    /// the prison wagon at Divine Gate, #658).
    static bool is_blocked_start(const StartPoint& p) {
        // Verra_ANV_StartingArea_DivineGate: CacheDB start (-1056905.6, -695606.6, 5357.3)
        // sits inside a static prison wagon. start_for goes on to the next start of the
        // list, (-1056854.5, -695442.9, 5356.3), 171 cm from it.
        return std::abs(p.x - (-1056905.6)) < 1.0 &&
               std::abs(p.y - (-695606.6)) < 1.0 &&
               std::abs(p.z - 5357.3) < 1.0;
    }

    /// The start a character of `character_id` stands at: one of the zone's,
    /// the same one for the same character. Skips starts inside blocked static
    /// geometry.
    static const StartPoint& start_for(const StartingZone& zone, std::string_view character_id) {
        uint64_t h = 1469598103934665603ULL;  // FNV-1a
        for (const unsigned char c : character_id) h = (h ^ c) * 1099511628211ULL;
        size_t idx = h % zone.starts.size();
        while (is_blocked_start(zone.starts[idx])) {
            idx = (idx + 1) % zone.starts.size();
            if (idx == h % zone.starts.size()) break;
        }
        return zone.starts[idx];
    }

private:
    std::vector<StartingZone> zones_;
};

/// CreateCharacterInfo's field 5 -- the starting area the player picked --
/// out of the lobby's stored blob (hex); none when the blob has no such
/// field or does not read as a protobuf message.
inline std::optional<std::string> create_info_starting_zone(std::string_view create_info_hex) {
    if (create_info_hex.size() % 2) return std::nullopt;
    std::string raw;
    raw.reserve(create_info_hex.size() / 2);
    const auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < create_info_hex.size(); i += 2) {
        const int high = digit(create_info_hex[i]), low = digit(create_info_hex[i + 1]);
        if (high < 0 || low < 0) return std::nullopt;
        raw.push_back(static_cast<char>(high * 16 + low));
    }
    size_t pos = 0;
    const auto varint = [&](uint64_t& out) {
        out = 0;
        for (int shift = 0; pos < raw.size() && shift < 64; shift += 7) {
            const auto b = static_cast<uint8_t>(raw[pos++]);
            out |= static_cast<uint64_t>(b & 0x7f) << shift;
            if (!(b & 0x80)) return true;
        }
        return false;
    };
    while (pos < raw.size()) {
        uint64_t key = 0;
        if (!varint(key)) return std::nullopt;
        const auto field = key >> 3;
        switch (key & 7) {
        case 0: {
            uint64_t ignored = 0;
            if (!varint(ignored)) return std::nullopt;
            break;
        }
        case 1:
            pos += 8;
            break;
        case 2: {
            uint64_t length = 0;
            if (!varint(length) || length > raw.size() - pos) return std::nullopt;
            if (field == 5) return raw.substr(pos, static_cast<size_t>(length));
            pos += static_cast<size_t>(length);
            break;
        }
        case 5:
            pos += 4;
            break;
        default:
            return std::nullopt;
        }
    }
    return std::nullopt;
}

}  // namespace aoc::world
