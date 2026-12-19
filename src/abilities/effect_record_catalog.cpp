// Holds the bodies moved out of effect_record_catalog.h.
// The header's own file comment explains the thing.
#include "abilities/effect_record_catalog.h"

#include <algorithm>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace aoc::abilities {

EffectRecordCatalog EffectRecordCatalog::load(const std::filesystem::path& path) {
        EffectRecordCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        std::vector<std::pair<std::string, std::string>> grouped;   // effect, group id
        const auto identifier = [](const nlohmann::json& object, const char* key) -> uint64_t {
            const auto text = object.value(key, std::string{});
            return text.empty() ? 0 : std::stoull(text, nullptr, 0);
        };
        const auto strings = [](const nlohmann::json& object, const char* key) {
            std::vector<std::string> out;
            for (const auto& value : object.value(key, nlohmann::json::array()))
                out.push_back(value.get<std::string>());
            return out;
        };
        const auto mask = [](const nlohmann::json& object, const char* key,
                             uint8_t allowed) -> std::optional<uint8_t> {
            const auto found = object.find(key);
            if (found == object.end() || !found->is_number_integer() || *found < 0 || *found > allowed)
                return std::nullopt;
            return found->get<uint8_t>();
        };
        for (const auto& entry : document.value("effects", nlohmann::json::array())) {
            EffectRecord record;
            record.name = entry.value("name", std::string{});
            if (record.name.empty()) continue;
            record.id = identifier(entry, "effect_id");
            record.tags = strings(entry, "tags");
            if (const auto rules = entry.find("application_roll"); rules != entry.end() && rules->is_object())
                record.application_roll = EffectApplicationRollRules{rules->at("immune").get<std::string>(),
                    rules->at("override_default_resist_rate").get<bool>(), rules->at("resist_rate").get<std::string>()};
            if (const auto id = entry.value("crowd_control_id", std::string{}); !id.empty())
                record.crowd_control_id = std::stoull(id, nullptr, 0);
            if (const auto id = entry.value("effect_fx_id", std::string{}); !id.empty())
                record.effect_fx_id = std::stoull(id, nullptr, 0);
            record.duration = entry.value("duration", std::string{});
            record.infinite_duration = entry.value("infinite_duration", false);
            if (const auto flag = entry.find("dispellable"); flag != entry.end() && flag->is_boolean())
                record.dispellable = flag->get<bool>();
            record.set_unkillable = entry.value("set_unkillable", false);
            record.grants_pvp_opt_in_protection = entry.value("grants_pvp_opt_in_protection", false);
            record.persists_through_death = entry.value("persists_through_death", false);
            record.persists_relog = entry.value("persists_relog", false);
            record.stacking = entry.value("stacking", std::string{});
            record.category = entry.value("category", std::string{});
            record.requirement = entry.value("requirement", std::string{});
            record.tick_timer = entry.value("tick_timer", 0.0);
            record.ignore_initial_tick = entry.value("ignore_initial_tick", false);
            record.recalculate_on_tick = entry.value("recalculate_on_tick", false);
            record.pre_apply = strings(entry, "pre_apply");
            record.apply = strings(entry, "apply");
            record.tick = strings(entry, "tick");
            record.consume = strings(entry, "consume");
            record.remove = strings(entry, "remove");
            record.expire = strings(entry, "expire");
            record.end = strings(entry, "end");
            record.stat_mods = strings(entry, "stat_mods");
            if (const auto rules = entry.find("proc_fragilities"); rules != entry.end()) {
                if (!rules->is_array()) throw std::invalid_argument("Effect proc fragilities must be an array");
                for (const auto& rule : *rules) {
                    const nlohmann::json consume_events = {{"ability", {"Consume"}}};
                    const nlohmann::json owner_hits_events = {{"hit", {"OwnerHits"}}};
                    const auto& events = rule.at("events");
                    const bool on_owner_hits = events == owner_hits_events;
                    if (!on_owner_hits && events != consume_events)
                        throw std::invalid_argument("Unsupported effect proc fragility events");
                    EffectProcFragility fragility{identifier(rule, "fragility_id"),
                        rule.at("name").get<std::string>(),
                        rule.at("should_break_effect_immediately").get<std::string>(),
                        on_owner_hits};
                    if (!fragility.id || fragility.name.empty() || fragility.should_break_effect_immediately.empty())
                        throw std::invalid_argument("Incomplete effect proc fragility");
                    record.proc_fragilities.push_back(std::move(fragility));
                }
            }
            if (const auto rules = entry.find("hit_fragilities"); rules != entry.end() && rules->is_array()) {
                for (const auto& rule : *rules) {
                    record.hit_fragilities.push_back({
                        identifier(rule, "fragility_id"),
                        rule.value("name", std::string{}),
                        rule.value("should_break_immediately", std::string{}),
                        rule.value("should_accumulate", std::string{}),
                        rule.value("break_threshold", std::string{}),
                        rule.value("accumulation_rate", std::string{}),
                    });
                }
            }
            if (const auto rules = entry.find("resistances"); rules != entry.end()) {
                if (!rules->is_array()) throw std::invalid_argument("Effect resistances must be an array");
                record.resistances.emplace();
                for (const auto& rule : *rules)
                    record.resistances->push_back({identifier(rule, "resistance_id"),
                        rule.at("name").get<std::string>(), rule.at("effect_filter").get<std::string>(),
                        rule.at("proc_rate").get<std::string>()});
            }
            record.stack = stacking_of(entry);
            record.stack.rule = record.stacking;
            const auto group = entry.value("effect_group", std::string{});
            if (!group.empty()) grouped.emplace_back(record.name, group);
            if (record.id) catalog.by_effect_id_[record.id] = record.name;
            catalog.effects_[record.name] = std::move(record);
        }
        // An effect in a group stacks by the group's block, whatever its own
        // says: that is how the client reads every one of these fields.
        // 280 effects are in one of 19 groups -- consumables, Bard notes,
        // Enchant Weapon -- and none of the Mage's.
        const auto groups = document.value("effect_groups", nlohmann::json::object());
        for (const auto& [name, entry] : groups.items()) {
            auto block = stacking_of(entry);
            block.rule = entry.value("stacking", std::string{});
            block.group = name;
            catalog.groups_[entry.value("group_id", std::string{})] = std::move(block);
        }
        for (const auto& [name, group] : grouped)
            if (const auto it = catalog.groups_.find(group); it != catalog.groups_.end()) {
                catalog.effects_[name].stack = it->second;
                catalog.members_[it->second.group].push_back(catalog.effects_[name].id);
            }
        // Bound, not a temporary: `items()` over a temporary object hands
        // back references into something already destroyed, and nlohmann
        // reports that as "cannot use value() with null".
        if (const auto defaults = document.find("critical_defaults"); defaults != document.end() && defaults->is_object())
            catalog.default_critical_rate_ = defaults->value("rate", std::string{});
        if (const auto defaults = document.find("hit_roll_defaults"); defaults != document.end() && defaults->is_object()) {
            catalog.default_miss_rate_ = defaults->value("miss", std::string{});
            catalog.default_block_rate_ = defaults->value("block", std::string{});
        }
        if (const auto defaults = document.find("effect_application_defaults");
            defaults != document.end() && defaults->is_object())
            catalog.default_effect_resist_rate_ = defaults->value("resist", std::string{});
        if (const auto context = document.find("effect_application_context");
            context != document.end() && context->is_object() && context->contains("boss_ignore_tags")) {
            if (!context->at("boss_ignore_tags").is_array())
                throw std::invalid_argument("Boss ignore tags must be an array");
            catalog.boss_ignore_tags_ = strings(*context, "boss_ignore_tags");
        }
        if (const auto debt = document.find("experience_debt_profile"); debt != document.end() && debt->is_object())
            catalog.experience_debt_profile_ = ExperienceDebtProfile{
                debt->at("base_ratio").get<double>(), debt->at("non_corrupt_threshold").get<double>(),
                debt->at("combatant_multiplier").get<double>(), debt->at("dampening_rate").get<double>(),
                identifier(*debt, "corruption_tier_stat_id"), identifier(*debt, "corruption_multiplier_curve_id"),
                identifier(*debt, "debt_multiplier_stat_id")};
        const auto fired = document.value("hits", nlohmann::json::object());
        for (const auto& [name, entry] : fired.items()) {
            EffectHit hit;
            hit.name = name;
            hit.id = identifier(entry, "hit_id");
            hit.requirement = entry.value("requirement", std::string{});
            const auto caps = entry.value("caps", nlohmann::json::object());
            hit.caps.max_targets = caps.value("max_targets", std::string{});
            hit.caps.max_per_target = caps.value("max_per_target", std::string{});
            hit.caps.max_global = caps.value("max_global", std::string{});
            if (const auto critical = entry.find("critical"); critical != entry.end() && critical->is_object())
                hit.critical = HitCriticalRules{critical->value("force_roll", false), critical->value("force_cant", false),
                                                critical->value("override_default_rate", false),
                                                critical->value("rate", std::string{}), critical->value("uses_item_tags", false)};
            const auto roll_rules = [&](const char* name) -> std::optional<HitRollRules> {
                const auto roll = entry.find(name);
                if (roll == entry.end() || !roll->is_object()) return std::nullopt;
                return HitRollRules{roll->at("force_roll").get<bool>(), roll->at("force_cant").get<bool>(),
                    roll->at("override_default_rate").get<bool>(), roll->at("rate").get<std::string>(),
                    roll->at("uses_item_tags").get<bool>()};
            };
            hit.miss = roll_rules("miss");
            hit.block = roll_rules("block");
            hit.stat_mods = strings(entry, "stat_mods");
            hit.tags = strings(entry, "tags");
            hit.removes = strings(entry, "removes");
            hit.max_removed = entry.value("max_removed", 0);
            hit.removal_filter = entry.value("removal_filter", std::string{});
            hit.remove_as_dispel = entry.value("remove_as_dispel", false);
            hit.modifies = strings(entry, "modify_effects");
            hit.modify_cooldowns = strings(entry, "modify_cooldowns");
            if (const auto push = entry.find("impulse"); push != entry.end() && push->is_object()) {
                EffectHit::Impulse impulse;
                impulse.magnitude = push->value("magnitude", std::string{});
                impulse.angle = push->value("angle", std::string{});
                if (const auto way = push->find("direction"); way != push->end() && way->is_array() && way->size() == 2
                    && (*way)[0].is_number() && (*way)[1].is_number()) {
                    impulse.direction_x = (*way)[0].get<double>();
                    impulse.direction_y = (*way)[1].get<double>();
                }
                impulse.velocity_change = push->value("velocity_change", false);
                impulse.origin_location = push->value("origin_location", std::string{});
                impulse.origin_orientation = push->value("origin_orientation", std::string{});
                impulse.rotation = push->value("rotation", std::string{});
                hit.impulse = std::move(impulse);
            }
            if (const auto revive = entry.find("resurrect"); revive != entry.end() && revive->is_object()) {
                hit.resurrect = revive->value("record", std::string{});
                hit.resurrect_id = identifier(*revive, "record_id");
            }
            // Separate masks cannot supply an unknown target mask.
            hit.targets = static_cast<uint8_t>(entry.value("applicable_targets", 0));
            hit.applicable_types = mask(entry, "applicable_types", 0x07);
            hit.life_states = mask(entry, "applicable_life_states", 0x03);
            if (const auto shape = entry.find("native_nonstat_stages_empty"); shape != entry.end())
                hit.native_nonstat_stages_empty = shape->get<bool>();
            if (const auto shape = entry.find("native_nc_only_application"); shape != entry.end())
                hit.native_nc_only_application = shape->get<bool>();
            if (const auto shape = entry.find("native_reflect_stat_only"); shape != entry.end())
                hit.native_reflect_stat_only = shape->get<bool>();
            hit.share_threats = entry.value("share_threats", false);
            hit.share_threat_values = entry.value("share_threat_values", false);
            hit.copy_hate = entry.value("copy_hate", false);
            for (const auto& applied : entry.value("effects", nlohmann::json::array())) {
                std::string requirement = applied.value("requirement", std::string{});
                const uint64_t effect_id = identifier(applied, "effect_id");
                // shortcut: Cleric_Condemn key 2 (Cleric_Condemn_Infernal) has no montage notify to
                // convert Burning into Status_Conflagrating before key 1 lands; remove once key 2 is wired.
                if (hit.id == 0x5429e43d88e40281ULL) {
                    if (effect_id == 0x5429e5cb5b5c0da0ULL)
                        requirement =
                            "GetEffectCount(GetTarget(), $#3377240744094973029:6064629030686294029$) == 0 && "
                            "GetStat(GetTarget(), $#5365104778484440215:6064631359014770589$) <= 0";
                    else if (effect_id == 0x5429e63a2851002bULL)
                        requirement =
                            "GetEffectCount(GetTarget(), $#3377240744094973029:6064629030686294029$) > 0 || "
                            "GetStat(GetTarget(), $#5365104778484440215:6064631359014770589$) > 0";
                }
                hit.effects.push_back({applied.value("effect", std::string{}),
                                       effect_id,
                                       applied.value("stacks", std::string{}),
                                       std::move(requirement),
                                       applied.value("duration", std::string{})});
            }
            for (const auto& link : entry.value("recursive", nlohmann::json::array()))
                hit.recursive.push_back({link.value("hit", std::string{}),
                                         identifier(link, "hit_id"),
                                         link.value("targeting", std::string{}),
                                         identifier(link, "targeting_id")});
            for (const auto& launched : entry.value("projectiles", nlohmann::json::array()))
                hit.projectiles.push_back(identifier(launched, "projectile_id"));
            for (const auto& self : entry.value("self_effects", nlohmann::json::array()))
                hit.self_effects.push_back({self.value("behavior", std::string{}),
                                            self.value("effect", std::string{}),
                                            identifier(self, "effect_id"),
                                            self.value("stacks", std::string{}),
                                            self.value("max_applications", 0)});
            for (const auto& term : entry.value("input_terms", nlohmann::json::array()))
                hit.input_terms.push_back({identifier(term, "term_id"),
                                           term.value("value", std::string{}),
                                           term.value("optional", false),
                                           term.value("filter", std::string{}),
                                           term.value("keep_beyond_scope", false),
                                           term.value("merge", std::string{})});
            for (const auto& modifier : entry.value("progress_modifiers", nlohmann::json::array()))
                hit.progress_modifiers.push_back({modifier.value("record", std::string{}),
                                                  identifier(modifier, "record_id"),
                                                  modifier.value("trigger", std::string{}),
                                                  modifier.value("seconds", std::string{})});
            catalog.by_hit_id_[hit.id] = name;
            catalog.hits_[name] = std::move(hit);
        }
        const auto moved = document.value("magnitudes", nlohmann::json::object());
        for (const auto& [name, entry] : moved.items()) {
            EffectMagnitude magnitude;
            magnitude.name = name;
            magnitude.id = identifier(entry, "magnitude_id");
            magnitude.stat = entry.value("stat", std::string{});
            magnitude.value = entry.value("value", std::string{});
            magnitude.terms = strings(entry, "terms");
            for (const auto& term : entry.value("term_ids", nlohmann::json::array()))
                magnitude.term_ids.push_back(std::stoull(term.get<std::string>(), nullptr, 0));
            magnitude.shows_text = entry.value("shows_text", true);
            catalog.magnitudes_[name] = std::move(magnitude);
            catalog.magnitude_by_folded_name_.emplace(lowercase(name), name);
            if (const auto id = catalog.magnitudes_[name].id) catalog.magnitude_name_by_id_[id] = name;
        }
        const auto modifying = document.value("modify_effects", nlohmann::json::object());
        for (const auto& [name, entry] : modifying.items()) {
            ModifyEffect modify;
            modify.name = name;
            modify.id = identifier(entry, "modify_id");
            modify.targets = strings(entry, "targets");
            modify.delta_seconds = entry.value("delta_seconds", std::string{});
            modify.delta_stacks = entry.value("delta_stacks", std::string{});
            catalog.modifies_[name] = std::move(modify);
        }
        const auto cooling = document.value("modify_cooldowns", nlohmann::json::object());
        for (const auto& [name, entry] : cooling.items()) {
            ModifyCooldown modify;
            modify.name = name;
            modify.id = identifier(entry, "modify_cooldown_id");
            modify.abilities = strings(entry, "abilities");
            modify.use_ability_cost = entry.value("use_ability_cost", false);
            modify.delta_seconds = entry.value("delta_seconds", std::string{});
            modify.delta_charges = entry.value("delta_charges", std::string{});
            modify.should_trigger = entry.value("should_trigger", std::string{});
            catalog.modify_cooldowns_[name] = std::move(modify);
        }
        const auto revivals = document.value("resurrects", nlohmann::json::object());
        for (const auto& [name, entry] : revivals.items()) {
            EffectResurrect revive;
            revive.name = name;
            revive.id = identifier(entry, "record_id");
            revive.prompt = entry.value("prompt", false);
            revive.health_ratio = entry.value("health_ratio", std::string{});
            revive.mana_ratio = entry.value("mana_ratio", std::string{});
            revive.stamina_ratio = entry.value("stamina_ratio", std::string{});
            catalog.resurrects_[name] = std::move(revive);
        }
        // Which hit moves a magnitude, for a magnitude no hit is named for:
        // a combo hit's damage row (`WeaponCombo_2H_Axe_03`) is moved by
        // `WeaponCombo_Axe_2H_Hit3`. A hit that is a weapon combo's beats any
        // other that names the same row.
        const auto is_combo = [](const EffectHit& hit) {
            return std::any_of(hit.tags.begin(), hit.tags.end(),
                               [](const std::string& tag) { return lowercase(tag) == "ability.weaponcombo"; });
        };
        for (const auto& [hit_name, hit] : catalog.hits_)
            for (const auto& moved : hit.stat_mods) {
                const auto [at, added] = catalog.hit_of_magnitude_.emplace(moved, hit_name);
                if (!added && !is_combo(catalog.hits_.at(at->second)) && is_combo(hit)) at->second = hit_name;
            }
        catalog.rebuild_indexes();
        return catalog;
}

