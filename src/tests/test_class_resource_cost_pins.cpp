// GameServer needs a live database. The behavioral selection tests live in
// test_ability_cost; these pins check the runtime pays and confirms that quote.
#include "source_pins.h"

int main() {
    using namespace source_pins;
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto abilities = without_comments(read_source(root / "src/net/game_server/game_server_abilities.cpp"));
    const auto use = between(abilities, "bool GameServer::pay_for_use(", "\n}", "pay_for_use");
    pin(occurrences(use, "aoc::abilities::select_cost(") == 1,
        "one complete cost selection before payment", "select_cost");
    pin(!has(use, "aoc::abilities::price_of(") && !has(use, "aoc::abilities::effect_price_of("),
        "stats and effects cannot independently choose entries", "one quote");
    pin(has(use, "paying->use_cost.reset()") && has(use, "paying->use_cost = quote"),
        "the confirmed use keeps its selected entry", "use_cost");
    pin(has(use, "available.stat =") && has(use, "return current(*pool);") &&
            has(use, "resource_value(state, resource->name)") && has(use, "std::nullopt"),
        "pool and class resources both participate in affordability", "available.stat");
    pin(has(use, "available.effect =") && has(use, "effect.record == record") &&
            has(use, "effect.expires > now") && has(use, "std::max(1, effect.stacks)"),
        "effect costs count live stacks before payment", "available.effect");
    pin(has(use, "available.charges =") && has(use, "owed->second.remaining"),
        "charge availability belongs to the same selection", "available.charges");
    pin(has(use, "available.cooldown_active =") && has(use, "owed->second.window_start != 0.0") &&
            has(use, "CostFailure::Cooldown"),
        "the native timed-cooldown flag remains separate from charge affordability", "available.cooldown_active");
    pin(use.find("if (!selected.quote)") < use.find("for (const auto& price : quote.stats)"),
        "no affordable entry refuses before payment", "selected.quote");
    pin(has(use, "for (const auto& price : quote.stats)") &&
            has(use, "for (const auto& price : quote.effects)"),
        "payment uses only the selected stat and effect prices", "quote.stats / quote.effects");
    pin(has(use, "character_states_.move_effect_stat(state.identity.id, resource->name,") &&
            has(use, "-price.amount, low, high);"),
        "resource payment keeps the stat bounds", "move_effect_stat");
    pin(has(use, "paying && had > left") && has(use, "had - left"),
        "the receipt carries what moved", "had - left");

    const auto cooldown = between(abilities, "int32_t GameServer::replicate_cooldown(", "\n}", "replicate_cooldown");
    pin(has(cooldown, "cs.use_cost->ability == ability_id") &&
            has(cooldown, "aoc::abilities::cooldown_debt(*price)"),
        "cooldown uses the paid entry and rejects a stale quote", "use_cost");
    pin(has(cooldown, "charge < charges") && has(cooldown, "!price->triggers_cooldown"),
        "selected charge count and cooldown flag survive payment", "charges / triggers_cooldown");
    const auto clock = between(cooldown, "const auto* timing =", "\n    owed.due_at", "played cooldown clock");
    pin(has(clock, "cs.last_trigger_ability == ability_id ? cs.last_trigger_animation : 0") &&
            has(clock, "timing->for_step(animation)") &&
            has(clock, "montage_speed(client_key, definition, animation)") &&
            has(clock, "aoc::net::cooldown_delay_seconds(") &&
            has(clock, "definition->consumes_at(animation)") &&
            has(clock, "cast_sections().resume_at(definition->name, animation)"),
        "every cooldown uses the played step, montage rate, and branched consumption notify (uncast steps start immediately)",
        "played step / cooldown_delay_seconds / consumes_at / montage_speed");
    pin(!has(clock, "definition->name ==") && !has(clock, "shared_cooldown_tag =="),
        "the played cooldown clock has no per-ability or class exception", "generic played clock");
    const auto remember = between(abilities, "void GameServer::remember_use(", "\n}", "remember_use");
    pin(has(remember, "receipt.paid = std::move(cs.use_paid)") &&
            has(remember, "definition.consumes_at(trigger.animation_index)") &&
            has(remember, "receipt.consumed_after_release = definition.held"),
        "Deliverance's prepayment remains refundable until its actual notify", "paid / consumes_at / held");
    const auto moved = between(abilities, "void GameServer::move_receipt_on(", "\n}", "move_receipt_on");
    pin(has(moved, "definition->consumes_at(receipt->animation)") &&
            has(moved, "step.wall_from(from, *at, rate)") && has(moved, "receipt->moved_on(") &&
            has(moved, "owed->second.due_at = synchronized_seconds() + ahead;"),
        "the actual consumption clock and pending cooldown move with the release or branch",
        "consumes_at / moved_on / due_at");
    const auto runtime = without_comments(read_source(root / "src/net/game_server/game_server.cpp"));
    const auto run = between(runtime, "void GameServer::run_admitted_trigger(", "\n}", "run_admitted_trigger");
    pin(has(run, "if ((!definition || definition->costs.empty()) && !cooldown_ready(cs, trigger->ability_id))"),
        "only admission defers costed abilities to alternative selection", "cooldown_ready admission");
    const auto ready = between(abilities, "bool GameServer::cooldown_ready(", "\n}", "cooldown_ready");
    pin(!has(ready, "costs.empty()") && has(ready, "owed->second.remaining > 0") &&
            has(ready, "definition->disable_during_cooldown") && has(ready, "owed->second.window_start != 0.0"),
        "shared callers get the actual charge and timed-cooldown state", "cooldown_ready");
    const auto consumables = without_comments(read_source(root / "src/net/game_server/consumables.cpp"));
    const auto item = between(consumables, "std::optional<GameServer::ItemCastUse> GameServer::item_cast_for(", "\n}", "item_cast_for");
    pin(has(item, "catalog.sharing_cooldown(ability_id)") && has(item, "if (cooldown_key(cs, other) != ability_id && !cooldown_ready(cs, other))"),
        "potions still enforce a running sibling cooldown", "shared potion cooldown");
    const auto prep = between(runtime, "GameServer::CastRelay::prepare(", "\n}", "CastRelay::prepare");
    pin(has(prep, "if (server.cooldown_ready(*cs, ability))") &&
            has(prep, "server.reset_cooldown(*cs, client_key, ability, label)"),
        "prep reset reads the real clock before deciding whether it needs a reset", "prep cooldown reset");
    pin(has(run, "effect_break_plan(client_key, *state, definition, break_now)") &&
            has(run, "lock_after_planned_breaks(*state, breaks, false, break_now)"),
        "Wings bypasses only locks in its current plan", "lock_after_planned_breaks");
    pin(run.find("pay_for_use(") < run.find("for (const auto& on : breaks.effects)") &&
            has(run, "effects().take_off(character_actor(client_key), on,"),
        "a refused or unpaid use removes no CC", "payment before take_off");
    const auto retry = between(runtime, "void GameServer::retry_parked_trigger(", "\n}", "retry_parked_trigger");
    pin(has(retry, "case Verdict::Locked:") && has(retry, "effect_break_plan(client_key, *state, definition, now)"),
        "parked Wings reevaluates its break permission", "effect_break_plan on retry");
    return 0;
}
