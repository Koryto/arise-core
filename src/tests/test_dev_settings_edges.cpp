// Edge cases the existing test misses: the exact inclusive lower edge of a UInt switch's declared range, find_index's exact "not found" sentinel, and flag()'s off-by-default polarity.
//
// Names are spelled out with their full qualified form rather than brought in
// with using-declarations: the global namespace already has a POSIX `uint`
// typedef (sys/types.h) that a `using aoc::config::dev_settings::uint;` at
// file scope would collide with.
// must precede <cassert>, and therefore also the header under test, which
// includes <cassert> itself: <cassert> freezes assert() to a no-op when NDEBUG
// is defined at the point it is first included (Release builds), and once
// included with NDEBUG set its include guard makes a later #undef a no-op.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "config/dev_settings.h"
#include <cassert>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace ds = aoc::config::dev_settings;

// detail::resolve() is the pure parse/validate function (env == nullptr means
// "unset"), and resolved()/flag()/uint()/text()/choice() cache per switch for
// the life of the process -- so wherever the resolved text itself is under
// test it is read through resolve(), which no environment variable can move.
static const ds::Entry& entry_named(std::string_view name) {
    const int idx = ds::detail::find_index(name);
    assert(idx >= 0);
    return ds::entries()[idx];
}

int main() {
    // --- 1. The inclusive lower edge of a UInt switch's declared range ---
    // AOC_GATHERING_FORCE_QUALITY is documented "1-1000; 0 = off"
    // (docs/gathering-wire.md, quoted in its kEntries description) and its row
    // declares min_value 1. The existing test only feeds "0", which
    // resolve()'s default-bypasses-range-check branch accepts regardless of
    // min_value -- so "1", the one value that is in range only while
    // min_value really is 1, is the input that separates them.
    {
        const ds::Entry& e = entry_named("AOC_GATHERING_FORCE_QUALITY");
        assert(e.kind == ds::Kind::UInt);
        assert(e.min_value == 1u);
        assert(e.max_value == 1000u);
        assert(e.default_value == "0");
        // exactly the minimum: in [min_value, max_value] and not the default,
        // so it resolves to itself
        assert(ds::detail::resolve(e, "1") == "1");
        // one below the minimum, but equal to the default, so the
        // default-is-always-accepted branch takes it
        assert(ds::detail::resolve(e, "0") == "0");
        // exactly the maximum is in range; one above it is not, and is not
        // the default either, so it falls back with a warning
        assert(ds::detail::resolve(e, "1000") == "1000");
        assert(ds::detail::resolve(e, "1001") == "0");
        // the same inclusive edge on the other UInt with a nonzero min_value:
        // AOC_GATHERABLE_RESPAWN_SECONDS declares 1-86400 (its description)
        const ds::Entry& r = entry_named("AOC_GATHERABLE_RESPAWN_SECONDS");
        assert(r.kind == ds::Kind::UInt);
        assert(r.min_value == 1u);
        assert(r.max_value == 86400u);
        assert(ds::detail::resolve(r, "1") == "1");
        assert(ds::detail::resolve(r, "86400") == "86400");
        assert(ds::detail::resolve(r, "86401") == "0");
    }

    // --- 2. find_index's "not found" value is exactly -1 ---
    // resolved() only branches on idx < 0, so the sentinel is only observable
    // at the function itself; resolved() throwing std::invalid_argument is
    // identical for -1 and -2 and cannot tell them apart.
    {
        assert(ds::detail::find_index("AOC_NOT_A_REGISTERED_SWITCH") == -1);
        assert(ds::detail::find_index("") == -1);
        assert(ds::detail::find_index("aoc_gathering_force_quality") == -1);  // names are matched whole
        assert(ds::detail::find_index("AOC_GATHERING_FORCE_QUALITY ") == -1);  // no trimming
        assert(ds::detail::find_index("AOC_GATHERING_FORCE_QUALIT") == -1);    // no prefix match
        // the sentinel is negative, so it can never be used as a table index
        assert(ds::detail::find_index("AOC_NOT_A_REGISTERED_SWITCH") < 0);
        // a registered name is never the sentinel
        assert(ds::detail::find_index("AOC_WIRE_JOURNAL") == 0);
        assert(ds::detail::find_index("AOC_GATHERING_FORCE_QUALITY") == 1);
    }

    // --- 3. flag() reads "1" as on and everything else as off ---
    // flag() is name-agnostic -- it compares the resolved text against "1" --
    // so any switch whose effective value is not "1" must read false. The
    // String switches below resolve to the empty string with their variable
    // unset (docs/dev-settings.md: each switch reads its variable once, cached
    // for the life of the process) and are never set to "1" by any call site.
    {
        for (std::string_view name : {"AOC_WIRE_JOURNAL", "AOC_COOLDOWN_PROBE",
                                      "AOC_CERT_OVERRIDE"}) {
            assert(ds::resolved(name) == "");
            assert(ds::flag(name) == false);
            // flag() is exactly resolved(name) == "1", on every name
            assert(ds::flag(name) == (ds::resolved(name) == "1"));
        }
        // a UInt whose default is 0 and a Choice whose default is "a" are not
        // Bool switches, but flag() is defined on any resolved value
        assert(ds::resolved("AOC_GATHERING_FORCE_QUALITY") == "0");
        assert(ds::flag("AOC_GATHERING_FORCE_QUALITY") == false);
        assert(ds::resolved("AOC_FOLIAGE_REOPEN_MODE") == "a");
        assert(ds::flag("AOC_FOLIAGE_REOPEN_MODE") == false);
        // the getters agree with resolved() on the same cached value
        assert(ds::uint("AOC_GATHERING_FORCE_QUALITY") == 0u);
        assert(ds::uint("AOC_GATHERABLE_RESPAWN_SECONDS") == 0u);
        assert(ds::text("AOC_GATHERING_TUNING") == "config/gathering-tuning.json");
        assert(ds::choice("AOC_FOLIAGE_REOPEN_MODE") == "a");
        // and the same polarity holds for a synthetic Bool entry, which
        // resolve() maps to "1" only for exactly "1" and to "0" for every
        // other spelling -- a name not in the table cannot be passed to
        // flag(), so this exercises the comparison through resolved() only.
        const ds::Entry bool_entry{"X", ds::Kind::Bool, "0", "", 0, 0, "d", "a", "[X]"};
        assert(ds::detail::resolve(bool_entry, nullptr) == "0");
        assert(ds::detail::resolve(bool_entry, "1") == "1");
        assert(ds::detail::resolve(bool_entry, "yes") == "0");
        assert(ds::detail::resolve(bool_entry, "0") == "0");
    }

    // --- a whole-word Choice: AOC_WAREHOUSE_CARGO_LEVEL (retail|any) ---
    // Its tokens are words, not letters, and are matched whole: a prefix, a longer word that starts with one, a token with a space around it or
    // two tokens joined are not it, and each falls back to the default `retail` -- the setting that keeps a town's Cargo tab behind retail's gate.
    {
        const ds::Entry& e = entry_named("AOC_WAREHOUSE_CARGO_LEVEL");
        assert(e.kind == ds::Kind::Choice && e.default_value == "retail" && e.choices == "retail|any");
        assert(ds::detail::resolve(e, "any") == "any");
        assert(ds::detail::resolve(e, "Any") == "any");
        assert(ds::detail::resolve(e, "a") == "retail");
        assert(ds::detail::resolve(e, "an") == "retail");
        assert(ds::detail::resolve(e, "anything") == "retail");
        assert(ds::detail::resolve(e, " any") == "retail");
        assert(ds::detail::resolve(e, "any ") == "retail");
        assert(ds::detail::resolve(e, "retail|any") == "retail");
        assert(ds::detail::resolve(e, "r") == "retail");
    }

    // --- cross-check: all() reports the same row and value the getters do ---
    {
        bool saw_force_quality = false;
        for (const auto& effective : ds::all()) {
            if (effective.entry.name == "AOC_GATHERING_FORCE_QUALITY") {
                saw_force_quality = true;
                assert(effective.entry.min_value == 1u);
                assert(effective.entry.max_value == 1000u);
                assert(effective.value == "0");
            }
        }
        assert(saw_force_quality);
    }

    std::cout << "dev_settings edge checks passed\n";
    return 0;
}