EffectRecordCatalog::EffectRecordCatalog(const EffectRecordCatalog& other)
    : effects_(other.effects_),
      hits_(other.hits_),
      default_critical_rate_(other.default_critical_rate_),
      default_miss_rate_(other.default_miss_rate_),
      default_block_rate_(other.default_block_rate_),
      default_effect_resist_rate_(other.default_effect_resist_rate_),
      boss_ignore_tags_(other.boss_ignore_tags_),
      experience_debt_profile_(other.experience_debt_profile_),
      by_effect_id_(other.by_effect_id_),
      by_hit_id_(other.by_hit_id_),
      magnitudes_(other.magnitudes_),
      magnitude_by_folded_name_(other.magnitude_by_folded_name_),
      magnitude_name_by_id_(other.magnitude_name_by_id_),
      hit_of_magnitude_(other.hit_of_magnitude_),
      modifies_(other.modifies_),
      modify_cooldowns_(other.modify_cooldowns_),
      resurrects_(other.resurrects_),
      groups_(other.groups_),
      members_(other.members_) {
    rebuild_indexes();
}

EffectRecordCatalog& EffectRecordCatalog::operator=(const EffectRecordCatalog& other) {
    if (this == &other) return *this;
    EffectRecordCatalog copy(other);
    *this = std::move(copy);
    return *this;
}

