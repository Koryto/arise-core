// Holds the bodies moved out of npc_effect_context.h.
// The header's own file comment explains the thing.
#include "world/npc_effect_context.h"
#include "abilities/effect_record_catalog.h"
#include "abilities/crowd_control_record_catalog.h"
#include "features/combat/data/stat_delta_history.h"
#include "world/character.h"
#include "world/stealth_perception.h"
#include "features/combat/data/native_hit_event.h"
#include "util/random_hex.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <limits>
#include <random>
#include <utility>

namespace aoc::world {

std::optional<aoc::stats::RecordRef> EffectContext::named(std::string_view type, std::string_view name) {
        if (design_) {
            if (type == "Stat")
                if (const auto* d = design_->definition_named(name)) return aoc::stats::RecordRef{aoc::stats::kStatTypeDefType, d->id};
            if (type == "Formula")
                if (const auto* f = design_->formula_named(name)) return aoc::stats::RecordRef{aoc::stats::kStatFormulaType, f->id};
            if (type == "E" || type == "Equation")
                if (const auto* e = design_->equation_named(name)) return aoc::stats::RecordRef{aoc::stats::kStatEquationType, e->id};
        }
        // An alignment by name, which the relationships hold every one of --
        // `$Alignment:BefallenForge_Dunir$`. It used to be refused for want of
        // an alignment catalog in reach (docs/open-defects.md). All three
        // places that write one sit behind `true//`, a comment, so none of
        // them had ever reached the evaluator.
        if (type == "Alignment" && relationships_)
            if (const auto* alignment = relationships_->alignment(name))
                return aoc::stats::RecordRef{kAlignmentRecordType, alignment->id};
        return names_ ? names_->named(type, name) : std::nullopt;
}

std::optional<float> EffectContext::record_value(const aoc::stats::RecordRef& record) {
        (void)record;
        if (!removal_filter_) return std::nullopt;
        return kEffect;
}

void EffectContext::set_application_context(const aoc::abilities::EffectRecord* incoming,
    const aoc::abilities::EffectRecordCatalog* records,
    const aoc::abilities::CrowdControlRecordCatalog* controls, std::optional<bool> incoming_snare) {
    application_progress_ = incoming;
    application_records_ = records;
    application_controls_ = controls;
    application_snare_ = incoming_snare;
}

const aoc::abilities::EffectRecord* EffectContext::application_record(const aoc::stats::Argument& argument) const {
    if (!application_progress_ || argument.text) return nullptr;
    uint64_t identifier = 0;
    if (argument.record) {
        if (argument.record->type != aoc::stats::kEffectType) return nullptr;
        identifier = argument.record->guid;
    } else if (argument.number == kEffectInProgress) {
        return application_progress_;
    } else if (argument.number == kEffect && instance_) {
        identifier = instance_->record;
    } else {
        return nullptr;
    }
    if (identifier == application_progress_->id) return application_progress_;
    return application_records_ ? application_records_->find_by_id(identifier) : nullptr;
}

float EffectContext::ability_handle(uint64_t record) {
        if (!record) return kNoAbility;
        if (native_current_hit_) return native_record_handle({kAbilityRecordType, record});
        const auto found = std::find(ability_handles_.begin(), ability_handles_.end(), record);
        const auto index = static_cast<size_t>(found - ability_handles_.begin());
        if (found == ability_handles_.end()) ability_handles_.push_back(record);
        return kFirstAbilityHandle + static_cast<float>(index);
}

float EffectContext::call(std::string_view function, const std::vector<aoc::stats::Argument>& arguments) {
        if (function == "GetEffectInProgressRecord") {
            if (!application_progress_ || !arguments.empty())
                throw aoc::stats::ExpressionError("GetEffectInProgressRecord without application slot1A");
            // Intern equal record identities, while reading the two actual
            // slots independently. Another standing effect keeps handle3.
            return instance_ && instance_->record == application_progress_->id ? kEffect : kEffectInProgress;
        }
        if (application_progress_) {
            const bool predicate = function == "EffectHasTag" || function == "IsBuff" || function == "IsDebuff"
                || function == "IsRoot" || function == "IsSnare";
            if (predicate && arguments.empty())
                throw aoc::stats::ExpressionError(std::string(function) + " without an application record");
            if (!arguments.empty()) {
                const auto* effect = application_record(arguments[0]);
                const bool effect_argument = (arguments[0].record
                        && arguments[0].record->type == aoc::stats::kEffectType)
                    || (!arguments[0].record && !arguments[0].text
                        && (arguments[0].number == kEffect || arguments[0].number == kEffectInProgress));
                if (predicate && !effect)
                    throw aoc::stats::ExpressionError(std::string(function) + " of an unavailable application record");
                if (effect) {
                    if (function == "EffectHasTag") {
                        if (arguments.size() != 2 || !arguments[1].text)
                            throw aoc::stats::ExpressionError("EffectHasTag without a tag");
                        return tagged(effect->tags, *arguments[1].text) ? 1.f : 0.f;
                    }
                    if (function == "IsBuff" || function == "IsDebuff") {
                        if (effect->category.empty())
                            throw aoc::stats::ExpressionError("application effect category unavailable");
                        const auto category = function == "IsDebuff" ? "EEffectCategory::EFFECT_Debuff"
                            : "EEffectCategory::EFFECT_Buff";
                        return effect->category == category ? 1.f : 0.f;
                    }
                    if (function == "IsRoot") {
                        if (!effect->crowd_control_id) return 0.f;
                        const auto* cc = application_controls_ ? application_controls_->find(effect->crowd_control_id) : nullptr;
                        if (!cc) throw aoc::stats::ExpressionError("application crowd-control record unavailable");
                        // Installed146205930 reads linked AppliedStatus bit8.
                        return (cc->applied_status & 8) ? 1.f : 0.f;
                    }
                    if (function == "IsSnare") {
                        // Installed client body is an all-false stub; its
                        // retail server answer needs an explicit witness.
                        if (effect->id != application_progress_->id || !application_snare_)
                            throw aoc::stats::ExpressionError("native application IsSnare unavailable");
                        return *application_snare_ ? 1.f : 0.f;
                    }
                    if (function == "GetRecordTypeId") return type_handle(aoc::stats::kEffectType);
                    if (function == "RecordNameIs" || function == "RecordNameContains") {
                        if (arguments.size() != 2 || !arguments[1].text)
                            throw aoc::stats::ExpressionError(std::string(function) + " without a name");
                        if (function == "RecordNameIs")
                            return aoc::stats::ci_equals(effect->name, *arguments[1].text) ? 1.f : 0.f;
                        return effect->name.find(*arguments[1].text) != std::string::npos ? 1.f : 0.f;
                    }
                } else if (effect_argument && (function == "GetRecordTypeId"
                        || function == "RecordNameIs" || function == "RecordNameContains")) {
                    throw aoc::stats::ExpressionError("application effect record unavailable");
                }
            }
        }
        const auto target_handle = use_ && use_->target_is_instigator.value_or(false) ? kInstigator : kTarget;
        if (native_current_hit_)
            if (const auto value = native_hit_call(function, arguments)) return *value;
        if (event_ && event_->native_hit) {
            if (function == "GetInstigator") return native_actor_handle(native_instigator_actor_);
            if (function == "GetSource") return native_actor_handle(native_source_actor_);
            if (function == "GetTarget" || function == "GetSelf") return native_actor_handle(native_target_actor_);
            if (function == "GetOwner" || function == "GetCreatureOwner")
                return native_actor_handle(event_->owner_is_instigator ? native_instigator_actor_
                    : event_->native_source_actor ? event_->native_source_actor : native_target_actor_);
        }
        // Who the expression is talking about, as handles: the caster, the
        // actor the hit spread from, the combatant in question, the effect,
        // and what an ability being begun is aimed at.
        // An expression only ever compares them or hands them to a getter,
        // so ordinals are all a handle has to be.
        if (function == "GetInstigator") return kInstigator;
        // Whoever put the entry in question on (`set_instance`): the use's
        // own key when it matches that entry's `StatusEffect::instigator`,
        // and a handle equal to no other actor when it does not -- that
        // someone is not an actor this context can otherwise name. With no
        // entry in question, or a use nobody told whose it is, the question
        // is refused rather than answered "no" (`EffectUse::owner_key`).
        if (function == "GetEffectInstigator") {
            if (!instance_ || !use_ || !use_->owner_key)
                throw aoc::stats::ExpressionError("GetEffectInstigator without the entry in question or a use that knows whose it is");
            return instance_->instigator == *use_->owner_key ? kInstigator : kOtherInstigator;
        }
        // The effect's owner: the caster, except in a reaction to being hit,
        // where the owner is the one struck and the instigator the striker.
        if (function == "GetOwner" || function == "GetCreatureOwner")
            return event_ && !event_->owner_is_instigator ? target_handle : kInstigator;
        // The event a reaction answers, and what it asks of it.
        if (function == "GetHitEvent" || function == "GetHitInProgress") return kHitEvent;
        if (function == "GetHitTargetByIndex") {
            const auto index = number(arguments, 1);
            if (event_ && event_->native_hit) {
                if (!std::isfinite(index) || index != std::floor(index)
                    || static_cast<double>(index) < std::numeric_limits<int32_t>::min()
                    || static_cast<double>(index) > std::numeric_limits<int32_t>::max())
                    throw aoc::stats::ExpressionError("Native hit index is not an int32");
                const auto selected = event_->native_hit->target_index(static_cast<int64_t>(index));
                if (!selected) return kNullActor;
                const auto& target = event_->native_hit->targets[*selected];
                return target.valid ? native_actor_handle(target.actor) : kNullActor;
            }
            if (!event_ || index < 0 || index != std::floor(index)
                || index >= static_cast<float>(event_->target_views.size()))
                throw aoc::stats::ExpressionError("GetHitTargetByIndex without that hit target");
            // Existing actor/record handles are nonnegative. Negative
            // handles identify distinct hit targets without colliding.
            return -1.0f - index;
        }
        if (function == "GetHitRecord") return kHitRecord;
        if (function == "GetHitSourceRecord") return kHitSource;
        if (function == "GetConsumedAbility") return kAbility;
        // What a consumable's own records ask of the item it was cast from
        // (`EffectUse::consumed_item_stat`): the springroll's buff is
        // `GetConsumedItemStat(MagicalMitigationRating)`, a salve's heal
        // `GetItemInstanceStat(GetAbilityItemInstance(), Health)`
        // (playtest 5fa4947f, ported into this file by the 2026-10-01 merge).
        if (function == "GetAbilityItemInstance") return kItemInstance;
        if (function == "GetConsumedItemStat" || function == "GetItemInstanceStat") {
            if (arguments.empty() || !arguments.back().record)
                throw aoc::stats::ExpressionError(std::string(function) + " without a stat record");
            if (function == "GetItemInstanceStat" && (arguments.size() < 2 || arguments[0].record ||
                                                      arguments[0].number != kItemInstance))
                throw aoc::stats::ExpressionError("GetItemInstanceStat of an item other than the ability's own");
            const auto value = use_ && use_->consumed_item_stat
                ? use_->consumed_item_stat(use_->consumed_ability, arguments.back().record->guid)
                : std::nullopt;
            if (!value) throw aoc::stats::ExpressionError(std::string(function) + " with no item consumed");
            return *value;
        }
        if (function == "GetNumTargets") return event_ && event_->native_hit
            ? static_cast<float>(event_->native_hit->targets.size()) : event_ ? static_cast<float>(event_->num_targets) : 1.0f;
        // protocol-ref -> protocol-ref: valid characters are neutral exactly
        // when their effective permission mask contains both Harm and Help.
        // Self is Help-only (Player protocol-ref..870, NPC protocol-ref..1C6).
        // These three Cleric requirements cannot read a raw relationship as
        // if it had already passed suppression/flagging/protection checks.
        if (function == "IsNeutral") {
            const auto source = actor_of(arguments, 0), target = actor_of(arguments, 1);
            if (source == Actor::Unknown || target == Actor::Unknown || source == target
                || (use_ && use_->target_is_caster)) return 0.0f;
            if (use_) {
                auto permissions = source == Actor::Instigator
                    ? use_->caster_target_permissions : use_->target_caster_permissions;
                if (!permissions && use_->permissions_for && use_->permission_target_actor)
                    permissions = use_->permissions_for(use_->permission_target_actor,
                        source != Actor::Instigator, use_->pvp_force);
                if (permissions) return (*permissions & 3) == 3 ? 1.0f : 0.0f;
                if (use_->permissions_for || use_->caster_target_permissions || use_->target_caster_permissions)
                    throw aoc::stats::ExpressionError("IsNeutral: that direction's effective permissions are not known");
            }
            // A context with no pair reader (no character caster) answers
            // not neutral; a pair reader must name the exact actor pair.
            return 0.0f;
        }
        if (function == "GetStatModValue") {
            // (hit, stat) or (hit, actor, stat): the stat is the last.
            if (arguments.empty() || !arguments.back().record)
                throw aoc::stats::ExpressionError("GetStatModValue without a stat record");
            if (!event_) return 0.0f;
            if (!event_->stat_totals_known)
                throw aoc::stats::ExpressionError("Grouped hit stat results are unavailable");
            if (event_->native_hit) {
                if (arguments.size() != 2 && arguments.size() != 3)
                    throw aoc::stats::ExpressionError("Native GetStatModValue arity");
                const auto actor = arguments.size() == 3
                    ? std::optional<uint64_t>(native_actor(number(arguments, 1))) : std::nullopt;
                return event_->native_hit->stat_value(arguments.back().record->guid, actor);
            }
            if (arguments.size() == 3 && !event_->target_views.empty()
                && event_->owner_is_instigator && !event_->struck_is_instigator
                && !arguments[1].record && arguments[1].number == kInstigator)
                return 0.0f;
            return event_->stat_mod(arguments.back().record->guid).value_or(0.0f);
        }
        if (function == "GetStatModEffectiveValue") {
            // Rogue_Poisoned_Mana_Owner reads the Health actually lost,
            // not requested damage (design/effect-records.json). Do not
            // borrow Value: a shield may leave EffectiveValue exactly zero.
            if (arguments.empty() || !arguments.back().record)
                throw aoc::stats::ExpressionError("GetStatModEffectiveValue without a stat record");
            if (event_ && !event_->stat_totals_known)
                throw aoc::stats::ExpressionError("Grouped hit effective stat results are unavailable");
            if (event_ && event_->native_hit) {
                if (arguments.size() != 2 && arguments.size() != 3)
                    throw aoc::stats::ExpressionError("Native GetStatModEffectiveValue arity");
                const auto actor = arguments.size() == 3
                    ? std::optional<uint64_t>(native_actor(number(arguments, 1))) : std::nullopt;
                const auto value = event_->native_hit->effective_stat_value(arguments.back().record->guid, actor);
                if (!value) throw aoc::stats::ExpressionError("Native effective stat result is not measured");
                return *value;
            }
            if (event_)
                if (const auto measured = event_->effective_stat_mod(arguments.back().record->guid)) return *measured;
            throw aoc::stats::ExpressionError("GetStatModEffectiveValue without a measured stat change");
        }
        if (function == "HitHasTag") {
            if (arguments.size() < 2 || !arguments[1].text)
                throw aoc::stats::ExpressionError("HitHasTag without a tag");
            return event_ && tagged(event_->tags, *arguments[1].text) ? 1.0f : 0.0f;
        }
        // The struck actor's `EHitFlag` (`ReactionEvent::hit_flags`), and a
        // test for one of them: `Cleric_DefiantLight_Unkillable`'s reactions
        // ask `HitFlagsContains(GetHitFlags(GetHitEvent(), GetOwner()),
        // EHitFlag::Lethal)` of the blow that would have killed (bug #15),
        // Guard's and Vengeance's ask `EHitFlag::Block`. The actor, when one
        // is named, has to be the one struck -- the owner of an OwnerIsHit
        // reaction, this context's own combatant, or on a self-hit the
        // instigator `GetOwner()` names (`ReactionEvent::struck_is_instigator`).
        // Flags the event does not carry, or another actor's, are refused, as
        // both functions always were before the event carried any.
        if (function == "GetHitFlags") {
            if (event_ && event_->native_hit) {
                if (arguments.size() != 1 && arguments.size() != 2)
                    throw aoc::stats::ExpressionError("Native GetHitFlags arity");
                const auto actor = arguments.size() == 2
                    ? std::optional<uint64_t>(native_actor(number(arguments, 1))) : std::nullopt;
                return event_->native_hit->hit_flags(actor);
            }
            if (!event_ || !event_->hit_flags)
                throw aoc::stats::ExpressionError("GetHitFlags of a hit whose flags are not known");
            const auto struck = [&](const aoc::stats::Argument& actor) {
                return !actor.record && (actor.number == kTarget
                    || (actor.number == kInstigator && (event_->struck_is_instigator
                        // An incoming reaction's caster can be its struck
                        // owner. Canonical self handles then name that same
                        // recipient, not the enemy who delivered the blow.
                        || (!event_->owner_is_instigator && use_
                            && use_->target_is_instigator.value_or(false)))));
            };
            if (arguments.size() >= 2 && !struck(arguments[1]))
                throw aoc::stats::ExpressionError("GetHitFlags of an actor other than the one struck");
            return static_cast<float>(*event_->hit_flags);
        }
        if (function == "HitFlagsContains") {
            if (arguments.size() < 2 || arguments[0].record || !arguments[1].text)
                throw aoc::stats::ExpressionError("HitFlagsContains without flags and a flag");
            static constexpr std::pair<std::string_view, unsigned> kFlags[] = {
                {"None", 0}, {"Crit", 1}, {"Lethal", 2}, {"Block", 4}, {"Miss", 8},
                {"Reflect", 16}, {"Redirect", 32}, {"ActiveBlock", 64}};
            std::string_view asked = *arguments[1].text;
            if (const auto colon = asked.rfind("::"); colon != std::string_view::npos) asked.remove_prefix(colon + 2);
            const auto flag = std::find_if(std::begin(kFlags), std::end(kFlags),
                                           [&](const auto& known) { return known.first == asked; });
            if (flag == std::end(kFlags))
                throw aoc::stats::ExpressionError("HitFlagsContains of an EHitFlag this server does not know");
            return (static_cast<unsigned>(arguments[0].number) & flag->second) != 0 ? 1.0f : 0.0f;
        }
        if (function == "AbilityHasTag") {
            if (arguments.size() < 2 || !arguments[1].text)
                throw aoc::stats::ExpressionError("AbilityHasTag without a tag");
            return event_ && tagged(event_->ability_tags, *arguments[1].text) ? 1.0f : 0.0f;
        }
        // A substring test on a record's own name. The design data asks it
        // of two actors: `GetHitSourceRecord(GetHitEvent())`
        // (design/effect-reactions.json:1385, 1506, the Cleric_CleansingWave
        // triggers) and `GetConsumedAbility()`
        // (design/effect-reactions.json:5368, `Reaction_Stealth_AbilityBreak`'s
        // own `!RecordNameContains(abil, "Consumable")`). Only the second is
        // answered here, from `ReactionEvent::ability_name`
        // (`EffectEngine::ability_consumed`, the ability catalog's own
        // `AbilityDefinition::name`) -- the hit-source reading stays refused,
        // as it always was.
        if (function == "RecordNameContains") {
            if (arguments.size() < 2 || !arguments[1].text)
                throw aoc::stats::ExpressionError("RecordNameContains without a text");
            if (!event_) throw aoc::stats::ExpressionError("RecordNameContains without the event it answers");
            if (!arguments[0].record && arguments[0].number == kAbility)
                return event_->ability_name.find(*arguments[1].text) != std::string::npos ? 1.0f : 0.0f;
            if (!arguments[0].record && arguments[0].number == kHitSource) {
                if (event_->source_type == kAbilityRecordType && !event_->ability_name.empty())
                    return event_->ability_name.find(*arguments[1].text) != std::string::npos ? 1.0f : 0.0f;
                if (!event_->hit_name.empty())
                    return event_->hit_name.find(*arguments[1].text) != std::string::npos ? 1.0f : 0.0f;
            }
            throw aoc::stats::ExpressionError("RecordNameContains of an actor this cannot name");
        }
        // Record types, as numbers a trigger compares: `GetRecordTypeId(
        // GetHitSourceRecord(GetHitEvent())) != GetReactionTypeId()` keeps a
        // passive from answering its own reaction's hit.
        if (function == "GetRecordTypeId") {
            if (arguments.empty()) throw aoc::stats::ExpressionError("GetRecordTypeId without a record");
            if (arguments[0].record) return type_handle(arguments[0].record->type);
            if (!event_) return 0.0f;
            if (arguments[0].number == kHitSource) return type_handle(event_->source_type);
            if (arguments[0].number == kHitRecord) return type_handle(kHitRecordType);
            if (arguments[0].number == kAbility) return type_handle(kAbilityRecordType);
            return 0.0f;
        }
        if (function == "GetReactionTypeId") return type_handle(kReactionRecordType);
        if (function == "GetEffectTypeId") return type_handle(aoc::stats::kEffectType);
        if (function == "GetAbilityTypeId") return type_handle(kAbilityRecordType);
        // The record type a projectile's hit source carries. Single-witness:
        // the id is read out of the one literal written against a projectile
        // source, `hitSourceRecord != $#979581256175327151:...$` in
        // `Weapon_Proc_Arrowstorm_Dmg`'s trigger (design/effect-reactions.json).
        if (function == "GetProjectileTypeId") return type_handle(kProjectileRecordType);
        if (function == "GetHitTypeId") return type_handle(kHitRecordType);
        if (function == "GetSource")
            return (event_ && event_->source_view) || (use_ && use_->source_view)
                ? kSource : (use_ && use_->target_is_source ? target_handle : kSource);
        // An activation requirement's target is the selection, which is not
        // the combatant (`EffectUse::activation`).
        if (function == "GetTarget")
            return use_ && use_->activation && !use_->target_is_instigator.value_or(false) ? kSelection : target_handle;
        if (function == "GetSelf") return target_handle;
        // The instigator's offensive active target, where the use knows
        // whether the combatant is it (`EffectUse::target_is_harm_target`):
        // the combatant's own handle, or one equal to no other actor. Any
        // other actor or intention falls through and is refused as before.
        if (function == "GetActiveTarget" && use_ && use_->target_is_harm_target && arguments.size() == 2
            && actor_of(arguments, 0) == Actor::Instigator && arguments[1].text
            && *arguments[1].text == "ETargetingIntention::Harm")
            return *use_->target_is_harm_target ? target_handle : kOtherActiveTarget;
        if (function == "GetEffect") return kEffect;
        // A gameplay tag matches itself and its children: `Debuff` matches
        // `Debuff.Chilled`. With no effect in question the answer is no,
        // rather than a refusal that would drop a whole duration.
        if (function == "EffectHasTag") {
            if (arguments.size() < 2 || !arguments[1].text || !tags_) return 0;
            return tagged(*tags_, *arguments[1].text) ? 1.0f : 0.0f;
        }
        if (function == "IsDebuff" || function == "IsBuff") {
            if (!instance_) return 0.0f;
            if (instance_->category.empty())
                throw aoc::stats::ExpressionError(std::string(function) + " without the effect's category");
            // Native protocol-ref / protocol-ref compare EffectCategory with
            // 2 / 1 (client type layout,25803).
            const auto category = function == "IsDebuff" ? "EEffectCategory::EFFECT_Debuff"
                                                         : "EEffectCategory::EFFECT_Buff";
            return instance_->category == category ? 1.0f : 0.0f;
        }
        // The entry's EffectCategory as its enum number (SDK
        // client type layout: Hidden 0, Buff 1, Debuff 2),
        // against `EEffectCategory::EFFECT_Buff` (`literal`):
        // Cleric_ConsecratingWave_EnemyHit_Dispel's removal filter.
        if (function == "GetEffectCategory") {
            if (!instance_ || instance_->category.empty())
                throw aoc::stats::ExpressionError("GetEffectCategory without the entry's category");
            if (const auto number = literal(instance_->category)) return *number;
            throw aoc::stats::ExpressionError("GetEffectCategory of an unknown category " + instance_->category);
        }
        // Whether the entry's record name holds the text: the 78 consumable
        // scrolls' "EffectNameContains(GetEffect(), \"Scroll\")" (a scroll
        // takes every other scroll off) and Debug_RemoveProgressionEffect1's
        // "Weapon_" -- record names, an underscore no display name carries.
        // Case-sensitive, as `RecordNameContains` above.
        if (function == "EffectNameContains") {
            if (!instance_ || arguments.size() != 2 || !arguments[1].text)
                throw aoc::stats::ExpressionError("EffectNameContains without the entry or a text");
            return instance_->name.find(*arguments[1].text) != std::string::npos ? 1.0f : 0.0f;
        }
        if (function == "IsSnare") return instance_ && tagged(instance_->tags, "Debuff.Snared") ? 1.0f : 0.0f;
        if (function == "IsRoot") return instance_ && tagged(instance_->tags, "Debuff.Rooted") ? 1.0f : 0.0f;
        // A named group is a progress of its own. "SongGroup" is the Bard
        // Music's, read by Counterpoint's duration and Crescendo's strength
        // (`song_group_ratio`). "DefaultGroup" is the cast the caster is in
        // the middle of, where the use knows it (`EffectUse::cast_progress`:
        // Divine Infusion's requirement and price). Any other name, no name,
        // and a use that does not know, is the charge.
        const bool default_group = !arguments.empty() && arguments[0].text && *arguments[0].text == "DefaultGroup";
        if (function == "GetAbilityProgressRatio") {
            if (!arguments.empty() && arguments[0].text && *arguments[0].text == "SongGroup" && use_
                && use_->progress_since)
                return song_group_ratio(std::chrono::duration<double>(now_ - *use_->progress_since).count());
            if (default_group && use_ && use_->cast_progress)
                return static_cast<float>(use_->cast_progress->ratio);
            return use_ ? use_->charge : 1.0f;
        }
        // The running cast's bar, in wall seconds: Divine Infusion's price,
        // 20 Divine Power for each one left. Only the "DefaultGroup" is
        // known, and only to a use that was told it; anything else is refused
        // as it always was, rather than priced at nothing.
        if (function == "GetProgressDuration") {
            if (default_group && use_ && use_->cast_progress)
                return static_cast<float>(use_->cast_progress->duration);
            throw aoc::stats::ExpressionError("no combatant answer for GetProgressDuration");
        }
        // How many times a hit has landed in this use (`EffectUse::landed_hits`,
        // then `EffectUse::hit_count`): the Mage's amplifications and
        // Rogue_Throw's bounce falloff ask it (playtest).
        if (function == "GetAbilityHitCount") {
            if (use_ && use_->landed_hits && !arguments.empty() && arguments.back().record) {
                const auto hit = arguments.back().record->guid;
                return static_cast<float>(std::count(use_->landed_hits->begin(), use_->landed_hits->end(), hit));
            }
            if (use_ && use_->ability_hit_count && !arguments.empty() && arguments.back().record)
                if (const auto count = use_->ability_hit_count(arguments.back().record->guid))
                    return static_cast<float>(*count);
            if (!use_ || !use_->hit_count)
                throw aoc::stats::ExpressionError("GetAbilityHitCount for a use that does not count its landings");
            return static_cast<float>(*use_->hit_count);
        }
        if (function == "GetHitTriggerCount") {
            if (arguments.size() != 2 || !arguments.back().record)
                throw aoc::stats::ExpressionError("GetHitTriggerCount without an actor and a hit record");
            // CountedLanding already includes the landing being evaluated.
            // Beam's first heal has x=0 in 2.86/(x+2.6)-0.1
            // (design/effect-records.json:95598), then falls with each bounce.
            if (use_ && use_->landed_hits) {
                const auto count = std::count(use_->landed_hits->begin(), use_->landed_hits->end(),
                                               arguments.back().record->guid);
                return static_cast<float>(std::max<std::ptrdiff_t>(0, count - 1));
            }
            if (!use_ || !use_->hit_count)
                throw aoc::stats::ExpressionError("GetHitTriggerCount for a use that does not count its landings");
            return static_cast<float>(*use_->hit_count);
        }
        // Whether the caster is moving, and whether it is in a fight -- for
        // the caster alone, and only when the use carries the answer
        // (`EffectUse::caster_moving`). Anyone else, or a use that does not
        // know, is the refusal it always was: answering zero would make
        // every mob stand still and every fight peaceful for whatever
        // expression asked.
        // `Ranger_Dash`'s requirement (design/ability-definitions.json):
        // `Now() - GetLastProjectileFireTime(GetOwner()) < 1.0`, and its
        // last, current and own ability records compared with each other.
        // `Now()` is seconds on the engine's clock (`set_clock_epoch`); the
        // launch time is on the same clock, the use's age of the last launch
        // before `now`. The records are handles (`ability_handle`), exact to
        // compare. Anything not known -- no epoch, no use, not the caster,
        // an ability name nobody answers -- is refused, as it always was.
        if (function == "Now") {
            if (!epoch_) throw aoc::stats::ExpressionError("no clock for Now");
            return std::chrono::duration<float>(now_ - *epoch_).count();
        }
        if (function == "GetLastProjectileFireTime") {
            if (!epoch_ || !use_ || !use_->caster_seconds_since_projectile_fire || !names_caster(arguments))
                throw aoc::stats::ExpressionError("no combatant answer for GetLastProjectileFireTime");
            return static_cast<float>(std::chrono::duration<double>(now_ - *epoch_).count()
                                      - *use_->caster_seconds_since_projectile_fire);
        }
        if (function == "GetLastAbility" || function == "GetUsingAbility") {
            const auto known = !use_ ? std::nullopt
                             : function == "GetLastAbility" ? use_->caster_last_ability : use_->caster_using_ability;
            if (!known || !names_caster(arguments))
                throw aoc::stats::ExpressionError("no combatant answer for " + std::string(function));
            return ability_handle(*known);
        }
        if (function == "IsUsingAnyAbility") {
            if (use_ && use_->caster_using_ability && names_caster(arguments))
                return *use_->caster_using_ability ? 1.0f : 0.0f;
            throw aoc::stats::ExpressionError("no combatant answer for IsUsingAnyAbility");
        }
        // Emberspring_PVPOptInProtection's requirement
        // (`!IsCombatant(GetOwner()) && !IsCorrupted(GetOwner())`). The
        // answers ride the use, filled from the live PvP tier when the buff
        // is put on its owner. Unset, refused: an unknown flag is not "no".
        if (function == "IsCombatant" || function == "IsCorrupted") {
            if (!use_ || !names_caster(arguments))
                throw aoc::stats::ExpressionError("no combatant answer for " + std::string(function));
            const auto known = function == "IsCombatant" ? use_->owner_is_combatant : use_->owner_is_corrupted;
            if (!known) throw aoc::stats::ExpressionError("no combatant answer for " + std::string(function));
            return *known ? 1.0f : 0.0f;
        }
        if (function == "GetAbilityRecordByName") {
            if (arguments.size() == 1 && arguments[0].text)
                if (const auto record = named("Ability", *arguments[0].text);
                    record && record->type == kAbilityRecordType)
                    return ability_handle(record->guid);
            throw aoc::stats::ExpressionError("no combatant answer for GetAbilityRecordByName");
        }
        // The combatant's own class, for Scorpion Focus's tick
        // (`Consumable_Potion_ScorpionFocus_Tick`: a stat mod per class, each
        // `if(GetPrimaryArchetype(GetTarget()) == ECharacterClass::X)`). Only
        // the combatant in question (`actor_of` == Target: GetTarget(), or
        // GetSource() when the source is that combatant): the caster's class
        // is not carried on a use (`Bard_Saga_MOC_ProjSpawn_*` ask
        // `GetPrimaryArchetype(GetSource())` of a Bard's ally), and a
        // creature's view has none -- both refused rather than answered.
        if (function == "GetPrimaryArchetype") {
            const auto who = actor_of(arguments, 0);
            if (target_.archetype && who == Actor::Target)
                return static_cast<float>(*target_.archetype);
            if (use_ && use_->caster_archetype
                && (who == Actor::Instigator
                    || (!arguments.empty() && !arguments[0].record && arguments[0].number == kSource)))
                return static_cast<float>(*use_->caster_archetype);
            throw aoc::stats::ExpressionError("no class to answer GetPrimaryArchetype with");
        }
        if (function == "GetTickCount") {
            if (use_ && use_->tick_count) return static_cast<float>(*use_->tick_count);
            if (instance_) return static_cast<float>(instance_->ticks + 1);
            throw aoc::stats::ExpressionError("no tick counter to answer GetTickCount with");
        }
        if (function == "IsMoving" || function == "IsInCombat") {
            // Rogue_Caltrops_Tick asks about the live recipient's movement;
            // a known self target must use that view too.
            if (function == "IsMoving" && target_.moving && actor_of(arguments, 0) == Actor::Target
                && (!names_caster(arguments) || (use_ && use_->target_is_instigator.value_or(false))))
                return *target_.moving ? 1.0f : 0.0f;
            std::optional<bool> known;
            if (use_) known = function == "IsMoving" ? use_->caster_moving : use_->caster_in_combat;
            if (known && names_caster(arguments)) return *known ? 1.0f : 0.0f;
            throw aoc::stats::ExpressionError("no combatant answer for " + std::string(function));
        }
        // The ability a cooldown question names, by a typed record or a
        // GetAbilityRecordByName handle; 0 where it names none.
        const auto ability_named = [&]() -> uint64_t {
            uint64_t ability = 0;
            if (arguments[0].record) {
                if (arguments[0].record->type == kAbilityRecordType) ability = arguments[0].record->guid;
            } else if (native_current_hit_) {
                const auto reference = native_record_arg(arguments[0]);
                if (reference.type == kAbilityRecordType) ability = reference.guid;
            } else {
                const float index_value = arguments[0].number - kFirstAbilityHandle;
                // Check the bound before converting to an unsigned index.
                if (std::isfinite(index_value) && index_value >= 0
                    && static_cast<double>(index_value) < static_cast<double>(ability_handles_.size())) {
                    const auto index = static_cast<size_t>(index_value);
                    if (index_value == static_cast<float>(index)) ability = ability_handles_[index];
                }
            }
            return ability;
        };
        // Seconds left on an ability's cooldown (`EffectUse::remaining_cooldown`).
        // Mage's finisher resets use direct references
        // (design/effect-records.json:197665, :197428, :197436); Piercing
        // Shot's cost uses a handle.
        if (function == "GetRemainingAbilityCooldown") {
            if (arguments.empty() || arguments[0].text || !use_ || !use_->remaining_cooldown)
                throw aoc::stats::ExpressionError("GetRemainingAbilityCooldown without cooldowns");
            const auto ability = ability_named();
            if (!ability)
                throw aoc::stats::ExpressionError("GetRemainingAbilityCooldown without an ability");
            return use_->remaining_cooldown(ability);
        }
        // Charges an ability can spend right now (`EffectUse::remaining_charges`):
        // Elemental Empowerment's Firebolt charge asks whether the pool is full.
        if (function == "GetRemainingAbilityCharges") {
            if (arguments.empty() || arguments[0].text || !use_ || !use_->remaining_charges)
                throw aoc::stats::ExpressionError("GetRemainingAbilityCharges without charges");
            const auto ability = ability_named();
            if (!ability)
                throw aoc::stats::ExpressionError("GetRemainingAbilityCharges without an ability");
            return use_->remaining_charges(ability);
        }
        // The whole cooldown an ability starts at for the one whose cooldowns
        // a hit's `ModifyCooldownsIds` moves (`EffectUse::initial_cooldown`):
        // Hex's two resets take `-GetInitialAbilityCooldown(Summoner_Hex)`
        // off its clock (R3-5). Of a `$#<ability type>:<id>$` reference, as
        // the records write it, or of a handle `GetAbilityRecordByName`
        // handed out; anything else, or an ability with no cooldown, is
        // refused rather than answered 0.
        if (function == "GetInitialAbilityCooldown") {
            if (arguments.empty() || arguments[0].text || !use_ || !use_->initial_cooldown)
                throw aoc::stats::ExpressionError("GetInitialAbilityCooldown without cooldowns");
            uint64_t ability = 0;
            if (arguments[0].record) {
                if (arguments[0].record->type == kAbilityRecordType) ability = arguments[0].record->guid;
            } else {
                const float handle = arguments[0].number;
                if (native_current_hit_) {
                    const auto reference = native_record_arg(arguments[0]);
                    if (reference.type == kAbilityRecordType) ability = reference.guid;
                } else if (std::isfinite(handle) && handle >= kFirstAbilityHandle) {
                    const auto index = static_cast<size_t>(handle - kFirstAbilityHandle);
                    if (handle == kFirstAbilityHandle + static_cast<float>(index) && index < ability_handles_.size())
                        ability = ability_handles_[index];
                }
            }
            if (!ability) throw aoc::stats::ExpressionError("GetInitialAbilityCooldown without an ability");
            const auto seconds = use_->initial_cooldown(ability);
            if (!seconds) throw aoc::stats::ExpressionError("GetInitialAbilityCooldown of an ability with no cooldown");
            return *seconds;
        }
        // The whole name, not a part of it, of the event's hit record or its
        // consumed ability. `Ranger_Focus_Cost` spends Focus on every
        // damaging hit but Power Shot's -- `!RecordNameIs(GetHitRecord(
        // GetHitEvent()), "Ranger_PowerShot")` -- and unanswered the whole
        // trigger threw, so Focus was never spent at all (playtest 1254afcc).
        if (function == "RecordNameIs") {
            if (arguments.size() < 2 || !arguments[1].text || !event_)
                throw aoc::stats::ExpressionError("RecordNameIs without a record and a name");
            const std::string* name = nullptr;
            if (!arguments[0].record && !arguments[0].text) {
                if (arguments[0].number == kHitRecord) name = &event_->hit_name;
                else if (arguments[0].number == kAbility) name = &event_->ability_name;
            }
            if (!name || name->empty())
                throw aoc::stats::ExpressionError("RecordNameIs without a named record");
            const auto& wanted = *arguments[1].text;
            return name->size() == wanted.size() &&
                   std::equal(name->begin(), name->end(), wanted.begin(), [](char a, char b) {
                       return std::tolower(static_cast<unsigned char>(a)) ==
                              std::tolower(static_cast<unsigned char>(b));
                   }) ? 1.0f : 0.0f;
        }
        // The tree of the weapon skill line the caster's client was last
        // told. Every weapon finisher asks this: `Weapon_Finisher_Bleeding`'s
        // reaction is
        // `GetSkillPurchased(GetInstigator(), GetCurrentWeaponSkilltree(GetInstigator()), Weapon_Finisher_Bleed)`
        // and more (design/effect-reactions.json). Unanswered, it made every
        // such trigger throw, so the passive never fired. Retail's function
        // answers a player and returns an empty tree for anyone else
        // (docs/abilities.md, "A finisher passive answers the Deadly
        // Finisher, from its own weapon's tree"). Here only the caster is
        // answered, and only when the use knows the tree.
        if (function == "GetCurrentWeaponSkilltree") {
            if (!names_caster(arguments) || !use_ || !use_->caster_weapon_tree)
                throw aoc::stats::ExpressionError("GetCurrentWeaponSkilltree of an actor this cannot name, "
                                                  "or of a caster whose weapon is not known");
            return kWeaponTree;
        }
        if (function == "GetSkillPurchased") {
            // (who, tree, skill): the skill -- or a rank -- is the last, and
            // it counts only when bought in the tree before it
            // (`EffectUse::skill_purchased`).
            if (arguments.empty() || !arguments.back().record)
                throw aoc::stats::ExpressionError("GetSkillPurchased without a skill record");
            if (!arguments[0].record && arguments[0].number == kOtherInstigator && instance_) {
                const auto bought = use_ && use_->skill_purchased_for && instance_
                    ? use_->skill_purchased_for(instance_->instigator, tree_named(arguments),
                                                arguments.back().record->guid)
                    : std::nullopt;
                if (!bought)
                    throw aoc::stats::ExpressionError("GetSkillPurchased of an unknown effect instigator");
                return *bought ? 1.0f : 0.0f;
            }
            if (!names_caster(arguments) && actor_of(arguments, 0) == Actor::Target) {
                const auto bought = use_ && use_->target_skill_purchased
                    ? use_->target_skill_purchased(tree_named(arguments), arguments.back().record->guid)
                    : std::nullopt;
                if (!bought)
                    throw aoc::stats::ExpressionError("GetSkillPurchased of an unknown target");
                return *bought ? 1.0f : 0.0f;
            }
            if (!names_caster(arguments))
                throw aoc::stats::ExpressionError("GetSkillPurchased of an unknown actor");
            if (!use_ || !use_->skill_purchased) return 0.0f;
            return use_->skill_purchased(tree_named(arguments), arguments.back().record->guid) ? 1.0f : 0.0f;
        }
        if (function == "GetStat") return stat_of(arguments);
        if (function == "GetStatDeltaOverTime") {
            if (arguments.size() != 3 || !names_caster(arguments) || !use_ || !use_->caster_health_history)
                throw aoc::stats::ExpressionError("GetStatDeltaOverTime without caster history");
            const auto& stat = record(arguments, 2);
            const auto* definition = design_ ? design_->definition(stat.guid) : nullptr;
            if (stat.type != aoc::stats::kStatTypeDefType || !definition || definition->name != "Health")
                throw aoc::stats::ExpressionError("GetStatDeltaOverTime: only Health history is available");
            const auto delta = use_->caster_health_history->delta_over(number(arguments, 1), now_);
            if (!delta) throw aoc::stats::ExpressionError("GetStatDeltaOverTime outside retained history");
            return *delta;
        }
        // Whether an actor carries an alignment (world/relationships.h). The
        // design data asks 47 times: 25 in the effect records, 6 in the stat
        // formulas (`BurnFormula`'s dampening, and an unused copy of
        // DamageMod's) and 16 in three stat equations nothing here evaluates.
        // The goblin shaman's ooze is one --
        //
        //   0.6 * SelectFloat(HasAlignment(GetTarget(), Goblin), 0.5, 1.0)
        //       * EvalFormula(DamageMod)
        //
        // which is half as much on a goblin, and could not be evaluated at all.
        // The combatant's own alignments, or the caster's; an actor whose
        // alignments this does not know is refused, never answered "no".
        if (function == "HasAlignment") {
            const auto& alignment = record(arguments, 1);
            if (alignment.type != kAlignmentRecordType)
                throw aoc::stats::ExpressionError("HasAlignment with a record that is not an alignment");
            const auto* carried = alignments_of(arguments, 0);
            if (!carried) throw aoc::stats::ExpressionError("HasAlignment: that actor's alignments are not known here");
            return std::find(carried->begin(), carried->end(), alignment.guid) != carried->end() ? 1.0f : 0.0f;
        }
        // What the first actor is to the second, by the client's own resolver
        // (world/relationships.h): Hostile is Harm alone, Friendly Help alone,
        // and both is Neutral, which is neither -- a mapping inferred from the
        // relationship records' names, not read (`combat_relationship`).
        // Asked without a hate map, so a guard is Friendly to the player it
        // would harm on a grudge: nothing here knows whose map to look in.
        // `Cleric_Judgment_Ally` asks `!IsEnemy(GetInstigator(), GetTarget())`;
        // `Scorpion_DeathExplosion_Damage` asks `IsFriendly(GetSource(),
        // GetTarget())` of an actor this server cannot name yet, and still
        // refuses. `IsNeutral`, which three records ask, is not this
        // resolver's: it is answered no, for every pair, near the top of
        // `call` (see its note there). The one a player's zone reaches asks
        // it of the caster about the caster (`Cleric_DivineFlare_EndHit`),
        // which is where the source's alignment context -- not walked here --
        // would decide once neutral actors exist; until then `!IsNeutral`
        // passing is what lets Divine Flare's heal land.
        if (function == "IsFriendly" || function == "IsEnemy") {
            if (!relationships_)
                throw aoc::stats::ExpressionError(std::string(function) + " without the relationships");
            const auto which = [&](size_t at) { return actor_of(arguments, at); };
            if (which(0) == Actor::Unknown || which(1) == Actor::Unknown)
                throw aoc::stats::ExpressionError(std::string(function) + ": one of the two is not an actor known here");
            if (which(0) == which(1)) {
                // A character asked about itself, which is where `bSkipSelf`
                // and the instance guids come in, and this resolver asks
                // neither (world/relationships.h). `IsEnemy` is answered
                // anyway: a character is never its own enemy here, the
                // reading `hit_is_for` gives its own source (Self, never
                // Enemy). Without it `Cleric_Judgment_Ally`'s
                // `!IsEnemy(GetInstigator(), GetTarget())` refused every
                // landing on the caster, so a Judgment on oneself healed
                // nothing although the hit is Self+Ally (#1335).
                // `IsFriendly` still refuses: Player->Player is Neutral and
                // Instigator->Instigator Friendly in the export, and which one
                // the client's walk reaches is not read.
                if (function == "IsEnemy") return 0.0f;
                throw aoc::stats::ExpressionError(std::string(function) + " of an actor about itself");
            }
            const auto source = side_of(arguments, 0), target = side_of(arguments, 1);
            if (!source || !target)
                throw aoc::stats::ExpressionError(std::string(function) + ": an actor's alignments are not known here");
            const auto relation = combat_relationship(relationships_->permissions(*source, *target, false));
            const auto wanted = function == "IsFriendly" ? CombatRelationship::Friendly : CombatRelationship::Hostile;
            return relation == wanted ? 1.0f : 0.0f;
        }
        // Whether an actor is one of the kinds a mask names, to the caster.
        // The client's `IsApplicableTarget`, registered as
        // `bool (actor, EAffectedTarget)`, hands the context's owner -- the
        // caster, in an activation requirement -- the actor and the mask to a
        // test that reads the mask as `hit_is_for` does (docs/abilities.md,
        // "Whom an ability may be aimed at", with the addresses and the
        // listing). No actor is false there, so nothing selected is false
        // here. Asked only of an activation requirement's selection -- the
        // one actor besides the combatant a use knows -- and refused of
        // anyone else.
        // Outside an activation, the struck actor where the landing says how
        // the caster sees it (`EffectUse::target_candidate`): Shadowstep's
        // Advantage asks `IsApplicableTarget(GetTarget(), TARGET_Enemy)`.
        if (function == "IsApplicableTarget") {
            const bool struck = use_ && !use_->activation && use_->target_candidate
                                && actor_of(arguments, 0) == Actor::Target;
            if (!struck && !names_selection(arguments))
                throw aoc::stats::ExpressionError("IsApplicableTarget of an actor this cannot name");
            const auto mask = arguments.size() > 1 && arguments[1].text
                ? affected_target::named(*arguments[1].text) : std::nullopt;
            if (!mask) throw aoc::stats::ExpressionError("IsApplicableTarget without an EAffectedTarget");
            if (struck) return hit_is_for(*mask, 0, 0, *use_->target_candidate) ? 1.0f : 0.0f;
            return use_->selection && hit_is_for(*mask, 0, 0, use_->selection->candidate) ? 1.0f : 0.0f;
        }
        // Whether an actor is dead. The client's `IsDead` (protocol-ref) does
        // not read `bIsDead`: it finds the actor's stats component
        // (protocol-ref) and asks `UAoCStatsComponent::IsDead` (protocol-ref),
        // which is `|Health| <= 1e-8` (docs/abilities.md, "What is on the
        // target"). No actor -- pending kill, or none -- is false, with no
        // error recorded. The three Resurrections ask `IsDead(GetTarget())`;
        // asked only of an activation requirement's selection, whose health
        // `EffectTargetView::health` already is, and false with nothing
        // selected. Refused of anyone else: this cannot yet find the
        // caster's own stats component the way the client's lookup does.
        if (function == "IsDead") {
            if (!arguments.empty() && !arguments[0].record && !arguments[0].text) {
                if (arguments[0].number == kNullActor) return 0.0f;
                if (const auto guid = blackboard_guid_of(arguments[0].number)) {
                    if (!use_ || !use_->actor_view_by_guid)
                        throw aoc::stats::ExpressionError("IsDead of a blackboard actor without actor_view_by_guid");
                    const auto* view = blackboard_view(*guid);
                    return view && std::fabs(view->health) <= 1e-8f ? 1.0f : 0.0f;
                }
            }
            if (!names_selection(arguments))
                throw aoc::stats::ExpressionError("IsDead of an actor this cannot name");
            return use_->selection && std::fabs(use_->selection->view.health) <= 1e-8f ? 1.0f : 0.0f;
        }
        // Whether the first actor may harm the second. The client's
        // `MayHarm(actor, actor, bool)` (protocol-ref) is false for a missing
        // or non-character actor and otherwise tail-calls
        // `ABaseCharacter::MayHarm` (protocol-ref) with `bAssumeAggro` false,
        // which asks the target's `IsHarmedBy` -- the Harm bit of
        // `GetCombatPermissionsBitmask` -- the same bit `IsApplicableTarget`'s
        // Enemy mask reads here (`hit_is_for`), without the invulnerability
        // check `IsApplicableTarget`'s Enemy bit makes and this server does
        // not model for a creature either. `Summoner_PetCommand_Sic` asks
        // `MayHarm(GetOwner(), GetTarget(), HasPVPForceFlag(GetOwner()))`;
        // the third argument is not read here, as far as a creature target
        // goes -- it is threaded into `ABaseCharacter::MayHarm` as
        // `bInPvPForceFlag` (`xor r9d,r9d` zeroes `bAssumeAggro`, `movzx
        // r8d,sil` carries it, both at protocol-ref-protocol-ref) but only
        // matters where a creature's owner has `bUsesPVPForceFlag`, which
        // this server does not model (docs/abilities.md, "What is on the
        // target", with the addresses and the listing). False with nothing
        // selected. Refused for any pair but the caster harming its
        // selection.
        if (function == "MayHarm") {
            if (arguments.size() < 2 || !names_caster(arguments, 0) || !names_selection(arguments, 1))
                throw aoc::stats::ExpressionError("MayHarm of actors this cannot name");
            return use_->selection && (use_->selection->candidate.permissions & combat_action::kHarm) ? 1.0f : 0.0f;
        }
        // Whether an actor's `bPvPForceFlag` is set. The client's
        // `HasPVPForceFlag` (protocol-ref) reads it off a player's own combat
        // info, or an owned creature's owner's; this server never replicates
        // the flag (`CombatInfoCodec` sends only `bIsDead`,
        // docs/open-defects.md), so nobody here has raised it and the answer
        // is always false. The player getter (protocol-ref) reads
        // `CharacterCombatInformationComponent+0x144` bit 2 (`Net,
        // RepNotify`; client type layout, 56256), not the
        // trigger's own `bPvPForceFlag` argument, so
        // decoding that argument out of `ServerTriggerAbility` would not
        // change this: setting and replicating the CombatInfo bit would,
        // most likely driven by `AAoCPlayerController::ServerSetPvpFlag`
        // (client type layout, already listed unhandled in
        // net_function_table.inc:873; docs/abilities.md, "What is on the
        // target").
        if (function == "HasPVPForceFlag") return 0.0f;
        // How far apart two actors stand, in cm. The client's
        // `GetDistanceBetween` measures between the two root components'
        // locations in three dimensions, and a missing actor is 0
        // (docs/abilities.md, "Whom an ability may be aimed at"). Answered
        // between the caster and an activation requirement's selection:
        // `Rogue_SleepDart` and `Rogue_DeathsMark` ask it of
        // `GetInstigator()` and `GetTarget()`. Refused of anyone else, and
        // when where the caster stands is not known.
        //
        // Except between an actor and itself, which is 0 wherever it stands,
        // known or not: `Rogue_ShadowCascade`'s mark lasts `0.75 +
        // GetDistanceBetween(GetInstigator(), GetOwner()) / 4000.0`, and
        // `GetOwner()` outside a reaction is the instigator here (above). A
        // player's use outside an activation knows no position, so the
        // duration was refused and the mark stood with no end -- its
        // `end`, `Rogue_ShadowCascade_Pop`, never fired (bug #13's review,
        // once the key-1 landing put the mark on at all).
        if (function == "GetDistanceBetween") {
            const auto first = actor_of(arguments, 0);
            if (first != Actor::Unknown && first == actor_of(arguments, 1)) return 0.0f;
            const auto from = position_of(arguments, 0), to = position_of(arguments, 1);
            if (!from || !to) return 0.0f;
            const double dx = (*to)[0] - (*from)[0], dy = (*to)[1] - (*from)[1], dz = (*to)[2] - (*from)[2];
            return static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz));
        }
        // How far off arg0's own facing arg1 stands, in degrees, 0..180. The
        // client's `GetAngleBetween` (registered protocol-ref, implementation
        // protocol-ref) takes the bearing in degrees from arg0's root location
        // to arg1's, subtracts arg0's own component yaw, and folds anything
        // past 180 back down with `360 - x` (the constants 180.0 at
        // protocol-ref and 360.0 at protocol-ref). A missing actor there reads
        // 0 (protocol-ref); here the pair is refused instead, the way
        // `GetDistanceBetween`'s own actor guard already is. Answered only
        // between the caster and the struck actor -- `Tank_Tomahawk->Tripped`'s
        // own requirement asks `GetAngleBetween(GetTarget(), GetInstigator())`,
        // "the tank stands in the creature's rear half" (design/effect-records.json,
        // hit `0x5429e46250980000`) -- and refused for anyone else, or when a
        // position or a facing is not known.
        if (function == "GetAngleBetween") {
            const auto from = angle_position_of(arguments, 0), to = angle_position_of(arguments, 1);
            const auto facing = angle_facing_of(arguments, 0);
            if (!from || !to || !facing)
                throw aoc::stats::ExpressionError("GetAngleBetween of an actor this cannot name, "
                                                  "or a position/facing not known");
            const double bearing = std::atan2((*to)[1] - (*from)[1], (*to)[0] - (*from)[0]) * 180.0
                                    / 3.14159265358979323846;
            double off = std::fmod(bearing - *facing, 360.0);
            if (off < 0) off += 360.0;
            if (off > 180.0) off = 360.0 - off;
            return static_cast<float>(off);
        }
        // Whether the expression runs on a client, which the client answers
        // `GetNetMode() == 3` (docs/abilities.md). This is the server.
        // `Rogue_SleepDart` keeps a stricter distance for the client's own
        // check "so this wont missfire between client / server
        // discrepancy", and the server's is the other branch.
        if (function == "IsClient") return 0.0f;
        // And the same question the other way round, which the records ask
        // too: this is the server.
        if (function == "IsServer") return 1.0f;
        if (function == "GetStealthPerceptionState") {
            if (arguments.empty())
                throw aoc::stats::ExpressionError("GetStealthPerceptionState without an actor");
            std::vector<StatusEffect> active;
            for (const auto& on : effects_of({arguments.front()})) {
                if ((on.expires.time_since_epoch().count() && on.expires <= now_) || on.removed) continue;
                if (on.record) active.push_back(on);
            }
            return is_stealthed(active)
                ? static_cast<float>(StealthPerceptionState::Hidden)
                : static_cast<float>(StealthPerceptionState::Observed);
        }
        if (function == "GetEffectCount") return count_of(arguments);
        if (function == "GetEffectRemainingDuration") return remaining_of(arguments);
        // An effect's own length, read here: the finisher staggers are
        // `CalcEffectDuration(Status_Staggered) * EvalFormula(ProcDuration)`,
        // and without it they went on for no time at all (fix-patterns P159).
        if (function == "CalcEffectDuration") {
            if (arguments.empty() || !arguments[0].record || !names_)
                throw aoc::stats::ExpressionError("CalcEffectDuration without an effect record");
            const auto source = names_->effect_duration(arguments[0].record->guid);
            if (!source || source->empty())
                throw aoc::stats::ExpressionError("CalcEffectDuration of an effect with no duration here");
            return static_cast<float>(aoc::stats::evaluate(*source, *this));
        }
        // How long an entry has stood since its clock last started: what
        // `Mage_ThermalEquilibrium` adds back to each Conflagrating entry,
        // which puts it back to its full length.
        if (function == "GetEffectElapsedTime") return elapsed_of(arguments);
        // By tag, which is how Cone of Cold asks whether its target is
        // chilled before it freezes it: `GetEffectCountByTag(GetTarget(),
        // "Debuff.Chilled") > 0`. A tag matches itself and its children.
        if (function == "GetEffectCountByTag") {
            if (arguments.size() < 2 || !arguments[1].text)
                throw aoc::stats::ExpressionError("GetEffectCountByTag without a tag");
            const auto& asked = *arguments[1].text;
            int stacks = 0;
            for (const auto& on : effects_of(arguments)) {
                if ((on.expires.time_since_epoch().count() && on.expires <= now_) || on.removed) continue;
                if (tagged(on.tags, asked)) stacks += on.stacks;
            }
            return static_cast<float>(stacks);
        }
        if (function == "GetEffectCountByRecordAndInstigator") {
            if (arguments.size() != 3 || !names_bare_instigator(arguments, 2) || !use_ || !use_->owner_key)
                throw aoc::stats::ExpressionError("GetEffectCountByRecordAndInstigator without known instigator");
            const auto& asked = record(arguments, 1);
            int stacks = 0;
            for (const auto& on : effects_of(arguments))
                if (on.record == asked.guid && on.instigator == *use_->owner_key && !on.removed
                    && (!on.expires.time_since_epoch().count() || on.expires > now_)) stacks += on.stacks;
            return static_cast<float>(stacks);
        }
        if (function == "GetBlackboardGuid") {
            if (arguments.size() != 2 || !arguments[1].text)
                throw aoc::stats::ExpressionError("GetBlackboardGuid without an actor and key name");
            if (!use_) throw aoc::stats::ExpressionError("GetBlackboardGuid without an EffectUse");
            const auto it = use_->blackboard_guids.find(*arguments[1].text);
            if (it == use_->blackboard_guids.end() || it->second == 0) return kNullActor;
            return blackboard_guid_handle(it->second);
        }
        if (function == "GetBlackboardInt") {
            if (arguments.size() != 2 || !arguments[1].text)
                throw aoc::stats::ExpressionError("GetBlackboardInt without an actor and key name");
            if (!use_) throw aoc::stats::ExpressionError("GetBlackboardInt without an EffectUse");
            const auto it = use_->blackboard_ints.find(*arguments[1].text);
            return it == use_->blackboard_ints.end() ? 0.0f : static_cast<float>(it->second);
        }
        if (function == "GetBlackboardBool") {
            if (arguments.size() != 2 || !arguments[1].text)
                throw aoc::stats::ExpressionError("GetBlackboardBool without an actor and key name");
            if (!use_) throw aoc::stats::ExpressionError("GetBlackboardBool without an EffectUse");
            const auto it = use_->blackboard_bools.find(*arguments[1].text);
            return (it != use_->blackboard_bools.end() && it->second) ? 1.0f : 0.0f;
        }
        if (function == "GetBlackboardFloat") {
            if (arguments.size() != 2 || !arguments[1].text)
                throw aoc::stats::ExpressionError("GetBlackboardFloat without an actor and key name");
            if (!use_) throw aoc::stats::ExpressionError("GetBlackboardFloat without an EffectUse");
            const auto it = use_->blackboard_floats.find(*arguments[1].text);
            return it == use_->blackboard_floats.end() ? 0.0f : it->second;
        }
        if (function == "GetHealthPercentage") {
            if (!arguments.empty() && !arguments[0].record && !arguments[0].text) {
                if (arguments[0].number == kNullActor) return 0.0f;
                if (const auto guid = blackboard_guid_of(arguments[0].number)) {
                    if (!use_ || !use_->actor_view_by_guid)
                        throw aoc::stats::ExpressionError(
                            "GetHealthPercentage of a blackboard actor without actor_view_by_guid");
                    const auto* view = blackboard_view(*guid);
                    return view && view->max_health > 0.0f ? view->health / view->max_health : 0.0f;
                }
            }
            if (!arguments.empty() && actor_of(arguments, 0) != Actor::Target && names_caster(arguments)
                && use_ && use_->caster_stat) {
                const auto hp = use_->caster_stat(kHealthStat);
                const auto max_hp = use_->caster_stat(kMaxHealthStat);
                if (hp && max_hp) return *max_hp > 0.0f ? *hp / *max_hp : 0.0f;
            }
            return target_.max_health > 0 ? target_.health / target_.max_health : 0.0f;
        }
        // The one swinging answers its own rank where the use is a
        // creature's (`EffectUse::caster_elite_rank`; round 2, stage 2.4):
        // ChainShockBounce's Status_Shocked asks it of `GetInstigator()`.
        if (function == "GetNpcEliteRank" || function == "GetNPCEliteRank") {
            if (handle_is_target(arguments)) return static_cast<float>(target_.elite_rank);
            if (use_ && use_->caster_elite_rank && names_bare_instigator(arguments, 0))
                return static_cast<float>(*use_->caster_elite_rank);
            return 0.0f;
        }
        if (function == "GetCharacterLevel")
            return handle_is_target(arguments) ? static_cast<float>(target_.level)
                                               : use_ ? static_cast<float>(use_->caster_level) : 0.0f;
        if (function == "Lerp")
            return number(arguments, 0) + (number(arguments, 1) - number(arguments, 0)) * number(arguments, 2);
        if (function == "Int" || function == "int") return std::trunc(number(arguments, 0));
        // Chance. `Wolf_Bite_Hit` is `RandDouble() < 0.25`; the game rolls,
        // and so does this.
        if (function == "RandDouble") return roll(0.0f, 1.0f);
        if (function == "RandDoubleRange") return roll(number(arguments, 0), number(arguments, 1));
        if (function == "RandIntRange")
            return std::floor(roll(number(arguments, 0), number(arguments, 1) + 1.0f));
        if (function == "RandBool") return roll(0.0f, 1.0f) < 0.5f ? 1.0f : 0.0f;
        // A formula binds an equation's inputs and evaluates it; the equation
        // reads them back through GetTerm. The same scope rule as
        // `stats::StatSheet`: a term is looked up through every enclosing
        // formula, innermost first, and evaluated outside the formula that
        // binds it, because it is an input.
        if (function == "EvalFormula" || function == "EvalF") return formula_of(arguments);
        if (function == "EvalE" || function == "EvalEquation") return equation_of(arguments);
        if (function == "EvalCurve") return curve_of(arguments);
        if (function == "GetTerm") return term_of(arguments);
        if (function == "max" || function == "Max")
            return std::max(number(arguments, 0), number(arguments, 1));
        if (function == "min" || function == "Min")
            return std::min(number(arguments, 0), number(arguments, 1));
        if (function == "Clamp")
            return std::clamp(number(arguments, 0), number(arguments, 1), number(arguments, 2));
        // Lower case is not a typo to be pitied: `Tank_Passive_Courageous_
        // CourageOnTakeDmg` and `Tank_Tomahawk_Damage` both write
        // `selectfloat` (design/effect-records.json:88949, :89017), and the
        // design language accepts it -- `stats::StatSheet::call` answers the
        // same spellings for the same reason (stats/stat_sheet.h:327-328).
        // Ranger's Barrage and Salvo and Tank's Vengeance write `selectInt`.
        if (function == "SelectFloat" || function == "SelectInt" ||
            function == "selectFloat" || function == "selectInt" ||
            function == "selectfloat" || function == "selectint")
            return number(arguments, 0) != 0 ? number(arguments, 1) : number(arguments, 2);
        if (function == "Float" || function == "float") return number(arguments, 0);
        if (function == "Abs" || function == "abs") return std::fabs(number(arguments, 0));
        if (function == "Floor") return std::floor(number(arguments, 0));
        if (function == "Ceil") return std::ceil(number(arguments, 0));
        if (function == "Round") return std::floor(number(arguments, 0) + 0.5f);
        // A node boon's own questions (EffectUse::zoi_node): who bears it, the zone it stands in, that zone's node, and
        // whether the bearer is a citizen of it -- the Factory's, the Farm's and the Memorial Site's stat mods ask all four
        // (design/effect-records.json Node_Factory_Default_Character_MiningSpeed). The zone and node are the boon's own,
        // as handles; anything else, or a use that is not a boon's, is refused as before.
        if (use_ && use_->zoi_node) {
            if (function == "GetActorGuid" && arguments.size() == 1) return number(arguments, 0);
            if (function == "GetCurrentZoi" && arguments.size() == 1) return kBoonZoi;
            if (function == "Node_GetNodeFromZoi" && arguments.size() == 1 && number(arguments, 0) == kBoonZoi) return kBoonZoiNode;
            if (function == "Node_IsPlayerCitizenOfNode" && arguments.size() == 2 && use_->zoi_citizen &&
                number(arguments, 1) == kBoonZoiNode)
                return *use_->zoi_citizen ? 1.0f : 0.0f;
        }
        throw aoc::stats::ExpressionError("no combatant answer for " + std::string(function));
}

