// GameServer needs a live database, so the hand-over of an NPC's sites to its successor is pinned at the
// source. A population creature that dies and is replaced (respawn.independent_of_corpse) keeps its trade,
// stall, dialogue and harbour talk only if move_population_sites moves every site map keyed by an
// InteractableComponent's ObjectId. Develop added harbour_sites_ beside the MR's successor path and no
// merge hunk joined them (review of MR !126, 2026-10-08): F on a respawned Harbor Master opened nothing.
#undef NDEBUG
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    assert(input);
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

}  // namespace

int main() {
    const std::filesystem::path dir = std::filesystem::path(AOC_REPO_ROOT) / "src/net/game_server";

    // Every `std::map<uint64_t, ...Site> name_sites_;` of the server: one NPC site per InteractableComponent.
    const std::regex declaration(R"(std::map<uint64_t,\s*\w+Site>\s+(\w+_sites_)\s*;)");
    std::vector<std::string> maps;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        const auto ext = entry.path().extension();
        if (ext != ".inl" && ext != ".h") continue;
        const auto text = read_source(entry.path());
        for (std::sregex_iterator it(text.begin(), text.end(), declaration), end; it != end; ++it)
            maps.push_back((*it)[1]);
    }
    // trader, vendor, starter NPC and harbour sites: fewer means the pattern above stopped seeing them.
    assert(maps.size() >= 4);

    const auto population = read_source(dir / "monster_population.cpp");
    const auto begin = population.find("void GameServer::move_population_sites(");
    assert(begin != std::string::npos);
    const auto end = population.find("void GameServer::stand_population_successor(", begin);
    assert(end != std::string::npos);
    const auto body = population.substr(begin, end - begin);

    int missing = 0;
    for (const auto& name : maps) {
        if (body.find("move(" + name + ");") != std::string::npos) continue;
        std::cerr << "move_population_sites does not move " << name << "\n";
        ++missing;
    }
    return missing == 0 ? 0 : 1;
}
