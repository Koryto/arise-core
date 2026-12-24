// Server-owned item stat overrides (config/items-tuning.json "item_stat_overrides", items/items_tuning.h):
// parsing (flat value, 14-slot rarity_min_max, malformed entries skipped without breaking the rest of the file),
// application onto ItemDefinitionCatalog without altering retail exports, worn_stats() through EquipmentService,
// and live StatSheet / crafting_quality_bonus evaluation for the shipped Santa Hat override.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "items/design_catalogs.h"
#include "items/equipment_service.h"
#include "items/items_tuning.h"
#include "stats/stat_design_data.h"
#include "stats/stat_sheet.h"
#include "world/artisan_rating.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#ifndef AOC_REPO_ROOT
#define AOC_REPO_ROOT "."
#endif
#ifndef AOC_GAME_DATA_DIR
#define AOC_GAME_DATA_DIR ""
#endif
#ifndef AOC_TEST_OVERLAY_DIRS
#define AOC_TEST_OVERLAY_DIRS ""
#endif

using namespace aoc;

namespace {

struct MemoryInventory final : items::IInventoryRepository {
    std::optional<items::InventorySnapshot> state;
    std::optional<items::InventorySnapshot> load(const std::string&) const override { return state; }
    void save(const items::InventorySnapshot& snapshot) override { state = snapshot; }
};

bool approx(double a, double b, double eps = 1e-4) { return std::abs(a - b) <= eps; }

std::vector<std::filesystem::path> parse_test_overlays() {
    std::vector<std::filesystem::path> overlays;
    const std::string raw = AOC_TEST_OVERLAY_DIRS;
    size_t pos = 0;
    while (pos <= raw.size()) {
        const size_t sep = raw.find('|', pos);
        const std::string part = raw.substr(pos, sep == std::string::npos ? sep : sep - pos);
        if (!part.empty()) overlays.emplace_back(part);
        if (sep == std::string::npos) break;
        pos = sep + 1;
    }
    return overlays;
}

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const std::filesystem::path data_root =
        std::string(AOC_GAME_DATA_DIR).empty() ? root : std::filesystem::path(AOC_GAME_DATA_DIR);
    const std::filesystem::path design = data_root / "design";
    if (!std::filesystem::is_regular_file(design / "item-definitions.json")) {
        std::cout << "SKIP test_item_stat_overrides (no design/item-definitions.json at " << design.string() << ")\n";
        return 0;
    }

    constexpr uint64_t kSantaHat = 0x5429e75b14a60000ULL;
    constexpr uint64_t kCraftingQualityRating = 0x5429e5240c970003ULL;
    constexpr uint64_t kLuckRating = 0x5429e60c38110092ULL;
    constexpr uint64_t kLuck = 0x5429e60c37c20091ULL;
    constexpr uint64_t kMoveSpeedMult = 0x6357c09a5679ULL;

    auto catalogs = items::DesignCatalogs::load(design);
    // Retail export stays untouched: Santa Hat carries no stats before tuning is applied.
    assert(catalogs.definitions.at(kSantaHat).stats.empty());