std::optional<bool> EffectContext::is_record(float handle, const aoc::stats::RecordRef& reference) {
        if (application_progress_ && (handle == kEffect || handle == kEffectInProgress)) {
            const auto* effect = application_record(aoc::stats::Argument::of(handle));
            if (!effect) return std::nullopt;
            return reference.type == aoc::stats::kEffectType && effect->id == reference.guid;
        }
        // A removal filter's own `GetEffect() == <record>`
        // (`Tank_Deflect_RemoveBuff`, `Tank_Protect_Cancel`): the entry in
        // question (`set_instance`), the answer `record_value` gives a bare
        // reference in the same filter. The evaluator asks this for every
        // `==`/`!=` against a record before either side is a number, so
        // without it those two filters would throw.
        if (handle == kEffect && removal_filter_) return instance_ && instance_->record == reference.guid;
        // An ability record `ability_handle` handed out, against a literal:
        // the same record type and id. None is equal to no record.
        if (handle == kNoAbility) return false;
        if (native_current_hit_) {
            if (const auto* actual = native_record_of(handle)) return *actual == reference;
            return std::nullopt;
        }
        if (std::isfinite(handle) && handle >= kFirstAbilityHandle) {
            const auto index = static_cast<size_t>(handle - kFirstAbilityHandle);
            if (handle == kFirstAbilityHandle + static_cast<float>(index) && index < ability_handles_.size())
                return reference.type == kAbilityRecordType && ability_handles_[index] == reference.guid;
        }
        if (!event_) return std::nullopt;
        if (handle == kHitRecord) return event_->hit_record == reference.guid;
        if (handle == kHitSource) return event_->source_record == reference.guid;
        if (handle == kAbility) return event_->ability == reference.guid;
        return std::nullopt;
}