EffectRecordCatalog::EffectRecordCatalog(EffectRecordCatalog&& other) noexcept
    : effects_(std::move(other.effects_)),
      hits_(std::move(other.hits_)),
      default_critical_rate_(std::move(other.default_critical_rate_)),
      default_miss_rate_(std::move(other.default_miss_rate_)),
      default_block_rate_(std::move(other.default_block_rate_)),
      default_effect_resist_rate_(std::move(other.default_effect_resist_rate_)),
      boss_ignore_tags_(std::move(other.boss_ignore_tags_)),
      experience_debt_profile_(std::move(other.experience_debt_profile_)),
      by_effect_id_(std::move(other.by_effect_id_)),
      by_hit_id_(std::move(other.by_hit_id_)),
      magnitudes_(std::move(other.magnitudes_)),
      magnitude_by_folded_name_(std::move(other.magnitude_by_folded_name_)),
      magnitude_name_by_id_(std::move(other.magnitude_name_by_id_)),
      hit_of_magnitude_(std::move(other.hit_of_magnitude_)),
      modifies_(std::move(other.modifies_)),
      modify_cooldowns_(std::move(other.modify_cooldowns_)),
      resurrects_(std::move(other.resurrects_)),
      groups_(std::move(other.groups_)),
      members_(std::move(other.members_)),
      effects_by_name_(std::move(other.effects_by_name_)),
      effect_by_id_idx_(std::move(other.effect_by_id_idx_)),
      mutable_effect_by_id_idx_(std::move(other.mutable_effect_by_id_idx_)),
      hits_by_name_(std::move(other.hits_by_name_)),
      hit_by_id_idx_(std::move(other.hit_by_id_idx_)),
      magnitudes_by_name_(std::move(other.magnitudes_by_name_)),
      magnitudes_by_folded_idx_(std::move(other.magnitudes_by_folded_idx_)),
      mutable_magnitude_by_id_idx_(std::move(other.mutable_magnitude_by_id_idx_)),
      hit_of_magnitude_idx_(std::move(other.hit_of_magnitude_idx_)),
      modifies_by_name_(std::move(other.modifies_by_name_)),
      modify_cooldowns_by_name_(std::move(other.modify_cooldowns_by_name_)),
      resurrects_by_name_(std::move(other.resurrects_by_name_)),
      members_by_name_(std::move(other.members_by_name_)) {}

