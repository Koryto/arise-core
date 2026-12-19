#include "world/mob_spawn.h"
#include "world/monster_catalog.h"
#include "net/character/character_position.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace aoc::world {

namespace {

// The largest `seed <n>`: RandomSeed is an int32 (FCharacterCustomizationSaveData, docs/character-customization-wire.md),
// and every seed in retail's captured looks is under it.
constexpr uint64_t kSeedMax = 2147483647;

std::string lower(std::string value) { return MonsterCatalog::lower(std::move(value)); }

// The number after `seed`: digits only. ChatCommandInvocation::number stops at nine digits and a seed has ten
// (1666920427), so the seed is read here; a sign, a point or a comma is no seed. More than ten digits, leading zeros
// aside, are past the range whatever they are and too many for stoull, so they read as the first number past it.
std::optional<uint64_t> seed_digits(const std::string& word) {
    if (word.empty() || !std::all_of(word.begin(), word.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
        return std::nullopt;
    const auto first = word.find_first_not_of('0');
    if (first == std::string::npos) return uint64_t{0};
    if (word.size() - first > 10) return kSeedMax + 1;
    return std::stoull(word);
}

// Words split on spaces and underscores, so "languid goblin" finds
// Goblin_LanguidGoblin and "grey wolf" finds a display name.
std::vector<std::string> words_of(const std::string& text) {
    std::vector<std::string> words;
    std::string word;
    for (const char c : text) {
        if (c == ' ' || c == '_') {
            if (!word.empty()) words.push_back(word);
            word.clear();
        } else {
            word += c;
        }
    }
    if (!word.empty()) words.push_back(word);
    return words;
}

bool keyword(const net::ChatCommandInvocation& in, size_t index) {
    const auto lowered = lower(in.arguments[index]);
    // `here`, `me` and `target` only after `at`, so no class name loses them.
    const bool anchor = index > 0 && lower(in.arguments[index - 1]) == "at" &&
                        (lowered == "here" || lowered == "me" || lowered == "target");
    // `seed` only before a number, so a class name that has the word keeps it (`seed pod 2`). The number is one either
    // way it reads: seed_digits takes the leading zeros past the 32 characters a decimal stops at.
    const bool seed = lowered == "seed" && index + 1 < in.arguments.size() &&
                      (in.decimal(index + 1) || seed_digits(in.arguments[index + 1]));
    return in.decimal(index) || lowered == "auto" || lowered == "front" || lowered == "at" ||
           lowered == "patrol" || anchor || seed || behaviour_from_word(lowered);
}

// What ends the type: a number or a word `!mob` knows. A behaviour word or
// `patrol` with a plain word after it belongs to a class name:
// `rabid patrol veteran` is Rabid_Patrol_Veteran.
bool option_word(const net::ChatCommandInvocation& in, size_t index) {
    if (!keyword(in, index)) return false;
    const auto lowered = lower(in.arguments[index]);
    if (lowered != "patrol" && !behaviour_from_word(lowered)) return true;
    for (size_t k = index + 1; k < in.arguments.size(); ++k)
        if (!keyword(in, k)) return false;
    return true;
}

// Whether a `!spawn` line starts with a name: its first word is no number, no
// place and no behaviour (`!spawn passive` names nothing).
bool spawn_names_something(const net::ChatCommandInvocation& in) {
    return net::spawn_has_archetype(in) && !behaviour_from_word(in.arguments[0]);
}

std::string without_class_suffix(const std::string& lowered) {
    return lowered.size() > 2 && lowered.compare(lowered.size() - 2, 2, "_c") == 0
        ? lowered.substr(0, lowered.size() - 2) : lowered;
}

} // namespace

const char* behaviour_name(MobBehaviour behaviour) {
    switch (behaviour) {
    case MobBehaviour::Data: return "data";
    case MobBehaviour::Hostile: return "hostile";
    case MobBehaviour::Defensive: return "defensive";
    case MobBehaviour::Passive: return "passive";
    case MobBehaviour::Stationary: return "stationary";
    }
    return "data";
}

std::optional<MobBehaviour> behaviour_from_word(const std::string& word) {
    const auto w = lower(word);
    if (w == "data") return MobBehaviour::Data;
    if (w == "hostile" || w == "aggressive") return MobBehaviour::Hostile;
    if (w == "defensive") return MobBehaviour::Defensive;
    if (w == "passive") return MobBehaviour::Passive;
    if (w == "stationary") return MobBehaviour::Stationary;
    return std::nullopt;
}

NpcIntelligence temper(MobBehaviour behaviour, const NpcIntelligence& data) {
    auto out = data;
    if (behaviour == MobBehaviour::Hostile && out.read)
        out.aggro_radius_cm = std::max(out.aggro_radius_cm, kHostileAggroRadiusCm);
    if (behaviour == MobBehaviour::Defensive) out.aggro_radius_cm = 0;
    return out;
}

MobSpawnWords parse_mob_words(const net::ChatCommandInvocation& in, const MobLimits& limits) {
    MobSpawnWords out;
    const auto& words = in.arguments;
    size_t i = 0;
    for (; i < words.size() && !option_word(in, i); ++i)
        out.type += (out.type.empty() ? "" : " ") + words[i];
    if (out.type.empty()) {
        out.error = "Name a creature first: !mob <type> [count] [level] [rank|auto] [behaviour] [seed <n>] "
                    "[front <m> | at <x> <y> <z> | at here | at target]";
        return out;
    }
    std::vector<uint32_t> numbers;
    bool rank_auto = false, behaviour_given = false, where_given = false;
    for (; i < words.size(); ++i) {
        const auto w = lower(words[i]);
        if (w == "patrol") {
            out.error = "patrol is not supported yet: the server has no patrol routes";
            return out;
        }
        if (const auto behaviour = behaviour_from_word(w)) {
            if (behaviour_given) { out.error = "One behaviour only"; return out; }
            behaviour_given = true;
            out.behaviour = *behaviour;
            continue;
        }
        if (w == "front" || w == "at") {
            if (where_given) { out.error = "Say front or at once"; return out; }
            where_given = true;
            if (w == "at" && i + 1 < words.size()) {
                const auto anchor = lower(words[i + 1]);
                if (anchor == "here" || anchor == "me" || anchor == "target") {
                    out.place = anchor == "target" ? MobPlace::Target : MobPlace::Here;
                    ++i;
                    continue;
                }
            }
            const size_t needed = w == "front" ? 1 : 3;
            std::array<double, 3> value{};
            for (size_t k = 0; k < needed; ++k) {
                const auto number = in.decimal(i + 1 + k);   // "(x," pasted from a log line too
                if (!number) {
                    out.error = w == "front" ? "front takes metres: front <m>"
                                             : "at takes here, target or world centimetres: at <x> <y> <z>";
                    if (i + 1 + k < words.size()) out.error += ": " + words[i + 1 + k];
                    return out;
                }
                value[k] = *number;
            }
            i += needed;
            if (w == "front") {
                if (value[0] <= 0 || value[0] > limits.front_max_m) {
                    out.error = "front: 0 to " + std::to_string(static_cast<int>(limits.front_max_m)) +
                                " metres: " + words[i];
                    return out;
                }
                out.front_m = value[0];
            } else {
                if (!net::valid_character_position(value)) {
                    for (size_t k = 0; k < needed; ++k)
                        if (!net::valid_character_position({value[k], 0, 0})) {
                            out.error = "Outside the world: " + words[i + 1 - needed + k];   // `i` is on the last coordinate word
                            return out;
                        }
                }
                out.place = MobPlace::Point;
                out.at = value;
            }
            continue;
        }
        if (w == "auto") {
            if (numbers.size() > 2 || rank_auto) { out.error = "auto stands in the rank's place"; return out; }
            rank_auto = true;
            continue;
        }
        if (w == "seed") {
            if (out.seed) { out.error = "One seed only"; return out; }
            const auto value = i + 1 < words.size() ? seed_digits(words[i + 1]) : std::nullopt;
            if (!value) {
                out.error = "seed takes a whole number: seed <n>";
                if (i + 1 < words.size()) out.error += ": " + words[i + 1];
                return out;
            }
            if (*value > kSeedMax) {
                out.error = "seed: 0 to " + std::to_string(kSeedMax) + ": " + words[i + 1];
                return out;
            }
            out.seed = static_cast<uint32_t>(*value);
            ++i;
            continue;
        }
        const auto number = in.number(i);
        if (!number) {
            out.error = in.decimal(i) ? "Count, level and rank are small whole numbers, not \"" + words[i] + "\""
                                   : "Unknown word \"" + words[i] + "\"";
            return out;
        }
        if (rank_auto || numbers.size() == 3) {
            out.error = "Too many numbers: count, level, rank";
            return out;
        }
        numbers.push_back(*number);
    }
    if (!numbers.empty()) out.count = numbers[0];
    if (numbers.size() > 1) out.level = numbers[1];
    if (numbers.size() > 2) out.rank = static_cast<int>(numbers[2]);
    if (out.count < 1 || out.count > limits.count)
        out.error = "Count must be 1.." + std::to_string(limits.count);
    else if (out.level < 1 || out.level > limits.level)
        out.error = "Level must be 1.." + std::to_string(limits.level);
    else if (out.rank && (*out.rank < 0 || *out.rank > limits.rank))
        out.error = "Rank must be 0.." + std::to_string(limits.rank) + " or auto";
    return out;
}

SpawnWords parse_spawn_words(const net::ChatCommandInvocation& in, const MobLimits& limits) {
    SpawnWords out;
    // The behaviours listed are the ones taken below, and no other.
    static const std::string usage = "!spawn <archetype> [count] [level] [rank] [passive|stationary|data] "
                                     "[front <metres> | at <x> <y> <z>]";
    out.named = spawn_names_something(in);
    const size_t first = out.named ? 1 : 0;
    if (out.named) {
        out.archetype = in.arguments[0];
        out.dummy = lower(out.archetype) == "dummy";
    }
    // The place ends the numbers: every word after `front` or `at` belongs to it.
    size_t place_word = in.size();
    for (size_t i = first; i < in.size(); ++i)
        if (in.arguments[i] == "front" || in.arguments[i] == "at") { place_word = i; break; }
    std::vector<double> place;
    for (size_t i = place_word + 1; i < in.size(); ++i) {
        const auto value = in.decimal(i);
        if (!value) { out.error = "Not a number: " + in.arguments[i]; return out; }
        if (!net::valid_character_position({*value, 0, 0})) { out.error = "Outside the world: " + in.arguments[i]; return out; }
        place.push_back(*value);
    }
    const bool front = place_word < in.size() && in.arguments[place_word] == "front";
    out.at_point = place_word < in.size() && !front;
    if ((front && place.size() != 1) || (out.at_point && place.size() != 3)) {
        out.error = "Usage: " + usage;
        return out;
    }
    if (front) {
        if (place[0] <= 0 || place[0] > limits.front_max_m) {
            out.error = "front: 0 to " + std::to_string(static_cast<int>(limits.front_max_m)) +
                        " metres: " + in.arguments[place_word + 1];
            return out;
        }
        out.front_m = place[0];
    }
    if (out.at_point) out.at = {place[0], place[1], place[2]};
    std::vector<uint32_t> numbers;
    for (size_t i = first; i < place_word; ++i) {
        if (const auto value = in.number(i)) { numbers.push_back(*value); continue; }
        const auto behaviour = behaviour_from_word(in.arguments[i]);
        if (!behaviour) {
            out.error = "Unknown word \"" + in.arguments[i] + "\": " + usage;
            return out;
        }
        if (out.behaviour_given) { out.error = "One behaviour only"; return out; }
        out.behaviour_given = true;
        out.behaviour = *behaviour;
    }
    if (numbers.size() > 3) { out.error = "Too many numbers: count, level, rank"; return out; }
    if (out.dummy && (numbers.size() > 1 || out.behaviour_given)) {
        out.error = "Usage: !spawn dummy [count] [front <metres> | at <x> <y> <z>] "
                    "(a dummy has no level, rank or behaviour)";
        return out;
    }
    // What this parser spawns is a captured template: it carries no
    // Blueprint, so nothing is known about its temper and it never fights or
    // holds a grudge (`tick_npc_attacks`). `hostile` and `defensive` ask for
    // a fight it cannot give, so they are refused rather than echoed over a
    // creature that only stands there; a creature class takes them through
    // `!mob` (`spawn_names_a_class`).
    if (out.behaviour == MobBehaviour::Hostile || out.behaviour == MobBehaviour::Defensive) {
        out.error = std::string("A captured template never fights, so ") + behaviour_name(out.behaviour) +
                    " would change nothing: name a creature class of !mobs instead";
        return out;
    }
    out.count = std::max<uint32_t>(1, std::min<uint32_t>(limits.count, numbers.empty() ? 1 : numbers[0]));
    out.level = numbers.size() > 1 ? std::min<uint32_t>(limits.level, numbers[1]) : 0u;
    out.rank = numbers.size() > 2 ? std::min<uint32_t>(static_cast<uint32_t>(limits.rank), numbers[2]) : 0u;
    return out;
}

bool spawn_names_a_class(const net::ChatCommandInvocation& in,
                         const std::function<bool(const std::string&)>& has_template) {
    // A first word `!mob` reads as one of its own options (`auto`, `FRONT`)
    // leaves it no name, and it would answer a `!spawn` line with `!mob`'s
    // usage. Such a line stays here: `!spawn` says what it can spawn
    // (`spawn_lacks_template`).
    if (!spawn_names_something(in) || option_word(in, 0)) return false;
    return lower(in.arguments[0]) != "dummy" && !has_template(in.arguments[0]);
}

bool spawn_lacks_template(const SpawnWords& words, const std::function<bool(const std::string&)>& has_template) {
    return words.named && !words.dummy && !has_template(words.archetype);
}

std::optional<size_t> MobLookup::single() const {
    if (hits.empty()) return std::nullopt;
    if (hits.size() > 1 && hits[1].match == hits[0].match) return std::nullopt;
    return hits[0].index;
}

MobLookup find_mobs(const std::vector<MobEntry>& entries, const std::string& typed) {
    MobLookup out;
    const auto needle = lower(typed);
    const auto needle_words = words_of(needle);
    if (needle_words.empty()) return out;
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto archetype = lower(entries[i].archetype);
        const auto display = lower(entries[i].display_name);
        const auto path = lower(entries[i].class_path);
        std::optional<MobMatch> match;
        if (needle == archetype || needle == path || needle == without_class_suffix(path))
            match = MobMatch::Exact;
        else if (!display.empty() && needle == display)
            match = MobMatch::DisplayName;
        else if (archetype.rfind(needle, 0) == 0 || (!display.empty() && display.rfind(needle, 0) == 0))
            match = MobMatch::Prefix;
        else {
            const auto haystack = archetype + " " + display + " " + path;
            if (std::all_of(needle_words.begin(), needle_words.end(),
                            [&](const auto& word) { return haystack.find(word) != std::string::npos; }))
                match = MobMatch::Words;
        }
        if (match) out.hits.push_back({i, *match});
    }
    std::sort(out.hits.begin(), out.hits.end(), [&](const MobHit& a, const MobHit& b) {
        if (a.match != b.match) return a.match < b.match;
        return lower(entries[a.index].archetype) < lower(entries[b.index].archetype);
    });
    if (!out.hits.empty()) return out;
    // Nothing matched: the names within a few typos of what was typed --
    // the whole archetype, the display name, or one word of either.
    const size_t allowed = std::max<size_t>(2, needle.size() / 3);
    // A whole name that close beats a word that close: "wolff" is Wolf
    // before it is AlphaWolf's "wolf".
    struct Close { size_t best, whole, index; };
    std::vector<Close> close;
    for (size_t i = 0; i < entries.size(); ++i) {
        size_t whole = edit_distance(needle, lower(entries[i].archetype));
        if (!entries[i].display_name.empty())
            whole = std::min(whole, edit_distance(needle, lower(entries[i].display_name)));
        size_t best = whole;
        if (needle_words.size() == 1)
            for (const auto& word : words_of(lower(entries[i].archetype + " " + entries[i].display_name)))
                best = std::min(best, edit_distance(needle, word));
        if (best <= allowed) close.push_back({best, whole, i});
    }
    std::sort(close.begin(), close.end(), [&](const Close& a, const Close& b) {
        if (a.best != b.best) return a.best < b.best;
        if (a.whole != b.whole) return a.whole < b.whole;
        return lower(entries[a.index].archetype) < lower(entries[b.index].archetype);
    });
    for (size_t k = 0; k < close.size() && k < 5; ++k) out.suggestions.push_back(close[k].index);
    return out;
}

std::string format_mob_list(const std::vector<MobEntry>& entries, const MobLookup& lookup,
                            bool unfiltered, size_t rejected) {
    size_t shown = 0;
    const size_t matches = unfiltered ? entries.size() : lookup.hits.size();
    std::string names;
    for (size_t i = 0; i < matches && shown < 12; ++i) {
        const size_t index = unfiltered ? i : lookup.hits[i].index;
        names += (names.empty() ? "" : ", ") + entries[index].archetype;
        ++shown;
    }
    return "Monsters: " + (names.empty() ? std::string{"none"} : names) +
        " (" + std::to_string(matches) + " matches; " +
        std::to_string(rejected) + " unsupported/support classes)." +
        (matches > shown ? " Use list <filter> to narrow." : "");
}

size_t edit_distance(const std::string& a, const std::string& b) {
    std::vector<size_t> row(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) row[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
        size_t diagonal = row[0];
        row[0] = i;
        for (size_t j = 1; j <= b.size(); ++j) {
            const size_t above = row[j];
            row[j] = std::min({row[j] + 1, row[j - 1] + 1, diagonal + (a[i - 1] == b[j - 1] ? 0 : 1)});
            diagonal = above;
        }
    }
    return row[b.size()];
}

} // namespace aoc::world