bool EffectContext::tagged(const std::vector<std::string>& tags, const std::string& asked) {
        // A gameplay tag is an FName, and FNames compare without regard to
        // case: `Weapon_Combo_Finisher` asks for "combostep.end" and the
        // records carry "ComboStep.End".
        const auto same = [](std::string_view a, std::string_view b) {
            return a.size() == b.size() &&
                   std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
                       return std::tolower(x) == std::tolower(y);
                   });
        };
        for (const auto& tag : tags)
            if (same(tag, asked) || (tag.size() > asked.size() && same(std::string_view(tag).substr(0, asked.size()), asked)
                                     && tag[asked.size()] == '.'))
                return true;
        return false;
}

std::optional<float> EffectContext::literal(std::string_view text) {
        constexpr std::string_view stealth_prefix = "EStealthPerceptionState::";
        if (text.substr(0, stealth_prefix.size()) == stealth_prefix) {
            const auto state = text.substr(stealth_prefix.size());
            if (state == "Observed") return static_cast<float>(StealthPerceptionState::Observed);
            if (state == "Revealed") return static_cast<float>(StealthPerceptionState::Revealed);
            if (state == "Detected") return static_cast<float>(StealthPerceptionState::Detected);
            if (state == "Hidden") return static_cast<float>(StealthPerceptionState::Hidden);
            return std::nullopt;
        }
        // client type layout.
        constexpr std::string_view category_prefix = "EEffectCategory::";
        if (text.substr(0, category_prefix.size()) == category_prefix) {
            const auto category = text.substr(category_prefix.size());
            if (category == "EFFECT_Hidden") return 0.0f;
            if (category == "EFFECT_Buff") return 1.0f;
            if (category == "EFFECT_Debuff") return 2.0f;
            return std::nullopt;
        }
        constexpr std::string_view prefix = "ECharacterClass::";
        if (text.substr(0, prefix.size()) != prefix) return std::nullopt;
        const auto name = text.substr(prefix.size());
        if (name == "None") return 0.0f;
        if (const auto number = archetype_number(name)) return static_cast<float>(number);
        return std::nullopt;
}

