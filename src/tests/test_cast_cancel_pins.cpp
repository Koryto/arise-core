// GameServer needs a live database, so these checks pin the zones of a cancelled use (#86) at their call sites. Each place
// that stands a lingering zone up for a press keeps the zone in the press's receipt with the notify that leaves it
// (`UseReceipt::zones`), and a cancel takes back those whose notify its montage never reached before it settles what is
// owed (`aoc::net::take_back_zones`, driven in test_cast_cancel.cpp). Tank_IntimidatingAura's press was marked as having
// placed its aura in the world when it had only queued it, to stand 0.39 s in: in the client round of 2026-10-19 a roll
// 0.11 s in took back the aura's hit and left the aura to stand, and its price and cooldown with it, while the client
// showed the cooldown sweep gone. A field a thrown projectile carries stands where the projectile lands, after its fire
// key: a cancel between the two leaves the projectile flying, so the field's notify is the fire key, not its landing,
// and the cancel asks for the launch on the same clock.
//
// The three places that put a use receipt through the cancel test (Esc: escape_cancels_use, taking the reins of a wagon:
// leave_foot_for_wagon, a lock on the caster: interrupt_locked_uses) all ask aoc::net::cancellable_use
// (net/connection/use_cancel.h, driven in test_cast_cancel) instead of each writing the never_cancel / pets_own / spared
// filter by hand.
#include "source_pins.h"

