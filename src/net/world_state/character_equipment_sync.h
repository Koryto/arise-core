#pragma once
#include "items/appearance_rules.h"
#include <algorithm>
#include <array>
#include <map>
#include "items/equipment_service.h"
#include "net/world_state/world_state.h"

namespace aoc::net::world_state {
// The single place that turns an inventory snapshot into the character's
// replicated appearance state. Every inventory change for an online character
// goes through here, so login and later edits cannot drift apart.
class CharacterEquipmentSync {
public:
    // With a service, the worn equipment's stats are replicated too.
    explicit CharacterEquipmentSync(WorldState& state, const items::EquipmentService* service = nullptr)
        : state_(state), service_(service) {}
    // Returns false when the character has no active session.
    bool apply(const std::string& character_id, const items::InventorySnapshot& inventory) const;
private:
    WorldState& state_;
    const items::EquipmentService* service_;
};
}