EffectRecordCatalog& EffectRecordCatalog::operator=(EffectRecordCatalog&& other) noexcept {
    if (this == &other) return *this;
    effects_ = std::move(other.effects_);
    hits_ = std::move(other.hits_);
    default_critical_rate_ = std::move(other.default_critical_rate_);
    default_miss_rate_ = std::move(other.default_miss_rate_);
    default_block_rate_ = std::move(other.default_block_rate_);
    default_effect_resist_rate_ = std::move(other.default_effect_resist_rate_);
    boss_ignore_tags_ = std::move(other.boss_ignore_tags_);
    experience_debt_profile_ = std::move(other.experience_debt_profile_);
    by_effect_id_ = std::move(other.by_effect_id_);
    by_hit_id_ = std::move(other.by_hit_id_);
    magnitudes_ = std::move(other.magnitudes_);
    magnitude_by_folded_name_ = std::move(other.magnitude_by_folded_name_);
    magnitude_name_by_id_ = std::move(other.magnitude_name_by_id_);
    hit_of_magnitude_ = std::move(other.hit_of_magnitude_);
    modifies_ = std::move(other.modifies_);
    modify_cooldowns_ = std::move(other.modify_cooldowns_);
    resurrects_ = std::move(other.resurrects_);
    groups_ = std::move(other.groups_);
    members_ = std::move(other.members_);
    effects_by_name_ = std::move(other.effects_by_name_);
    effect_by_id_idx_ = std::move(other.effect_by_id_idx_);
    mutable_effect_by_id_idx_ = std::move(other.mutable_effect_by_id_idx_);
    hits_by_name_ = std::move(other.hits_by_name_);
    hit_by_id_idx_ = std::move(other.hit_by_id_idx_);
    magnitudes_by_name_ = std::move(other.magnitudes_by_name_);
    magnitudes_by_folded_idx_ = std::move(other.magnitudes_by_folded_idx_);
    mutable_magnitude_by_id_idx_ = std::move(other.mutable_magnitude_by_id_idx_);
    hit_of_magnitude_idx_ = std::move(other.hit_of_magnitude_idx_);
    modifies_by_name_ = std::move(other.modifies_by_name_);
    modify_cooldowns_by_name_ = std::move(other.modify_cooldowns_by_name_);
    resurrects_by_name_ = std::move(other.resurrects_by_name_);
    members_by_name_ = std::move(other.members_by_name_);
    return *this;
}

