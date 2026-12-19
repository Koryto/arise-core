#include "net/skill_command.h"

#include "stats/stat_sheet.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <map>
#include <set>
#include <utility>
#include <optional>

namespace aoc::net {

namespace {

bool owns(const std::vector<OwnedRank>& owned, uint64_t tree, uint64_t rank) {
    return std::any_of(owned.begin(), owned.end(),
                       [&](const OwnedRank& held) { return held.tree == tree && held.rank == rank; });
}

// The point type a tree's ranks cost: the class tree Combat_Archetype, the
// Universal tree Combat_Stamina, a weapon tree Combat_Weapon (how many is the
// rank's own SkillCost, rank_points).
std::string point_type_of(const std::string& tree_name) {
    if (abilities::SkillTreeCatalog::is_weapon_tree(tree_name)) return "Combat_Weapon";
    return tree_name == abilities::SkillTreeCatalog::kUniversalTree ? "Combat_Stamina" : "Combat_Archetype";
}

void append_entries(const abilities::SkillTree& tree, bool weapon_tree, const std::string& point_type,
                    std::vector<SkillEntry>& out) {
    // A weapon tree stacks the same skill over several nodes (three
    // Finisher_Damage picks) and grants its accuracy ranks by itself: the
    // repeats are told apart as "<name>#2", "<name>#3" in node order, and the
    // automatic nodes are left out.
    std::map<std::string, int> seen;
    const auto named = [&](const std::string& name) {
        if (!weapon_tree) return name;
        const int nth = ++seen[name];
        return nth == 1 ? name : name + "#" + std::to_string(nth);
    };
    const auto passive = [](const std::vector<abilities::SkillRank>& ranks) {
        return !ranks.empty() && std::all_of(ranks.begin(), ranks.end(), [](const auto& rank) { return rank.effect != 0; });
    };
    for (const auto& node : tree.nodes) {
        if (weapon_tree && node.auto_granted) continue;
        if (node.skill && !node.ranks.empty()) {
            out.push_back({tree.id, tree.leveling_type, tree.leveling_type_type, node.skill, named(node.name),
                           node.ranks, passive(node.ranks), {}, {}, node.auto_granted, point_type});
            continue;
        }
        for (const auto& choice : node.choices) {
            if (!choice.skill || choice.ranks.empty()) continue;
            SkillEntry entry{tree.id, tree.leveling_type, tree.leveling_type_type, choice.skill, named(choice.name),
                             choice.ranks, passive(choice.ranks), {}, {}, node.auto_granted, point_type};
            for (const auto& other : node.choices)
                if (other.skill != choice.skill) {
                    entry.rivals.push_back(other.skill);
                    entry.rival_names.push_back(other.name);
                }
            out.push_back(std::move(entry));
        }
    }
}

// The rank of `!skill set`: digits and nothing after them. `1e30` and `1,5` are not rank 1, and `-1` is not a refund.
std::optional<int> rank_word(const std::string& word) {
    int value = 0;
    const char* const end = word.data() + word.size();
    if (word.empty() || !std::isdigit(static_cast<unsigned char>(word.front()))) return std::nullopt;
    const auto parsed = std::from_chars(word.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end) return std::nullopt;
    return value;
}

abilities::SkillGrant grant_of(const abilities::SkillTreeCatalog& catalog, const SkillEntry& entry,
                               const abilities::SkillRank& rank) {
    abilities::SkillGrant grant;
    grant.tree = entry.tree;
    grant.tree_type = catalog.tree_type();
    grant.rank = rank.id;
    grant.rank_type = catalog.rank_type();
    grant.leveling = entry.leveling;
    grant.leveling_type = entry.leveling_type;
    grant.ability = rank.ability;
    grant.skill_name = entry.name;
    return grant;
}

bool ends_with_ci(const std::string& text, const std::string& tail) {
    return text.size() >= tail.size() && stats::ci_equals(std::string_view(text).substr(text.size() - tail.size()), tail);
}

}  // namespace

std::vector<SkillEntry> skills_for(const abilities::SkillTreeCatalog& catalog, const std::string& class_name,
                                   const std::string& weapon_line) {
    std::vector<SkillEntry> out;
    for (const std::string tree_name : {class_name, std::string(abilities::SkillTreeCatalog::kUniversalTree), weapon_line}) {
        if (tree_name.empty()) continue;
        const auto* tree = catalog.find(tree_name);
        if (!tree) continue;
        append_entries(*tree, tree_name == weapon_line && tree_name != class_name, point_type_of(tree_name), out);
    }
    return out;
}

std::vector<SkillEntry> entries_of_tree(const abilities::SkillTree& tree) {
    std::vector<SkillEntry> out;
    append_entries(tree, abilities::SkillTreeCatalog::is_weapon_tree(tree), point_type_of(tree.name), out);
    return out;
}

std::vector<OwnedRank> ranks_standing(const abilities::SkillTreeCatalog& catalog, const std::vector<OwnedRank>& owned,
                                      const std::string& weapon_line) {
    std::vector<OwnedRank> out;
    for (const auto& rank : owned) {
        const auto* tree = catalog.find_by_id(rank.tree);
        if (tree && abilities::SkillTreeCatalog::is_weapon_tree(*tree) && tree->name != weapon_line) continue;
        out.push_back(rank);
    }
    return out;
}

const SkillEntry* find_skill(const std::vector<SkillEntry>& skills, const std::string& word) {
    for (const auto& entry : skills)
        if (stats::ci_equals(entry.name, word)) return &entry;
    const SkillEntry* found = nullptr;
    for (const auto& entry : skills)
        if (ends_with_ci(entry.name, "_" + word)) {
            if (found) return nullptr;   // two match: say it plainly instead of guessing
            found = &entry;
        }
    return found;
}

int ranks_owned(const SkillEntry& entry, const std::vector<OwnedRank>& owned) {
    int count = 0;
    for (const auto& rank : entry.ranks) count += owns(owned, entry.tree, rank.id) ? 1 : 0;
    return count;
}

int rank_points(const abilities::SkillRank& rank) {
    int total = 0;
    for (const auto& cost : rank.cost_points) total += cost.quantity;
    return total;
}

int points_spent(const std::vector<SkillEntry>& skills, const SkillEntry& entry, const std::vector<OwnedRank>& owned) {
    int spent = 0;
    for (const auto& other : skills) {
        if (other.automatic || other.point_type != entry.point_type || other.leveling != entry.leveling) continue;
        for (const auto& rank : other.ranks)
            if (owns(owned, other.tree, rank.id)) spent += rank_points(rank);  // a free choice costs 0
    }
    return spent;
}

SkillChange plan_set(const abilities::SkillTreeCatalog& catalog, const std::vector<SkillEntry>& skills,
                     const SkillEntry& entry, const std::vector<OwnedRank>& owned, int rank) {
    SkillChange change;
    if (rank < 0 || rank > static_cast<int>(entry.ranks.size())) {
        change.refused = entry.name + " has " + std::to_string(entry.ranks.size()) + " rank(s)";
        return change;
    }
    if (rank > 0)
        for (const auto& rival : skills) {
            if (std::find(entry.rivals.begin(), entry.rivals.end(), rival.skill) == entry.rivals.end()) continue;
            if (ranks_owned(rival, owned) > 0) {
                change.refused = entry.name + " is one of a choice: refund " + rival.name + " first";
                return change;
            }
        }
    for (int i = 0; i < static_cast<int>(entry.ranks.size()); ++i) {
        const auto& one = entry.ranks[static_cast<size_t>(i)];
        const bool want = i < rank, have = owns(owned, entry.tree, one.id);
        if (want && !have) change.buy.push_back(grant_of(catalog, entry, one));
        if (!want && have) change.refund.push_back(grant_of(catalog, entry, one));
    }
    return change;
}

std::string owns_line(const abilities::SkillTreeCatalog& catalog, const std::string& who,
                      const std::vector<uint64_t>& owned) {
    std::string passives;
    size_t count = 0;
    for (const auto rank_id : owned) {
        const auto* rank = catalog.rank_by_id(rank_id);
        if (!rank || !rank->effect) continue;
        const auto skill = catalog.skill_of_rank(rank_id);
        const auto name = skill ? catalog.skill_name(*skill) : std::string();
        char id[24];
        std::snprintf(id, sizeof(id), "%#llx", static_cast<unsigned long long>(rank_id));
        passives += (passives.empty() ? "" : ", ") + (name.empty() ? std::string("?") : name) + "=" + id;
        ++count;
    }
    return "[Skills] " + who + " owns " + std::to_string(owned.size()) + " ranks, " + std::to_string(count) +
           " passive: " + (passives.empty() ? std::string("none") : passives);
}

void SkillCommand::run(const std::string& client_key, const std::vector<std::string>& words) {
    const auto who = sink_.owner(client_key);
    if (!who) return sink_.reply(client_key, "No character session");
    const auto& catalog = catalog_();
    auto skills = skills_for(catalog, who->class_name, who->weapon_line);
    if (skills.empty()) return sink_.reply(client_key, "No skill tree for " + who->class_name);
    // A weapon in the other hand is not drawn, yet its picks are bought by name
    // all the same (a test setup does it before the first swap): the carried
    // weapons' trees are searched when the drawn one does not have the name.
    if (words.size() >= 2 && !find_skill(skills, words[1])) {
        std::vector<SkillEntry> found;
        std::set<std::string> seen{who->weapon_line};
        for (const auto& line : who->carried_lines) {
            const auto* tree = seen.insert(line).second ? catalog.find(line) : nullptr;
            if (!tree || !abilities::SkillTreeCatalog::is_weapon_tree(*tree)) continue;
            auto entries = entries_of_tree(*tree);
            if (const auto* hit = find_skill(entries, words[1])) found.push_back(*hit);
        }
        if (found.size() == 1) skills.push_back(found.front());
    }
    const std::string what = words.empty() ? std::string("list") : words[0];

    if (stats::ci_equals(what, "list")) {
        std::string held, open;
        for (const auto& entry : skills) {
            if (!entry.passive) continue;
            const int have = ranks_owned(entry, who->ranks);
            const auto text = entry.name + " " + std::to_string(have) + "/" + std::to_string(entry.ranks.size());
            (have ? held : open) += ((have ? held : open).empty() ? "" : ", ") + text;
        }
        sink_.reply(client_key, "Passives owned: " + (held.empty() ? std::string("none") : held));
        sink_.reply(client_key, "Passives not owned: " + (open.empty() ? std::string("none") : open));
        std::string pools;
        std::set<std::pair<std::string, uint64_t>> shown;
        for (const auto& entry : skills) {
            if (entry.automatic || !shown.insert({entry.point_type, entry.leveling}).second) continue;
            const auto granted = sink_.points_granted(client_key, entry);
            if (!granted) continue;
            pools += (pools.empty() ? "" : ", ") + entry.point_type + " " + std::to_string(points_spent(skills, entry, who->ranks)) +
                     "/" + std::to_string(*granted) + " spent";
        }
        if (!pools.empty()) sink_.reply(client_key, "Skill points: " + pools);
        return;
    }
    if (stats::ci_equals(what, "clear")) {
        const bool everything = words.size() > 1 && stats::ci_equals(words[1], "all");
        if (words.size() > 1 && !everything) return sink_.reply(client_key, "Usage: !skill clear [all]");
        SkillChange change;
        std::set<uint64_t> trees;
        for (const auto& held : who->ranks) trees.insert(held.tree);
        for (const auto tree_id : trees) {
            const auto* tree = catalog.find_by_id(tree_id);
            if (!tree || (!everything && !abilities::SkillTreeCatalog::is_weapon_tree(*tree))) continue;
            for (const auto& entry : entries_of_tree(*tree)) {
                if (entry.automatic) continue;
                for (const auto& rank : entry.ranks)
                    if (owns(who->ranks, entry.tree, rank.id)) change.refund.push_back(grant_of(catalog, entry, rank));
            }
        }
        if (change.refund.empty()) return sink_.reply(client_key, "Nothing to refund");
        const auto refunded = change.refund.size();
        sink_.apply(client_key, change);
        return sink_.reply(client_key, std::to_string(refunded) + " rank(s) refunded (" +
                                           (everything ? "every tree" : "weapon trees") + ")");
    }
    if (words.size() < 2) return sink_.reply(client_key, "Usage: !skill list | buy <skill> | refund <skill> | set <skill> <rank> | clear [all]");
    const auto* entry = find_skill(skills, words[1]);
    if (!entry) return sink_.reply(client_key, "No single skill \"" + words[1] + "\" in the " + who->class_name +
                                                   ", Universal or drawn weapon tree (!skill list)");
    const int have = ranks_owned(*entry, who->ranks);
    int rank = have;
    if (stats::ci_equals(what, "buy")) rank = have + 1;
    else if (stats::ci_equals(what, "refund")) rank = have - 1;
    else if (stats::ci_equals(what, "set")) {
        std::optional<int> asked;
        if (words.size() >= 3) asked = rank_word(words[2]);
        if (!asked) return sink_.reply(client_key, "Usage: !skill set <skill> <rank>");
        rank = *asked;
    } else {
        return sink_.reply(client_key, "Usage: !skill list | buy <skill> | refund <skill> | set <skill> <rank> | clear [all]");
    }
    if (rank < 0) return sink_.reply(client_key, entry->name + " is not owned");
    // A skill stacked over nodes is Name, Name#2, Name#3, one rank each: buying a
    // full node again names the next one rather than "has 1 rank(s)".
    if (stats::ci_equals(what, "buy") && have == static_cast<int>(entry->ranks.size())) {
        const auto hash = entry->name.rfind('#');
        int n = 1;
        if (hash != std::string::npos)
            std::from_chars(entry->name.data() + hash + 1, entry->name.data() + entry->name.size(), n);
        const auto next_name = entry->name.substr(0, hash) + "#" + std::to_string(n + 1);
        std::string text = entry->name + " is at its top rank (" + std::to_string(have) + "/" + std::to_string(have) + ")";
        if (const auto* next = find_skill(skills, next_name); next && next->tree == entry->tree)
            text += "; the next pick is " + next->name +
                    (ranks_owned(*next, who->ranks) == static_cast<int>(next->ranks.size()) ? " (owned)" : "");
        return sink_.reply(client_key, text);
    }
    const auto change = plan_set(catalog, skills, *entry, who->ranks, rank);
    // An owned rank asked for again: the client lost the server's state, so resend what it owns.
    if (have > 0 && (!change.refused.empty() || (change.buy.empty() && change.refund.empty())))
        sink_.resync(client_key, entry->tree, catalog.tree_type());
    if (!change.refused.empty()) return sink_.reply(client_key, change.refused);
    if (change.buy.empty() && change.refund.empty())
        return sink_.reply(client_key, entry->name + " already at rank " + std::to_string(have));
    // A rank past the points handed out would show the client's own counter
    // negative. What a rank costs is its SkillCost (SkillRank::cost_points, 0 for the
    // free choices); the buy is still applied -- the points granted are this
    // server's reading of the leveling data -- and the reply says so.
    std::string warning;
    if (!change.buy.empty() && !entry->automatic)
        if (const auto granted = sink_.points_granted(client_key, *entry)) {
            auto after_owned = who->ranks;
            for (const auto& grant : change.refund)
                after_owned.erase(std::remove_if(after_owned.begin(), after_owned.end(),
                                                 [&](const OwnedRank& held) { return held.tree == grant.tree && held.rank == grant.rank; }),
                                  after_owned.end());
            for (const auto& grant : change.buy) after_owned.push_back({grant.tree, grant.rank});
            const int after = points_spent(skills, *entry, after_owned);
            if (after > *granted)
                warning = ". Warning: " + std::to_string(after) + " " + entry->point_type + " points spent against " +
                          std::to_string(*granted) + " granted, the client's counter may read negative";
        }
    sink_.apply(client_key, change);
    sink_.reply(client_key, entry->name + " now at rank " + std::to_string(rank) + "/" +
                                std::to_string(entry->ranks.size()) + warning);
}

}  // namespace aoc::net