bool EffectContext::handle_is_target(const std::vector<aoc::stats::Argument>& arguments) const {
        return arguments.empty() || arguments[0].record
            || arguments[0].number == kTarget || arguments[0].number == kSource
            || actor_of(arguments, 0) == Actor::Target;
}

bool EffectContext::names_caster(const std::vector<aoc::stats::Argument>& arguments, size_t at) const {
        if (at >= arguments.size() || arguments[at].record || arguments[at].text) return false;
        return arguments[at].number == kInstigator
            || (use_ && use_->target_is_source && !event_ && arguments[at].number == kTarget);
}

bool EffectContext::reads_source_view(const std::vector<aoc::stats::Argument>& arguments) const {
        return use_ && use_->source_view && !native_current_hit_ && !(event_ && event_->native_hit)
            && !arguments.empty() && !arguments[0].record && !arguments[0].text && arguments[0].number == kSource;
}

bool EffectContext::names_bare_instigator(const std::vector<aoc::stats::Argument>& arguments, size_t at) const {
        if (at >= arguments.size() || arguments[at].record || arguments[at].text) return false;
        const auto num = arguments[at].number;
        return num == kInstigator || (num == kSource && (!use_ || !use_->target_is_source));
}

bool EffectContext::names_selection(const std::vector<aoc::stats::Argument>& arguments, size_t at) const {
        return use_ && use_->activation && at < arguments.size() && !arguments[at].record && !arguments[at].text
            && arguments[at].number == kSelection;
}