void EffectRecordCatalog::rebuild_indexes() {
    effects_by_name_.clear();
    effects_by_name_.reserve(effects_.size());
    mutable_effect_by_id_idx_.clear();
    mutable_effect_by_id_idx_.reserve(effects_.size());
    for (auto& [name, record] : effects_) {
        effects_by_name_.emplace(name, &record);
        mutable_effect_by_id_idx_.try_emplace(record.id, &record);
    }

    effect_by_id_idx_.clear();
    effect_by_id_idx_.reserve(by_effect_id_.size());
    for (const auto& [id, name] : by_effect_id_)
        if (const auto it = effects_.find(name); it != effects_.end())
            effect_by_id_idx_.emplace(id, &it->second);

    hits_by_name_.clear();
    hits_by_name_.reserve(hits_.size());
    for (const auto& [name, hit] : hits_) hits_by_name_.emplace(name, &hit);

    hit_by_id_idx_.clear();
    hit_by_id_idx_.reserve(by_hit_id_.size());
    for (const auto& [id, name] : by_hit_id_)
        if (const auto it = hits_.find(name); it != hits_.end())
            hit_by_id_idx_.emplace(id, &it->second);

    magnitudes_by_name_.clear();
    magnitudes_by_name_.reserve(magnitudes_.size());
    for (const auto& [name, mag] : magnitudes_) magnitudes_by_name_.emplace(name, &mag);

    magnitudes_by_folded_idx_.clear();
    magnitudes_by_folded_idx_.reserve(magnitude_by_folded_name_.size());
    for (const auto& [folded, name] : magnitude_by_folded_name_)
        if (const auto it = magnitudes_.find(name); it != magnitudes_.end())
            magnitudes_by_folded_idx_.emplace(folded, &it->second);

    mutable_magnitude_by_id_idx_.clear();
    mutable_magnitude_by_id_idx_.reserve(magnitude_name_by_id_.size());
    for (const auto& [id, name] : magnitude_name_by_id_)
        if (const auto it = magnitudes_.find(name); it != magnitudes_.end() && it->second.id == id)
            mutable_magnitude_by_id_idx_.emplace(id, &it->second);

    hit_of_magnitude_idx_.clear();
    hit_of_magnitude_idx_.reserve(hit_of_magnitude_.size());
    for (const auto& [mag_name, hit_name] : hit_of_magnitude_)
        if (const auto it = hits_.find(hit_name); it != hits_.end())
            hit_of_magnitude_idx_.emplace(mag_name, &it->second);

    modifies_by_name_.clear();
    modifies_by_name_.reserve(modifies_.size());
    for (const auto& [name, mod] : modifies_) modifies_by_name_.emplace(name, &mod);

    modify_cooldowns_by_name_.clear();
    modify_cooldowns_by_name_.reserve(modify_cooldowns_.size());
    for (const auto& [name, mod] : modify_cooldowns_) modify_cooldowns_by_name_.emplace(name, &mod);

    resurrects_by_name_.clear();
    resurrects_by_name_.reserve(resurrects_.size());
    for (const auto& [name, revive] : resurrects_) resurrects_by_name_.emplace(name, &revive);

    members_by_name_.clear();
    members_by_name_.reserve(members_.size());
    for (const auto& [group, ids] : members_) members_by_name_.emplace(group, &ids);
}

