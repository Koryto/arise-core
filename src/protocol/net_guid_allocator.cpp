// Holds the bodies moved out of net_guid_allocator.h.
// The header's own file comment explains the thing.
#include "protocol/net_guid_allocator.h"

#include <string>

namespace aoc::protocol {

uint32_t randomizer_for(uint64_t object_id) {
    uint64_t h = object_id * 0x9E3779B97F4A7C15ULL;
    h ^= h >> 33;
    h *= 0xFF51AFD7ED558CCDULL;
    h ^= h >> 33;
    return static_cast<uint32_t>(h);
}

PlayerNetGuidBlock NetGuidAllocator::allocate_player_block(const std::string& player_key, bool quiet) {
        const uint64_t slot = next_slot_.fetch_add(1, std::memory_order_relaxed);
        const uint64_t base = kDynamicBase + slot * kBlockSize;

        if (base + kBlockSize < base) {
            // Overflow — should never realistically happen
            spdlog::error("[NetGuidAllocator] Overflow: {} slots exhausted",
                          slot);
            return {};
        }

        // PM52: stride by 2 to keep ObjectId bit 0 = 0 (bare-dynamic flag).
        PlayerNetGuidBlock block;
        block.base                 = base;
        block.player_controller    = base + 0;
        block.pawn                 = base + 2;
        block.player_state         = base + 4;
        block.ability_component    = base + 6;
        block.stats_component      = base + 8;
        block.alignment_component  = base + 10;
        block.combat_component     = base + 12;
        block.base_character_info  = base + 14;
        block.interact_info        = base + 16;

        {
            std::lock_guard<std::mutex> lk(mu_);
            player_to_block_[player_key] = block;
        }

        spdlog::log(quiet ? spdlog::level::debug : spdlog::level::info,
                    "[NetGuidAllocator] Allocated block for \"{}\": "
                    "base=0x{:x} (PC={}, Pawn={}, PS={})",
                    player_key, base,
                    block.player_controller, block.pawn, block.player_state);
        return block;
}

PlayerNetGuidBlock NetGuidAllocator::get_block(const std::string& player_key) const {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = player_to_block_.find(player_key);
        if (it == player_to_block_.end()) return {};
        return it->second;
}

void NetGuidAllocator::release_player_block(const std::string& player_key) {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = player_to_block_.find(player_key);
        if (it == player_to_block_.end()) return;
        spdlog::info("[NetGuidAllocator] Released block for \"{}\" "
                     "(base=0x{:x})", player_key, it->second.base);
        player_to_block_.erase(it);
}

}  // namespace aoc::protocol
