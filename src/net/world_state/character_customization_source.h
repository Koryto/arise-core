#pragma once
// The customization the client sent at character creation, read back out of
// the lobby's stored creation blob so the appearance component can replicate
// it (docs/character-customization-wire.md).
//
// The blob is the CreateCharacterInfo protobuf, and the customization sits
// inside it as a JSON object under "CustomizationDataKey" — the same text the
// XClient service already fishes out at login. Numbers that do not survive
// JSON intact (the design-data record ids) are strings there, and race and
// gender are names rather than the byte enums the wire wants.
#include "world/appearance.h"

#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>

namespace aoc::net::world_state {

// The body record (SharedAppearanceInfoId, handles 4 and 5) is deliberately
// not overridden. The Humanoid_<Race>_<Gender>_SharedAppearanceInfo records
// are the NPC family: forcing one gave a Dunir the Dun_M_NPC_Default
// race/gender appearance and with it an NPC's idle. The generic
// PlayerCharacter_SharedAappearanceInfo the pawn spawn carries is the right
// one for a player, and the client derives <Race>_<Gender>_PlayerCharacter
// from the race and gender bytes of the customization itself
// (docs/character-customization-wire.md).

/// Extracts the customization JSON object from raw CreateCharacterInfo / CharacterData bytes,
/// reading the "CustomizationDataKey" protobuf map value regardless of JSON key order (#2027),
/// with fallback to embedded objects carrying "presetGuid".
std::optional<std::string> extract_customization_json_raw(std::string_view raw);

std::optional<std::string> customization_json_of(const std::string& create_info_hex);

std::optional<world::CharacterCustomization> customization_of(const std::string& create_info_hex);
}