EffectStacking EffectRecordCatalog::stacking_of(const nlohmann::json& entry) {
        EffectStacking out;
        out.refresh = entry.value("stack_duration_refresh", std::string{});
        out.compare_source = entry.value("compare_source", false);
        out.global_limit = entry.value("global_stack_limit", 0);
        out.in_place_limit = entry.value("in_place_stack_limit", std::string{});
        out.extension = entry.value("extension_amount", std::string{});
        out.extended_maximum = entry.value("extended_maximum", 0.0);
        out.limit_stacks_from_instigator = entry.value("limit_stacks_from_instigator", false);
        if (entry.contains("instigator_stack_limit")) {
            const auto& v = entry["instigator_stack_limit"];
            if (v.is_number()) out.instigator_stack_limit = v.get<int>();
            else if (v.is_string()) {
                const auto str = v.get<std::string>();
                if (!str.empty()) out.instigator_stack_limit = std::stoi(str);
            }
        }
        return out;
}

const EffectRecord* EffectRecordCatalog::find(std::string_view name) const {
        const auto it = effects_by_name_.find(name);
        return it == effects_by_name_.end() ? nullptr : it->second;
}

const EffectRecord* EffectRecordCatalog::find_by_id(uint64_t id) const {
        const auto it = effect_by_id_idx_.find(id);
        return it == effect_by_id_idx_.end() ? nullptr : it->second;
}