uint64_t EffectContext::tree_named(const std::vector<aoc::stats::Argument>& arguments) const {
        if (arguments.size() != 3)
            throw aoc::stats::ExpressionError("GetSkillPurchased without an actor, a tree and a skill");
        const auto& tree = arguments[1];
        if (tree.record) return tree.record->guid;
        if (!tree.text && tree.number == kWeaponTree && use_ && use_->caster_weapon_tree)
            return *use_->caster_weapon_tree;
        throw aoc::stats::ExpressionError("GetSkillPurchased of a tree this cannot name");
}

std::optional<std::array<double, 3>> EffectContext::position_of(const std::vector<aoc::stats::Argument>& arguments,
                                                                 size_t at) const {
        // A hit, outside any activation: the caster and whom it struck, where
        // the landing placed them. A creature's (`EffectUse::creature_caster`;
        // round 2, stage 2.4 -- the fire drake's claw asks
        // `GetDistanceBetween(GetInstigator(), GetTarget())`), and a player's
        // landed by `GameServer::land_effects`: `Rogue_ShadowStep_Target`
        // puts Advantage on the caster only when
        // `GetDistanceBetween(GetTarget(), GetInstigator()) > 1500`
        // (design/stat-equations.json, Rogue_ShadowStep_AdvantagePredicate),
        // and refused, Shadowstep never gave Advantage (Rogue kit round 2).
        // A creature's is refused where either is not known.
        if (use_ && !use_->activation && at < arguments.size() && !arguments[at].text) {
            switch (actor_of(arguments, at)) {
            case Actor::Target:
                if (use_->target_at) return use_->target_at;
                break;
            case Actor::Instigator:
                if (use_->caster_at) return use_->caster_at;
                break;
            case Actor::Unknown: break;
            }
            if (use_->creature_caster)
                throw aoc::stats::ExpressionError("GetDistanceBetween: where the creature or whom it struck stands is"
                                                  " not known");
        }
        if (!use_ || !use_->activation || at >= arguments.size() || arguments[at].text)
            throw aoc::stats::ExpressionError("GetDistanceBetween of an actor this cannot name");
        if (names_selection(arguments, at))
            return use_->selection ? std::optional(use_->selection->at) : std::nullopt;
        if (names_caster(arguments, at)) {
            if (actor_of(arguments, at) == Actor::Target && use_->target_at) return use_->target_at;
            if (!use_->caster_at)
                throw aoc::stats::ExpressionError("GetDistanceBetween: where the caster stands is not known");
            return use_->caster_at;
        }
        throw aoc::stats::ExpressionError("GetDistanceBetween of an actor this cannot name");
}

