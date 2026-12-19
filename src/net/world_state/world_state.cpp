#include "net/world_state/world_state.h"
#include "features/live_rates/data/live_rates.h"
#include <algorithm>
#include <unordered_set>
namespace aoc::net::world_state {
namespace {
/// `amount` under `multiplier` and the operator's live factor for `rate` (features/live_rates). A positive grant under a positive live
/// factor stays at least 1 (xp_profession 0.3 on a grant of 1 still pays 1), as `live_rates::scaled` does; at a factor of 1 it is
/// `multiplied_experience(amount, multiplier)` as it always was.
int64_t multiplied_live(int64_t amount, double multiplier, live_rates::Rate rate) {
    const double live = live_rates::factor(rate);
    const int64_t paid = world::multiplied_experience(amount, multiplier * live);
    return amount > 0 && live > 0.0 && live != 1.0 && paid >= 0 ? std::max<int64_t>(1, paid) : paid;   // an overflow stays negative
}
}  // namespace
bool WorldState::login(const std::string& connection, const std::string& id) {
    std::lock_guard<std::mutex> gate(mutate_mutex_);
    std::lock_guard<std::mutex> lock(mutex_);
    auto identity = repository_.find(id);
    if (!identity) return false;
    const auto saved_xp = repository_.experience(id);
    if (saved_xp) identity->level = experience_curve_->level_for(*saved_xp);
    const auto maxima = bootstrap::initial_class_vitals(identity->class_name, identity->level);
    // Preserve the existing explicit emulator fallback for unknown class rules.
    const auto values = maxima.value_or(bootstrap::kUnknownClassFallback);
    world::Character character(*identity, values.health, values.mana, values.stamina, experience_curve_, stat_design_);
    if (saved_xp) character.set_experience(*saved_xp, values.health, values.mana, values.stamina);
    if (const auto debt = repository_.experience_debt(id)) character.set_experience_debt(*debt);
    if (const auto held = repository_.corruption(id)) character.set_corruption(held->corruption, held->blight);
    character.set_skill_of_rank(skill_of_rank_);
    character.set_weapon_tree_test(weapon_tree_test_);
    character.set_profession_level_of(profession_level_of_);
    seat(connection, id, std::move(character), /*persistent=*/true);
    return true;
}
bool WorldState::login_transient(const std::string& connection, const world::CharacterIdentity& identity) {
    std::lock_guard<std::mutex> gate(mutate_mutex_);
    std::lock_guard<std::mutex> lock(mutex_);
    const auto maxima = bootstrap::initial_class_vitals(identity.class_name, identity.level);
    const auto values = maxima.value_or(bootstrap::kUnknownClassFallback);
    world::Character character(identity, values.health, values.mana, values.stamina, experience_curve_, stat_design_);
    character.set_skill_of_rank(skill_of_rank_);
    character.set_weapon_tree_test(weapon_tree_test_);
    character.set_profession_level_of(profession_level_of_);
    seat(connection, identity.id, std::move(character), /*persistent=*/false);
    return true;
}
void WorldState::sync_effect_clock_locked(const std::string& id) {
    const auto it = characters_.find(id);
    if (it == characters_.end()) return;
    effect_clock_.schedule(it->second.generation, it->second.character.effect_clock_wake());
}
void WorldState::seat(const std::string& connection, const std::string& id, world::Character character,
                      bool persistent) {
    unseat(connection);
    // A character already seated elsewhere moves here: its old connection no longer names it.
    if (const auto it = characters_.find(id); it != characters_.end()) {
        effect_clock_.remove(it->second.generation);
        id_by_generation_.erase(it->second.generation);
        id_by_connection_.erase(it->second.connection);
    }
    if (++native_session_generation_ == 0) throw std::overflow_error("character session generation exhausted");
    characters_.insert_or_assign(
        id, Session{connection, std::move(character), persistent, native_session_generation_, ++purse_clock_});
    id_by_connection_.insert_or_assign(connection, id);
    id_by_generation_.insert_or_assign(native_session_generation_, id);
    seat_revision_.fetch_add(1, std::memory_order_relaxed);
    sync_effect_clock_locked(id);
}
void WorldState::unseat(const std::string& connection) {
    const auto it = id_by_connection_.find(connection);
    if (it == id_by_connection_.end()) return;
    if (const auto seated = characters_.find(it->second); seated != characters_.end()) {
        effect_clock_.remove(seated->second.generation);
        id_by_generation_.erase(seated->second.generation);
    }
    characters_.erase(it->second);
    id_by_connection_.erase(it);
    seat_revision_.fetch_add(1, std::memory_order_relaxed);
}
void WorldState::logout(const std::string& connection) {
    std::lock_guard<std::mutex> gate(mutate_mutex_);
    std::lock_guard<std::mutex> lock(mutex_);
    unseat(connection);
}
std::optional<world::CharacterSnapshot> WorldState::snapshot(const std::string& connection) const {
    return read(connection, [](const world::Character& c) { return c.snapshot(); });
}
std::optional<bool> WorldState::dead(const std::string& character_id) const {
    return read_id(character_id, [](const world::Character& c) { return c.dead(); });
}
std::optional<std::string> WorldState::name_of(const std::string& connection) const {
    return read(connection, [](const world::Character& c) { return c.identity().name; });
}
std::optional<std::string> WorldState::connection_of(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = characters_.find(id);
    if (it == characters_.end()) return std::nullopt;
    return it->second.connection;
}
std::optional<std::string> WorldState::id_of(const std::string& connection) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = id_by_connection_.find(connection);
    if (it == id_by_connection_.end()) return std::nullopt;
    return it->second;
}
std::vector<std::string> WorldState::persistent_ids() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> ids;
    for (const auto& [id, session] : characters_)
        if (session.persistent) ids.push_back(id);
    return ids;
}
std::optional<world::CharacterSnapshot> WorldState::find(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = characters_.find(id);
    if (it == characters_.end()) return std::nullopt;
    return it->second.character.snapshot();
}
bool WorldState::living(const std::string& id) const {
    return read_id(id, [](const world::Character& character) { return !character.dead(); }).value_or(false);
}
std::optional<WorldState::EffectTarget> WorldState::effect_target(const std::string& id) const {
    // Read off the seated character under the lock, not off a snapshot of it: a snapshot also copies the appearance,
    // the held items, the skills, the currencies and the rest of the sheet, which this never looks at (perf on the live
    // server, 2026-11-02: 1.1 % of the combat thread, every tick).
    return read_id(id, [](const world::Character& character) {
        EffectTarget out;
        out.health = character.health();
        out.mana = character.mana();
        out.stamina = character.stamina();
        out.level = character.identity().level;
        out.class_name = character.identity().class_name;
        out.effects = character.standing_effects(world::EffectClock::now());
        for (const auto& running : character.effects()) out.sheet_held.push_back(running.effect_id);
        out.sheet_stats = character.sheet_stats();
        out.hidden_combat_stats = character.hidden_combat_stats();
        out.effect_stats = character.effect_stats();
        return out;
    });
}
bool WorldState::persistent(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = characters_.find(id);
    return it == characters_.end() || it->second.persistent;
}
bool WorldState::mutate(const std::string& id, const std::function<void(world::Character&)>& fn,
    std::optional<uint64_t> expected_generation, uint64_t* used_generation, bool purse_write) {
    // `mutate_mutex_` is held across metadata/progress writes, `mutex_` is not: readers (snapshot, find, persistent)
    // never wait for the database. Everything that changes a session (mutate, login, logout, set_skill_of_rank)
    // takes the gate first, so nothing can change the character between the copy below and the publish, and two
    // awards can neither lose XP nor reach the database out of order. Always gate, then `mutex_`, never the reverse.
    std::lock_guard<std::mutex> gate(mutate_mutex_);
    std::optional<world::Character> next;
    bool persistent = false;
    int64_t before_total = 0, after_total = 0;
    int64_t before_debt = 0, after_debt = 0;
    float before_corruption = 0, after_corruption = 0, before_blight = 0, after_blight = 0;
    uint32_t before_level = 0, after_level = 0;
    std::optional<std::string> changed_name;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = characters_.find(id);
        if (it == characters_.end()) return false;
        if (expected_generation && it->second.generation != *expected_generation) return false;
        if (used_generation) *used_generation = it->second.generation;
        next.emplace(it->second.character);
        fn(*next);
        // The few facts that decide what is stored, read off both characters: not two `snapshot()`s, which copy
        // every effect, purchase and stat on every hit, heal and cost (perf on the live server, 2026-10-31).
        const auto& before = it->second.character;
        const auto& after = *next;
        persistent = it->second.persistent;
        before_total = before.experience_total();
        after_total = after.experience_total();
        before_debt = before.experience_debt();
        after_debt = after.experience_debt();
        before_corruption = before.corruption();
        after_corruption = after.corruption();
        before_blight = before.corruption_blight();
        after_blight = after.corruption_blight();
        before_level = before.identity().level;
        after_level = after.identity().level;
        if (before.identity().name != after.identity().name) changed_name = after.identity().name;
    }
    // A transient session (`login_transient`, a `TestPlayer` bot) has no row
    // in `repository_` to write: its name/XP live only as long as the process,
    // like the rest of the character. A failed write leaves the live character unchanged.
    if (persistent) {
        if (changed_name) repository_.save_name(id, *changed_name);
        if (after_debt != before_debt) repository_.save_progress(id, after_total, after_level, after_debt);
        else if (after_total != before_total || after_level != before_level)
            repository_.save_progress(id, after_total, after_level);
        if (after_corruption != before_corruption || after_blight != before_blight)
            repository_.save_corruption(id, after_corruption, after_blight);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto& published = characters_.at(id);
    published.character = std::move(*next);
    if (purse_write) published.purse_generation = ++purse_clock_;
    sync_effect_clock_locked(id);
    return true;
}
// The changes that never touch what `mutate` stores (vitals, status effects): made on the live character in place,
// under the same gate and `mutex_`. `mutate` copies the whole Character first so that a failed database write leaves
// it as it was; these have no write, and that copy was the combat pass's largest allocation (perf, 2026-10-31). The
// gate still serializes them with `mutate`, whose copy-and-publish would otherwise overwrite a change made between.
bool WorldState::mutate_live(const std::string& id, const std::function<void(world::Character&)>& fn) {
    std::lock_guard<std::mutex> gate(mutate_mutex_);
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = characters_.find(id);
    if (it == characters_.end()) return false;
    fn(it->second.character);
    sync_effect_clock_locked(id);
    return true;
}
bool WorldState::set_gm_speed(const std::string& id, float multiplier) {
    return mutate(id, [&](auto& c){ c.set_gm_speed(multiplier); });
}
void WorldState::refresh_sheets() {
    std::vector<std::string> ids;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& [id, seated] : characters_) ids.push_back(id);
    }
    for (const auto& id : ids) mutate(id, [](auto& c) { c.refresh_live_rates(); });
}
bool WorldState::set_gm_hidden(const std::string& id, bool hidden) {
    return mutate(id, [&](auto& c){ c.set_gm_hidden(hidden); });
}
bool WorldState::set_gm_fly_speed(const std::string& id, float multiplier) {
    return mutate(id, [&](auto& c){ c.set_gm_fly_speed(multiplier); });
}