const EffectHit* EffectRecordCatalog::hit(std::string_view name) const {
        const auto it = hits_by_name_.find(name);
        return it == hits_by_name_.end() ? nullptr : it->second;
}

const EffectHit* EffectRecordCatalog::hit_by_id(uint64_t id) const {
        const auto it = hit_by_id_idx_.find(id);
        return it == hit_by_id_idx_.end() ? nullptr : it->second;
}

const ModifyEffect* EffectRecordCatalog::modify(std::string_view name) const {
        const auto it = modifies_by_name_.find(name);
        return it == modifies_by_name_.end() ? nullptr : it->second;
}

const ModifyCooldown* EffectRecordCatalog::modify_cooldown(std::string_view name) const {
        const auto it = modify_cooldowns_by_name_.find(name);
        return it == modify_cooldowns_by_name_.end() ? nullptr : it->second;
}

const EffectResurrect* EffectRecordCatalog::resurrect(std::string_view name) const {
        const auto it = resurrects_by_name_.find(name);
        return it == resurrects_by_name_.end() ? nullptr : it->second;
}

const std::vector<uint64_t>& EffectRecordCatalog::members(const std::string& group) const {
        static const std::vector<uint64_t> none;
        const auto it = members_by_name_.find(group);
        return it == members_by_name_.end() ? none : *it->second;
}

