// Runtime config-overlay resolution (util/runtime_paths.h): --config-overlay / AOC_CONFIG_OVERLAYS.
// Verifies overlay precedence (last wins), fallback to base config/, leading "config/" normalization,
// absolute-path passthrough, layered resolve_config_files(), and env-var splitting. No database.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "util/runtime_paths.h"

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("aoc_test_config_overlay_" + tag + "_" + std::to_string(nonce));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void touch(const fs::path& file, const std::string& content = "{}") {
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out << content;
}

}  // namespace

int main() {
    // 1. Environment variable parsing.
    {
        assert(aoc::util::parse_config_overlay_env("").empty());
#ifdef _WIN32
        const auto parsed = aoc::util::parse_config_overlay_env(";a;b;;c;");
#else
        const auto parsed = aoc::util::parse_config_overlay_env(":a:b::c:");
#endif
        assert(parsed.size() == 3 && parsed[0] == "a" && parsed[1] == "b" && parsed[2] == "c");
    }

    TempDir tmp("layers");
    const fs::path base = tmp.path / "base";
    const fs::path content = tmp.path / "content";
    const fs::path qol = tmp.path / "qol";

    touch(base / "nodes.json", "base-nodes");
    touch(base / "story-quests.json", "base-quests");
    touch(base / "items-tuning.json", "base-items");
    touch(base / "world" / "data_layers.json", "base-layers");

    touch(content / "story-quests.json", "content-quests");
    touch(content / "items-tuning.json", "content-items");
    touch(content / "monsters" / "populations" / "world-bosses.json", "content-bosses");

    touch(qol / "items-tuning.json", "qol-items");
    touch(qol / "item-givers.json", "qol-givers");

    // 2. Without overlays, everything resolves to base config/.
    aoc::util::set_config_overlays({});
    assert(aoc::util::config_overlays().empty());
    assert(aoc::util::resolve_config_file("story-quests.json", base) == base / "story-quests.json");
    assert(aoc::util::resolve_config_file("config/story-quests.json", base) == base / "story-quests.json");
    assert(aoc::util::resolve_config_file("config/world/data_layers.json", base) == base / "world" / "data_layers.json");

    // 3. With [content, qol] overlays: last overlay wins; missing files fall back down the stack.
    aoc::util::set_config_overlays({content, qol});
    assert(aoc::util::config_overlays().size() == 2);

    // Present in all three -> qol wins.
    assert(aoc::util::resolve_config_file("items-tuning.json", base) == qol / "items-tuning.json");
    assert(aoc::util::resolve_config_file("config/items-tuning.json", base) == qol / "items-tuning.json");

    // Present in base and content -> content wins.
    assert(aoc::util::resolve_config_file("story-quests.json", base) == content / "story-quests.json");
    assert(aoc::util::resolve_config_file("config/story-quests.json", base) == content / "story-quests.json");

    // Present only in qol -> qol wins.
    assert(aoc::util::resolve_config_file("item-givers.json", base) == qol / "item-givers.json");

    // Nested path only in content -> content wins.
    assert(aoc::util::resolve_config_file("config/monsters/populations/world-bosses.json", base) ==
           content / "monsters" / "populations" / "world-bosses.json");

    // Present only in base -> falls back to base.
    assert(aoc::util::resolve_config_file("nodes.json", base) == base / "nodes.json");
    assert(aoc::util::resolve_config_file("world/data_layers.json", base) == base / "world" / "data_layers.json");

    // Present nowhere -> falls back to base path (so caller reports the expected path).
    assert(aoc::util::resolve_config_file("nonexistent.json", base) == base / "nonexistent.json");

    // Absolute paths bypass overlays completely.
    const fs::path explicit_abs = base / "items-tuning.json";
    assert(aoc::util::resolve_config_file(explicit_abs, base) == explicit_abs);

    // 4. Layered resolve_config_files returns all existing layers in base-to-top order.
    {
        const auto layers = aoc::util::resolve_config_files("config/items-tuning.json", base);
        assert((layers == std::vector<fs::path>{
            base / "items-tuning.json",
            content / "items-tuning.json",
            qol / "items-tuning.json"}));
    }
    {
        const auto layers = aoc::util::resolve_config_files("item-givers.json", base);
        assert((layers == std::vector<fs::path>{qol / "item-givers.json"}));
    }
    {
        const auto layers = aoc::util::resolve_config_files("nonexistent.json", base);
        assert(layers.empty());
    }

    aoc::util::set_config_overlays({});
    std::cout << "test_config_overlay: ok\n";
    return 0;
}
