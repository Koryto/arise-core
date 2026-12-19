// util::write_json_file, the one temporary-then-rename JSON write every
// file-drop inbox and the status file share: the file appears whole, an
// existing one is replaced, and a failure throws naming the file and leaves
// neither a temporary nor a changed file behind.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "util/json_file.h"
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>

int main() {
    const auto dir = std::filesystem::temp_directory_path() /
        ("aoc-json-file-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(dir);
    const auto read = [](const std::filesystem::path& path) {
        std::ifstream input(path);
        return nlohmann::json::parse(input);
    };

    // A new file, then the same file replaced; never a temporary left over.
    const auto file = dir / "request.json.result";
    const std::filesystem::path temporary = file.string() + ".tmp";
    aoc::util::write_json_file(file, {{"ok", true}});
    assert(read(file) == (nlohmann::json{{"ok", true}}));
    assert(!std::filesystem::exists(temporary));
    aoc::util::write_json_file(file, {{"ok", false}, {"error", "no"}});
    assert(read(file) == (nlohmann::json{{"ok", false}, {"error", "no"}}));
    assert(!std::filesystem::exists(temporary));

    // The temporary can't be created (no such folder): throws, names the file.
    {
        const auto missing = dir / "no-such-folder" / "status.json";
        bool threw = false;
        try { aoc::util::write_json_file(missing, {{"x", 1}}); }
        catch (const std::runtime_error& ex) {
            threw = true;
            assert(std::string(ex.what()).find(missing.string()) != std::string::npos);
        }
        assert(threw);
    }

    // The temporary is written but the rename fails (a non-empty folder sits
    // where the file goes): throws, and the temporary is removed -- the old
    // inbox copies left `<file>.tmp` behind here.
    {
        const auto blocked = dir / "blocked.json";
        std::filesystem::create_directory(blocked);
        std::ofstream(blocked / "keep") << "x";
        const std::filesystem::path blocked_tmp = blocked.string() + ".tmp";
        bool threw = false;
        try { aoc::util::write_json_file(blocked, {{"x", 1}}); }
        catch (const std::runtime_error&) { threw = true; }
        assert(threw);
        assert(!std::filesystem::exists(blocked_tmp));
        assert(std::filesystem::is_directory(blocked));
    }

    std::filesystem::remove_all(dir);
    std::cout << "test_json_file: ok\n";
    return 0;
}
