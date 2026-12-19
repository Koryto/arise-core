// Out-of-line GameServer members of parked_effects_persist.inl.
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "features/effects_persist/net/held_custom_item.h"
#include "features/effects_persist/storage/parked_effects_json.h"

namespace {

/// AOC_RELOG_EFFECTS (docs/dev-settings.md), read once: the clock the parked entries run on, and whether any are kept.
std::string relog_effects_mode() {
    static const std::string mode = aoc::config::dev_settings::choice("AOC_RELOG_EFFECTS");
    return mode;
}

}  // namespace

void GameServer::load_parked_effects() {
    try {
        // Taken, not read: the rows are deleted by the statement that returns them, so what is put in memory below is the only copy
        // and a crash after this cannot restore a consumed buff twice.
        const auto rows = parked_effects_store_.take_all();
        if (rows.empty()) return;
        // `off` parks nothing, so nothing is put back; the rows are only dropped, so a later `runs` does not find them stale.
        const bool off = relog_effects_mode() == "off";
        parked_effects_.set_offline_clock(relog_effects_mode() == "paused" ? aoc::world::OfflineClock::Paused
                                                                           : aoc::world::OfflineClock::Runs);
        const auto now = aoc::world::EffectClock::now();
        size_t characters = 0, effects = 0, customs = 0;
        for (const auto& row : rows) {
            if (off) break;
            try {
                auto waiting = aoc::effects_persist::ParkedEffectsJson::read(row.payload, now, row.away_ms);
                effects += waiting.effects.size();
                customs += waiting.custom ? 1 : 0;
                ++characters;
                parked_effects_.put(row.character, std::move(waiting));
            } catch (const std::exception& ex) {
                spdlog::warn("[Effects] The parked effects of {} could not be read and are dropped: {}", row.character, ex.what());
            }
        }
        spdlog::info("[Effects] {} character(s) with {} parked effect(s) and {} custom toggle(s) read back from the last stop{}", characters,
                     effects, customs, off ? " (AOC_RELOG_EFFECTS=off: dropped)" : "");
    } catch (const std::exception& ex) {
        spdlog::error("[Effects] The parked effects of the last stop could not be read: {}", ex.what());
    }
}

void GameServer::save_parked_effects() {
    if (relog_effects_mode() == "off") return;
    try {
        parked_effects_.set_offline_clock(relog_effects_mode() == "paused" ? aoc::world::OfflineClock::Paused
                                                                           : aoc::world::OfflineClock::Runs);
        const auto now = aoc::world::EffectClock::now();
        std::vector<std::pair<std::string, nlohmann::json>> rows;
        for (const auto& [character, waiting] : parked_effects_.all(now))
            rows.emplace_back(character, aoc::effects_persist::ParkedEffectsJson::write(parked_effects_, waiting, now));
        parked_effects_store_.replace(rows);
        spdlog::info("[Effects] {} character(s)' parked effects written for the next start", rows.size());
    } catch (const std::exception& ex) {
        spdlog::error("[Effects] The parked effects could not be written, a restart loses them: {}", ex.what());
    }
}

void GameServer::restore_custom_xp(ClientState& cs, const aoc::world::CharacterSnapshot& state, const aoc::world::ParkedEffects::CustomXp& custom) {
    // The toggle is the config's item as it is NOW, and the character must still hold a marked copy: a scroll handed on gives nothing
    // to the one that left it, and a lowered factor is the one that counts. Gone, unlisted or at 1: nothing comes back and the marker is dropped.
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(state.identity.id);
    } catch (const std::exception& ex) {
        parked_effects_.park_custom(cs.char_id, custom);   // not read, so not judged: the next heartbeat asks again
        spdlog::warn("[Effects] {}'s inventory was not read to put its custom item's XP toggle back: {}", state.identity.name, ex.what());
        return;
    }
    const auto* item = inventory ? aoc::effects_persist::held_custom_item(custom_items_, *inventory, custom.item_id) : nullptr;
    if (!item) {
        spdlog::info("[Effects] {} does not get its custom item's XP toggle back: no marked copy of {:#x} is held, or it is no longer listed", state.identity.name,
                     custom.item_id);
        return;
    }
    const auto* keys = ability_hits().find(custom.ability_id);
    if (!keys) {
        spdlog::warn("[Effects] {} comes back without its custom item's XP toggle: ability {:#x} names no hits", state.identity.name,
                     custom.ability_id);
        return;
    }
    aoc::world::ConsumedItem consumed;
    consumed.ability_id = custom.ability_id;
    consumed.item_id = custom.item_id;
    consumed.quality = 1;
    consumed.xp_multiplier = item->xp_multiplier;
    character_states_.set_consumed_item(state.identity.id, std::move(consumed));
    const auto now = std::chrono::steady_clock::now();
    for (const auto& [key, record] : keys->hits) {
        if (!record) continue;
        ClientState::PendingItemLanding landing;
        landing.began = landing.due = now;
        landing.ability_id = custom.ability_id;
        landing.hit_record = record;
        landing.endless = true;
        cs.pending_item_landings.push_back(landing);
    }
    spdlog::info("[Effects] {} comes back with its custom item's XP toggle on: x{}", state.identity.name, item->xp_multiplier);
}
