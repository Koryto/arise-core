#pragma once
// The combat log for a script: `logs/combat-<time>.jsonl`, one JSON object per
// line, keys always in the same order, nothing written as a sentence.
//
// The `[Ability]`, `[Combat]` and `[Event]` lines say the same things in words
// for a person. A judge of a test round (tools/oracle/combatlog.py) needs to
// ask "which hits, finishers and effects fired for cast 231, and what did the
// data say should have?" without one regex per sentence, so every fact is one
// line here and a cast is followed through its `cast_id`:
//
//     cast            a use the server accepted            (cast_id = the use instance)
//     refuse          a use it refused, with the reason
//     hit             one landing of a cast: the hit record, combo step, finisher
//                     or not, damage and the inputs of its number, the effects
//                     the record lists (`expected`), those that went on
//                     (`added`) and those it lists that stand on nobody
//                     afterwards (`missing`)
//     miss            a use that landed nothing, and why
//     effect_apply    an effect newly on an actor
//     effect_refresh  the same effect put on again while it stands
//     effect_recv     what an actor takes: damage, heal, shield soak, cc
//     effect_expire   an effect off an actor
//     points          a skill-point purchase or refusal
//
// `cast_id` is the log's own number, counted up from 1 for every cast written
// and never reused in a file. The client numbers its uses itself (`use`, the
// `[Ability] use=N` of the text log): two players both count from 1, and a
// client restarting its counter repeats numbers, so `use` alone names no cast.
// A use is found by who did it (`actor_id`, else `actor`) and its `use`; the
// newest cast of that pair wins. The log remembers the newest `kRememberedCasts`
// casts and forgets the oldest first: a hit, miss or refusal for a cast past
// that is written under a new `cast_id` with no actor filled in. An id invented
// that way is counted from the same number, so no two lines of a file share
// one, and it is kept in a window of its own (`kRememberedStrays`): the lines
// of that one press still share an id while it lasts, and a forgotten cast's
// late hit never takes a slot a real cast is holding.
//
// An effect carries the `cast_id` of the last cast of whoever put it on
// (`from`), and its expiry the cast_id it was applied under, so a bleed's end
// still points at the finisher that started it. A proc that fires inside a hit
// therefore lands under that hit's cast.
//
// Only the JSON is built here; where it goes is `CombatLog::open`. Nothing is
// written until a file is opened, so a test or a run with no file pays nothing.
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::net {

/// What went into one hit's number, when the server can name it: the record's
/// coefficient, the caster's power, the share left after the target's
/// mitigation and the level difference's factor. `dmg == round(base * power *
/// mitigation * level * mult)` (at least one).
struct DamageInputs {
    double base = 0;
    double power = 0;
    double mitigation = 1;
    double level = 1;
    long long result = 0;
    double mult = 1;
};

struct CombatEvent {
    std::string ev;                              // cast refuse hit miss effect_apply effect_refresh effect_recv effect_expire points
    double t = 0;                                // unix seconds; 0 is stamped now
    std::optional<long long> cast_id;            // the log's own number for the use, unique in the file; `emit` sets it from `use`
    std::optional<long long> use;                // the client's instance number of the use (`[Ability] use=N`), on cast, refuse, miss, hit
    std::string actor_id, actor;                 // the one who did it: a placement id or key, and its name
    std::string target_id, target;               // the one it was done to
    std::string weapon;                          // the actor's weapon skill line, on a cast
    std::string ability;                         // the ability record
    std::string hit;                             // the hit record
    std::optional<int> hit_key;
    std::optional<int> combo_step;               // a weapon combo's step (its montage index)
    std::optional<int> chain_press;              // cast: the press of its chain the step stands at (1-based)
    std::optional<int> expect_finisher_press;    // cast: the press the data ends the plain combo on
    std::optional<int> expect_extended_press;    // cast: the press the data ends the extended combo on
    std::optional<bool> is_finisher;             // the hit record carries ComboStep.End or EndSecondary
    std::optional<bool> is_extended_finisher;    // the hit record carries ComboStep.End2 or End2Secondary
    std::optional<long long> dmg;
    std::optional<double> heal;
    std::optional<DamageInputs> inputs;
    std::string effect;                          // effect_*: the record
    std::optional<int> stacks;
    std::optional<double> duration;              // seconds; 0 = no end
    std::optional<double> extended_by;           // effect_refresh of a standing STACK_ExtendDuration entry: seconds added
    std::optional<double> remaining_before;      // the same: seconds that entry had left before the refresh
    std::string source_ability;                  // effect_*: the ability that put it there
    std::string reason;                          // refuse, miss, points
    std::vector<std::string> expected;           // hit: effects its record lists (no requirement)
    std::vector<std::string> added;              // hit: effects that went on
    std::vector<std::string> removed;            // hit: effects that came off
    std::vector<std::string> missing;            // hit: expected and standing on nobody afterwards
    std::string kind;                            // effect_recv: damage heal shield cc_on cc_off death revive
    std::optional<double> value;                 // effect_recv: the amount
    std::string point_type;                      // points
    std::optional<int> spent, granted;           // points
};

/// A hit that ends a combo: retail's WeaponCombo_SkillTreeCalculation counts
/// `ComboStep.End` and `ComboStep.EndSecondary` alike for the finisher picks.
inline bool ends_combo(const std::vector<std::string>& tags) {
    for (const auto& tag : tags)
        if (tag == "ComboStep.End" || tag == "ComboStep.EndSecondary") return true;
    return false;
}

/// A hit that ends an extended combo (the press behind the ExtendedFinisher
/// picks). Most of these also carry `ComboStep.End`, so read both fields.
inline bool ends_extended_combo(const std::vector<std::string>& tags) {
    for (const auto& tag : tags)
        if (tag == "ComboStep.End2" || tag == "ComboStep.End2Secondary") return true;
    return false;
}

/// One event's JSON: keys in a fixed order, every absent one left out.
std::string combat_json(const CombatEvent& event);

class CombatLog {
public:
    /// How many casts the log keeps to fill in later hits, misses and refusals.
    static constexpr std::size_t kRememberedCasts = 4000;
    /// How many ids invented for a line whose cast is forgotten the log keeps, so the lines of that one press
    /// (a refusal and a miss, a late hit and its effects) share an id. They have no cast to wait for, so this
    /// window is small and is never taken out of `kRememberedCasts`.
    static constexpr std::size_t kRememberedStrays = 256;

    static CombatLog& instance();

    /// Starts writing to `path` (created with its folder). Without a call, `emit` does nothing.
    bool open(const std::string& path);
    /// A stream instead of a file, for a test.
    void open_into(std::ostream& out);
    void close();
    bool is_open() const;

    /// Writes one event and follows the cast and effect it belongs to.
    void emit(CombatEvent event);

    /// The cast the last `cast` of `actor` started (0 when none): a hit fills its
    /// `actor` and `cast_id` from the use it names.
    std::optional<long long> last_cast_of(const std::string& actor) const;
    /// Who a use belongs to, from its `cast` line.
    std::string owner_of(long long cast_id) const;
    /// The use's own ability record, from its `cast` line.
    std::string ability_of(long long cast_id) const;

    /// Forgets every cast and effect seen (a new run, a test).
    void reset();

private:
    /// What names a use: who did it (a placement id or key, else the name) and the client's `use` number.
    using UseKey = std::pair<std::string, long long>;

    struct Use {
        std::string actor, ability;
        UseKey key;  // (who, the client's `use`) it was found by
    };

    void write_locked(const CombatEvent& event);
    /// A new cast_id for (who, use), remembered as the newest cast of that pair; drops the oldest past the limit.
    long long remember_locked(const std::string& actor, const std::string& ability, const std::string& owner, long long use);
    /// A new cast_id for a hit, miss or refusal whose cast the log does not have, counted from the same number and
    /// kept apart from the real casts: it takes no slot of theirs.
    long long stray_locked(const std::string& actor, const std::string& ability, const std::string& owner, long long use);
    /// Drops the oldest of `uses` past `cap`, each with the (who, use) entry that names it.
    void forget_locked(std::map<long long, Use>& uses, std::map<UseKey, long long>& found_by, std::size_t cap);
    /// The cast a `cast_id` is, real or invented, or nothing when it is past both windows.
    const Use* use_of(long long cast_id) const;

    mutable std::mutex mutex_;
    std::ofstream file_;
    std::ostream* out_ = nullptr;
    long long last_id_ = 0;
    std::map<std::string, long long> last_cast_;                    // actor -> cast_id
    std::map<long long, Use> uses_;                                 // cast_id -> actor, ability; ids only grow, so begin() is the oldest
    std::map<UseKey, long long> found_by_;                          // (who, use) -> the newest cast_id of it
    std::map<long long, Use> strays_;                               // as uses_, for an id invented for a forgotten cast
    std::map<UseKey, long long> stray_by_;                          // (who, use) -> the invented cast_id its lines share
    std::map<std::pair<std::string, std::string>, long long> standing_; // (target, effect) -> cast_id it was put on under
};

}  // namespace aoc::net
