#include "features/marketplace/net/marketplace_adoption.h"

#include "storage/postgres/character_state_store.h"
#include "storage/postgres/inventory_repository.h"

#include <spdlog/spdlog.h>

#include <utility>

namespace aoc::marketplace {

BagsFate MarketplaceAdoption::adopt_bags(const std::string& character, const std::string& planned_key, aoc::items::InventorySnapshot stored) {
    const auto key = edges_.connection_of(character);
    if (!key) return BagsFate::Absent;  // the character left while the step was stored: its next login reads the database
    if (const auto cached = edges_.bags_revision(character); cached && *cached > stored.revision) {
        // The callers skip the storage events of a Newer commit, so the client is told by the containers instead.
        edges_.resend_containers(*key);
        return BagsFate::Newer;
    }
    edges_.put_bags(std::move(stored));
    if (*key == planned_key) return BagsFate::Adopted;
    // A relog in flight: the new connection read the bags before the commit, so it is sent them again.
    edges_.resend_containers(*key);
    return BagsFate::Relogged;
}

MarketplaceAdoption::Adopted MarketplaceAdoption::adopt_purse(const std::string& character, uint64_t currency, std::optional<uint64_t> planned,
                                                              int64_t stored) {
    const auto now = edges_.purse_generation(character);
    if (!now) return {};
    if (planned && *planned == *now) {
        edges_.adopt_purse(character, currency, stored);
        return {true, std::nullopt};
    }
    MarketplaceReread read;
    read.kind = MarketplaceReread::Kind::Purse;
    read.character = character;
    read.currency = currency;
    read.generation = *now;
    return moved(std::move(read));
}

MarketplaceAdoption::Adopted MarketplaceAdoption::adopt_treasury(int64_t node, uint64_t planned, int64_t stored) {
    if (edges_.treasury_generation(node) == planned) {
        edges_.adopt_treasury(node, stored);
        return {true, std::nullopt};
    }
    MarketplaceReread read;
    read.kind = MarketplaceReread::Kind::Treasury;
    read.node = node;
    read.generation = edges_.treasury_generation(node);
    return moved(std::move(read));
}

MarketplaceAdoption::Adopted MarketplaceAdoption::moved(MarketplaceReread read) {
    read.attempt = 1;
    return {false, std::move(read)};
}

std::optional<MarketplaceReread> MarketplaceAdoption::begin_purse_read(const std::string& character, uint64_t currency) const {
    const auto now = edges_.purse_generation(character);
    if (!now) return std::nullopt;
    MarketplaceReread read;
    read.kind = MarketplaceReread::Kind::Purse;
    read.character = character;
    read.currency = currency;
    read.generation = *now;
    return read;
}

MarketplaceReread MarketplaceAdoption::begin_treasury_read(int64_t node) const {
    MarketplaceReread read;
    read.kind = MarketplaceReread::Kind::Treasury;
    read.node = node;
    read.generation = edges_.treasury_generation(node);
    return read;
}

MarketplaceAdoption::Adopted MarketplaceAdoption::adopt_unread(const std::string& character, std::optional<uint64_t> planned, int32_t unread) {
    const auto now = edges_.mail_generation(character);
    if (!now) return {};  // no mail service
    if (planned && *planned == *now) {
        edges_.announce_unread(character, unread);
        return {true, std::nullopt};
    }
    MarketplaceReread read;
    read.kind = MarketplaceReread::Kind::Unread;
    read.character = character;
    read.generation = *now;
    return moved(std::move(read));
}

MarketplaceAdoption::Adopted MarketplaceAdoption::adopt_read(const MarketplaceReread& read, int64_t stored) {
    const bool purse = read.kind == MarketplaceReread::Kind::Purse;
    const bool unread = read.kind == MarketplaceReread::Kind::Unread;
    const auto now = purse    ? edges_.purse_generation(read.character)
                     : unread ? edges_.mail_generation(read.character)
                              : std::optional<uint64_t>(edges_.treasury_generation(read.node));
    if (!now) return {};  // the character left
    if (*now == read.generation) {
        if (purse) edges_.adopt_purse(read.character, read.currency, stored);
        else if (unread) edges_.announce_unread(read.character, static_cast<int32_t>(stored));
        else edges_.adopt_treasury(read.node, stored);
        return {true, std::nullopt};
    }
    // Written again since the read was posted: that writer's value is the newer one, or the read is older than it.
    if (read.attempt >= kRereads) {
        spdlog::warn("[Marketplace] The {} of {} moved under {} reads of its stored value; memory is left as the newer writer made it",
                     purse ? "purse" : unread ? "unread mail count" : "treasury", purse || unread ? read.character : std::to_string(read.node),
                     read.attempt);
        return {};
    }
    MarketplaceReread again = read;
    again.generation = *now;
    again.attempt = read.attempt + 1;
    return {false, std::move(again)};
}

MarketplaceAdoption::Adopted MarketplaceAdoption::adopt_resync(const std::string& character, std::optional<aoc::items::InventorySnapshot> bags,
                                                               const MarketplaceReread& purse, int64_t stored_purse) {
    const auto key = edges_.connection_of(character);
    if (!key) return {};
    if (bags) edges_.put_bags(std::move(*bags));
    edges_.resend_containers(*key);
    return adopt_read(purse, stored_purse);
}

int64_t read_stored_purse(aoc::storage::pg::Database& database, const std::string& character, uint64_t currency) {
    auto session = database.session();
    const auto wallet = aoc::storage::pg::WalletStore::load(session, character);
    const auto it = wallet.find(currency);
    return it == wallet.end() ? 0 : static_cast<int64_t>(it->second);
}

int64_t read_stored_treasury(aoc::storage::pg::Database& database, int64_t node) {
    auto session = database.session();
    const auto rows = session.exec("select copper from node_inventories where node_guid = $1", {std::to_string(node)});
    return rows.empty() ? 0 : rows.integer(0, 0);
}

std::optional<aoc::items::InventorySnapshot> read_stored_bags(aoc::storage::pg::Database& database, const std::string& character) {
    auto session = database.session();
    return aoc::items::PostgresInventoryRepository::load_stored(session, character);
}

}  // namespace aoc::marketplace
