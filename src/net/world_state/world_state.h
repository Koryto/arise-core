#pragma once
#include <vector>
#include "net/world_state/character_repository.h"
#include "net/bootstrap/class_vitals.h"
#include "stats/stat_design_data.h"
#include "world/effect_clock_index.h"
#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <optional>
#include <mutex>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace aoc::net::world_state {
// Replaces the unused logging-only WorldState scaffold. This service owns
// mutable characters; callers receive snapshots, never unprotected pointers.
// GameServer owns connection framing and polls snapshots for replication.
class WorldState {
public:
    explicit WorldState(ICharacterRepository& repository,
                        std::shared_ptr<const world::ExperienceCurve> curve = world::adventuring_experience_curve())
        : repository_(repository), experience_curve_(std::move(curve)) {
        if (!experience_curve_ || experience_curve_->max_level() > 50)
            throw std::invalid_argument("Experience rules must support at most 50 levels");
    }
    // Stat design data for characters created from now on (docs/stat-system.md).
    void set_stat_design(std::shared_ptr<const stats::StatDesignData> design) {
        std::lock_guard<std::mutex> lock(mutex_);
        stat_design_ = std::move(design);
    }
    // Which skill a rank belongs to (the skill trees), for every character
    // logged in from now on: their sheet answers `GetSkillPurchased` by skill
    // as well as by rank (world/skill_purchase.h).
    void set_skill_of_rank(world::SkillOfRank skill_of_rank) {
        std::lock_guard<std::mutex> gate(mutate_mutex_);
        std::lock_guard<std::mutex> lock(mutex_);
        skill_of_rank_ = std::move(skill_of_rank);
        for (auto& [id, session] : characters_) session.character.set_skill_of_rank(skill_of_rank_);
    }
    // Which trees are weapon trees, the same way: a sheet formula that names
    // no tree counts only the drawn weapon's picks (world/skill_purchase.h).
    void set_weapon_tree_test(world::WeaponTreeTest is_weapon_tree) {
        std::lock_guard<std::mutex> gate(mutate_mutex_);
        std::lock_guard<std::mutex> lock(mutex_);
        weapon_tree_test_ = std::move(is_weapon_tree);
        for (auto& [id, session] : characters_) session.character.set_weapon_tree_test(weapon_tree_test_);
    }
    // A profession's level for the sheet's GetPlayerProfessionLevel, the same way.
    void set_profession_level_of(world::ProfessionLevelOf of) {
        std::lock_guard<std::mutex> gate(mutate_mutex_);
        std::lock_guard<std::mutex> lock(mutex_);
        profession_level_of_ = std::move(of);
        for (auto& [id, session] : characters_) session.character.set_profession_level_of(profession_level_of_);
    }
    bool login(const std::string& connection, const std::string& character_id);
    // A character with no row in the repository: a `TestPlayer` bot
    // (net/test_player.h). `identity` is taken as given, not looked up, and
    // nothing here ever calls `repository_.find`, `save_name` or `save_experience` for
    // it -- `mutate` reads the session's own `persistent` flag before it
    // writes name/XP back, the one store this class reaches on its own (every
    // other store is `CharacterPersistence`'s, and a bot's own `restore()`
    // never runs, net/character/character_persistence.h). `logout` removes
    // it the same way an ordinary connection's does.
    bool login_transient(const std::string& connection, const world::CharacterIdentity& identity);
    void logout(const std::string& connection);
    std::optional<world::CharacterSnapshot> snapshot(const std::string& connection) const;
    std::optional<world::CharacterSnapshot> find(const std::string& character_id) const;
    // A session holds the character and it is not dead: `find(id) && !find(id)->dead` without the snapshot's copy
    // (`CharacterEffectWorld::alive`, asked of every target of every hit).
    bool living(const std::string& character_id) const;
    // What the effect engine's view of a character is built from (`CharacterEffectWorld::view`, asked of every actor on
    // every tick): the pools, the level and class, the effects standing on either list once each, the ability path's
    // running records, and the two stat tables -- the part of a snapshot that view reads, without the rest of it.
    struct EffectTarget {
        world::VitalSnapshot health, mana, stamina;
        uint32_t level = 0;
        std::string class_name;
        std::vector<world::StatusEffect> effects;   // `Character::standing_effects`
        std::vector<uint64_t> sheet_held;           // the ability path's running effects, by record
        std::vector<world::StatValue> sheet_stats;
        std::vector<world::StatValue> hidden_combat_stats;
        std::map<std::string, float> effect_stats;
    };
    std::optional<EffectTarget> effect_target(const std::string& character_id) const;
    // Whether the character is dead, nullopt when no session holds the id: `CharacterEffectWorld::has`/`alive`, asked
    // per hit and recipient, without the snapshot `find` copies.
    std::optional<bool> dead(const std::string& character_id) const;
    bool record_health_hit(const std::string& character_id, float delta,
                           std::chrono::steady_clock::time_point now = world::EffectClock::now());
    struct NativeDeathLease {
        std::string character;
        uint64_t session_generation = 0;
        world::NativeDeathScopes::Token scope = 0;
    };
    std::optional<uint64_t> native_death_generation(const std::string& character_id) const;
    bool native_death_lease_current(const NativeDeathLease& lease) const;
    std::optional<NativeDeathLease> begin_native_death_scope(
        const std::string& character_id, uint64_t instigator);
    std::optional<world::Character::NativeDeathNotice> release_native_death_scope(
        const NativeDeathLease& lease,
        const world::NativeDeathScopes::ActorValid& actor_valid);
    world::Character::NativeDeathCompletion finish_native_death_notice(const NativeDeathLease& lease,
        const world::Character::NativeDeathNotice& notice,
        const world::NativeDeathScopes::ActorValid& actor_valid);
    bool damage_native(const NativeDeathLease& lease, float amount, float floor = 0.0f);
    float take_native(const NativeDeathLease& lease, world::Vital which, float amount);
    // The seated character's name on a connection, without the copy of a whole snapshot (chat's tell scan asks it per connection).
    std::optional<std::string> name_of(const std::string& connection) const;
    // The connection seating a character, without copying a whole snapshot.
    std::optional<std::string> connection_of(const std::string& character_id) const;
    // The seated character's id on a connection, without copying a whole snapshot.
    std::optional<std::string> id_of(const std::string& connection) const;
    // `fn` applied to the seated character under the lock, nullopt for an empty seat: what a per-tick caller reads
    // without copying a whole snapshot's vectors and maps. `fn` must not call back into this class.
    template <class Fn>
    auto read(const std::string& connection, Fn&& fn) const
        -> std::optional<std::decay_t<decltype(fn(std::declval<const world::Character&>()))>> {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto id = id_by_connection_.find(connection);
        if (id == id_by_connection_.end()) return std::nullopt;
        return fn(characters_.at(id->second).character);
    }
    // `read`, keyed by the character's id instead of its connection (what `find` is to `snapshot`): `fn` applied to the
    // seated character under the lock, nullopt when no session holds that id. `fn` must not call back into this class.
    template <class Fn>
    auto read_id(const std::string& character_id, Fn&& fn) const
        -> std::optional<std::decay_t<decltype(fn(std::declval<const world::Character&>()))>> {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = characters_.find(character_id);
        if (it == characters_.end()) return std::nullopt;
        return fn(it->second.character);
    }
    /// Visits every seated `(connection_key, Character)` under a single lock acquisition.
    /// Avoids O(N) mutex lock/unlock cycles on 62.5 Hz per-pass sweeps; `fn` must not call back into WorldState.
    template <class Fn>
    void for_each_seated_connection(Fn&& fn) const {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& [connection_key, character_id] : id_by_connection_) {
            const auto it = characters_.find(character_id);
            if (it != characters_.end()) fn(connection_key, it->second.character);
        }
    }
    // The ids of the characters seated by an ordinary login: the ones playtime counts (a bot's transient session is not a player).
    std::vector<std::string> persistent_ids() const;
    // Whether this character's session is saved to the database, for a
    // caller deciding how loudly to say a store refused to write over it
    // (`CharacterPersistence::save_*`): false only for a live
    // `login_transient` session; true for an ordinary login and, so a
    // character with no session keeps warning exactly as it always has, for
    // one with none at all. `mutate` is where this matters for `WorldState`'s
    // own store, XP; this is for the four stores `CharacterPersistence` keeps,
    // which never restore a transient character in the first place.
    bool persistent(const std::string& character_id) const;
    // A skill rank bought or refunded (docs/abilities.md).
    bool purchase_skill(const std::string& character_id, const world::SkillPurchase& purchase, bool buy);
    // Puts an ability's effect on a character: the expressions are evaluated
    // in the character's own stat context (docs/abilities.md).
    bool apply_effect_request(const std::string& character_id, const world::Character::EffectRequest& request);
    /// Takes one effect off a character; true when there was one to take.
    /// A toggle switched off and a hold that ends need it; everything else
    /// expires (abilities/effect_lifetime.h).
    bool remove_effect(const std::string& character_id, uint64_t effect_id);
    bool has_effect(const std::string& character_id, uint64_t effect_id);
    /// What a shield still holds, for a caller that wants to say so.
    float temporary_health(const std::string& character_id);
    /// Each shield separately, which is how the bar draws them.
    std::vector<world::Character::Shield> shields(const std::string& character_id);
    // Runs the clock on the character's effects and drops those that ran out.
    bool age_effects(const std::string& character_id, double seconds);
    // What a design expression comes to for this character: a cooldown is
    // written in the same language a buff's value is.
    float evaluate_expression(const std::string& character_id, const std::string& expression,
                              const std::string& what);
    // The character's own `StatSheetInput` (world::Character::sheet_input),
    // for a caller that wants to build its own `StatSheet` rather than go
    // through `evaluate_expression` -- the gathering roll, which needs its
    // own roll-only functions bound through `StatSheetInput::extra` and its
    // own error channel (`RollResult::notes`) rather than the character's
    // effect-error buffer. `stat_design()` is the design data that sheet
    // goes with.
    std::optional<stats::StatSheetInput> sheet_input(const std::string& character_id);
    std::shared_ptr<const stats::StatDesignData> stat_design() const;
    // What the last effect request evaluated to, for the log.
    std::vector<world::EquipmentStat> take_effect_evaluation(const std::string& character_id);
    std::vector<std::string> take_effect_evaluation_errors(const std::string& character_id);
    bool set_gm_tag_visible(const std::string& character_id, bool visible);
    bool set_dev_tag_visible(const std::string& character_id, bool visible);
    bool set_supporter_title(const std::string& character_id, std::string title);
    // Clears the tag for a fresh login without forgetting the player's choice.
    bool hide_gm_tag_for_login(const std::string& character_id);
    // The stored tag preference of an earlier session.
    bool set_gm_tag_wanted(const std::string& character_id, bool wanted);
    bool set_dev_tag_wanted(const std::string& character_id, bool wanted);
    bool set_gm_hidden(const std::string& character_id, bool hidden);
    bool set_gm_no_clip(const std::string& character_id, bool no_clip);
    /// Sets the session's GM movement multiplier; false when the character is absent.
    bool set_gm_speed(const std::string& character_id, float multiplier);
    /// Computes every seated character's sheet again: a live rate it reads (move_player) changed.
    void refresh_sheets();
    /// The GM's flight multiplier (world::Character::set_gm_fly_speed): MoveSpeedMult while no-clip is on.
    bool set_gm_fly_speed(const std::string& character_id, float multiplier);
    bool set_modifier(const std::string& character_id, const std::string& source, world::Attribute attribute, float value);
    // The attribute modifiers and equipment stats a set of worn gear grants,
    // applied together in one sheet refresh (`Character::set_equipment`):
    // the two must not land as separate mutations, or a swap that lowers an
    // attribute while raising a stat like MaxHealth directly can clamp
    // `current` to an intermediate maximum and never give it back.
    bool set_equipment(const std::string& character_id, const std::string& source,
                       const std::array<float, 6>& attributes, std::vector<world::EquipmentStat> stats);
    /// Updates the Common +0 equivalent worn-gear baseline used for developer observer disguise without bumping revision.
    bool set_common_equipment(const std::string& character_id, const std::string& source,
                              const std::array<float, 6>& attributes, std::vector<world::EquipmentStat> stats);
    bool remove_modifiers(const std::string& character_id, const std::string& source);
    bool rename(const std::string& character_id, std::string name);
    /// Applies a character rename in memory after an atomic DB function already updated `player.characters.name`.
    bool apply_renamed(const std::string& character_id, std::string name);
    bool set_current(const std::string& character_id, world::Vital vital, float value);
    // `floor`: the least health the blow may leave (`Character::damage`) --
    // one while an unkillable effect stands, `GameServer::health_floor`.
    bool damage(const std::string& character_id, float amount, float floor = 0.0f);
    bool heal(const std::string& character_id, float amount);
    /// Atomically checks life, records the heal in health_history, applies `heal(amount)` and returns the actual
    /// health delta in one live mutation — zero CharacterSnapshot copies (used by CharacterEffectWorld::restore).
    float heal_effect(const std::string& character_id, float amount);
    // A character's death (world::Character, "Death"). Dead from the blow
    // that took health to zero until `revive`, which is the only way back and
    // refills every pool; true only when there was somebody to stand up.
    bool is_dead(const std::string& character_id) const;
    bool revive(const std::string& character_id);
    // The effect engine's status effects on a character (world/status_effects.h),
    // through the same door as every other change: one mutation, one revision.
    world::HoldResult hold_status(const std::string& character_id, world::StatusEffect effect,
                                  const world::StackOrder& order = {});
    std::vector<world::StatusEffect> reap_status(const std::string& character_id,
                                                 std::chrono::steady_clock::time_point now);
    std::vector<world::StatusEffect> due_status(const std::string& character_id,
                                                std::chrono::steady_clock::time_point now);
    /// Single-lock batch variants of `reap_status` / `due_status` over all bound `(actor, character_id)` entries:
    /// scans all seated characters under one `mutex_` lock and invokes `mutate_live` only for the due subset.
    std::vector<std::pair<uint64_t, world::StatusEffect>> reap_status_batch(
        const std::map<uint64_t, std::string>& actors, std::chrono::steady_clock::time_point now);
    std::vector<std::pair<uint64_t, world::StatusEffect>> due_status_batch(
        const std::map<uint64_t, std::string>& actors, std::chrono::steady_clock::time_point now);
    float move_effect_stat(const std::string& character_id, const std::string& stat, float by,
                           std::optional<float> low, std::optional<float> high);
    /// The next entry id under this character's vitals, shared with the
    /// engine's own effects so the two cannot claim the same one.
    uint32_t reserve_effect_item(const std::string& character_id);
    // `floor`: the least the price may leave (`Character::spend`) -- one
    // point of Health while an unkillable effect stands,
    // `GameServer::health_floor`.
    bool spend(const std::string& character_id, world::Vital vital, float amount, float floor = 0.0f);
    /// Up to `amount` off a pool, clamped at zero rather than refused; what
    /// went (`Character::take`). Zero for a character with no session.
    float take(const std::string& character_id, world::Vital vital, float amount);
    /// Up to `amount` back into a pool, capped at its maximum; what came
    /// (`Character::restore`). Zero for a character with no session.
    float restore(const std::string& character_id, world::Vital vital, float amount);
    bool set_experience(const std::string& character_id, int64_t total);
    // An Adventuring grant: `amount` x the Adventuring LevelingTypeDef's
    // XPMultiplier, 1 + the character's AdventuringXPAddMult (an Adventuring
    // XP scroll's buff; world/adventuring_experience.h), read and paid under
    // the one lock. What was paid into `paid` when given. Every Adventuring
    // grant goes through here (a kill, a craft, a claim, a harvest, a quest's
    // reward); `set_experience` is a game master's, unmultiplied.
    bool add_experience(const std::string& character_id, int64_t amount, int64_t* paid = nullptr);
    bool set_level(const std::string& character_id, uint32_t level);
    // Experience on a clock other than adventuring, absolute (a weapon's).
    bool set_leveling_experience(const std::string& character_id, uint64_t leveling_type, int64_t total);
    // The Embersprings a character is attuned to (world::Character,
    // "Attunement"): one more, true only when it was not attuned already;
    // or the whole set, as the store held it or a game master set it.
    bool attune(const std::string& character_id, uint64_t attune_record);
    bool set_attunements(const std::string& character_id, const std::vector<uint64_t>& attune_records);
    // The Emberspring set home, by attune record; 0 clears it
    // (net/character/emberspring_attunement.h, `decide_home_attune`).
    bool set_home_attunement(const std::string& character_id, uint64_t attune_record);
    // When a respawn at the home was last taken, on the game clock (GameClock::seconds()); 0 is never.
    bool set_home_respawn_used(const std::string& character_id, double game_seconds);
    // The wallet (world::Character, "The wallet"): the amount the database holds, as read at login or as a
    // committed economy.adjust returned it (CharacterPersistence::apply_adjusted). Memory never computes a balance.
    bool set_currency(const std::string& character_id, uint64_t currency_def, uint64_t amount);
    // Counts the purse's memory writes, per seated character: `set_currency` (the only path that changes a purse after
    // login) takes a new value from one clock, and a login seats the purse as the database held it with another. A
    // worker that planned a purchase against the purse it read compares the number it saw then with this one when it
    // is done: a different number means memory moved in between (a commit adopted, a relog) and the plan is read
    // again. Nullopt for a character with no session.
    std::optional<uint64_t> purse_generation(const std::string& character_id) const;
    // The same clock, additive: reads the current total under the same lock
    // it writes under, so two kills credited from two different snapshots in
    // one drain (`drain_pending_hits`, `award_kill`) both land instead of the
    // second overwriting the first.
    bool add_leveling_experience(const std::string& character_id, uint64_t leveling_type, int64_t amount, int64_t* paid = nullptr);
    // The same, under a cap (a profession's certification cap, docs/crafting.md
    // C4): what the total was and is, read and written under the one lock. At
    // or above the cap nothing changes; the rest of a grant that reaches it is
    // discarded, as retail does. Nothing for a character with no session.
    std::optional<world::LevelingGrant> add_leveling_experience_capped(const std::string& character_id,
                                                                       uint64_t leveling_type, int64_t amount,
                                                                       std::optional<int64_t> cap);
    // A profession held to a lower cap (a demotion, docs/gathering-wire.md "Promotion and demotion"): a total above `cap`
    // comes down to it, read and written under the one lock. The total before, when it came down; nothing when it was at
    // or under the cap, or the character has no session.
    std::optional<int64_t> lower_leveling_experience_to(const std::string& character_id, uint64_t leveling_type, int64_t cap);
    // `amount` on the clock `leveling_type` names; 0 is the Adventuring total (add_experience). The one path a
    // gathering harvest and a craft pay experience through.
    bool grant_experience(const std::string& character_id, uint64_t leveling_type, int64_t amount);
    // A native GameStatProfile debt award on any character, capped by its current level span.
    bool add_experience_debt(const std::string& character_id, int64_t amount);
    // Sets an online character's XP debt directly (0 clears it), persisted with progress.
    bool set_experience_debt(const std::string& character_id, int64_t debt);
    // The character's `Corruption` and `Corruption_Blight` (docs/pvp-corruption.md): written to the repository with the
    // live change, and a failed write leaves the live character unchanged (it throws, as `mutate` does). False for a
    // character with no session; a transient one (a bot) keeps them in memory only.
    bool set_corruption(const std::string& character_id, float corruption, float blight);
    bool set_corruption_penalties(const std::string& character_id, world::Character::CorruptionPenalties penalties);
    bool set_appearance(const std::string& character_id, std::vector<world::AppearanceEntry> entries);
    bool set_held_items(const std::string& character_id, std::vector<world::HeldItemEntry> entries);
    bool set_using_ranged_weapon(const std::string& character_id, bool ranged);
    // The tree of the weapon skill line the client was last told, which
    // `GetCurrentWeaponSkilltree` answers (world::CharacterSnapshot::weapon_skill_tree).
    bool set_weapon_skill_tree(const std::string& character_id, uint64_t tree);
    // A shield in the Secondary slot, for the sheet's block stats.
    bool set_shield_equipped(const std::string& character_id, bool worn);
    // The item records carried, and what a consumable was last cast from
    // (world::Character::set_carried_items, set_consumed_item).
    bool set_carried_items(const std::string& character_id, std::vector<uint64_t> items);
    // The crate on the back (world::CargoHoldItem), from CharacterEquipmentSync; a hint for the interactables.
    bool set_cargo_hold(const std::string& character_id, std::optional<world::CargoHoldItem> crate);
    bool set_consumed_item(const std::string& character_id, world::ConsumedItem consumed);
    // Whether the server currently reads this character as in combat, for
    // HealthRegeneration/ManaRegeneration's OutOfCombatBonus (world::Character::set_in_combat).
    bool set_in_combat(const std::string& character_id, bool fighting);
    // The character menu's helmet and cape toggles (docs/helmet-and-cape-visibility.md).
    bool set_customization(const std::string& character_id, world::CharacterCustomization values);
    bool set_helmet_visible(const std::string& character_id, bool visible);
    bool set_cape_visible(const std::string& character_id, bool visible);
    bool set_equipment_stats(const std::string& character_id, std::vector<world::EquipmentStat> stats);
    // Every pool to its maximum (`Character::fill_vitals`). At login, once
    // equipment has been synced: raising a maximum through worn gear never
    // raises `current` with it, so a character wearing MaxHealth/MaxMana/
    // MaxStamina gear needs this to actually enter the world full. And on an
    // Adventuring level-up (GameServer::refresh_automatic_skills), as retail.
    bool fill_vitals(const std::string& character_id);
    // Applies `seconds` of vital regeneration (world::Character::regenerate);
    // `stamina` false holds the Stamina pool where it is while a held
    // ability's drain has regeneration off.
    bool regenerate(const std::string& character_id, double seconds, bool stamina = true);
    // Single-lock upkeep batch combining `set_in_combat`, `regenerate`, and `age_effects`
    // (`GameServer::regenerate_character`, 1 Hz per connected player).
    bool tick_regeneration(const std::string& character_id, bool fighting, double seconds, bool stamina = true);
    /// Monotonic counter incremented whenever a session is seated or unseated (`seat`/`unseat`).
    /// Used by `PartyFrameRelay` to detect online/offline party membership changes without per-tick scans.
    uint64_t seat_revision() const noexcept { return seat_revision_.load(std::memory_order_relaxed); }
