#pragma once
// One registry for every `AOC_*` switch this server reads at runtime for
// developer/operator convenience -- probes, test-only overrides, delays.
// Not the game's own tuning data (see abilities/combat_settings.h for that);
// this is the scattered `std::getenv("AOC_...")` calls that used to live one
// per call site, gathered so a later settings panel can list and edit them
// (`dev_settings::all()`) without knowing where each one lives.
//
// Every switch here reads its environment variable once and caches the
// result for the life of the process. An invalid Choice or UInt falls back
// to its default with a single warning; a Bool or String has no invalid
// form -- anything that isn't recognised behaves like "unset".
//
// A new switch or tuning factor belongs in kEntries in dev_settings.cpp, not as a new
// `std::getenv` somewhere else. See docs/dev-settings.md.
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::config::dev_settings {

enum class Kind { Bool, UInt, String, Choice };

struct Entry {
    std::string_view name;             // the environment variable
    Kind kind;
    std::string_view default_value;    // as text: "0"/"1" for Bool, decimal for UInt,
                                        // a choice token for Choice, raw text for String
    std::string_view choices;          // Choice only: '|'-separated tokens, matched whole
                                        // and case-insensitively (a single letter for every
                                        // Choice switch today)
    uint32_t min_value = 0;            // UInt only
    uint32_t max_value = 0xFFFFFFFFu;  // UInt only
    std::string_view description;      // one line, for a future settings panel
    std::string_view area;             // "gathering" | "loot" | "net" | "tether" | "abilities" | "devtools" | "chat" | "auth" | "metrics" | "population" | "freeholds" | "warehouse" | "commissions"
    std::string_view log_tag;          // e.g. "[Foliage]" -- used only in the invalid-value warning
};

/// Read-only view of the registered switch table (defined in dev_settings.cpp).
std::span<const Entry> entries();

namespace detail {

int find_index(std::string_view name);

/// `choices` is `|`-separated tokens, matched whole (a single letter, as
/// every Choice switch today uses, or a whole word); `value` must already be
/// lowercased. A single-letter switch's caller reads `choice(name)[0]`, so a
/// full-word token here would change nothing for those.
bool choice_matches(std::string_view choices, std::string_view value);

/// Pure parse/validate: no getenv, no cache, `env` is nullptr for "unset".
/// The one place every switch's validation and fallback wording lives, so
/// the caching lookup below and the test can share it.
std::string resolve(const Entry& entry, const char* env);

}  // namespace detail

/// The effective value of `name`, read from its environment variable and
/// validated once, then cached for the life of the process.
const std::string& resolved(std::string_view name);

inline bool flag(std::string_view name) { return resolved(name) == "1"; }
inline uint32_t uint(std::string_view name) { return static_cast<uint32_t>(std::stoul(resolved(name))); }
inline std::string text(std::string_view name) { return resolved(name); }
inline std::string choice(std::string_view name) { return resolved(name); }

struct Effective {
    Entry entry;
    std::string value;
};

/// The whole table plus each switch's effective value -- what a future
/// settings panel would list. Nothing here renders one.
std::vector<Effective> all();

}  // namespace aoc::config::dev_settings