std::optional<std::array<double, 3>> EffectContext::angle_position_of(const std::vector<aoc::stats::Argument>& arguments,
                                                                        size_t at) const {
        switch (actor_of(arguments, at)) {
        case Actor::Target: return use_ ? use_->target_at : std::nullopt;
        case Actor::Instigator: return use_ ? use_->caster_at : std::nullopt;
        case Actor::Unknown: break;
        }
        return std::nullopt;
}

std::optional<double> EffectContext::angle_facing_of(const std::vector<aoc::stats::Argument>& arguments, size_t at) const {
        const auto actor = actor_of(arguments, at);
        // A creature's own facing (`EffectUse::caster_facing_deg`; round 2,
        // stage 2.4): `GetAngleBetween(GetInstigator(), GetTarget()) < 90`,
        // the creature facing whom it strikes.
        if (actor == Actor::Instigator) return use_ ? use_->caster_facing_deg : std::nullopt;
        if (actor != Actor::Target) return std::nullopt;
        return use_ ? use_->target_facing_deg : std::nullopt;
}

EffectContext::Actor EffectContext::actor_of(const std::vector<aoc::stats::Argument>& arguments, size_t at) const {
        if (at >= arguments.size() || arguments[at].record || arguments[at].text) return Actor::Unknown;
        const auto handle = arguments[at].number;
        if (native_current_hit_ || (event_ && event_->native_hit)) {
            const auto actor = native_actor(handle);
            if (actor && actor == native_target_actor_) return Actor::Target;
            if (actor && actor == native_instigator_actor_) return Actor::Instigator;
            return Actor::Unknown;
        }
        if (handle == kTarget || (handle == kSource && use_ && use_->target_is_source)) return Actor::Target;
        // Canonical self handles still name the live recipient. The caster
        // snapshot can predate earlier effects in the same application chain.
        if (handle == kInstigator && use_ && use_->target_is_instigator.value_or(false)) return Actor::Target;
        if (handle == kInstigator || (handle == kSource && (!use_ || !use_->target_is_source))) return Actor::Instigator;
        return Actor::Unknown;
}

const std::vector<uint64_t>* EffectContext::alignments_of(const std::vector<aoc::stats::Argument>& arguments, size_t at) const {
        switch (actor_of(arguments, at)) {
        case Actor::Target: return target_.alignments ? &*target_.alignments : nullptr;
        case Actor::Instigator: return use_ && use_->caster_alignments ? &*use_->caster_alignments : nullptr;
        case Actor::Unknown: break;
        }
        return nullptr;
}

std::optional<RelationshipSide> EffectContext::side_of(const std::vector<aoc::stats::Argument>& arguments, size_t at) const {
        const auto* carried = alignments_of(arguments, at);
        if (!carried) return std::nullopt;
        RelationshipSide side;
        side.alignments = *carried;
        if (actor_of(arguments, at) == Actor::Target) side.default_outgoing = target_.default_outgoing;
        return side;
}

float EffectContext::roll(float low, float high) const {
        const float lo = std::min(low, high), hi = std::max(low, high);
        if (roll_override_) return lo + static_cast<float>(*roll_override_) * (hi - lo);
        thread_local std::mt19937 engine{static_cast<uint32_t>(aoc::util::random_seed64())};
        std::uniform_real_distribution<float> spread(lo, hi);
        return spread(engine);
}

float EffectContext::number(const std::vector<aoc::stats::Argument>& arguments, size_t at) const {
        if (at >= arguments.size()) throw aoc::stats::ExpressionError("missing argument");
        return arguments[at].number;
}

const aoc::stats::RecordRef& EffectContext::record(const std::vector<aoc::stats::Argument>& arguments, size_t at) const {
        if (at >= arguments.size() || !arguments[at].record)
            throw aoc::stats::ExpressionError("a record reference was expected");
        return *arguments[at].record;
}

