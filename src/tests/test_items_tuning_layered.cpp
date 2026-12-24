// Layered ItemsTuning merge (items/items_tuning.h): proves base core/ + modules/content/ + modules/qol/
// items-tuning.json layers combine cleanly without colliding (loot repairs from content + rune stacking,
// custom items and stat overrides from qol; top layer wins on duplicate keys). No design data or DB needed.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "items/items_tuning.h"

#include <cassert>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("aoc_test_items_layered_" + tag + "_" + std::to_string(nonce));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void write_file(const fs::path& p, const std::string& body) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary);
    out << body;
}

}  // namespace

int main() {
    TempDir tmp("merge");
    const fs::path core_file = tmp.path / "core" / "items-tuning.json";
    const fs::path content_file = tmp.path / "content" / "items-tuning.json";
    const fs::path qol_file = tmp.path / "qol" / "items-tuning.json";

    write_file(core_file, "{}\n");
    write_file(content_file, R"({
        "disabled_creature_loot_tables": [
            { "table_id": "0x1001", "name": "DisabledA", "reason": "test" }
        ],
        "linked_creature_loot_tables": [
            { "population_asset": "0x2001", "table_id": "0x3001", "name": "LinkedA", "reason": "test" }
        ],
        "item_stat_overrides": [
            { "item_id": "0x5429e75b14a60000", "name": "SantaHat", "stats": [
                { "stat_id": "0x6357c09a5679", "value": 0.02 }
            ] }
        ]
    })");
    write_file(qol_file, R"({
        "stack_by_rarity": {
            "enabled": true,
            "items": [ { "item_id": "0x5429e6db89910016", "name": "RuneDesert" } ]
        },
        "custom_items": [
            { "label": "Project Arise", "base_item_id": "0x5429e8877f8d045f", "name": "Scroll of Ascension", "xp_multiplier": 25 }
        ],
        "item_stat_overrides": [
            { "item_id": "0x5429e75b14a60000", "name": "SantaHat", "stats": [
                { "stat_id": "0x6357c09a5679", "value": 0.05 },
                { "stat_id": "0x5429e60c38110092", "value": 200 }
            ] }
        ]
    })");

    const auto merged = aoc::items::ItemsTuning::load_layered({core_file, content_file, qol_file});
    assert(merged.stack_by_rarity.enabled);
    assert(merged.stack_by_rarity.items.count(0x5429e6db89910016ULL) == 1);
    assert(merged.custom_items.size() == 1 && merged.custom_items[0].name == "Scroll of Ascension");
    assert(merged.disabled_creature_loot_tables.size() == 1 && merged.disabled_creature_loot_tables[0].table_id == 0x1001ULL);
    assert(merged.linked_creature_loot_tables.size() == 1 && merged.linked_creature_loot_tables[0].table_id == 0x3001ULL);
    // Top layer (qol) overrides content for the same item_id.
    assert(merged.item_stat_overrides.size() == 1);
    assert(merged.item_stat_overrides[0].item_id == 0x5429e75b14a60000ULL);
    assert(merged.item_stat_overrides[0].stats.size() == 2);
    assert(std::fabs(merged.item_stat_overrides[0].stats.at(0x6357c09a5679ULL)[0] - 0.05f) < 1e-4f);
    assert(std::fabs(merged.item_stat_overrides[0].stats.at(0x5429e60c38110092ULL)[0] - 200.0f) < 1e-4f);

    // An explicit higher overlay with stack_by_rarity.enabled = false (even with empty items) disables lower layers,
    // while an overlay omitting stack_by_rarity leaves the lower layer enabled.
    const fs::path unrelated_file = tmp.path / "unrelated" / "items-tuning.json";
    const fs::path disable_file = tmp.path / "disable" / "items-tuning.json";
    write_file(unrelated_file, "{}\n");
    write_file(disable_file, R"({ "stack_by_rarity": { "enabled": false } })");
    const auto still_on = aoc::items::ItemsTuning::load_layered({core_file, content_file, qol_file, unrelated_file});
    assert(still_on.stack_by_rarity.enabled);
    const auto turned_off = aoc::items::ItemsTuning::load_layered({core_file, content_file, qol_file, disable_file});
    assert(!turned_off.stack_by_rarity.enabled);

    std::cout << "test_items_tuning_layered: ok\n";
    return 0;
}
