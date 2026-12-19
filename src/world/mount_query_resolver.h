#pragma once
// ============================================================================
//  world/mount_query_resolver.h
//
//  Resolves GM chat-command mount queries (`!mounts`, `!givemount`,
//  `!summonmount`) against MountCatalog:
//    - `#n`   -> 1-based pick from the connection's last numbered mount list
//    - `0x..` -> exact item record id lookup
//    - text   -> case-insensitive match against mount kind, display name, or
//                record name (exact record-name match breaks prefix ties;
//                multiple matches return the candidate list for disambiguation)
//
//  Kept independent of GameServer so the parsing and matching rules are
//  directly unit-tested without spinning up networking or storage.
// ============================================================================
#include "world/mount_catalog.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world {

class MountQueryResolver {
public:
    using KindLookup = std::function<std::string(uint64_t)>;

    struct Resolution {
        const MountClass* mount = nullptr;
        std::vector<const MountClass*> ambiguous;
        std::string error;

        bool matched() const { return mount != nullptr; }
    };

    explicit MountQueryResolver(const MountCatalog& catalog, KindLookup kind_lookup = {});

    // Display name when present, otherwise the design record name.
    static std::string label_of(const MountClass& mount);

    // Mounts a player can own and summon in the shipping client: present in the
    // installed paks and excluding ships (`Vehicle_`), test stubs (`Test_`),
    // and monster coins (`MonsterCoin_`).
    static bool is_player_ownable(const MountClass& mount);

    // Case-insensitive search across mount kind, display name, and record name,
    // sorted alphabetically by `label_of`.
    std::vector<const MountClass*> match(std::string_view raw_filter) const;

    // Resolves a single mount argument (`#n`, `0x<hex>`, or name/filter) for
    // commands that act on exactly one mount (such as `!summonmount`).
    Resolution resolve_single(std::string_view raw_query, const std::vector<uint64_t>& numbered_choices) const;

private:
    static std::string to_lower(std::string_view text);
    static std::string_view trim(std::string_view text);

    const MountCatalog& catalog_;
    KindLookup kind_lookup_;
};

} // namespace aoc::world
