// Out-of-line GameServer wiring for plain-Actor world props (features/world_props, #1497/#81).
#include "net/game_server/game_server.h"  // first: winsock order on Windows
#include "config/dev_settings.h"

#include <filesystem>

bool GameServer::initialize_world_props() {
    if (world_props_) return true;
    if (!config_.native_mode || is_relay_mode()) return true;
    if (!aoc::config::dev_settings::flag("AOC_WORLD_PROPS")) {
        spdlog::info("[WorldProps] Disabled via AOC_WORLD_PROPS=0");
        return true;
    }
    const auto path = config_.design_directory / "world-props.json";
    try {
        if (!std::filesystem::exists(path)) {
            spdlog::warn("[WorldProps] No {}; no world props stand", path.string());
            return true;
        }
        auto catalog = aoc::net::WorldPropCatalog::load(path);
        struct WorldPropRelay final : aoc::net::IWorldPropSink {
            GameServer& server;
            explicit WorldPropRelay(GameServer& owner) : server(owner) {}
            aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key) override {
                return server.allocate_player_block(key);
            }
            bool may_open(const ClientState& cs, uint64_t actor_id) const override {
                return cs.population_channels.may_open(actor_id);
            }
            uint32_t acquire_channel(ClientState& cs, uint64_t actor_id) override {
                return server.acquire_channel(cs, actor_id);
            }
            uint32_t channel_for(const ClientState& cs, uint64_t actor_id) const override {
                return server.channel_for(cs, actor_id, 0);
            }
            uint32_t open_sequence(ClientState& cs, uint32_t channel, bool& reopen) override {
                return server.next_open_sequence(cs, channel, reopen);
            }
            bool deliver_open(ClientState& cs, const std::string& client_key, uint32_t channel,
                              aoc::net::PopulationDelivery& view) override {
                return server.deliver_open(cs, client_key, channel, view);
            }
            bool close_and_release(ClientState& cs, const std::string& client_key, uint32_t channel,
                                   uint64_t actor_id) override {
                return server.close_or_abandon_population_channel(cs, client_key, channel, actor_id);
            }
        };
        auto relay = std::make_unique<WorldPropRelay>(*this);
        auto service = std::make_unique<aoc::net::WorldPropService>(std::move(catalog), *relay);
        spdlog::info("[WorldProps] Loaded {} world props (checksum {:#x}) from {}", service->size(),
                     service->catalog().plain_actor_class_checksum(), path.string());
        world_prop_relay_ = std::move(relay);
        world_props_ = std::move(service);
        return true;
    } catch (const std::exception& error) {
        spdlog::error("[WorldProps] Configuration rejected (startup aborted): {}", error.what());
        return false;
    }
}
