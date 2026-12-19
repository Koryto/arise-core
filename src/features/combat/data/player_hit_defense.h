#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "abilities/effect_record_catalog.h"

namespace aoc::abilities { struct GuardBlockRecords; }
namespace aoc::protocol::emit { struct HitInstance; }

namespace aoc::combat {

// A player hit retains its existing roll while the recipient supplies the
// same passive BlockChance and held Guard used for incoming creature hits.
std::optional<bool> player_hit_roll_eligible(const std::optional<abilities::HitRollRules>& rules,
    bool tagged_health, uint64_t source_type);
uint8_t player_hit_block_flags(uint8_t flags, bool guarding, bool passive_block);
uint8_t player_hit_lethal_flags(uint8_t flags, bool lethal);
std::vector<protocol::emit::HitInstance> player_guard_confirmations(protocol::emit::HitInstance hit,
    const abilities::GuardBlockRecords& records, uint64_t reaction_instance);

}  // namespace aoc::combat