private:
    void sync_effect_clock_locked(const std::string& id);
    // Whether `due` holds for the character as it stands, read under `mutex_` alone (reap_status, due_status).
    bool status_due(const std::string& id, bool (world::Character::*due)(std::chrono::steady_clock::time_point) const,
                    std::chrono::steady_clock::time_point now) const;
    bool mutate(const std::string& id, const std::function<void(world::Character&)>& fn,
        std::optional<uint64_t> expected_generation = {}, uint64_t* used_generation = nullptr, bool purse_write = false);
    // A change that stores nothing (vitals, status effects), made in place: no copy, no snapshots (world_state.cpp).
    bool mutate_live(const std::string& id, const std::function<void(world::Character&)>& fn);
    // The tail `login` and `login_transient` share: replaces whatever
    // session this connection already held (a relog through character
    // select comes back on a new port and a bot's second login is refused
    // before this is called) and enters the new one under `id`. Called with
    // `mutex_` already held.
    void seat(const std::string& connection, const std::string& id, world::Character character, bool persistent);
    // Drops the session `connection` holds, if any. `mutex_` held.
    void unseat(const std::string& connection);
    ICharacterRepository& repository_;
    std::shared_ptr<const world::ExperienceCurve> experience_curve_;
    std::shared_ptr<const stats::StatDesignData> stat_design_;
    world::SkillOfRank skill_of_rank_;
    world::WeaponTreeTest weapon_tree_test_;
    world::ProfessionLevelOf profession_level_of_;
    // Serializes whoever changes a session; held across the experience write (see `mutate`). Taken before `mutex_`.
    std::mutex mutate_mutex_;
    mutable std::mutex mutex_;
    struct Session {
        std::string connection;
        world::Character character;
        // False for a `login_transient` session: `mutate` then never calls
        // `repository_.save_experience` for it, the one store `WorldState`
        // writes on its own.
        bool persistent = true;
        uint64_t generation = 0;
        // `purse_generation`: from `purse_clock_` when the session is seated and at every `set_currency`.
        uint64_t purse_generation = 0;
    };
    uint64_t native_session_generation_ = 0;
    uint64_t purse_clock_ = 0;  // under mutex_
    std::atomic<uint64_t> seat_revision_{0};
    std::unordered_map<std::string, Session> characters_;
    // connection -> character id, so `read` (and `snapshot`, `name_of` through it), asked per connection per tick,
    // finds a session without walking every seated character. Kept in step by `seat` and `unseat`, the only two that
    // seat or drop one.
    std::unordered_map<std::string, std::string> id_by_connection_;
    // Session generation -> character id + min-heap wake index for O(1) 62.5 Hz status reap/tick checks.
    std::unordered_map<uint64_t, std::string> id_by_generation_;
    world::EffectClockIndex effect_clock_;
};
}