bool WorldState::set_gm_no_clip(const std::string& id, bool no_clip) {
    return mutate(id, [&](auto& c){ c.set_gm_no_clip(no_clip); });
}
bool WorldState::set_customization(const std::string& id, world::CharacterCustomization values) {
    return mutate(id, [&](auto& c){ c.set_customization(std::move(values)); });
}
bool WorldState::set_helmet_visible(const std::string& id, bool visible) {
    return mutate(id, [&](auto& c){ c.set_helmet_visible(visible); });
}
bool WorldState::set_cape_visible(const std::string& id, bool visible) {
    return mutate(id, [&](auto& c){ c.set_cape_visible(visible); });
}
bool WorldState::set_leveling_experience(const std::string& id, uint64_t leveling_type, int64_t total) {
    return mutate(id, [&](auto& c){ c.set_leveling_experience(leveling_type, total); });
}
bool WorldState::attune(const std::string& id, uint64_t attune_record) {
    bool added = false;
    return mutate(id, [&](auto& c){ added = c.attune(attune_record); }) && added;
}
bool WorldState::set_attunements(const std::string& id, const std::vector<uint64_t>& attune_records) {
    bool changed = false;
    return mutate(id, [&](auto& c){ changed = c.set_attunements(attune_records); }) && changed;
}
bool WorldState::set_home_attunement(const std::string& id, uint64_t attune_record) {
    bool changed = false;
    return mutate(id, [&](auto& c){ changed = c.set_home_attunement(attune_record); }) && changed;
}
bool WorldState::set_home_respawn_used(const std::string& id, double game_seconds) {
    bool changed = false;
    return mutate(id, [&](auto& c){ changed = c.set_home_respawn_used(game_seconds); }) && changed;
}
bool WorldState::set_currency(const std::string& id, uint64_t currency_def, uint64_t amount) {
    return mutate(id, [&](auto& c){ c.set_currency(currency_def, amount); }, {}, nullptr, /*purse_write=*/true);
}
std::optional<uint64_t> WorldState::purse_generation(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = characters_.find(id);
    if (it == characters_.end()) return std::nullopt;
    return it->second.purse_generation;
}
bool WorldState::add_leveling_experience(const std::string& id, uint64_t leveling_type, int64_t amount, int64_t* paid) {
    return mutate(id, [&](auto& c){
        // The owner's custom item (Character::custom_xp_multiplier) and the operator's live xp_weapon factor
        // (features/live_rates; the kill is the only caller, game_server_combat.cpp): a grant is multiplied, a removal is not.
        if (amount > 0)
            amount = multiplied_live(amount, c.custom_xp_multiplier(), live_rates::Rate::XpWeapon);
        c.set_leveling_experience(leveling_type, c.leveling_experience(leveling_type) + amount);
        if (paid) *paid = amount;
    });
}
std::optional<world::LevelingGrant> WorldState::add_leveling_experience_capped(const std::string& id,
                                                                              uint64_t leveling_type, int64_t amount,
                                                                              std::optional<int64_t> cap) {
    std::optional<world::LevelingGrant> grant;
    mutate(id, [&](auto& c){
        // Before the cap, so the cap still holds (Character::custom_xp_multiplier, and the operator's live xp_profession factor).
        if (amount > 0)
            amount = multiplied_live(amount, c.custom_xp_multiplier(), live_rates::Rate::XpProfession);
        grant = world::capped_leveling_grant(c.leveling_experience(leveling_type), amount, cap);
        if (grant->after != grant->before) c.set_leveling_experience(leveling_type, grant->after);
    });
    return grant;
}
std::optional<int64_t> WorldState::lower_leveling_experience_to(const std::string& id, uint64_t leveling_type, int64_t cap) {
    std::optional<int64_t> before;
    mutate(id, [&](auto& c){
        const int64_t total = c.leveling_experience(leveling_type);
        if (total <= cap) return;
        before = total;
        c.set_leveling_experience(leveling_type, cap);
    });
    return before;
}
bool WorldState::grant_experience(const std::string& id, uint64_t leveling_type, int64_t amount) {
    return leveling_type ? add_leveling_experience(id, leveling_type, amount) : add_experience(id, amount);
}
bool WorldState::add_experience_debt(const std::string& id, int64_t amount) {
    return mutate(id, [&](auto& c){
        const auto span = combat::experience_debt_span(c.snapshot().experience);
        c.set_experience_debt(combat::experience_debt_after(c.experience_debt(), amount, span));
    });
}
bool WorldState::set_experience_debt(const std::string& id, int64_t debt) {
    if (debt < 0) return false;
    return mutate(id, [&](auto& c){ c.set_experience_debt(debt); });
}
bool WorldState::set_corruption(const std::string& id, float corruption, float blight) {
    return mutate(id, [&](auto& c){ c.set_corruption(corruption, blight); });
}
bool WorldState::set_corruption_penalties(const std::string& id, world::Character::CorruptionPenalties penalties) {
    return mutate(id, [&](auto& c){ c.set_corruption_penalties(penalties); });
}
bool WorldState::purchase_skill(const std::string& id, const world::SkillPurchase& purchase, bool buy) {
    return mutate(id, [&](auto& c){ c.purchase_skill(purchase, buy); });
}
bool WorldState::remove_effect(const std::string& id, uint64_t effect_id) {
    bool removed = false;
    auto fn = [&](world::Character& c){ removed = c.remove_effect(effect_id); };
    mutate_live(id, std::ref(fn));
    return removed;
}

