#include "features/players/net/character_profile.h"

#include "net/world_state/character_customization_source.h"
#include "storage/postgres/character_store.h"

#include <spdlog/spdlog.h>

namespace aoc::players {

std::optional<ConnectionProfile> profile_of(const storage::pg::CharacterStore& store, const std::string& character_id) {
    const auto identity = store.find(character_id);
    if (!identity) return std::nullopt;
    ConnectionProfile profile;
    profile.name = identity->name;
    profile.archetype_id = identity->archetype_id;
    // create_info_of is the stored hex of the CreateCharacterInfo blob; the JSON is the object inside it.
    if (const auto blob = store.create_info_of(character_id))
        if (auto json = net::world_state::customization_json_of(*blob)) profile.customization_json = std::move(*json);
    return profile;
}

const ConnectionProfile& ProfileSlot::of(const std::string& character_id, const storage::pg::CharacterStore& store) {
    if (loaded_ && for_character_ == character_id) return value_;
    value_ = {};
    loaded_ = false;
    if (character_id.empty()) return value_;   // a connection without a ticketed character (replay, a bot's record): nothing to read
    try {
        value_ = profile_of(store, character_id).value_or(ConnectionProfile{});
        for_character_ = character_id;
        loaded_ = true;
    } catch (const std::exception& error) {
        spdlog::warn("[Profile] character {} could not be read: {}", character_id, error.what());
        value_ = {};
    }
    return value_;
}

}  // namespace aoc::players
