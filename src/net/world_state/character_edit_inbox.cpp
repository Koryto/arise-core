// Holds the bodies moved out of character_edit_inbox.h.
// The header's own file comment explains the thing.
#include "net/world_state/character_edit_inbox.h"

#include "util/json_file.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace aoc::net::world_state {

nlohmann::json CharacterEditInbox::execute(const nlohmann::json& request) {
        const auto id = request.at("character_id").get<std::string>();
        const auto op = request.at("operation").get<std::string>();
        bool found = false;
        if (op == "set_name") found = state_.rename(id, request.at("value").get<std::string>());
        else if (op == "set_gm_tag_visible") {
            const auto& value = request.at("value");
            if (!value.is_boolean()) throw std::invalid_argument("GM tag visibility must be boolean");
            found = state_.set_gm_tag_visible(id, value.get<bool>());
        }
        else if (op == "set_gm_hidden") {
            const auto& value = request.at("value");
            if (!value.is_boolean()) throw std::invalid_argument("GM hidden must be boolean");
            found = state_.set_gm_hidden(id, value.get<bool>());
        }
        else if (op == "set_gm_no_clip") {
            const auto& value = request.at("value");
            if (!value.is_boolean()) throw std::invalid_argument("GM no-clip must be boolean");
            found = state_.set_gm_no_clip(id, value.get<bool>());
        }
        else if (op == "set_modifier") {
            const auto& value = request.at("value");
            if (!value.is_number()) throw std::invalid_argument("Modifier value must be numeric");
            const double points = value.get<double>();
            // Negative points lower the attribute (world/attribute_modifiers.h).
            // Both ends of float's range are checked before the cast: a double
            // outside it has no float to convert to.
            if (!std::isfinite(points) || std::floor(points) != points ||
                std::fabs(points) > std::numeric_limits<float>::max() ||
                static_cast<double>(static_cast<float>(points)) != points)
                throw std::invalid_argument("Modifier must be exactly representable whole attribute points");
            const auto name = request.at("attribute").get<std::string>();
            const std::array<std::string,6> names{{"strength","dexterity","constitution","intelligence","wisdom","mentality"}};
            const auto it = std::find(names.begin(), names.end(), name);
            if (it == names.end()) throw std::invalid_argument("Unknown attribute");
            found = state_.set_modifier(id, request.at("source").get<std::string>(),
                static_cast<world::Attribute>(it-names.begin()), static_cast<float>(points));
        }
        else if (op == "remove_modifiers") {
            found = state_.remove_modifiers(id, request.at("source").get<std::string>());
        }
        else if (op == "set_experience") {
            const auto& value = request.at("value");
            if (!value.is_number_integer() ||
                (value.is_number_unsigned() && value.get<uint64_t>() > uint64_t(INT64_MAX)) ||
                (!value.is_number_unsigned() && value.get<int64_t>() < 0))
                throw std::invalid_argument("Experience must be a nonnegative int64 integer");
            found = state_.set_experience(id, value.get<int64_t>());
        }
        else if (op == "set_leveling_experience") {
            // {"operation":"set_leveling_experience","leveling_type":"0x…","value":N}
            const auto& type = request.at("leveling_type");
            const auto leveling_type = type.is_string() ? std::stoull(type.get<std::string>(), nullptr, 0)
                                                        : type.get<uint64_t>();
            const auto& value = request.at("value");
            if (!value.is_number_integer() || value.get<int64_t>() < 0)
                throw std::invalid_argument("value must be nonnegative experience");
            found = state_.set_leveling_experience(id, leveling_type, value.get<int64_t>());
        }
        else if (op == "set_level") {
            const auto& value = request.at("value");
            if (!value.is_number_integer() || value < 1 || value > 50)
                throw std::invalid_argument("Level must be an integer from 1 to 50");
            found = state_.set_level(id, value.get<uint32_t>());
        }
        else if (op == "teleport") {
            // {"character_id":"…","operation":"teleport","x":…,"y":…,"z":…} in cm.
            const auto& x = request.at("x"), &y = request.at("y"), &z = request.at("z");
            if (!x.is_number() || !y.is_number() || !z.is_number())
                throw std::invalid_argument("Teleport coordinates must be numeric");
            const aoc::net::CharacterPosition target{x.get<double>(), y.get<double>(), z.get<double>()};
            if (!aoc::net::valid_character_position(target))
                throw std::invalid_argument("That point is out of bounds");
            found = teleport_ && teleport_(id, target);
        }
        else {
            world::Vital vital;
            if (op == "set_health") vital = world::Vital::Health;
            else if (op == "set_mana") vital = world::Vital::Mana;
            else if (op == "set_stamina") vital = world::Vital::Stamina;
            else throw std::invalid_argument("Unsupported operation; class/equipment/skill replication is not decoded");
            const auto value = request.at("value").get<float>();
            // A corpse's pools are not edited one at a time (world::Character,
            // "Death"): `set_health` above zero is a whole revive, every pool
            // full whatever number was asked for, and `set_health` 0 finds it
            // at zero already. A `set_mana` or `set_stamina` would change
            // nothing, and `ok` must not say it did.
            const bool dead = state_.is_dead(id);
            if (dead && vital != world::Vital::Health)
                throw std::invalid_argument("Character is dead; set_health above 0 revives it with every pool full");
            found = state_.set_current(id, vital, value);
            if (found && dead)
                return {{"ok", true}, {"character_id", id}, {"operation", op}, {"revived", value > 0}};
        }
        if (!found) throw std::invalid_argument("Character has no active runtime session");
        return {{"ok", true}, {"character_id", id}, {"operation", op}};
}

bool CharacterEditInbox::poll() {
        if (!std::filesystem::exists(request_)) return false;
        nlohmann::json result;
        try {
            std::ifstream input(request_);
            const auto request = nlohmann::json::parse(input);
            result = execute(request);
        } catch (const std::exception& ex) { result = {{"ok", false}, {"error", ex.what()}}; }
        // Write the result before consuming the request. Interrupted absolute
        // edits can be retried harmlessly. The producer must wait for this
        // result before publishing another request via temporary-file rename.
        util::write_json_file(request_.string() + ".result", result);
        std::filesystem::remove(request_);
        return true;
}

}  // namespace aoc::net::world_state