bool WorldState::has_effect(const std::string& id, uint64_t effect_id) {
    return read_id(id, [&](const auto& c){ return c.has_effect(effect_id); }).value_or(false);
}

float WorldState::temporary_health(const std::string& id) {
    return read_id(id, [](const auto& c){ return c.temporary_health(); }).value_or(0.0f);
}

std::vector<world::Character::Shield> WorldState::shields(const std::string& id) {
    return read_id(id, [](const auto& c){ return c.shields(); }).value_or(std::vector<world::Character::Shield>{});
}

bool WorldState::apply_effect_request(const std::string& id, const world::Character::EffectRequest& request) {
    bool applied = false;
    auto fn = [&](world::Character& c){ applied = c.apply_effect_request(request); };
    mutate_live(id, std::ref(fn));
    return applied;
}

float WorldState::evaluate_expression(const std::string& id, const std::string& expression,
                                      const std::string& what) {
    float value = 0.0f;
    auto fn = [&](world::Character& c){ value = c.evaluate_expression(expression, what); };
    mutate_live(id, std::ref(fn));
    return value;
}

std::optional<stats::StatSheetInput> WorldState::sheet_input(const std::string& id) {
    return read_id(id, [](const auto& c){ return c.sheet_input(); });
}

std::shared_ptr<const stats::StatDesignData> WorldState::stat_design() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stat_design_;
}

