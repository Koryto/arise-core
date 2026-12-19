// Public core default when modules/shop is absent or disabled (-DAOC_ENABLE_PRIVATE_MODULES=OFF).
// Every GameServer shop/wardrobe/supporter hook is a clean no-op so the core compiles and runs
// without private monetization, external payment provider, or cosmetic catalog code.
#include "net/game_server/game_server.h"

struct GameServer::WardrobeHolder {};

const aoc::shop::ShopCatalog* GameServer::shop_catalog() { return nullptr; }

std::optional<aoc::items::RolledItem> GameServer::roll_boss_cosmetic_drop(
    bool, int, int, std::string_view, std::string_view) {
    return std::nullopt;
}

aoc::shop::WardrobeService* GameServer::wardrobe_service() { return nullptr; }

void GameServer::tick_wardrobe_mail(std::chrono::steady_clock::time_point) {}

std::string GameServer::handle_shop_mod_request(const std::string&, std::string_view) {
    return R"({"ok":false,"error":"shop module not enabled"})";
}

std::vector<std::string> GameServer::handle_wardrobe_chat_command(const std::string&, std::string_view) {
    return {"Shop wardrobe is not enabled on this server."};
}

std::vector<std::string> GameServer::handle_supporter_chat_command(const std::string&, std::string_view) {
    return {"Supporter badges are not enabled on this server."};
}

void GameServer::sync_supporter_title(ClientState&, const std::string&) {}

std::string GameServer::RemotePlayerRelay::character_title(const std::string&) { return {}; }