float EffectContext::stat_of(const std::vector<aoc::stats::Argument>& arguments) const {
        const auto& reference = record(arguments, 1);
        if (reference.type != aoc::stats::kStatTypeDefType)
            throw aoc::stats::ExpressionError("GetStat with a non-stat record");
        // The caster's own sheet, when the handle is the instigator's and a
        // use is known. `DisableDurationMod` reads the instigator's
        // `DisableDuration` and the target's `DisableReduction`, and both
        // used to be read off the target. Without a use the target answers,
        // as before: a tick from the effect worker has no caster at hand.
        if (!arguments.empty() && !arguments[0].record && arguments[0].number == kInstigator
            && actor_of(arguments, 0) != Actor::Target && use_ && use_->caster_stat) {
            if (const auto value = use_->caster_stat(reference.guid)) return *value;
            return 0;
        }
        if (!design_) throw aoc::stats::ExpressionError("GetStat without stat design data");
        const auto* definition = design_->definition(reference.guid);
        if (!definition) throw aoc::stats::ExpressionError("GetStat for an unknown stat");
        // The selection's, in an activation requirement: `Bard_Misc_Gambit`
        // weighs the caster's health fraction against its target's. Nothing
        // selected is refused, because the client records
        // "get_stat_by_actor(): Error, invalid actor" for a missing actor
        // (docs/abilities.md, "Whom an ability may be aimed at").
        const EffectTargetView* of = &target_;
        if (const auto guid = blackboard_guid_of(arguments, 0)) {
            if (!use_ || !use_->actor_view_by_guid)
                throw aoc::stats::ExpressionError("GetStat of a blackboard actor without actor_view_by_guid");
            of = blackboard_view(*guid);
            if (!of) throw aoc::stats::ExpressionError("GetStat of a missing blackboard actor");
        } else {
            if (const auto* struck = hit_target_of(arguments)) of = struck;
            if (!arguments.empty() && !arguments[0].record && arguments[0].number == kSource
                && event_ && event_->source_view)
                of = &*event_->source_view;
            if (names_selection(arguments)) {
                if (!use_->selection) throw aoc::stats::ExpressionError("GetStat of the selection with nothing selected");
                of = &use_->selection->view;
            }
        }
        // Health is the combatant's own, not an effect's doing.
        if (definition->name == "Health") return of->health;
        if (definition->name == "MaxHealth") return of->max_health;
        const bool same_actor = native_current_hit_ || (event_ && event_->native_hit)
            ? native_instigator_actor_ && native_instigator_actor_ == native_target_actor_
            : use_ && use_->target_is_instigator.value_or(false);
        if (same_actor && use_ && use_->caster_base_stat && !names_selection(arguments)
            && actor_of(arguments, 0) == Actor::Target) {
            const auto base = use_->caster_base_stat(reference.guid);
            if (!base || !std::isfinite(*base))
                throw aoc::stats::ExpressionError("GetStat without the self actor's base stat");
            return *base + of->stat_of(definition->name);
        }
        const float value = of->stat_of(definition->name);
        if (value == 0.0f && definition->name != "Mana" && definition->name != "Stamina"
            && definition->name != "MaxMana" && definition->name != "MaxStamina"
            && !arguments.empty() && !arguments[0].record && arguments[0].number == kInstigator
            && use_ && use_->caster_stat)
            if (const auto caster_val = use_->caster_stat(reference.guid)) return *caster_val;
        return value;
}

float EffectContext::count_of(const std::vector<aoc::stats::Argument>& arguments) const {
        const auto& reference = record(arguments, 1);
        const int stacks = effect_count(effects_of(arguments), reference.guid, now_);
        // `GetEffectCount(GetInstigator(), ...)` also has to see the
        // caster's per-press effects (`EffectUse::caster_press_effects`,
        // above): they carry no `StatusEffect` entry, so the loop above
        // never finds them. Only when the ordinary count came back at 0 --
        // `Character::apply_effect` replaces an id in place, so there is at
        // most one entry to find, never a double count.
        if (stacks == 0 && use_ && use_->caster_press_effects && names_bare_instigator(arguments)
            && !reads_source_view(arguments)
            && std::find(use_->caster_press_effects->begin(), use_->caster_press_effects->end(), reference.guid)
                   != use_->caster_press_effects->end())
            return 1;
        return static_cast<float>(stacks);
}

float EffectContext::evaluate_nested(const std::string& source) {
        return aoc::stats::evaluate(source, *this);
}

float EffectContext::formula_of(const std::vector<aoc::stats::Argument>& arguments) {
        const auto& reference = record(arguments, 0);
        if (!design_) throw aoc::stats::ExpressionError("EvalFormula without stat design data");
        const auto* formula = design_->formula(reference.guid);
        if (!formula) throw aoc::stats::ExpressionError("EvalFormula for an unknown formula");
        if (damage_mod_as_power_ && reference.guid == aoc::abilities::EffectMagnitude::kDamageModFormulaId) {
            float power = 0.0f;
            if (use_ && use_->caster_stat) {
                const auto phys = use_->caster_stat(aoc::world::kPhysicalPowerStat).value_or(0.0f);
                const auto mag = use_->caster_stat(aoc::world::kMagicalPowerStat).value_or(0.0f);
                power = std::max(phys, mag);
            }
            if (power <= 0.0f) {
                power = std::max(target_.stat_of("PhysicalPower"), target_.stat_of("MagicalPower"));
            }
            return -power;
        }
        const auto* equation = design_->equation(formula->equation);
        if (!equation) throw aoc::stats::ExpressionError("formula " + formula->name + " names no equation");
        terms_.push_back(formula);
        struct Pop { std::vector<const aoc::stats::StatFormula*>& scope; ~Pop() { scope.pop_back(); } } pop{terms_};
        return evaluate_nested(equation->equation);
}

float EffectContext::equation_of(const std::vector<aoc::stats::Argument>& arguments) {
        const auto& reference = record(arguments, 0);
        if (!design_) throw aoc::stats::ExpressionError("EvalE without stat design data");
        const auto* equation = design_->equation(reference.guid);
        if (!equation) throw aoc::stats::ExpressionError("EvalE for an unknown equation");
        return evaluate_nested(equation->equation);
}

float EffectContext::curve_of(const std::vector<aoc::stats::Argument>& arguments) const {
        const auto& reference = record(arguments, 0);
        if (!design_) throw aoc::stats::ExpressionError("EvalCurve without stat design data");
        const auto* curve = design_->curve(reference.guid);
        if (!curve) throw aoc::stats::ExpressionError("EvalCurve for an unknown curve");
        return curve->evaluate(number(arguments, 1));
}

float EffectContext::term_of(const std::vector<aoc::stats::Argument>& arguments) {
        const auto& reference = record(arguments, 0);
        for (size_t depth = terms_.size(); depth > 0; --depth) {
            const auto& bound = terms_[depth - 1]->terms;
            const auto it = std::find_if(bound.begin(), bound.end(),
                [&](const aoc::stats::StatTerm& term) { return term.id == reference.guid; });
            if (it == bound.end()) continue;
            // The term is an input: evaluated outside the formula that binds
            // it, so a term that reached for GetTerm would not read itself.
            auto scope = std::move(terms_);
            terms_.assign(scope.begin(), scope.begin() + static_cast<std::ptrdiff_t>(depth - 1));
            float value = 0;
            try { value = evaluate_nested(it->value); }
            catch (...) { terms_ = std::move(scope); throw; }
            terms_ = std::move(scope);
            return value;
        }
        // No formula scope binds it: the hit that is landing's own
        // `InputTerms` answers next, the way `Ranger_MarkOfTheBear`'s bare
        // `GetTerm` duration is answered with no scope open at all.
        if (hit_terms_)
            for (const auto& [id, value] : *hit_terms_)
                if (id == reference.guid) return static_cast<float>(value);
        // Outside every formula and unbound by the landing hit, `GetTerm` has
        // nothing to read.
        if (terms_.empty()) throw aoc::stats::ExpressionError("GetTerm outside a formula");
        // An input nothing in scope binds: optional terms are simply absent,
        // which the game reads as nothing.
        return 0;
}

const StatusEffect* EffectContext::entry_of(const aoc::stats::RecordRef& reference) const {
        if (instance_ && instance_->record == reference.guid) return instance_;
        const bool has_owner = use_ && use_->owner_key && !use_->owner_key->empty();
        const auto longer = [](const StatusEffect& candidate, const StatusEffect* current) {
            if (!current) return true;
            const bool cand_finite = candidate.expires.time_since_epoch().count() != 0;
            const bool curr_finite = current->expires.time_since_epoch().count() != 0;
            if (cand_finite != curr_finite) return cand_finite;
            return cand_finite && candidate.expires > current->expires;
        };
        const StatusEffect* owned = nullptr;
        const StatusEffect* best = nullptr;
        for (const auto& on : effects()) {
            if ((on.expires.time_since_epoch().count() && on.expires <= now_) || on.removed) continue;
            if (on.record != reference.guid) continue;
            if (has_owner && on.instigator == *use_->owner_key && longer(on, owned)) owned = &on;
            if (longer(on, best)) best = &on;
        }
        return owned ? owned : best;
}

float EffectContext::remaining_of(const std::vector<aoc::stats::Argument>& arguments) const {
        const auto* on = entry_of(record(arguments, 1));
        if (!on || !on->expires.time_since_epoch().count()) return 0;
        return std::max(0.0f, std::chrono::duration<float>(on->expires - now_).count());
}

float EffectContext::elapsed_of(const std::vector<aoc::stats::Argument>& arguments) const {
        const auto* on = entry_of(record(arguments, 1));
        if (!on || !on->applied.time_since_epoch().count()) return 0;
        return std::max(0.0f, std::chrono::duration<float>(now_ - on->applied).count());
}

const std::vector<StatusEffect>& EffectContext::effects_of(const std::vector<aoc::stats::Argument>& arguments) const {
        static const std::vector<StatusEffect> none;
        if (!arguments.empty() && !arguments[0].record && !arguments[0].text) {
            if (arguments[0].number == kNullActor) return none;
            if (const auto guid = blackboard_guid_of(arguments[0].number)) {
                const auto* view = blackboard_view(*guid);
                return view ? view->effects : none;
            }
        }
        if (reads_source_view(arguments)) return use_->source_view->effects;
        if (const auto* struck = hit_target_of(arguments)) return struck->effects;
        if (names_selection(arguments)) return use_->selection ? use_->selection->view.effects : none;
        if (actor_of(arguments, 0) == Actor::Target) return effects();
        if (use_ && use_->caster_effects && names_bare_instigator(arguments)) return *use_->caster_effects;
        return effects();
}

float EffectContext::blackboard_guid_handle(uint64_t guid) const {
    if (!guid) return kNullActor;
    const auto found = std::find(blackboard_guid_handles_.begin(), blackboard_guid_handles_.end(), guid);
    const auto index = static_cast<size_t>(found - blackboard_guid_handles_.begin());
    if (found == blackboard_guid_handles_.end()) blackboard_guid_handles_.push_back(guid);
    return kBlackboardGuidBase - static_cast<float>(index);
}

std::optional<uint64_t> EffectContext::blackboard_guid_of(float handle) const {
    if (!std::isfinite(handle) || handle > kBlackboardGuidBase) return std::nullopt;
    const float diff = kBlackboardGuidBase - handle;
    if (diff < 0.0f || diff != std::floor(diff)
        || diff >= static_cast<float>(blackboard_guid_handles_.size()))
        return std::nullopt;
    return blackboard_guid_handles_[static_cast<size_t>(diff)];
}

std::optional<uint64_t> EffectContext::blackboard_guid_of(
    const std::vector<aoc::stats::Argument>& arguments, size_t at) const {
    if (at >= arguments.size() || arguments[at].record || arguments[at].text) return std::nullopt;
    return blackboard_guid_of(arguments[at].number);
}

const EffectTargetView* EffectContext::blackboard_view(uint64_t guid) const {
    auto it = blackboard_views_.find(guid);
    if (it == blackboard_views_.end()) {
        std::optional<EffectTargetView> resolved;
        if (use_ && use_->actor_view_by_guid) resolved = use_->actor_view_by_guid(guid);
        it = blackboard_views_.emplace(guid, std::move(resolved)).first;
    }
    return it->second ? &*it->second : nullptr;
}

const EffectTargetView* EffectContext::hit_target_of(const std::vector<aoc::stats::Argument>& arguments) const {
        if (native_current_hit_ && !arguments.empty()
            && !arguments[0].record && !arguments[0].text) {
            const auto actor = native_actor(arguments[0].number);
            if (!actor) throw aoc::stats::ExpressionError("The native hit actor is null");
            if (actor == native_target_actor_) return &target_;
            if (actor == native_instigator_actor_) return nullptr;
            for (const auto* event : {native_current_hit_, event_}) {
                if (!event || !event->native_hit) continue;
                for (const auto& target : event->native_hit->targets)
                    if (target.valid && target.actor == actor && target.view) return &*target.view;
            }
            throw aoc::stats::ExpressionError("The native hit actor's state is unavailable");
        }
        if (event_ && event_->native_hit && !arguments.empty()
            && !arguments[0].record && !arguments[0].text) {
            const auto actor = native_actor(arguments[0].number);
            if (!actor) throw aoc::stats::ExpressionError("The native hit actor is null");
            if (actor && actor == native_target_actor_) return &target_;
            for (const auto& target : event_->native_hit->targets)
                if (target.valid && target.actor == actor) {
                    if (!target.view) throw aoc::stats::ExpressionError("The native hit target's state is unavailable");
                    return &*target.view;
                }
            if (actor == native_instigator_actor_) return nullptr;
            throw aoc::stats::ExpressionError("The native hit actor's state is unavailable");
        }
        if (arguments.empty() || arguments[0].record || arguments[0].text || arguments[0].number >= 0)
            return nullptr;
        const float index = -1.0f - arguments[0].number;
        if (!event_ || index < 0 || index != std::floor(index)
            || index >= static_cast<float>(event_->target_views.size()))
            throw aoc::stats::ExpressionError("Unknown hit target handle");
        const auto& target = event_->target_views[static_cast<size_t>(index)];
        if (!target) throw aoc::stats::ExpressionError("The hit target's state is unavailable");
        return &*target;
}