// Live, not `mutate`: the effects and the sheet are nothing `mutate` stores, and it is asked every second of every
// connection, mostly with no effect to age, which `mutate` found out only after copying the whole Character.
bool WorldState::age_effects(const std::string& id, double seconds) {
    auto fn = [&](world::Character& c){ c.age_effects(seconds); };
    return mutate_live(id, std::ref(fn));
}
std::vector<world::EquipmentStat> WorldState::take_effect_evaluation(const std::string& id) {
    std::vector<world::EquipmentStat> out;
    auto fn = [&](world::Character& c){ out = c.take_evaluation(); };
    mutate_live(id, std::ref(fn));
    return out;
}
std::vector<std::string> WorldState::take_effect_evaluation_errors(const std::string& id) {
    std::vector<std::string> out;
    auto fn = [&](world::Character& c){ out = c.take_evaluation_errors(); };
    mutate_live(id, std::ref(fn));
    return out;
}
bool WorldState::set_gm_tag_visible(const std::string& id, bool visible) {
    return mutate(id, [&](auto& c){ c.set_gm_tag_visible(visible); });
}
bool WorldState::set_dev_tag_visible(const std::string& id, bool visible) {
    return mutate(id, [&](auto& c){ c.set_dev_tag_visible(visible); });
}
bool WorldState::set_supporter_title(const std::string& id, std::string title) {
    auto fn = [&](world::Character& c){ c.set_supporter_title(std::move(title)); };
    return mutate_live(id, std::ref(fn));
}
bool WorldState::set_gm_tag_wanted(const std::string& id, bool wanted) {
    return mutate(id, [&](auto& c){ c.set_gm_tag_wanted(wanted); });
}
bool WorldState::set_dev_tag_wanted(const std::string& id, bool wanted) {
    return mutate(id, [&](auto& c){ c.set_dev_tag_wanted(wanted); });
}
bool WorldState::hide_gm_tag_for_login(const std::string& id) {
    return mutate(id, [](auto& c){ c.hide_gm_tag_for_login(); });
}
bool WorldState::set_modifier(const std::string& id, const std::string& source, world::Attribute attribute, float value) {
    return mutate(id, [&](auto& c){ c.set_modifier(source, attribute, value); });
}
bool WorldState::set_equipment(const std::string& id, const std::string& source,
                               const std::array<float, 6>& attributes, std::vector<world::EquipmentStat> stats) {
    return mutate(id, [&](auto& c){ c.set_equipment(source, attributes, std::move(stats)); });
}
bool WorldState::set_common_equipment(const std::string& id, const std::string& source,
                                      const std::array<float, 6>& attributes, std::vector<world::EquipmentStat> stats) {
    auto fn = [&](world::Character& c) { c.set_common_equipment(source, attributes, std::move(stats)); };
    return mutate_live(id, std::ref(fn));
}
bool WorldState::remove_modifiers(const std::string& id, const std::string& source) {
    return mutate(id, [&](auto& c){ c.remove_modifiers(source); });
}
bool WorldState::rename(const std::string& id, std::string name) {
    return mutate(id, [&](auto& c){ c.rename(std::move(name)); });
}
bool WorldState::apply_renamed(const std::string& id, std::string name) {
    auto fn = [&](world::Character& c){ c.rename(std::move(name)); };
    return mutate_live(id, std::ref(fn));
}
bool WorldState::set_current(const std::string& id, world::Vital vital, float value) {
    auto fn = [&](world::Character& c){ c.set_current(vital, value); };
    return mutate_live(id, std::ref(fn));
}
bool WorldState::damage(const std::string& id, float amount, float floor) {
    // Character::damage spends shields before VitalPool::damage validates amount/floor; keep mutate() rollback for invalid inputs.
    if (!std::isfinite(amount) || amount < 0.0f || !std::isfinite(floor) || floor < 0.0f)
        return mutate(id, [&](auto& c){ c.damage(amount, floor); });
    auto fn = [&](world::Character& c){ c.damage(amount, floor); };
    return mutate_live(id, std::ref(fn));
}
bool WorldState::heal(const std::string& id, float amount) {
    auto fn = [&](world::Character& c){ c.heal(amount); };
    return mutate_live(id, std::ref(fn));
}
bool WorldState::record_health_hit(const std::string& id, float delta, std::chrono::steady_clock::time_point now) {
    auto fn = [&](world::Character& c) { c.record_health_hit(delta, now); };
    return mutate_live(id, std::ref(fn));
}
std::optional<uint64_t> WorldState::native_death_generation(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = characters_.find(id);
    return found == characters_.end() ? std::nullopt : std::optional(found->second.generation);
}
bool WorldState::native_death_lease_current(const NativeDeathLease& lease) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = characters_.find(lease.character);
    return found != characters_.end() && found->second.generation == lease.session_generation;
}
std::optional<WorldState::NativeDeathLease> WorldState::begin_native_death_scope(
    const std::string& id, uint64_t instigator) {
    std::lock_guard<std::mutex> gate(mutate_mutex_);
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = characters_.find(id);
    if (it == characters_.end()) return std::nullopt;
    return NativeDeathLease{id, it->second.generation, it->second.character.begin_native_death_scope(instigator)};
}
std::optional<world::Character::NativeDeathNotice> WorldState::release_native_death_scope(
    const NativeDeathLease& lease,
    const world::NativeDeathScopes::ActorValid& actor_valid) {
    std::optional<world::Character::NativeDeathNotice> result;
    // actor_valid may consult already protected actor bindings, but must not
    // call a WorldState read/snapshot while mutate holds its lock.
    mutate(lease.character, [&](auto& c) { result = c.release_native_death_scope(lease.scope, actor_valid); },
        lease.session_generation);
    return result;
}
world::Character::NativeDeathCompletion WorldState::finish_native_death_notice(const NativeDeathLease& lease,
    const world::Character::NativeDeathNotice& notice,
    const world::NativeDeathScopes::ActorValid& actor_valid) {
    world::Character::NativeDeathCompletion result;
    mutate(lease.character, [&](auto& c) { result = c.finish_native_death_notice(notice, actor_valid); },
        lease.session_generation);
    return result;
}
bool WorldState::damage_native(const NativeDeathLease& lease, float amount, float floor) {
    // damage_native records history and spends shields before VitalPool::damage checks amount/floor; keep mutate() rollback for invalid inputs.
    if (!std::isfinite(amount) || amount < 0.0f || !std::isfinite(floor) || floor < 0.0f)
        return mutate(lease.character, [&](auto& c) { c.damage_native(lease.scope, amount, floor); },
            lease.session_generation);
    std::lock_guard<std::mutex> gate(mutate_mutex_);
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = characters_.find(lease.character);
    if (it == characters_.end() || it->second.generation != lease.session_generation) return false;
    it->second.character.damage_native(lease.scope, amount, floor);
    sync_effect_clock_locked(lease.character);
    return true;
}

