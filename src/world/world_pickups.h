#pragma once
// The discarded starter weapons and gathering tools lying at the two
// starting areas (docs/starter-quests.md "Weapon pick-ups"), from
// design/world-pickups.json: written by design generator/
// make_world_pickups.py out of the client's population groups, ICDs and
// PIDs, and retail's opens of them in fixtures/reference trace.
//
// 347 of them: 76 at the Riverlands spawn around Gatewatcher Bronsen (the
// Aela Gateway, 16 weapon kinds), 140 in the Anvils' Divine Gate hall, 64 at
// Bonfire and 67 at Hammer Rest (weapons and the five crude gathering
// tools). Each is a world actor with one input, "Pick up a Rusty Sword": F
// gives one *_Starter item into the backpack, and only while the player
// holds none of it (the input's GameplayRequirements, ALL{ ((<item>) == 0) }).
// It is not once per character: after selling or dropping yours, you can
// take another. The one that is taken is gone for everyone and lies there
// again after its RespawnTime (40 s at the spawns, 60, 150 or 5 s in the
// villages).
//
// The rules are here, apart from the sending, so they can be tested
// (`decide_pickup`); net/game_server/world_pickups.inl carries them out and
// net/emitters/pickup_emitter.h opens the actor.
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

struct PickupKind {
    std::string key;                 // "1HandedSword"
    uint64_t icd = 0, pid = 0, item = 0;
    std::string icd_name, pid_name, prompt, item_name, item_display_name;
    double radius_cm = 0, tolerance_cm = 0;
    int32_t zone = 0;                // the input's ZoneID (InteractInput1: 0, which the 78 does not send)
    uint32_t quantity = 1;
    /// Retail's InteractableComponent property stream before its two
    /// FastMaps, for the weapon kinds the replay opens: h5 the ICD, h14 the
    /// input with its PID and GameplayRequirements. Empty for the five tool
    /// kinds, which are written from the ICD and PID alone.
    std::vector<uint8_t> ic_rep_layout;
    size_t ic_rep_layout_bits = 0;
    double reach_cm() const { return radius_cm + tolerance_cm; }
};

struct PickupPlacement {
    size_t index = 0;
    std::string kind, place, record, class_path;
    uint64_t spawn = 0;              // the t230 instance
    uint64_t actor_def = 0;          // its InteractableActorDef (t154), the actor's h23
    double x_cm = 0, y_cm = 0, z_cm = 0;
    double pitch_deg = 0, yaw_deg = 0, roll_deg = 0;
    double respawn_s = 60;
};

class WorldPickupCatalog {
public:
    static uint64_t record_id(const nlohmann::json& value) {
        const auto text = value.get<std::string>();
        size_t used = 0;
        const uint64_t id = std::stoull(text, &used, 0);
        if (used != text.size() || !id) throw std::runtime_error("not a record id: " + text);
        return id;
    }

