// The GM command catalog (features/gm_tools/data/command_catalog.h) against the registrations: every `!` command the
// server registers has exactly one entry, every entry is registered, a development command is one in both, and every
// entry names known powers, so no command falls back to needing every power by being forgotten.
#include "features/gm_tools/data/command_catalog.h"
#include "features/gm_tools/data/permissions.h"

#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>

using namespace aoc::gm_tools;

int main() {
    const std::filesystem::path root(AOC_REPO_ROOT);
    // name -> registered with add_dev_command
    std::map<std::string, bool> registered;
    const std::regex registration(R"re((add|add_dev_command)\(\s*\{\s*"(![a-z]+)")re");
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root / "src")) {
        if (!entry.is_regular_file()) continue;
        const auto path = entry.path().generic_string();
        if (path.find("/src/tests/") != std::string::npos) continue;
        const auto ext = entry.path().extension().string();
        if (ext != ".inl" && ext != ".cpp" && ext != ".h") continue;
        std::ifstream in(entry.path(), std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        const auto body = text.str();
        for (std::sregex_iterator it(body.begin(), body.end(), registration), end; it != end; ++it) {
            const auto name = (*it)[2].str();
            const bool dev = (*it)[1].str() == "add_dev_command";
            const auto [at, fresh] = registered.emplace(name, dev);
            if (!fresh) assert(at->second == dev);  // registered twice (a helper per build) must agree
        }
    }
    assert(registered.size() > 130);

    std::set<std::string> known_powers;
    for (const auto& cap : capabilities()) known_powers.insert(cap.id);
    const std::set<std::string> powerless{"!help", "!mounts", "!mobs"};
    std::set<std::string> cataloged;
    for (const auto& info : command_catalog()) {
        assert(cataloged.insert(info.name).second);  // one entry per command
        const auto found = registered.find(info.name);
        if (found == registered.end()) std::cerr << "catalog names an unregistered command: " << info.name << "\n";
        assert(found != registered.end());
        if (found->second != info.dev) std::cerr << info.name << ": dev flag differs from its registration\n";
        assert(found->second == info.dev);
        assert(!info.category.empty());
        if (info.capability.empty()) assert(powerless.count(info.name));
        else assert(known_powers.count(info.capability));
        for (const auto& cap : command_base_capabilities(info.name)) assert(known_powers.count(cap));
        // Nothing in the catalog falls back to every power for its plainest form.
        assert(command_base_capabilities(info.name).size() < known_powers.size() - 1 || info.capability == "testing.run");
        for (const auto& arg : info.args) {
            assert(!arg.name.empty());
            if (arg.kind == CommandArgKind::Choice || arg.kind == CommandArgKind::Toggle) assert(!arg.choices.empty());
        }
        // A form's power never asks less than the plainest one's area: the rule's answer names known powers.
        if (info.rule) {
            for (const auto& words : std::vector<std::vector<std::string>>{{info.name}, {info.name, "list"}, {info.name, "x", "1"}})
                for (const auto& cap : info.rule(words))
                    assert(cap.empty() || known_powers.count(cap));
        }
    }
    for (const auto& [name, dev] : registered) {
        if (!cataloged.count(name)) std::cerr << "registered command missing from the catalog: " << name << "\n";
        assert(cataloged.count(name));
    }
    // `!nodelevel <node> 0 force` (the guard on a fall to Wilderness, a server choice of 2026-11-18): the catalog names the third word, an optional
    // text, and the form that sets a level with it still needs the write power.
    {
        const auto* nodelevel = find_command("!nodelevel");
        assert(nodelevel && nodelevel->args.size() == 3);
        assert(nodelevel->args[2].name == "force" && nodelevel->args[2].kind == CommandArgKind::Text && !nodelevel->args[2].required);
        const auto powers = nodelevel->rule({"!nodelevel", "Winstead", "0", "force"});
        assert(std::find(powers.begin(), powers.end(), "world.edit") != powers.end());

        // The chat table's usage line (node_commands.inl) names the same word in its own: a GM who reads `!help` finds `0 force` there, not only in
        // the refusal's text. The catalog's third argument is the source of the word.
        std::ifstream in(root / "src/net/game_server/node_commands.inl", std::ios::binary);
        assert(in);
        std::stringstream file;
        file << in.rdbuf();
        const auto body = file.str();
        std::smatch line;
        const std::regex usage_line(R"re(add\(\{\s*"!nodelevel",\s*"([^"]*)")re");
        assert(std::regex_search(body, line, usage_line));
        const auto usage = line[1].str();
        if (usage.find("[" + nodelevel->args[2].name + "]") == std::string::npos)
            std::cerr << "!nodelevel's chat usage line does not name the catalog's `" << nodelevel->args[2].name << "` word: " << usage << "\n";
        assert(usage.find("[" + nodelevel->args[2].name + "]") != std::string::npos);
    }
    std::cout << "command catalog: " << cataloged.size() << " commands, each registered once with its power and arguments\n";
    return 0;
}