float WorldState::take_native(const NativeDeathLease& lease, world::Vital which, float amount) {
    std::lock_guard<std::mutex> gate(mutate_mutex_);
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = characters_.find(lease.character);
    if (it == characters_.end() || it->second.generation != lease.session_generation) return 0;
    const float taken = it->second.character.take_native(lease.scope, which, amount);
    sync_effect_clock_locked(lease.character);
    return taken;
}

bool WorldState::is_dead(const std::string& id) const {
    return read_id(id, [](const auto& c){ return !c.alive(); }).value_or(false);
}
bool WorldState::revive(const std::string& id) {
    bool revived = false;
    auto fn = [&](world::Character& c){ revived = c.revive(); };
    return mutate_live(id, std::ref(fn)) && revived;
}
world::HoldResult WorldState::hold_status(const std::string& id, world::StatusEffect effect,
                                          const world::StackOrder& order) {
    world::HoldResult result;
    auto fn = [&](world::Character& c){ result = c.hold_status(std::move(effect), order); };
    mutate_live(id, std::ref(fn));
    return result;
}
// The effect pass asks both for every character on every combat pass (`CharacterEffectWorld::expired`,
// `due_ticks`), and nearly always nothing is due. `mutate` copies the whole character and takes two snapshots of
// it; for 61 players that was the largest share of the live server's allocations (perf, 2026-10-31). So the
// question is asked first on the character as it stands, under `mutex_` alone, as a reader. What comes due between
// the two is the next pass's.
bool WorldState::status_due(const std::string& id, bool (world::Character::*due)(std::chrono::steady_clock::time_point) const,
                            std::chrono::steady_clock::time_point now) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = characters_.find(id);
    return it != characters_.end() && (it->second.character.*due)(now);
}
std::vector<world::StatusEffect> WorldState::reap_status(const std::string& id, std::chrono::steady_clock::time_point now) {
    std::vector<world::StatusEffect> out;
    if (!status_due(id, &world::Character::status_reap_due, now)) return out;
    auto fn = [&](world::Character& c){ out = c.reap_status(now); };
    mutate_live(id, std::ref(fn));
    return out;
}
std::vector<world::StatusEffect> WorldState::due_status(const std::string& id, std::chrono::steady_clock::time_point now) {
    std::vector<world::StatusEffect> out;
    if (!status_due(id, &world::Character::status_tick_due, now)) return out;
    auto fn = [&](world::Character& c){ out = c.due_status(now); };
    mutate_live(id, std::ref(fn));
    return out;
}
std::vector<std::pair<uint64_t, world::StatusEffect>> WorldState::reap_status_batch(
    const std::map<uint64_t, std::string>& actors, std::chrono::steady_clock::time_point now) {
    std::vector<std::pair<uint64_t, std::string>> due;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!effect_clock_.has_due_expiry(now)) return {};
        const auto due_gens = effect_clock_.pop_due_expiries(now);
        std::unordered_set<std::string> due_ids;
        due_ids.reserve(due_gens.size());
        for (const uint64_t gen : due_gens) {
            if (const auto found = id_by_generation_.find(gen); found != id_by_generation_.end())
                due_ids.insert(found->second);
        }
        std::unordered_set<std::string> matched_ids;
        for (const auto& [actor, id] : actors) {
            if (!due_ids.count(id)) continue;
            const auto it = characters_.find(id);
            if (it != characters_.end() && it->second.character.status_reap_due(now)) {
                due.emplace_back(actor, id);
                matched_ids.insert(id);
            } else if (it != characters_.end()) {
                sync_effect_clock_locked(id);
            }
        }
        for (const auto& id : due_ids) {
            if (!matched_ids.count(id)) sync_effect_clock_locked(id);
        }
    }
    std::vector<std::pair<uint64_t, world::StatusEffect>> out;
    for (const auto& [actor, id] : due) {
        std::vector<world::StatusEffect> reaped;
        auto fn = [&](world::Character& c) { reaped = c.reap_status(now); };
        mutate_live(id, std::ref(fn));
        for (auto& effect : reaped) out.emplace_back(actor, std::move(effect));
    }
    return out;
}
std::vector<std::pair<uint64_t, world::StatusEffect>> WorldState::due_status_batch(
    const std::map<uint64_t, std::string>& actors, std::chrono::steady_clock::time_point now) {
    std::vector<std::pair<uint64_t, std::string>> due;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!effect_clock_.has_due_tick(now)) return {};
        const auto due_gens = effect_clock_.pop_due_ticks(now);
        std::unordered_set<std::string> due_ids;
        due_ids.reserve(due_gens.size());
        for (const uint64_t gen : due_gens) {
            if (const auto found = id_by_generation_.find(gen); found != id_by_generation_.end())
                due_ids.insert(found->second);
        }
        std::unordered_set<std::string> matched_ids;
        for (const auto& [actor, id] : actors) {
            if (!due_ids.count(id)) continue;
            const auto it = characters_.find(id);
            if (it != characters_.end() && it->second.character.status_tick_due(now)) {
                due.emplace_back(actor, id);
                matched_ids.insert(id);
            } else if (it != characters_.end()) {
                sync_effect_clock_locked(id);
            }
        }
        for (const auto& id : due_ids) {
            if (!matched_ids.count(id)) sync_effect_clock_locked(id);
        }
    }
    std::vector<std::pair<uint64_t, world::StatusEffect>> out;
    for (const auto& [actor, id] : due) {
        std::vector<world::StatusEffect> ticked;
        auto fn = [&](world::Character& c) { ticked = c.due_status(now); };
        mutate_live(id, std::ref(fn));
        for (auto& effect : ticked) out.emplace_back(actor, std::move(effect));
    }
    return out;
}
float WorldState::heal_effect(const std::string& id, float amount) {
    if (!(amount > 0.0f)) return 0.0f;
    float delta = 0.0f;
    auto fn = [&](world::Character& c) {
        if (c.dead()) return;
        const float before = c.health().current;
        c.record_health_hit(amount);
        c.heal(amount);
        delta = c.health().current - before;
    };
    mutate_live(id, std::ref(fn));
    return delta;
}
float WorldState::move_effect_stat(const std::string& id, const std::string& stat, float by,
                                   std::optional<float> low, std::optional<float> high) {
    float value = 0.0f;
    auto fn = [&](world::Character& c){ value = c.move_effect_stat(stat, by, low, high); };
    mutate_live(id, std::ref(fn));
    return value;
}
bool WorldState::spend(const std::string& id, world::Vital vital, float amount, float floor) {
    bool spent = false;
    auto fn = [&](world::Character& c){ spent = c.spend(vital, amount, floor); };
    return mutate_live(id, std::ref(fn)) && spent;
}
float WorldState::take(const std::string& id, world::Vital vital, float amount) {
    float taken = 0;
    auto fn = [&](world::Character& c){ taken = c.take(vital, amount); };
    mutate_live(id, std::ref(fn));
    return taken;
}
float WorldState::restore(const std::string& id, world::Vital vital, float amount) {
    float given = 0;
    auto fn = [&](world::Character& c){ given = c.restore(vital, amount); };
    mutate_live(id, std::ref(fn));
    return given;
}
bool WorldState::set_experience(const std::string& id, int64_t total) {
    return mutate(id, [&](auto& c){
        const auto level = experience_curve_->level_for(total);
        const auto maxima = bootstrap::initial_class_vitals(c.snapshot().identity.class_name, level);
        if (!maxima) throw std::invalid_argument("No verified class/level rules");
        c.set_experience(total, maxima->health, maxima->mana, maxima->stamina);
    });
}
bool WorldState::add_experience(const std::string& id, int64_t amount, int64_t* paid) {
    return mutate(id, [&](auto& c){
        // The Adventuring LevelingTypeDef's XPMultiplier, read on the sheet
        // the grant lands on (world/adventuring_experience.h): an Adventuring
        // XP scroll's +0.05 makes a kill's 100 a 105.
        // And the operator's live xp_character factor (features/live_rates).
        const auto requested = multiplied_live(
            amount, c.adventuring_xp_multiplier() * c.custom_xp_multiplier(), live_rates::Rate::XpCharacter);
        if (requested < 0) throw std::invalid_argument("Experience award is negative or overflows");
        // Compute and apply under the same lock: concurrent awards cannot lose XP.
        const auto before = c.snapshot().experience.total;
        const auto repayment = combat::repay_experience_debt(c.experience_debt(), requested);
        // Stop ordinary awards before the client's unsupported level 26.
        // Apply the cap after scrolls; already higher saved or GM totals stay
        // intact. Bootstrap and runtime bound their wire total separately.
        const auto cap = world::adventuring_experience_cap(*experience_curve_);
        const auto granted = cap ? world::capped_leveling_grant(before, repayment.experience, cap).granted()
                                 : repayment.experience;
        world::ExperienceProgress next(experience_curve_, before);
        next.add_experience(granted);
        const auto maxima = bootstrap::initial_class_vitals(c.snapshot().identity.class_name,
                                                             next.snapshot().level);
        // login's fallback for a class outside the eight verified rule sets:
        // a kill on the combat thread must not throw out of add_experience,
        // since nothing above it (tick_lingering_zones, drain_pending_hits,
        // award_kill) catches on that thread.
        const auto values = maxima.value_or(bootstrap::kUnknownClassFallback);
        c.add_experience(granted, values.health, values.mana, values.stamina);
        const auto debt_paid = c.experience_debt() - repayment.debt;
        c.set_experience_debt(repayment.debt);
        if (paid) *paid = debt_paid + granted;
    });
}
bool WorldState::set_level(const std::string& id, uint32_t level) {
    return mutate(id, [&](auto& c){
        const auto maxima = bootstrap::initial_class_vitals(c.snapshot().identity.class_name, level);
        if (!maxima) throw std::invalid_argument("No verified class/level rules");
        c.set_level(level, maxima->health, maxima->mana, maxima->stamina);
    });
}
bool WorldState::set_appearance(const std::string& id, std::vector<world::AppearanceEntry> entries) {
    return mutate(id, [&](auto& c){ c.set_appearance(std::move(entries)); });
}
bool WorldState::set_held_items(const std::string& id, std::vector<world::HeldItemEntry> entries) {
    return mutate(id, [&](auto& c){ c.set_held_items(std::move(entries)); });
}
bool WorldState::set_using_ranged_weapon(const std::string& id, bool ranged) {
    return mutate(id, [&](auto& c){ c.set_using_ranged_weapon(ranged); });
}
bool WorldState::set_weapon_skill_tree(const std::string& id, uint64_t tree) {
    return mutate(id, [&](auto& c){ c.set_weapon_skill_tree(tree); });
}
bool WorldState::set_shield_equipped(const std::string& id, bool worn) {
    return mutate(id, [&](auto& c){ c.set_shield_equipped(worn); });
}
bool WorldState::set_cargo_hold(const std::string& id, std::optional<world::CargoHoldItem> crate) {
    return mutate(id, [&](auto& c){ c.set_cargo_hold(crate); });
}
bool WorldState::set_carried_items(const std::string& id, std::vector<uint64_t> items) {
    return mutate(id, [&](auto& c){ c.set_carried_items(std::move(items)); });
}
bool WorldState::set_consumed_item(const std::string& id, world::ConsumedItem consumed) {
    return mutate(id, [&](auto& c){ c.set_consumed_item(std::move(consumed)); });
}
// Live, as `age_effects`: the combat bit and the sheet it re-evaluates are not stored, and this too runs every second
// of every connection (regenerate_character), nearly always with the bit unchanged.
bool WorldState::set_in_combat(const std::string& id, bool fighting) {
    auto fn = [&](world::Character& c){ c.set_in_combat(fighting); };
    return mutate_live(id, std::ref(fn));
}
bool WorldState::set_equipment_stats(const std::string& id, std::vector<world::EquipmentStat> stats) {
    return mutate(id, [&](auto& c){ c.set_equipment_stats(std::move(stats)); });
}
bool WorldState::fill_vitals(const std::string& id) {
    auto fn = [](world::Character& c){ c.fill_vitals(); };
    return mutate_live(id, std::ref(fn));
}
uint32_t WorldState::reserve_effect_item(const std::string& id) {
    uint32_t item = 0;
    auto fn = [&](world::Character& c){ item = c.next_effect_item(); };
    mutate_live(id, std::ref(fn));
    return item;
}

bool WorldState::regenerate(const std::string& id, double seconds, bool stamina) {
    auto fn = [&](world::Character& c){ c.regenerate(seconds, stamina); };
    return mutate_live(id, std::ref(fn));
}
bool WorldState::tick_regeneration(const std::string& id, bool fighting, double seconds, bool stamina) {
    auto fn = [&](world::Character& c) {
        c.set_in_combat(fighting);
        c.regenerate(seconds, stamina);
        c.age_effects(seconds);
    };
    return mutate_live(id, std::ref(fn));
}
}
