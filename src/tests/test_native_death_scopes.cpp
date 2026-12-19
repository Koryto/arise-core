#ifdef NDEBUG
#undef NDEBUG
#endif
#include "features/combat/data/native_death_scopes.h"

#include <cassert>
#include <set>

using Scopes = aoc::world::NativeDeathScopes;

int main() {
    const auto known = [](uint64_t actor) { return actor == 11 || actor == 22 || actor == 33; };

    // A live target can reach zero during its accepted row. Its later
    // same-player share gets another object, beginning StatsDead but actor
    // life still Alive. Forward object destruction is not a LIFO-token API.
    {
        Scopes scopes;
        const auto original = scopes.begin(false, 11);
        const auto share = scopes.begin(true, 11);
        assert(scopes.depth() == 2);
        assert(!scopes.release(original, true, known));
        assert(scopes.depth() == 1 && scopes.outstanding_objects() == 2);
        const auto death = scopes.release(share, true, known);
        assert(death && death->instigator == 11);
        assert(!scopes.active() && scopes.outstanding_objects() == 0);
    }
    // Three duplicate recipient objects expose a separate native check:
    // after A's destructor, A remains the active parent but its component
    // pointer is null. B's chosen cause must NOT overwrite destroyed A.
    {
        Scopes scopes;
        const auto a = scopes.begin(false, 11);
        const auto b = scopes.begin(false, 22);
        const auto c = scopes.begin(true, 33);
        assert(!scopes.release(a, true, known)); // pops C, destroys A
        assert(!scopes.release(b, true, known)); // pops B, cannot merge into A
        const auto death = scopes.release(c, true, known); // pops A
        assert(death && death->instigator == 11);
        assert(!scopes.active() && scopes.outstanding_objects() == 0);
    }
    // A parent currently being destroyed still owns its component during
    // the pop. A previously merged child cause on B can therefore replace
    // A's own cause when release(A) pops B; only afterward is A cleared.
    {
        Scopes scopes;
        const auto a = scopes.begin(false, 11);
        const auto b = scopes.begin(false, 22);
        const auto child = scopes.begin(false, 33);
        assert(!scopes.release(child, true, known)); // merges33 into B
        assert(!scopes.release(a, true, known)); // pops B, merges33 into live A
        const auto death = scopes.release(b, true, known); // pops cleared A
        assert(death && death->instigator == 33);
    }
    // A nested actual hit can supply a different killer. Its valid cause
    // merges into the parent and must not be replaced by the outer Sword.
    {
        Scopes scopes;
        const auto original = scopes.begin(false, 11);
        const auto nested = scopes.begin(false, 22);
        assert(!scopes.release(nested, true, known));
        const auto death = scopes.release(original, true, known);
        assert(death && death->instigator == 22);
    }
    // Last valid child wins, as the native merge's direct assignment does.
    {
        Scopes scopes;
        const auto original = scopes.begin(false, 11);
        const auto first = scopes.begin(false, 22);
        assert(!scopes.release(first, true, known));
        const auto second = scopes.begin(false, 33);
        assert(!scopes.release(second, true, known));
        const auto death = scopes.release(original, true, known);
        assert(death && death->instigator == 33);
    }
    // If the chosen child actor became invalid, the released outer object
    // takes its own known instigator before the final component pop.
    {
        Scopes scopes;
        const auto outer = scopes.begin(false, 11);
        const auto child = scopes.begin(false, 22);
        assert(!scopes.release(child, true, known));
        const auto death = scopes.release(outer, true, [](uint64_t actor) { return actor == 11; });
        assert(death && death->instigator == 11);
    }
    // This API represents an absent/unresolvable cause as0. It must never
    // turn an unknown killer into another hit's outer instigator. Native
    // raw-pointer invalid-original consumption remains a runtime proof gap.
    for (const uint64_t absent_or_invalid : {uint64_t{0}, uint64_t{99}}) {
        Scopes scopes;
        const auto scope = scopes.begin(false, absent_or_invalid);
        const auto death = scopes.release(scope, true, known);
        assert(death && death->instigator == 0);
    }
    // An invalid child cannot overwrite a valid parent's chosen cause.
    {
        Scopes scopes;
        const auto outer = scopes.begin(false, 11);
        const auto child = scopes.begin(false, 99);
        assert(!scopes.release(child, true, known));
        const auto death = scopes.release(outer, true, known);
        assert(death && death->instigator == 11);
    }
    // A target already StatsDead when this hit starts cannot manufacture
    // another transition, even when its actor-life state allowed the row.
    {
        Scopes scopes;
        const auto scope = scopes.begin(true, 11);
        assert(!scopes.release(scope, true, known));
        assert(!scopes.active() && !scopes.outstanding_objects());
    }
    // Health recovery before the final scope ends prevents the transition.
    {
        Scopes scopes;
        const auto scope = scopes.begin(false, 11);
        assert(!scopes.release(scope, false, known));
    }
    // Copies retain IDs/frames, matching WorldState's copy-on-mutate model.
    {
        Scopes original;
        const auto first = original.begin(false, 11);
        const auto second = original.begin(false, 22);
        auto copied = original;
        assert(!copied.release(first, true, known));
        const auto death = copied.release(second, true, known);
        assert(death && death->instigator == 11);
        assert(original.depth() == 2 && original.outstanding_objects() == 2);
    }
}
