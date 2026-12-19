#include "world/mount_query_resolver.h"

#include <algorithm>
#include <cctype>
#include <charconv>

namespace aoc::world {

MountQueryResolver::MountQueryResolver(const MountCatalog& catalog, KindLookup kind_lookup)
    : catalog_(catalog), kind_lookup_(std::move(kind_lookup)) {}

std::string MountQueryResolver::label_of(const MountClass& mount) {
    return mount.display_name.empty() ? mount.name : mount.display_name;
}

bool MountQueryResolver::is_player_ownable(const MountClass& mount) {
    if (!mount.in_client) return false;
    if (mount.name.rfind("Vehicle_", 0) == 0 || mount.name.rfind("Test_", 0) == 0 ||
        mount.name.rfind("MonsterCoin_", 0) == 0) {
        return false;
    }
    return true;
}

std::string MountQueryResolver::to_lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string_view MountQueryResolver::trim(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    return text;
}

std::vector<const MountClass*> MountQueryResolver::match(std::string_view raw_filter) const {
    const std::string filter = to_lower(trim(raw_filter));
    std::vector<const MountClass*> out;
    for (const auto& mount : catalog_.all()) {
        if (!is_player_ownable(mount)) continue;
        if (!filter.empty()) {
            const std::string kind = kind_lookup_ ? to_lower(kind_lookup_(mount.item_id)) : std::string{};
            const bool kind_hit = !kind.empty() && filter == kind;
            const bool label_hit = to_lower(label_of(mount)).find(filter) != std::string::npos;
            const bool name_hit = to_lower(mount.name).find(filter) != std::string::npos;
            if (!kind_hit && !label_hit && !name_hit) continue;
        }
        out.push_back(&mount);
    }
    std::sort(out.begin(), out.end(), [](const MountClass* a, const MountClass* b) {
        const std::string la = label_of(*a);
        const std::string lb = label_of(*b);
        if (la != lb) return la < lb;
        return a->name < b->name;
    });
    return out;
}

MountQueryResolver::Resolution MountQueryResolver::resolve_single(
    std::string_view raw_query, const std::vector<uint64_t>& numbered_choices) const {
    const std::string_view trimmed = trim(raw_query);
    if (trimmed.empty()) {
        return {nullptr, {}, "Missing mount argument"};
    }
    const std::string query = to_lower(trimmed);

    if (query[0] == '#') {
        uint32_t number = 0;
        const char* const begin = query.data() + 1;
        const char* const end = query.data() + query.size();
        const auto parsed = std::from_chars(begin, end, number);
        if (parsed.ec != std::errc{} || parsed.ptr != end || number == 0 || number > numbered_choices.size()) {
            return {nullptr, {}, "Pick a number from the last !mounts list"};
        }
        const uint64_t item_id = numbered_choices[number - 1];
        const auto* mount = catalog_.find(item_id);
        if (!mount) return {nullptr, {}, "Pick a number from the last !mounts list"};
        if (!mount->in_client) {
            return {nullptr, {}, label_of(*mount) + " is not in the installed client"};
        }
        return {mount, {}, {}};
    }

    if (query.rfind("0x", 0) == 0) {
        uint64_t by_id = 0;
        const char* const begin = query.data() + 2;
        const char* const end = query.data() + query.size();
        const auto parsed = std::from_chars(begin, end, by_id, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != end) {
            return {nullptr, {}, "\"" + std::string(trimmed) + "\" is not a mount's record id"};
        }
        const auto* mount = catalog_.find(by_id);
        if (!mount) {
            return {nullptr, {}, "\"" + std::string(trimmed) + "\" is not a mount's record id"};
        }
        if (!mount->in_client) {
            return {nullptr, {}, label_of(*mount) + " is not in the installed client"};
        }
        return {mount, {}, {}};
    }

    auto found = match(trimmed);
    if (found.empty()) {
        return {nullptr, {}, "No mount matches \"" + std::string(trimmed) + "\""};
    }
    if (found.size() == 1) {
        return {found.front(), {}, {}};
    }

    // Break substring ties when the caller typed an exact design record name
    // (e.g. "Mount_Mayor_Winstead" when another record shares that prefix).
    std::vector<const MountClass*> exact_record;
    for (const auto* mount : found) {
        if (to_lower(mount->name) == query) exact_record.push_back(mount);
    }
    if (exact_record.size() == 1) {
        return {exact_record.front(), {}, {}};
    }
    return {nullptr, std::move(found), {}};
}

} // namespace aoc::world
