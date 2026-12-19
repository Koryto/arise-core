#pragma once
// Design overrides: the operator's number for one field of one ability, damage or effect record or effect magnitude, or of what a creature
// drops (a reward table, an item variation, a stat curve key, an equation), held in world.design_overrides (migration 129, the loot catalogs
// 184, magnitudes 185) and
// picked up within seconds by storage/live_rates_poller.h, no restart. Retail has no such thing; these are this server's
// tuning, not evidence. docs/dev-settings.md "Design overrides" has the table of offered fields with what the client does with each.
//
// The catalogs (DesignLibrary) are plain values handed out as const& and read by the receive and combat threads under `client_mu_`. An
// override patches the loaded value IN PLACE, on the game thread under that same lock (GameServer::reap_idle_connections), and keeps the
// retail text, so deleting an override puts back exactly what the design file said. Only the difference to what is applied is touched.
//
// The loot catalogs are patched in copies only a creature's roll reads (GameServer::loot_override_copies): the retail creature loot
// and stat data stay as loaded for everything else, the drop log's "expected" among them.
//
// One catalog is no catalog: `gather_band` (a kind's band of nodes per place, 184 -> 193) patches nothing in `DesignLibrary`. `apply`
// hands its rows to gather_band_overrides.h, which the gatherable spawn service's worker thread reads (it must not read catalogs under
// `client_mu_`); they are not counted in `applied`/`restored`, which tell the caller whether the combat catalogs changed.
//
// Not applied anywhere else: a replay-mode server has no poller, so nothing is ever published and every catalog stays as loaded.
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace aoc::abilities {
class AbilityCatalog;
class DamageCatalog;
class EffectRecordCatalog;
}  // namespace aoc::abilities
namespace aoc::items {
class RewardTableCatalog;
}
namespace aoc::stats {
class StatDesignData;
}

namespace aoc::live_rates {

/// One row of world.design_overrides. `record` is the design record's id as the exports write it ("0x5429e62bb34e07e4"; a `gather_band`
/// row's is a kind's name, "Stone_Slate"), `field` a JSON pointer into the export's row ("/cooldown"), `op` "set" (the value replaces the retail text, 0 or more) or "scale" (the retail text
/// times the value, above 0 and at most 100). A plain number scales to a plain number ("30" x 0.5 is "15"), a single expression to
/// "(<retail>)*k"; a script text (statements: `var x = ...; ... x`) cannot be wrapped, the parser fails inside parentheses
/// (stats/stat_expression.h), so `scale` on one is refused and only `set` works. A magnitude takes `scale` only (it is signed, "-150",
/// and the table's set is 0 or more), so a magnitude whose text is a script (General_Sprint's) cannot be overridden at all, nor can one
/// with no value; nor a damage record's (every damage_id of ability-damage.json): its number is `damage /base`'s.
struct DesignOverride {
    std::string catalog;   // "ability" (design/ability-definitions.json), "damage" (ability-damage.json), "effect" (effect-records.json),
                           // "magnitude" (effect-records.json "magnitudes": what a heal, buff, debuff or burn moves its stat by),
                           // "loot" (creature-loot.json: a reward table or an item variation), "curve" (stat-curves.json), "equation"
                           // (stat-equations.json), "gather_band" (a kind's band per place, config/gathering-tuning.json
                           // `dynamic_gathering`; no catalog: gather_band_overrides.h)
    std::string record;
    std::string field;
    std::string op;
    double value = 0;
    bool operator==(const DesignOverride&) const = default;
};

/// Whether `record` is a kind's name the way a `gather_band` row spells it: a letter, then letters, digits and underscores (the CHECK of
/// migration 193 spells the same shape).
bool gather_band_kind(std::string_view record);

/// Whether the server offers this field of this catalog, the whitelist (docs/dev-settings.md "Design overrides"):
///   ability: /cooldown, /cooldown_charges, /costs/<i>/stats/<j>/value     damage: /base     effect: /duration
///   magnitude: /value, /terms/<i> (scale only; not a damage record's)
///   loot:    /containers/<i>/percentages/<j>, /containers/<i>/weights/<j>, /containers/<i>/rewards/<j>/items/<k>/quantity,
///            /subtable_percentages/<j>, /subtable_weights/<j>, /subtable_expression_weights/<j> (a reward table), /quality (a variation)
///   curve:   /keys/<i>/value     equation: /equation
///   gather_band: /min, /max, /spread (op set only; a kind's name as the record)
/// An index is a number without a leading zero. Everything else (ranges, cast times, ids, item ids, selection modes, predicates, tags,
/// flags) is not: the client owns those, the wire width fixes them, or they are what a record is rather than how much of it drops.
bool offered(std::string_view catalog, std::string_view field);

class DesignOverrides {
public:
    struct Summary {
        size_t applied = 0;    // rows written (new or changed)
        size_t restored = 0;   // rows that went back to the retail text
        size_t skipped = 0;    // rows that name nothing the server offers or holds, or hold a bad number
        size_t bands = 0;      // `gather_band` rows published to the gatherable spawn service (not in the three above)
    };