const EffectMagnitude* EffectRecordCatalog::magnitude(std::string_view name) const {
        if (const auto it = magnitudes_by_name_.find(name); it != magnitudes_by_name_.end())
            return it->second;
        // Record names are FNames, which compare without regard to case:
        // ability-damage.json names the axe's rows `WeaponCombo_2H_AXE_01`
        // where this export has `WeaponCombo_2H_Axe_01`.
        if (name.size() <= 128) {
            char buf[128];
            for (size_t i = 0; i < name.size(); ++i)
                buf[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[i])));
            const auto folded = magnitudes_by_folded_idx_.find(std::string_view(buf, name.size()));
            return folded == magnitudes_by_folded_idx_.end() ? nullptr : folded->second;
        }
        const auto folded = magnitudes_by_folded_idx_.find(lowercase(name));
        return folded == magnitudes_by_folded_idx_.end() ? nullptr : folded->second;
}

std::vector<const EffectMagnitude*> EffectRecordCatalog::moved_by(std::string_view hit_name) const {
        std::vector<const EffectMagnitude*> out;
        const auto* fired = hit(hit_name);
        if (!fired) return out;
        out.reserve(fired->stat_mods.size());
        for (const auto& name : fired->stat_mods)
            if (const auto* found = magnitude(name)) out.push_back(found);
        return out;
}

}  // namespace aoc::abilities