    static WorldPickupCatalog from_json(const nlohmann::json& document) {
        WorldPickupCatalog catalog;
        catalog.class_checksum_ = document.at("class_checksum").get<uint32_t>();
        catalog.interactable_checksum_ = document.at("interactable_checksum").get<uint32_t>();
        catalog.montage_checksum_ = document.at("montage_checksum").get<uint32_t>();
        for (const auto& row : document.at("kinds")) {
            PickupKind kind;
            kind.key = row.at("key").get<std::string>();
            kind.icd = record_id(row.at("icd"));
            kind.pid = record_id(row.at("pid"));
            kind.item = record_id(row.at("item"));
            kind.icd_name = row.value("icd_name", std::string{});
            kind.pid_name = row.value("pid_name", std::string{});
            kind.prompt = row.value("prompt", std::string{});
            kind.item_name = row.value("item_name", std::string{});
            kind.item_display_name = row.value("item_display_name", std::string{});
            kind.radius_cm = row.at("radius_cm").get<double>();
            kind.tolerance_cm = row.value("tolerance_cm", 0.0);
            kind.zone = row.value("zone", 0);
            kind.quantity = row.value("quantity", 1u);
            if (kind.zone < 0 || kind.zone > 3 || !kind.quantity || !(kind.radius_cm > 0))
                throw std::runtime_error(kind.key + ": an input, a quantity or a radius a pickup cannot have");
            if (row.contains("ic_rep_layout")) {
                const auto& layout = row.at("ic_rep_layout");
                kind.ic_rep_layout_bits = layout.at("bits").get<size_t>();
                const auto hex = layout.at("hex").get<std::string>();
                if (hex.size() % 2 || hex.size() / 2 != (kind.ic_rep_layout_bits + 7) / 8)
                    throw std::runtime_error(kind.key + ": an IC layout whose bytes do not hold its bits");
                for (size_t i = 0; i < hex.size(); i += 2)
                    kind.ic_rep_layout.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
            }
            if (catalog.kinds_.count(kind.key)) throw std::runtime_error(kind.key + ": a kind listed twice");
            const auto key = kind.key;
            catalog.kinds_.emplace(key, std::move(kind));
        }
        for (const auto& row : document.at("placements")) {
            PickupPlacement placement;
            placement.index = catalog.placements_.size();
            placement.kind = row.at("kind").get<std::string>();
            if (!catalog.kinds_.count(placement.kind))
                throw std::runtime_error("a pickup of kind " + placement.kind + ", which is not listed");
            placement.place = row.value("place", std::string{});
            placement.record = row.value("record", std::string{});
            placement.class_path = row.at("class_path").get<std::string>();
            placement.spawn = record_id(row.at("spawn"));
            placement.actor_def = record_id(row.at("actor_def"));
            placement.x_cm = row.at("x_cm").get<double>();
            placement.y_cm = row.at("y_cm").get<double>();
            placement.z_cm = row.at("z_cm").get<double>();
            placement.pitch_deg = row.value("pitch_deg", 0.0);
            placement.yaw_deg = row.value("yaw_deg", 0.0);
            placement.roll_deg = row.value("roll_deg", 0.0);
            placement.respawn_s = row.value("respawn_s", 60.0);
            for (const double v : {placement.x_cm, placement.y_cm, placement.z_cm, placement.pitch_deg,
                                   placement.yaw_deg, placement.roll_deg})
                if (!std::isfinite(v) || std::abs(v) > 10000000.0)
                    throw std::runtime_error(placement.record + ": a transform outside the world");
            if (!(placement.respawn_s >= 0) || placement.respawn_s > 86400)
                throw std::runtime_error(placement.record + ": a respawn time past a day");
            if (placement.class_path.rfind("/Game/", 0) != 0 || placement.class_path.rfind('.') == std::string::npos)
                throw std::runtime_error(placement.record + ": a class that is no /Game/<package>.<Class>_C");
            catalog.placements_.push_back(std::move(placement));
        }
        return catalog;
    }

    /// An absent file is an empty catalog: nothing lies at the starts, and
    /// the server says so.
    static WorldPickupCatalog load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return {};
        return from_json(nlohmann::json::parse(input));
    }

    bool empty() const { return placements_.empty(); }
    const std::vector<PickupPlacement>& placements() const { return placements_; }
    const std::map<std::string, PickupKind>& kinds() const { return kinds_; }
    const PickupKind* kind(const std::string& key) const {
        const auto it = kinds_.find(key);
        return it == kinds_.end() ? nullptr : &it->second;
    }
    uint32_t class_checksum() const { return class_checksum_; }
    uint32_t interactable_checksum() const { return interactable_checksum_; }
    uint32_t montage_checksum() const { return montage_checksum_; }

private:
    uint32_t class_checksum_ = 0, interactable_checksum_ = 0, montage_checksum_ = 0;
    std::map<std::string, PickupKind> kinds_;
    std::vector<PickupPlacement> placements_;
};

/// Why a pick-up is refused, or None.
enum class PickupRefusal { None, NotOpen, Taken, Dead, TooFar, AlreadyHeld, Unreadable };

inline std::string_view pickup_refusal_name(PickupRefusal refusal) {
    switch (refusal) {
    case PickupRefusal::None: return "none";
    case PickupRefusal::NotOpen: return "it is not open to this connection";
    case PickupRefusal::Taken: return "someone took it; it lies there again after its respawn time";
    case PickupRefusal::Dead: return "the player is dead";
    case PickupRefusal::TooFar: return "the player is past its radius and tolerance";
    case PickupRefusal::AlreadyHeld: return "the player holds one already (Has no ...)";
    case PickupRefusal::Unreadable: return "the player's inventory could not be read";
    }
    return "?";
}

/// What a 78 on a pickup comes to: taken, or refused and why. `held` is how
/// many of the kind's item the player carries in the backpack and the bags;
/// nothing when that could not be read.
inline PickupRefusal decide_pickup(bool open_here, bool taken, bool dead, std::optional<double> distance_cm,
                                   double reach_cm, std::optional<int64_t> held) {
    if (!open_here) return PickupRefusal::NotOpen;
    if (taken) return PickupRefusal::Taken;
    if (dead) return PickupRefusal::Dead;
    if (!distance_cm || *distance_cm > reach_cm) return PickupRefusal::TooFar;
    if (!held) return PickupRefusal::Unreadable;
    if (*held > 0) return PickupRefusal::AlreadyHeld;
    return PickupRefusal::None;
}

}  // namespace aoc::world