void EffectContext::set_native_hit_actors(uint64_t instigator, uint64_t source, uint64_t target) {
    if (native_current_hit_ && (!native_record_handles_.empty() || !native_actor_handles_.empty())
        && (native_instigator_actor_ != instigator || native_source_actor_ != source || native_target_actor_ != target))
        throw aoc::stats::ExpressionError("Native expression actors changed after handles were issued");
    native_instigator_actor_ = instigator;
    native_source_actor_ = source;
    native_target_actor_ = target;
}

uint64_t EffectContext::native_actor(float handle) const {
    if (native_current_hit_) {
        if (!std::isfinite(handle)) throw aoc::stats::ExpressionError("Nonfinite native actor handle");
        if (handle == kNullActor) return 0;
        if (handle == kInstigator && native_instigator_actor_) return native_instigator_actor_;
        if (handle == kSource && native_source_actor_) return native_source_actor_;
        if (handle == kTarget && native_target_actor_) return native_target_actor_;
        const auto index = -1.0f - handle;
        if (handle < 0 && index >= 0 && index == std::floor(index)
            && index < static_cast<float>(native_actor_handles_.size()))
            return native_actor_handles_[static_cast<size_t>(index)];
        throw aoc::stats::ExpressionError("Unknown native actor handle");
    }
    if (!event_ || !event_->native_hit || !std::isfinite(handle))
        throw aoc::stats::ExpressionError("Actor without a native hit context");
    if (handle == kNullActor) return 0;
    if (handle == kInstigator && native_instigator_actor_) return native_instigator_actor_;
    if (handle == kSource && native_source_actor_) return native_source_actor_;
    if (handle == kTarget && native_target_actor_) return native_target_actor_;
    const auto index = -1.0f - handle;
    if (handle < 0 && index >= 0 && index == std::floor(index)
        && index < static_cast<float>(event_->native_hit->targets.size())) {
        const auto& target = event_->native_hit->targets[static_cast<size_t>(index)];
        return target.valid ? target.actor : 0;
    }
    throw aoc::stats::ExpressionError("Unknown native hit actor handle");
}

float EffectContext::native_actor_handle(uint64_t actor) const {
    if (!actor) return kNullActor;
    if (actor == native_instigator_actor_) return kInstigator;
    if (actor == native_source_actor_) return kSource;
    if (actor == native_target_actor_) return kTarget;
    if (native_current_hit_) {
        const auto found = std::find(native_actor_handles_.begin(), native_actor_handles_.end(), actor);
        const auto index = static_cast<size_t>(found - native_actor_handles_.begin());
        if (index >= (1u << 24) - 1)
            throw aoc::stats::ExpressionError("Native actor handle limit");
        if (found == native_actor_handles_.end()) native_actor_handles_.push_back(actor);
        return -1.0f - static_cast<float>(index);
    }
    if (event_ && event_->native_hit)
        for (size_t index = 0; index < event_->native_hit->targets.size(); ++index)
            if (const auto& target = event_->native_hit->targets[index]; target.valid && target.actor == actor)
                return -1.0f - static_cast<float>(index);
    throw aoc::stats::ExpressionError("Actor is not in the native hit context");
}

void EffectContext::set_native_hit_in_progress(const ReactionEvent* current) {
    if (current == native_current_hit_) return;
    if (!ability_handles_.empty() || !native_record_handles_.empty() || !native_actor_handles_.empty())
        throw aoc::stats::ExpressionError("Native hit slots changed after handles were issued");
    if (current && (!current->native_hit || !current->native_header))
        throw aoc::stats::ExpressionError("Current native hit has no raw rows/header");
    if (current && event_ && (!event_->native_hit || !event_->native_header))
        throw aoc::stats::ExpressionError("Causal native hit has no raw rows/header");
    native_current_hit_ = current;
}

const ReactionEvent& EffectContext::native_event_arg(
    const std::vector<aoc::stats::Argument>& arguments) const {
    if (!native_current_hit_ || arguments.empty() || arguments[0].record || arguments[0].text)
        throw aoc::stats::ExpressionError("Native hit getter without an event handle");
    const auto handle = arguments[0].number;
    const auto* selected = handle == kHitEvent ? event_ : handle == kHitInProgress ? native_current_hit_ : nullptr;
    if (!selected || !selected->native_hit || !selected->native_header)
        throw aoc::stats::ExpressionError("Selected native hit slot is unavailable");
    return *selected;
}

float EffectContext::native_record_handle(const aoc::stats::RecordRef& reference) {
    if (!reference.type || !reference.guid)
        throw aoc::stats::ExpressionError("Native record identity is unavailable");
    const auto found = std::find(native_record_handles_.begin(), native_record_handles_.end(), reference);
    const auto index = static_cast<size_t>(found - native_record_handles_.begin());
    if (index >= (1u << 24) - static_cast<size_t>(kFirstAbilityHandle))
        throw aoc::stats::ExpressionError("Native record handle limit");
    if (found == native_record_handles_.end()) native_record_handles_.push_back(reference);
    return kFirstAbilityHandle + static_cast<float>(index);
}

const aoc::stats::RecordRef* EffectContext::native_record_of(float handle) const {
    if (!std::isfinite(handle) || handle < kFirstAbilityHandle) return nullptr;
    const auto index = handle - kFirstAbilityHandle;
    if (index != std::floor(index) || index >= static_cast<float>(native_record_handles_.size())) return nullptr;
    return &native_record_handles_[static_cast<size_t>(index)];
}

aoc::stats::RecordRef EffectContext::native_record_arg(const aoc::stats::Argument& argument) const {
    if (argument.record) return *argument.record;
    if (!argument.text)
        if (const auto* reference = native_record_of(argument.number)) return *reference;
    throw aoc::stats::ExpressionError("Native getter without an actual typed record");
}

const std::string* EffectContext::native_record_name(const aoc::stats::RecordRef& reference) const {
    const std::string* name = nullptr;
    const auto accept = [&](const std::optional<aoc::stats::RecordRef>& candidate,
                            const std::optional<std::string>& candidate_name) {
        if (!candidate || *candidate != reference || !candidate_name) return;
        if (name && *name != *candidate_name)
            throw aoc::stats::ExpressionError("Conflicting native record names");
        name = &*candidate_name;
    };
    for (const auto* event : {native_current_hit_, event_}) {
        if (!event || !event->native_header) continue;
        accept(event->native_header->hit_record, event->native_header->hit_name);
        accept(event->native_header->source_record, event->native_header->source_name);
    }
    return name;
}

std::optional<float> EffectContext::native_hit_call(std::string_view function,
    const std::vector<aoc::stats::Argument>& arguments) {
    const auto no_arguments = [&] {
        if (!arguments.empty()) throw aoc::stats::ExpressionError(std::string(function) + " takes no arguments");
    };
    if (function == "GetHitEvent") {
        no_arguments();
        if (!event_) throw aoc::stats::ExpressionError("Causal native hit slot18 is unavailable");
        return kHitEvent;
    }
    if (function == "GetHitInProgress") { no_arguments(); return kHitInProgress; }
    if (function == "GetInstigator") { no_arguments(); return native_actor_handle(native_instigator_actor_); }
    if (function == "GetSource") { no_arguments(); return native_actor_handle(native_source_actor_); }
    if (function == "GetTarget" || function == "GetSelf") {
        no_arguments(); return native_actor_handle(native_target_actor_);
    }
    if (function == "GetOwner" || function == "GetCreatureOwner") {
        no_arguments();
        return native_actor_handle(native_current_hit_->owner_is_instigator
            ? native_instigator_actor_ : native_target_actor_);
    }
    if (function == "GetNumTargets" || function == "GetHitRecord" || function == "GetHitSourceRecord") {
        if (arguments.size() != 1) throw aoc::stats::ExpressionError(std::string(function) + " arity");
        const auto& selected = native_event_arg(arguments);
        if (function == "GetNumTargets") return static_cast<float>(selected.native_hit->targets.size());
        const auto& reference = function == "GetHitRecord" ? selected.native_header->hit_record
            : selected.native_header->source_record;
        if (!reference) throw aoc::stats::ExpressionError("Selected native hit record is unavailable");
        return native_record_handle(*reference);
    }
    if (function == "GetStatModValue" || function == "GetStatModEffectiveValue") {
        if ((arguments.size() != 2 && arguments.size() != 3) || !arguments.back().record)
            throw aoc::stats::ExpressionError(std::string(function) + " arity/stat");
        const auto& selected = native_event_arg(arguments);
        if (!selected.stat_totals_known)
            throw aoc::stats::ExpressionError("Selected grouped hit stat results are unavailable");
        const auto actor = arguments.size() == 3
            ? std::optional<uint64_t>(native_actor(number(arguments, 1))) : std::nullopt;
        if (function == "GetStatModValue")
            return selected.native_hit->stat_value(arguments.back().record->guid, actor);
        const auto value = selected.native_hit->effective_stat_value(arguments.back().record->guid, actor);
        if (!value) throw aoc::stats::ExpressionError("Selected native hit effective stat is not measured");
        return *value;
    }
    if (function == "GetHitFlags") {
        if (arguments.size() != 1 && arguments.size() != 2)
            throw aoc::stats::ExpressionError("Native GetHitFlags arity");
        const auto& selected = native_event_arg(arguments);
        const auto actor = arguments.size() == 2
            ? std::optional<uint64_t>(native_actor(number(arguments, 1))) : std::nullopt;
        return selected.native_hit->hit_flags(actor);
    }
    if (function == "GetHitTargetByIndex") {
        if (arguments.size() != 2) throw aoc::stats::ExpressionError("Native target index arity");
        const auto& selected = native_event_arg(arguments);
        const auto index = number(arguments, 1);
        if (!std::isfinite(index) || index != std::floor(index)
            || static_cast<double>(index) < std::numeric_limits<int32_t>::min()
            || static_cast<double>(index) > std::numeric_limits<int32_t>::max())
            throw aoc::stats::ExpressionError("Native hit index is not an int32");
        const auto target = selected.native_hit->target_index(static_cast<int64_t>(index));
        if (!target) return kNullActor;
        const auto& row = selected.native_hit->targets[*target];
        return row.valid ? native_actor_handle(row.actor) : kNullActor;
    }
    if (function == "HitHasTag") {
        if (arguments.size() != 2 || !arguments[1].text)
            throw aoc::stats::ExpressionError("Native HitHasTag arity/tag");
        const auto& selected = native_event_arg(arguments);
        if (!selected.native_header->hit_tags)
            throw aoc::stats::ExpressionError("Selected native hit tags are unavailable");
        return tagged(*selected.native_header->hit_tags, *arguments[1].text) ? 1.f : 0.f;
    }
    if (function == "GetConsumedAbility") {
        no_arguments();
        return ability_handle(event_ ? event_->ability : 0);
    }
    if (function == "GetRecordTypeId") {
        if (arguments.size() != 1) throw aoc::stats::ExpressionError("Native record type arity");
        return type_handle(native_record_arg(arguments[0]).type);
    }
    if (function == "RecordNameIs" || function == "RecordNameContains") {
        if (arguments.size() != 2 || !arguments[1].text)
            throw aoc::stats::ExpressionError("Native record name arity/name");
        const auto reference = native_record_arg(arguments[0]);
        const auto* name = native_record_name(reference);
        if (!name) throw aoc::stats::ExpressionError("Native record name is unavailable");
        if (function == "RecordNameContains") return name->find(*arguments[1].text) != std::string::npos ? 1.f : 0.f;
        return aoc::stats::ci_equals(*name, *arguments[1].text) ? 1.f : 0.f;
    }
    if (function == "AbilityHasTag") {
        if (arguments.size() != 2 || !arguments[1].text)
            throw aoc::stats::ExpressionError("Native ability tag arity/tag");
        const auto reference = native_record_arg(arguments[0]);
        if (reference.type != kAbilityRecordType)
            throw aoc::stats::ExpressionError("Native AbilityHasTag of a non-ability");
        const std::vector<std::string>* tags = nullptr;
        for (const auto* event : {native_current_hit_, event_}) {
            if (!event || !event->native_header) continue;
            const auto& header = *event->native_header;
            if (!header.source_record || *header.source_record != reference || !header.source_tags) continue;
            if (tags && *tags != *header.source_tags)
                throw aoc::stats::ExpressionError("Conflicting native ability tags");
            tags = &*header.source_tags;
        }
        if (!tags) throw aoc::stats::ExpressionError("Native ability tags are unavailable");
        return tagged(*tags, *arguments[1].text) ? 1.f : 0.f;
    }
    return std::nullopt;
}

}  // namespace aoc::world
