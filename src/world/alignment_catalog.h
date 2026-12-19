#pragma once
// Which alignments a character class starts with (docs/abilities.md).
//
// `design generator export` reads every class's
// `ABaseCharacter::StartingAlignments` out of the running client and writes
// `character-alignments.json`; the player pawn's class starts as `Player` and
// `NonCombatant`. The server replicates that set, because only the authority
// applies starting alignments and a client without them has no relationship
// to anyone at all.
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

struct StartingAlignments {
    std::string class_name;             // the blueprint class, e.g. "PlayerPawn_C"
    std::vector<uint64_t> alignments;   // the records it starts with, in order
    std::vector<std::string> names;     // their record names, for the log
};

class AlignmentCatalog {
public:
    // The class the server's own characters use; the client spawns them as
    // this blueprint, so its starting alignments are the player's.
    static constexpr const char* kPlayerClass = "PlayerPawn_C";

    static AlignmentCatalog load(const std::filesystem::path& path);

    bool empty() const { return characters_.empty(); }
    size_t size() const { return characters_.size(); }

    const StartingAlignments* find(std::string_view class_name) const;
    const StartingAlignments* player() const { return find(kPlayerClass); }

private:
    std::vector<StartingAlignments> characters_;
};
}
