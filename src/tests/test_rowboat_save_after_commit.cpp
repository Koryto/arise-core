// rowboat_save_after_commit: the wear a Rowboat deploy stores (boats.inl, rowboat_deploy) is a revision-guarded save.
// The deploy loads the bags, takes one point of durability and saves. Another writer may have committed in between
// -- the marketplace worker moving the very item into escrow -- and an unconditional save then writes the old cached
// bags over that commit: the item is in the bags AND in the listing. Through the server's TransientInventoryRepository
// the revision-guarded form must stay guarded: its default save_from fell back to the unconditional save (docs/
// persistence.md "The AR002 contract"), so the guard never reached the database.
//
// Part 1 needs AOC_DATABASE_URL (a database of its own, OwnDatabase) and skips without one. Part 2 reads the source of
// boats.inl (AOC_REPO_ROOT) and needs no database. Every check throws rather than assert()s.
#include "items/transient_inventory_repository.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/schema.h"
#include "tests/pg_test_schema.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::storage::pg;
using namespace aoc::items;

namespace {

constexpr uint64_t kRowboat = 0x3002;

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

std::string id_of(uint64_t n) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(32) << n;
    return out.str();
}

ItemInstance rowboat(uint64_t n) {
    return ItemInstance{id_of(n), {kRowboat, 0}, ItemCreationState{1, 40.0f, 777}, 1};
}

bool stale(const std::function<void()>& action) {
    try {
        action();
    } catch (const DatabaseError& error) {
        return error.is(kStaleRevision);
    }
    return false;
}

void database_part(const char* url) {
    const aoc::test::OwnDatabase owned(url, "aoc_test_rowboat_save_after_commit");
    Database database(owned.url());
    apply_schema(database);
    database.session().exec("insert into characters (id) values ($1)", {"anna"});
    PostgresInventoryRepository postgres(database);
    TransientInventoryRepository repository(postgres);

    std::map<std::string, std::vector<StartingItem>> starter_records{
        {"Fighter", {StartingItem{EquipSlot::Chest, ItemVariant{0x1001, 0}}}}};
    StartingEquipmentCatalog catalog(starter_records);
    catalog.allow_item(ItemVariant{kRowboat, 0});
    uint64_t serial = 0x2000;
    {
        InventorySession first(catalog, repository, "anna", "Fighter", 10);
        check(first.grant_starting_equipment([&] { return id_of(++serial); }), "the starting grant");
        first.grant_item(0, rowboat(0x100));
    }

    // The deploy's read: the bags and the revision they were read at.
    auto loaded = *repository.load("anna");
    const uint64_t read_at = loaded.revision;
    check(loaded.backpack.contains(0), "the Rowboat is in the bags");

    // The listing commits meanwhile: the Rowboat leaves the bags (it is in escrow now).
    {
        InventorySession listing(catalog, repository, "anna", "Fighter", 10);
        listing.remove_item(id_of(0x100));
    }
    check(!postgres.load("anna")->backpack.contains(0), "the listing took the Rowboat out of the bags");

    // The deploy's save: one point of wear on its old copy. Refused, and the item stays out of the bags.
    loaded.backpack.at(0).creation->durability -= 1.0f;
    check(stale([&] { repository.save_from(loaded, read_at); }),
          "the wear saved against a read revision that moved is refused (AR002)");
    check(!postgres.load("anna")->backpack.contains(0), "the refused save did not put the listed Rowboat back in the bags");

    // Read again, the same save lands, and the stored item carries the wear.
    {
        InventorySession again(catalog, repository, "anna", "Fighter", 10);
        again.grant_item(0, rowboat(0x101));
    }
    auto fresh = *repository.load("anna");
    fresh.backpack.at(0).creation->durability -= 1.0f;
    const uint64_t stored = repository.save_from(fresh, fresh.revision);
    check(stored > fresh.revision, "an unmoved revision saves, and returns the one stored");
    check(postgres.load("anna")->backpack.at(0).creation->durability == 39.0f, "the stored Rowboat carries the wear");

    // A bot's inventory lives in memory only: the guarded save is the memory save there.
    repository.hold("bot");
    InventorySnapshot bot;
    bot.owner_id = "bot";
    bot.class_name = "Fighter";
    bot.backpack_capacity = 10;
    bot.backpack.emplace(0, rowboat(0x200));
    repository.save_from(bot, 0);
    check(repository.load("bot")->backpack.contains(0), "a held owner's guarded save stays in memory");
    check(!postgres.load("bot").has_value(), "and never reaches the database");
}

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("cannot read " + path.string());
    std::ostringstream contents;
    contents << input.rdbuf();
    auto source = contents.str();
    source.erase(std::remove(source.begin(), source.end(), '\r'), source.end());
    return source;
}

void source_part() {
    const auto boats = read_source(std::filesystem::path(AOC_REPO_ROOT) / "src/net/game_server/boats.cpp");
    const auto begin = boats.find("void GameServer::rowboat_deploy(");
    check(begin != std::string::npos, "rowboat_deploy is in boats.cpp");
    const auto end = boats.find("\nvoid ", begin + 1);
    const auto deploy = boats.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
    check(deploy.find("inventory_repository().save_from(") != std::string::npos,
          "rowboat_deploy stores the wear with save_from");
    check(deploy.find("inventory_repository().save(") == std::string::npos,
          "rowboat_deploy has no unconditional bag save");
    // A refused (stale) wear save ends the deploy: kFailedToDeploy and a return come before the kSuccess and the launch.
    const auto stale_at = deploy.find("kStaleRevision");
    check(stale_at != std::string::npos, "rowboat_deploy tells a stale save from another failure");
    const auto failed_at = deploy.find("kFailedToDeploy", stale_at);
    const auto success_at = deploy.find("kSuccess", stale_at);
    check(failed_at != std::string::npos && failed_at < success_at,
          "a stale wear save answers kFailedToDeploy before the kSuccess");
    const auto return_at = deploy.find("return;", failed_at);
    check(return_at != std::string::npos && return_at < success_at,
          "a stale wear save returns before the kSuccess and the launch");
}

}  // namespace

int main() {
    try {
        source_part();
        if (const char* url = std::getenv("AOC_DATABASE_URL"); url && *url) database_part(url);
        else std::cout << "test_rowboat_save_after_commit: database part skipped (set AOC_DATABASE_URL to run it)\n";
    } catch (const std::exception& error) {
        std::cerr << "test_rowboat_save_after_commit: FAILED: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_rowboat_save_after_commit: ok\n";
    return 0;
}