    /// Makes the catalogs say `wanted`: restores what is applied and no longer wanted, writes what is new or changed, leaves the rest.
    /// One log line per change. Not thread-safe by itself: the caller holds the lock every reader of the catalogs holds. `loot` and
    /// `stats` are the copies a creature's roll reads; without one, every row of its catalogs is skipped.
    Summary apply(const std::vector<DesignOverride>& everything, aoc::abilities::AbilityCatalog& abilities,
                  aoc::abilities::DamageCatalog& damage, aoc::abilities::EffectRecordCatalog& effects,
                  aoc::items::RewardTableCatalog* loot = nullptr, aoc::stats::StatDesignData* stats = nullptr);

    /// How many rows are applied now.
    size_t active() const { return active_.size(); }

private:
    // catalog, the record's parsed id, field: the id and not its text, so "0x06308a47a5678" and "0x6308a47a5678" are one record.
    using Key = std::tuple<std::string, uint64_t, std::string>;
    /// What the row replaced: the retail text of the field, or its number (a damage coefficient, a weight, a curve key).
    struct Applied {
        DesignOverride row;
        std::string retail_text;
        double retail_number = 0;
    };
    struct Targets;   // the catalogs of one apply
    // Writes `row` into the catalogs; false with `why` set when it cannot (no such record, nothing to set, a script text under scale).
    bool write(const DesignOverride& row, const Applied* standing, Applied& out, std::string& why, const Targets& targets);
    void restore(const Applied& applied, const Targets& targets);

    std::map<Key, Applied> active_;
    std::vector<DesignOverride> skipped_;   // the rows already warned about, so a changed set does not repeat the warning
};

/// The hand-off from the poller thread to the game thread (the shape of SessionWatch::take_inactive): the poller publishes the whole set
/// when it differs from the one it last published, the game thread takes it once. Process-wide, like the live rate factors.
namespace detail {
struct Mailbox {
    std::mutex mutex;
    std::optional<std::vector<DesignOverride>> waiting;
};
inline Mailbox& mailbox() {
    static Mailbox instance;
    return instance;
}
}  // namespace detail

inline void publish_design_overrides(std::vector<DesignOverride> wanted) {
    auto& box = detail::mailbox();
    std::lock_guard<std::mutex> lock(box.mutex);
    box.waiting = std::move(wanted);
}

/// The set published since the last take, or nothing.
inline std::optional<std::vector<DesignOverride>> take_design_overrides() {
    auto& box = detail::mailbox();
    std::lock_guard<std::mutex> lock(box.mutex);
    auto out = std::move(box.waiting);
    box.waiting.reset();
    return out;
}

}  // namespace aoc::live_rates
