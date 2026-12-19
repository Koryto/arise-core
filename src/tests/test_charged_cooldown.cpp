// A cooldown pool's spend and its spent counter (abilities/charged_cooldown.h),
// the count `[Timing] ... ready after Ns measured (expected Ns)` multiplies.
#include "abilities/charged_cooldown.h"
#undef NDEBUG
#include <cassert>

using namespace aoc::abilities;

int main() {
    // A single-charge ability's first use, on the entry the use makes: its
    // one charge is spent and counted. With `maximum` defaulted to 1 the
    // entry was never filled and this read 0 -- "expected 0.0s".
    {
        ChargedCooldown owed;
        owed.spend(1);
        assert(owed.maximum == 1);
        assert(owed.remaining == 0);
        assert(owed.spent == 1);
        // Pressed again with nothing left (a refused use never gets here,
        // but the counter holds if one did).
        owed.spend(1);
        assert(owed.remaining == 0);
        assert(owed.spent == 1);
    }

    // Three charges spent inside one window count three.
    {
        ChargedCooldown owed;
        owed.spend(3);
        assert(owed.remaining == 2 && owed.spent == 1);
        owed.spend(3);
        owed.spend(3);
        assert(owed.remaining == 0 && owed.spent == 3);
    }

    // One charge back (refill_cooldown) and spent again: the counter goes on
    // from the window, it does not restart.
    {
        ChargedCooldown owed;
        owed.spend(3);
        owed.spend(3);
        owed.remaining += 1;
        owed.spend(3);
        assert(owed.remaining == 1 && owed.spent == 3);
    }

    // A pool whose size changed (a skill bought mid-window) is full again at
    // the new size.
    {
        ChargedCooldown owed;
        owed.spend(1);
        owed.spend(2);
        assert(owed.maximum == 2 && owed.remaining == 1 && owed.spent == 1);
    }

    // A hit's ModifyCooldownsIds moves the running window's clock (R3-5).
    // Hex, 20 s with Accelerated, cast at world time 100: its detonation's
    // `-GetInitialAbilityCooldown` 11 s on takes the whole 20 back -- the
    // one charge is due, and the caller's refill takes the entry out, as
    // retail removed Hex's item at every detonation.
    const auto hex = [] {
        ChargedCooldown owed;
        owed.seconds = 20.0f;
        owed.spend(1);
        owed.window_start = 100.0;
        owed.refill_at = 120.0;
        return owed;
    };
    {
        auto owed = hex();
        assert(owed.shift(-20.0, 111.0) == 1);
        assert(owed.refill_at == 100.0 && owed.window_start == 100.0);
    }
    // Less than what is left: the end moves, the anchor stays, nothing is
    // back yet -- Perfect Timing's -5 on a fresh Hex is the 15 s window
    // retail sent (start the cast, end start + 15).
    {
        auto owed = hex();
        assert(owed.shift(-5.0, 100.0) == 0);
        assert(owed.refill_at == 115.0 && owed.window_start == 100.0 && owed.remaining == 0);
    }
    // Exactly what is left is due now, not a moment later.
    {
        auto owed = hex();
        assert(owed.shift(-9.0, 111.0) == 1 && owed.refill_at == 111.0);
    }
    // A pool of three, all spent at 100 on a 10 s clock: 25 s taken back at
    // 101 returns the charges due at 110 and 120 (moved to 85 and 95), not
    // the one due at 130 (moved to 105).
    {
        ChargedCooldown owed;
        owed.seconds = 10.0f;
        owed.spend(3);
        owed.spend(3);
        owed.spend(3);
        owed.window_start = 100.0;
        owed.refill_at = 110.0;
        assert(owed.shift(-25.0, 101.0) == 2);
        assert(owed.refill_at == 85.0 && owed.remaining == 0);
        // And never more than the pool holds, however far it is moved.
        ChargedCooldown far = owed;
        far.refill_at = 110.0;
        assert(far.shift(-1000.0, 101.0) == 3);
    }
    // No window running has no clock to move: a full pool, a pool that was
    // never spent from, and a use whose cast has not finished yet.
    {
        assert(hex().running());
        ChargedCooldown never;
        assert(!never.running());
        assert(never.shift(-20.0, 100.0) == 0 && never.refill_at == 0.0);
        auto casting = hex();
        casting.window_start = 0.0;
        casting.refill_at = 0.0;
        casting.due_at = 101.5;
        assert(!casting.running());
        assert(casting.shift(-20.0, 101.0) == 0 && casting.refill_at == 0.0);
        auto full = hex();
        full.remaining = 1;
        assert(!full.running());
        assert(full.shift(-20.0, 111.0) == 0 && full.refill_at == 120.0);
        // A second use inside a window already running, its cast not done:
        // not moved until the cast ends (`GameServer::modify_cooldown` asks
        // `running` rather than comparing clocks).
        auto pending = hex();
        pending.due_at = 112.0;
        assert(!pending.running() && pending.shift(-20.0, 111.0) == 0 && pending.refill_at == 120.0);
    }
    return 0;
}
