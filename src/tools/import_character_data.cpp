// Moves the character data of a file-backed server into Postgres, once.
//
//     import_character_data <data directory>      [$AOC_DATABASE_URL]
//
// Reads the seven files the stores used to own — characters.json,
// character_progress/<id>.json, character_positions.json,
// character_skills.json, character_preferences.json and inventory/<id>.json —
// and writes their contents as rows (docs/persistence.md). The files are only
// read, never changed, so a failed run can simply be repeated; every character
// is written whole, so a second run overwrites what the first one wrote rather
// than duplicating it.
//
// The file formats are parsed here rather than through the old store classes:
// those are gone, and a one-time tool that carries its own reader cannot be
// broken by a later change to the live ones.
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/character_store.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/schema.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <string>

namespace fs = std::filesystem;
using namespace aoc::storage::pg;

namespace {

nlohmann::json read(const fs::path& path) {
    std::ifstream input(path);
    if (!input) return {};
    try {
        return nlohmann::json::parse(input);
    } catch (const std::exception& error) {
        std::cerr << "  cannot read " << path << ": " << error.what() << "\n";
        return {};
    }
}

uint64_t number(const nlohmann::json& entry, const char* key) {
    // The skill store wrote its ids as "0x..." strings, everything else as
    // JSON numbers.
    if (!entry.contains(key)) return 0;
    const auto& value = entry.at(key);
    if (value.is_string()) {
        const auto text = value.get<std::string>();
        return text.empty() ? 0 : std::stoull(text, nullptr, 0);
    }
    return value.is_number_unsigned() ? value.get<uint64_t>() : 0;
}

aoc::items::ItemInstance item_of(const nlohmann::json& entry, uint64_t version) {
    aoc::items::ItemInstance item{entry.at("instance_id").get<std::string>(),
                                  {number(entry, "item_id"), number(entry, "variation_id")}};
    if (entry.contains("quantity")) item.quantity = static_cast<uint32_t>(number(entry, "quantity"));
    if (!item.quantity) item.quantity = 1;
    if (version >= 2 && entry.contains("creation") && !entry.at("creation").is_null()) {
        const auto& creation = entry.at("creation");
        item.creation = aoc::items::ItemCreationState{static_cast<uint32_t>(number(creation, "quality")),
                                                      creation.at("durability").get<float>(),
                                                      number(creation, "creation_time")};
    }
    return item;
}

std::string hex_of(const nlohmann::json& entry) {
    return entry.value("create_info_hex", std::string{});
}
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cerr << "usage: import_character_data <data directory>   (database from $AOC_DATABASE_URL)\n";
        return 2;
    }
    const fs::path directory = argv[1];
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cerr << "Set AOC_DATABASE_URL to the database to import into.\n";
        return 2;
    }
    if (!fs::is_directory(directory)) {
        std::cerr << directory << " is not a directory.\n";
        return 2;
    }

    try {
        Database database(url);
        std::cout << "Schema version " << apply_schema(database) << "\n";
        CharacterStore characters(database);
        PositionStore positions(database);
        SkillStore skills(database);
        PreferenceStore preferences(database);
        aoc::items::PostgresInventoryRepository inventories(database);

        // ── The character list, and the experience beside it ─────────────────
        const auto list = read(directory / "characters.json");
        if (!list.is_array()) {
            std::cerr << "No characters.json in " << directory << "; nothing to import.\n";
            return 1;
        }
        size_t imported = 0;
        for (const auto& entry : list) {
            CharacterRecord record;
            record.id = entry.value("character_id", std::string{});
            if (record.id.empty()) continue;
            record.name = entry.value("character_name", std::string{});
            record.world_id = entry.value("world_id", std::string{});
            record.class_name = entry.value("class_name", std::string{});
            record.race_name = entry.value("race_name", std::string{});
            record.gender_name = entry.value("gender_name", std::string{});
            record.create_info_hex = hex_of(entry);
            record.archetype_id = number(entry, "archetype_id");
            record.race_id = number(entry, "race_id");
            record.gender_id = number(entry, "gender_id");
            record.level = static_cast<uint32_t>(entry.value("level", 1));
            record.created_at_ms = number(entry, "created_at_ms");
            characters.save(record);
            // The flag lived in the same file, hand-edited; it is a column now
            // and the lobby can no longer overwrite it.
            if (entry.value("game_master", false)) characters.set_game_master(record.id, true);

            const auto progress = read(directory / "character_progress" / (record.id + ".json"));
            if (progress.contains("experience") && progress.at("experience").is_number_integer())
                characters.save_experience(record.id, progress.at("experience").get<int64_t>());
            ++imported;
        }
        std::cout << imported << " character(s)\n";

        // ── Positions ────────────────────────────────────────────────────────
        size_t moved = 0;
        const auto stored_positions = read(directory / "character_positions.json");
        if (stored_positions.is_object())
            for (const auto& [id, entry] : stored_positions.items()) {
                if (!entry.contains("position_cm") || !entry.contains("world_id")) continue;
                const auto axes = entry.at("position_cm");
                if (!axes.is_array() || axes.size() != 3) continue;
                try {
                    positions.save(id, entry.at("world_id").get<std::string>(),
                                   {axes[0].get<double>(), axes[1].get<double>(), axes[2].get<double>()});
                    ++moved;
                } catch (const std::exception& error) {
                    std::cerr << "  position of " << id << " skipped: " << error.what() << "\n";
                }
            }
        std::cout << moved << " position(s)\n";

        // ── Skill builds ─────────────────────────────────────────────────────
        size_t builds = 0;
        const auto stored_skills = read(directory / "character_skills.json");
        if (stored_skills.is_object())
            for (const auto& [id, entries] : stored_skills.items()) {
                if (!entries.is_array()) continue;
                std::vector<aoc::world::SkillPurchase> build;
                for (const auto& entry : entries)
                    build.push_back({number(entry, "rank"), number(entry, "rank_type"), number(entry, "tree"),
                                     number(entry, "tree_type"), number(entry, "leveling"),
                                     number(entry, "leveling_type")});
                try {
                    skills.save(id, build);
                    ++builds;
                } catch (const std::exception& error) {
                    std::cerr << "  skills of " << id << " skipped: " << error.what() << "\n";
                }
            }
        std::cout << builds << " skill build(s)\n";

        // ── Preferences ──────────────────────────────────────────────────────
        size_t chosen = 0;
        const auto stored_preferences = read(directory / "character_preferences.json");
        if (stored_preferences.is_object())
            for (const auto& [id, entry] : stored_preferences.items()) {
                if (!entry.is_object()) continue;
                try {
                    preferences.save(id, {entry.value("gm_tag", true)});
                    ++chosen;
                } catch (const std::exception& error) {
                    std::cerr << "  preferences of " << id << " skipped: " << error.what() << "\n";
                }
            }
        std::cout << chosen << " preference(s)\n";

        // ── Inventories ──────────────────────────────────────────────────────
        size_t bags = 0;
        const auto inventory_directory = directory / "inventory";
        if (fs::is_directory(inventory_directory))
            for (const auto& file : fs::directory_iterator(inventory_directory)) {
                if (file.path().extension() != ".json") continue;
                const auto record = read(file.path());
                if (!record.is_object() || !record.contains("owner_id")) continue;
                const auto version = number(record, "version");
                aoc::items::InventorySnapshot snapshot;
                snapshot.owner_id = record.at("owner_id").get<std::string>();
                snapshot.class_name = record.value("class_name", std::string{});
                snapshot.backpack_capacity = static_cast<uint32_t>(number(record, "backpack_capacity"));
                snapshot.starting_equipment_granted = record.value("starting_equipment_granted", false);
                snapshot.revision = number(record, "revision");
                for (const auto& entry : record.value("backpack", nlohmann::json::array()))
                    snapshot.backpack.emplace(static_cast<uint32_t>(number(entry, "slot")), item_of(entry, version));
                for (const auto& entry : record.value("equipment", nlohmann::json::array()))
                    snapshot.equipment.emplace(static_cast<aoc::items::EquipSlot>(number(entry, "slot")),
                                               item_of(entry, version));
                for (const auto& bag : record.value("resource_bags", nlohmann::json::array()))
                    for (const auto& entry : bag.value("items", nlohmann::json::array()))
                        snapshot.resource_bags[static_cast<aoc::items::EquipSlot>(number(bag, "bag_slot"))]
                            .emplace(static_cast<uint32_t>(number(entry, "slot")), item_of(entry, version));
                try {
                    inventories.save(snapshot);
                    ++bags;
                } catch (const std::exception& error) {
                    std::cerr << "  inventory of " << snapshot.owner_id << " skipped: " << error.what() << "\n";
                }
            }
        std::cout << bags << " inventor(y/ies)\n";
        std::cout << "Done. The files were not changed; keep them until the server has run on the database.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Import failed: " << error.what() << "\n";
        return 1;
    }
}
