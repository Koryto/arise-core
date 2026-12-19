#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/character.h"

#include <cassert>

using namespace aoc::world;

static Character player() {
    return Character({"native-scope", "world", "NativeScope", "Tank", 0, 1}, 100, 80, 50);
}

int main() {
    const auto actor_valid = [](uint64_t actor) { return actor == 11 || actor == 22; };
    // Default callers retain the existing immediate death/pool behavior.
    {
        auto actor = player();
        const auto before = actor.snapshot();
        actor.damage(before.health.current);
        assert(actor.dead() && actor.snapshot().mana.current == 0);
        assert(actor.take(Vital::Stamina, 10) == 0);
    }
    // During a native admitted target, actor life and raw StatsDead differ.
    // Both the original and a later duplicate share can debit Stamina. The
    // actual source hook sees those measured debits before the death phase.
    {
        auto actor = player();
        const auto before = actor.snapshot();
        const auto original = actor.begin_native_death_scope(11);
        actor.damage_native(original, before.health.current);
        assert(actor.snapshot().health.current == 0 && !actor.dead() && actor.alive());
        assert(actor.snapshot().mana.current == before.mana.current);
        const auto first = actor.take(Vital::Stamina, 10);
        assert(first == 10);
        const auto share = actor.begin_native_death_scope(11);
        actor.damage_native(share, 5); // admitted at actor Alive even though raw Health is0
        const auto second = actor.take(Vital::Stamina, 5);
        assert(second == 5 && actor.snapshot().stamina.current == before.stamina.current - 15);
        assert(!actor.release_native_death_scope(original, actor_valid));
        const auto notice = actor.release_native_death_scope(share, actor_valid);
        assert(notice && notice->instigator == 11);
        assert(!actor.dead() && actor.snapshot().mana.current == before.mana.current);
        // This stands for the actual OwnerDies effect phase. Ordinary pool
        // operations there must not recursively finalize the actor early.
        actor.set_current(Vital::Health, 0);
        assert(!actor.dead());
        assert(actor.finish_native_death_notice(*notice, actor_valid).transitioned);
        assert(actor.dead() && actor.snapshot().mana.current == 0);
        // The final Mana assertion above preserves current emulator cleanup;
        // it is NOT an oracle for an unread native lifecycle reset.
    }
    // Once the outer scope qualified death, OwnerDies runs before actor
    // death. A heal there does not cancel the already dispatched event:
    // BaseDeath explicitly writes Health0 before setting the actor bit.
    {
        auto actor = player();
        const auto scope = actor.begin_native_death_scope(11);
        actor.damage_native(scope, actor.snapshot().health.current);
        const auto notice = actor.release_native_death_scope(scope, actor_valid);
        assert(notice && !actor.dead());
        assert(actor.restore(Vital::Health, 7) == 7);
        const auto completed = actor.finish_native_death_notice(*notice, actor_valid);
        assert(completed.transitioned && completed.repeated && completed.repeated->cause_known
            && completed.repeated->instigator == 0);
        assert(actor.dead() && actor.snapshot().health.current == 0);
        // Runtime dispatches OwnerDies again, then the already-dead actor
        // vetoes another actor transition and no third notice is created.
        const auto repeated = actor.finish_native_death_notice(*completed.repeated, actor_valid);
        assert(!repeated.transitioned && !repeated.repeated);
    }
    // A raw heal during incoming/source hooks can rescue Health before the
    // outer death check. It does not refill other pools as revive would.
    {
        auto actor = player();
        const auto before = actor.snapshot();
        const auto scope = actor.begin_native_death_scope(11);
        actor.damage_native(scope, before.health.current);
        assert(actor.restore(Vital::Health, 7) == 7);
        assert(!actor.release_native_death_scope(scope, actor_valid));
        assert(!actor.dead() && actor.snapshot().health.current == 7);
        assert(actor.snapshot().mana.current == before.mana.current);
    }
    // All existing zero-Health routes pass through settle_death, including
    // a Health cost and an explicit current-pool edit.
    for (const bool health_cost : {false, true}) {
        auto actor = player();
        const auto scope = actor.begin_native_death_scope(11);
        if (health_cost) assert(actor.spend(Vital::Health, actor.snapshot().health.current));
        else actor.set_current(Vital::Health, 0);
        assert(!actor.dead());
        const auto notice = actor.release_native_death_scope(scope, actor_valid);
        assert(notice && !notice->cause_known && notice->instigator == 0
            && actor.finish_native_death_notice(*notice, actor_valid).transitioned && actor.dead());
    }
    // An unqualified legacy nested Health write must not inherit the
    // outer Sword's actor. Its origin stays explicitly unknown on notice.
    {
        auto actor = player();
        const auto scope = actor.begin_native_death_scope(11);
        actor.damage(actor.snapshot().health.current);
        const auto notice = actor.release_native_death_scope(scope, actor_valid);
        assert(notice && !notice->cause_known && notice->instigator == 0);
        assert(actor.finish_native_death_notice(*notice, actor_valid).transitioned);
    }
    // A heal cancels the old zero transition. A later genuine native hit
    // supplies the actual new cause instead of retaining old uncertainty.
    {
        auto actor = player();
        const auto scope = actor.begin_native_death_scope(11);
        actor.damage(actor.snapshot().health.current);
        assert(actor.restore(Vital::Health, 7) == 7);
        actor.damage_native(scope, 7);
        const auto notice = actor.release_native_death_scope(scope, actor_valid);
        assert(notice && notice->cause_known && notice->instigator == 11);
        assert(actor.finish_native_death_notice(*notice, actor_valid).transitioned);
    }
    // A maximum/level refresh can change raw Health without any qualified
    // damage write. Its final zero is still caught by the scope, and must
    // not acquire the outer Sword's cause merely because no hook saw it.
    {
        auto actor = player();
        const auto scope = actor.begin_native_death_scope(11);
        actor.set_level(1, 1.0e-9f, 80, 50);
        assert(actor.snapshot().health.current <= 1.0e-8f && !actor.dead());
        const auto notice = actor.release_native_death_scope(scope, actor_valid);
        assert(notice && !notice->cause_known && notice->instigator == 0);
        assert(actor.finish_native_death_notice(*notice, actor_valid).transitioned);
    }
    // Value-owned scope tokens survive the copy/publish mutation model.
    {
        auto actor = player();
        const auto outer = actor.begin_native_death_scope(11);
        auto published = actor;
        const auto nested = published.begin_native_death_scope(22);
        published.damage_native(nested, published.snapshot().health.current);
        assert(!published.release_native_death_scope(nested, actor_valid));
        const auto notice = published.release_native_death_scope(outer, actor_valid);
        assert(notice && notice->instigator == 22);
        assert(published.finish_native_death_notice(*notice, actor_valid).transitioned);
        assert(published.dead() && !actor.dead() && actor.native_death_scope_active());
    }
}
