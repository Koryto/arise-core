#pragma once
// A name a game master types for something the world holds -- an
// Emberspring, a settlement, an ability -- compared the one way every GM
// command compares it (docs/chat-commands.md: `!goto`, `!nodelevel`, and
// `!grant`'s fragments): without regard to case, with underscores read as
// spaces, so a record's own name (`NODE_ANV_Kal_Torhum`) and the one the
// game shows (`Kal Torhum`) are typed the same way.
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world {

/// Lower case, underscores as spaces, and no stray spaces: the form a
/// record's names and what was typed are compared in.
std::string fold_name(std::string_view text);

/// What a person means by what they typed. An exact name wins outright:
/// every item one of whose names folds to exactly what was typed. Failing
/// that, a fragment of a name has to pick out exactly one item. One match is
/// `found`; several are the `candidates`, in the order the items were given,
/// for the caller to offer rather than guess between.
template <typename Item>
struct NameMatch {
    const Item* found = nullptr;
    std::vector<const Item*> candidates;
};

/// `names(item)` gives the names an item answers to, as anything a range-for
/// can walk that holds strings or string views.
template <typename Item, typename Names>
NameMatch<Item> match_name(const std::vector<const Item*>& items, std::string_view typed, Names names) {
    NameMatch<Item> out;
    const auto wanted = fold_name(typed);
    if (wanted.empty()) return out;
    const auto any_name = [&](const Item& item, bool exact) {
        for (const auto& name : names(item)) {
            const auto folded = fold_name(name);
            if (exact ? folded == wanted : folded.find(wanted) != std::string::npos) return true;
        }
        return false;
    };
    for (const auto* item : items)
        if (any_name(*item, true)) out.candidates.push_back(item);
    if (out.candidates.empty())
        for (const auto* item : items)
            if (any_name(*item, false)) out.candidates.push_back(item);
    if (out.candidates.size() == 1) {
        out.found = out.candidates.front();
        out.candidates.clear();
    }
    return out;
}

}