    // Malformed entries are skipped individually; valid flat and rarity_min_max entries still load and apply.
    {
        auto copy = catalogs.definitions;
        const auto path = std::filesystem::temp_directory_path() / "test_item_stat_overrides_edges.json";
        std::ofstream(path) << R"({
            "item_stat_overrides": [
                { "item_id": "0x0", "stats": [ { "stat_id": "0x6357c09a5679", "value": 0.1 } ] },
                { "item_id": "0x5429e75b14a60000", "stats": [] },
                { "item_id": "0x5429e75b14a60000", "stats": [ { "stat_id": "0x6357c09a5679", "value": 0.1, "rarity_min_max": [0,0,0,0,0,0,0,0,0,0,0,0,0,0] } ] },
                { "item_id": "0x5429e75b14a60000", "stats": [ { "stat_id": "0x6357c09a5679", "rarity_min_max": [1, 2, 3] } ] },
                { "item_id": "0x5429e75b14a60000", "stats": [ { "stat_id": "0x6357c09a5679", "value": 0.05 }, { "stat_id": "0x6357c09a5679", "value": 0.10 } ] },
                { "item_id": "0xdeadbeef12345678", "name": "Unknown", "stats": [ { "stat_id": "0x6357c09a5679", "value": 0.05 } ] },
                { "item_id": "0x5429e75b14a60000", "name": "CurveCheck", "stats": [
                    { "stat_id": "0x5429e60c38110092", "rarity_min_max": [100,100, 150,150, 200,200, 250,250, 300,300, 400,400, 400,400] }
                ] }
            ]
        })";
        const auto parsed = items::ItemsTuning::load(path);
        std::filesystem::remove(path);
        assert(parsed.item_stat_overrides.size() == 2);
        assert(parsed.apply_stat_overrides(copy) == 1);
        assert(approx(*copy.stat_value(kSantaHat, kLuckRating, 1), 100.0));
        assert(approx(*copy.stat_value(kSantaHat, kLuckRating, 16), 200.0));
        assert(approx(*copy.stat_value(kSantaHat, kLuckRating, 71), 400.0));
    }

    // Shipped config/items-tuning.json (layered across configured test overlays when present):
    // Santa Hat carries Crafting Quality Rating, LuckRating and MoveSpeedMult.
    const auto overlays = parse_test_overlays();
    std::vector<std::filesystem::path> tuning_files;
    if (std::filesystem::is_regular_file(root / "config" / "items-tuning.json"))
        tuning_files.push_back(root / "config" / "items-tuning.json");
    for (const auto& dir : overlays) {
        const auto candidate = dir / "items-tuning.json";
        if (std::filesystem::is_regular_file(candidate)) tuning_files.push_back(candidate);
    }
    const auto tuning = items::ItemsTuning::load_layered(tuning_files);
    if (overlays.empty()) {
        assert(tuning.item_stat_overrides.empty());
        std::cout << "PASS test_item_stat_overrides (standalone core stub; edge parser verified)\n";
        return 0;
    }
    assert(tuning.apply(catalogs.definitions) == 8);
    assert(tuning.apply_stat_overrides(catalogs.definitions) >= 1);

    // Quality 1 (Common) and Quality 71 (Legendary) both yield the flat stats; MoveSpeedMult is not rounded to 0.
    for (uint32_t quality : {1u, 16u, 71u}) {
        const auto crafting = catalogs.definitions.stat_value(kSantaHat, kCraftingQualityRating, quality);
        const auto luck = catalogs.definitions.stat_value(kSantaHat, kLuckRating, quality);
        const auto speed = catalogs.definitions.stat_value(kSantaHat, kMoveSpeedMult, quality);
        assert(crafting && approx(*crafting, 316.0));
        assert(luck && approx(*luck, 200.0));
        assert(speed && approx(*speed, 0.05));
    }

    // Equip Santa Hat via EquipmentService and verify worn_stats() delivers all three stats.
    MemoryInventory repository;
    items::EquipmentService service(catalogs, repository);
    unsigned serial = 0;
    const auto next_id = [&] {
        std::ostringstream out;
        out << std::hex << std::setw(32) << std::setfill('0') << ++serial;
        return out.str();
    };
    service.prepare_durable_equipment("crafter", "Bard", 70, next_id, 1000);
    const auto equipped = service.equip_new_item("crafter", "Bard", 70, kSantaHat, items::EquipSlot::Helmet, next_id, 2000);

    std::map<uint64_t, float> worn;
    for (const auto& stat : service.worn_stats(equipped.inventory)) worn[stat.stat_id] += stat.value;
    assert(approx(worn[kCraftingQualityRating], 316.0));
    assert(approx(worn[kLuckRating], 200.0));
    assert(approx(worn[kMoveSpeedMult], 0.05));

    // Verify end-to-end StatSheet evaluation: MoveSpeedMult = 1.05, Luck > 0, Crafting Quality = +3.0.
    const auto stat_data = stats::StatDesignData::load({
        (design / "stat-definitions.json").string(),
        (design / "stat-initializers.json").string(),
        (design / "stat-equations.json").string(),
        (design / "stat-curves.json").string(),
        (design / "stat-formulas.json").string(),
    });
    stats::StatSheetInput input{"Bard", 1};
    for (const auto& [id, value] : worn) input.equipment.emplace_back(id, value);

    stats::StatSheet sheet(stat_data, input);
    assert(approx(sheet.value(kMoveSpeedMult), 1.05, 1e-4));
    assert(approx(sheet.value(kLuckRating), 200.0, 1e-4));
    assert(sheet.value(kLuck) > 0.04f && sheet.value(kLuck) < 0.05f);
    assert(approx(world::crafting_quality_bonus(stat_data, input, "Weaponsmithing"), 3.0, 1e-4));
    assert(approx(world::crafting_quality_bonus(stat_data, input, "Tailoring"), 3.0, 1e-4));

    std::cout << "PASS test_item_stat_overrides (Santa Hat: CraftingQuality +3.0, LuckRating +200 -> Luck "
              << sheet.value(kLuck) << ", MoveSpeedMult " << sheet.value(kMoveSpeedMult) << ")\n";
    return 0;
}