int main() {
    using namespace source_pins;
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto combat = without_comments(read_source(root / "src/features/combat/net/game_server_combat.cpp"));
    const auto abilities = without_comments(read_source(root / "src/net/game_server/game_server_abilities.cpp"));
    const auto caravans = without_comments(read_source(root / "src/net/game_server/caravans.cpp"));

    // Standing a zone up does not say it is in the world: the cancel asks the zones themselves.
    pin(!has(combat, "placed_zone"), "a press that stands a zone up is not marked as having placed it", "placed_zone");

    // The three places a press stands a zone up keep it in that press's receipt, with its notify.
    constexpr std::string_view at_hit = "receipt->zones.push_back({standing->instance(), notify});";
    const auto at_press = between(combat, "void GameServer::leave_lingering_zones(", "\n}", "the press's zones");
    pin(in_order(at_press, "lingering_zones_.place(", at_hit), "the zone a press leaves is kept in its receipt",
        std::string(at_hit));
    // That notify is the montage's hit, or the fire key of the projectile that carries the zone (`zone_notify`, driven
    // in test_cast_cancel against every thrown field's records), not the moment the zone stands (`stands_at`, past the
    // flight).
    constexpr std::string_view first = "const auto at = record ? aoc::net::zone_notify(step, rate) : 0.0;";
    constexpr std::string_view notify =
        "const auto notify = start + std::chrono::milliseconds(static_cast<int>(std::lround(at * 1000.0)));";
    pin(in_order(at_press, first, notify), "a press's zone notify is its first arrival with no flight",
        std::string(first));
    pin(in_order(at_press, notify, at_hit), "a press's zone keeps its hit or fire key as its notify", std::string(notify));
    constexpr std::string_view at_window = "receipt->zones.push_back({standing->instance(), begins_at, true});";
    const auto window = between(combat, "void GameServer::stand_montage_fields(", "\n}", "a montage window's zones");
    pin(in_order(window, "lingering_zones_.place(", at_window),
        "the zone a montage window stands is kept in its receipt, with the window's start, marked as the montage's",
        std::string(at_window));
    constexpr std::string_view at_end = "receipt->zones.push_back({standing->instance(), stood_at});";
    const auto cast_end = between(combat, "void GameServer::stand_pending_zone(", "\n}", "a cast's zone");
    pin(in_order(cast_end, "lingering_zones_.place(", at_end),
        "the zone a cast leaves at its end is kept in its receipt, with the moment it stands", std::string(at_end));

    // A cancel takes back the zones whose notify it came before, before it settles, so only one past its notify keeps
    // the press standing.
    const auto cancel = between(abilities, "void GameServer::cancel_running_uses(", "\n}", "the cancel");
    pin(in_order(cancel, "aoc::net::take_back_zones(lingering_zones_, receipt, now)",
                 "aoc::abilities::settle_cancel(receipt, now, hold_stood)"),
        "a cancel takes back the zones whose notify it came before, before it settles",
        "take_back_zones, then settle_cancel");

    // And it asks whether a projectile is loosed on the press's clock, the one the zones' notifies were placed on: a
    // press queued behind the cancelled one takes `use_speed` over, and the speed stat at the cancel could move the
    // launch away from the field's notify.
    const auto press = between(abilities, "void GameServer::remember_use(", "\n}", "the receipt");
    pin(has(press, "receipt.speed = cast_speed_stat(client_key, &definition);"),
        "a receipt keeps the speed its press was given", "receipt.speed");
    pin(has(cancel, "const auto rate = step.play_rate(receipt.speed);") && !has(cancel, "montage_speed("),
        "a cancel places a projectile's launch at its press's speed", "step.play_rate(receipt.speed)");

    // Esc, a lock on the caster and taking the reins ask cancellable_use which uses they end, and none writes the filter again.
    constexpr std::string_view call = "aoc::net::cancellable_use(";
    const auto escape = between(abilities, "bool GameServer::escape_cancels_use(", "\n}", "Esc's cancel");
    pin(has(escape, call), "Esc asks cancellable_use which uses it cancels", std::string(call));
    const auto lock = between(abilities, "void GameServer::interrupt_locked_uses(", "\n}", "a lock's cancel");
    pin(has(lock, call), "a lock on the caster asks cancellable_use which uses it ends", std::string(call));
    const auto reins = between(caravans, "void GameServer::leave_foot_for_wagon(", "\n}", "taking the reins");
    pin(has(reins, call), "taking the reins asks cancellable_use which casts it cancels", std::string(call));
    for (const auto* site : {&escape, &lock, &reins})
        pin(!has(*site, "->never_cancel") && !has(*site, "pets_own("),
            "a cancel site does not hand-write the never_cancel / pets_own filter", "never_cancel, pets_own");

    // A cast a progress modifier completed (Divine Infusion, Accelerative): the cast's receipt, which a cancel reads,
    // moves with the rest of its schedule (`UseReceipt::moved_with_cast`, driven in test_cast_cancel against
    // Cleric_Resurrect and Cleric_Judgment), unless AOC_DIVINE_INFUSION_RECEIPT_OFF is set. Left where `remember_use`
    // put it, a roll after the completion of a cast with no branch read it as not yet consumed and gave its price and
    // its charge back.
    const auto moved = between(abilities, "void GameServer::move_running_cast(", "\n}", "a cast's schedule moved");
    constexpr std::string_view off = "aoc::config::dev_settings::flag(\"AOC_DIVINE_INFUSION_RECEIPT_OFF\")";
    constexpr std::string_view with_cast = "receipt->moved_with_cast(by, cast.cast_end, now);";
    pin(in_order(moved, "aoc::net::shift_cast_hits(", off) && in_order(moved, off, with_cast),
        "a completed cast's receipt moves with its schedule, behind its off switch", std::string(with_cast));
    pin(has(moved, "aoc::abilities::receipt_of(cs.use_receipts, cs.last_trigger_ability, cs.last_trigger_instance)"),
        "the receipt moved is the running cast's own", "receipt_of(..., last_trigger_instance)");
    // Divine Infusion is there to complete the running cast, never to cancel it, and it leaves no receipt of its own.
    const auto server = without_comments(read_source(root / "src/net/game_server/game_server.cpp"));
    const auto admitted = between(server, "void GameServer::run_admitted_trigger(", "\n}", "an admitted press");
    pin(in_order(admitted, "const bool modifies_cast = definition && modifies_running_cast(*definition);",
                 "const auto cancelling = definition && !modifies_cast"),
        "a use that modifies the running cast cancels nothing", "modifies_cast");
    pin(in_order(admitted, "modify_running_cast(cs, addr, client_key, *state, *definition, *trigger);",
                 "cs.use_paid.clear();"),
        "a cast modifier's own price is not left for the next press", "cs.use_paid.clear()");

    // #1759: Cast-time spells with DeferredAbilityConsumption defer passive Consume reactions until
    // consumes_at (so Mage_EE_Apply / Mage_Amplification_Apply do not set reacted on press and block
    // refund on CC interrupt), clear deferred_consume before end_ability on an unconsumed cancel, and
    // drain deferred consumption in drain_pending_hits before hits land.
    pin(has(admitted, "defers_ability_consumed(definition, trigger->animation_index)"),
        "run_admitted_trigger defers ability_consumed for cast-time deferred-consumption spells (#1759)",
        "defers_ability_consumed(definition, trigger->animation_index)");
    pin(has(press, "receipt.deferred_consume = !receipt.deferred_cost && defers_ability_consumed(&definition, trigger.animation_index);"),
        "remember_use marks deferred_consume on the use receipt (#1759)",
        "receipt.deferred_consume");
    pin(in_order(cancel, "live->deferred_consume = false;", "end_ability(cs, addr, client_key, receipt.ability);"),
        "an unconsumed cancel clears deferred_consume before end_ability drains deferred costs (#1759)",
        "live->deferred_consume = false; then end_ability");
    const auto drain = between(combat, "void GameServer::drain_pending_hits(", "\n}", "pending hit drain");
    pin(in_order(drain, "cancel_moved_casts(cs, addr, client_key);",
                 "drain_deferred_effect_costs(cs, addr, client_key);"),
        "drain_pending_hits settles deferred ability consumption right after cancel_moved_casts (#1759)",
        "drain_deferred_effect_costs");

    // #1705: Cooldown start aligns with consumes_at (not cast_end), rebases on branch/release,
    // waits while an unreleased held cast has not been consumed, and mid-cast target death
    // cancels and refunds unconsumed single-target casts.
    const auto cooldown = between(abilities, "int32_t GameServer::replicate_cooldown(", "\n}", "replicate_cooldown");
    pin(has(cooldown, "aoc::net::cooldown_delay_seconds(") &&
            has(cooldown, "definition->consumes_at(animation)") &&
            has(cooldown, "cast_sections().resume_at(definition->name, animation)"),
        "replicate_cooldown aligns cast-time due_at with branched consumes_at (#1705)",
        "cooldown_delay_seconds");
    const auto moved_on = between(abilities, "void GameServer::move_receipt_on(", "\n}", "move_receipt_on");
    pin(has(moved_on, "owed->second.due_at = synchronized_seconds() + ahead;"),
        "move_receipt_on rebases pending cooldown due_at on cast branch or hold release (#1705)",
        "owed->second.due_at");
    const auto advance = between(abilities, "void GameServer::advance_cooldowns(", "\n}", "advance_cooldowns");
    pin(has(advance, "aoc::net::cooldown_waits_on_hold("),
        "advance_cooldowns does not start cooldown while a held cast awaits release (#1705)",
        "cooldown_waits_on_hold");
    const auto release = between(server, "int32_t GameServer::report_hold_release(", "\n}", "report_hold_release");
    pin(in_order(release, "if (!waits_for_consume)",
                 "start_cooldown(cs, cs.addr, client_key, held, cooldown_entry_name(held, name));"),
        "report_hold_release lets rebased deferred-consumption holds wait for consumes_at (#1705)",
        "waits_for_consume");
    pin(in_order(drain, "aoc::net::orphaned_cast_cancels(",
                 "cancel_running_uses(cs, addr, client_key, *state, orphaned, \"target died\", true, now);"),
        "drain_pending_hits cancels and refunds unconsumed single-target casts whose target died (#1705)",
        "orphaned_cast_cancels / target died");
    return 0;
}
