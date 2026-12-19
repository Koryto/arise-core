// Tests for AttributeModifiers flat attribute points accumulation, limits, and zero flooring.
#include "world/attribute_modifiers.h"
#include "world/attributes.h"
#undef NDEBUG
#include <array>
#include <cassert>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

using aoc::world::Attribute;
using aoc::world::AttributeModifiers;
using aoc::world::AttributeSet;

int main() {
    // Source name length validation in set: empty source and names exceeding 128 chars throw, 1 and 128 chars succeed.
    {
        AttributeModifiers mods;
        bool threw = false;
        try {
            mods.set("", Attribute::Strength, 1.0f);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        // Just inside lower limit: 1-character source is valid
        assert((mods.set("a", Attribute::Strength, 1.0f)));

        // Just inside upper limit: 128-character source is valid
        const std::string source_128(128, 'x');
        assert((mods.set(source_128, Attribute::Strength, 1.0f)));

        // Just outside upper limit: 129-character source throws
        const std::string source_129(129, 'x');
        threw = false;
        try {
            mods.set(source_129, Attribute::Strength, 1.0f);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }

    // Source character validation in set: ASCII < 32 and > 126 throw, ASCII 32 (space) and 126 (tilde) succeed.
    {
        AttributeModifiers mods;
        bool threw = false;

        // ASCII 31 (unit separator, control character just below 32) throws
        try {
            mods.set(std::string("item\x1f"), Attribute::Strength, 1.0f);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        // Control characters newline (10) and tab (9) throw
        threw = false;
        try {
            mods.set("item\nslot", Attribute::Strength, 1.0f);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            mods.set("item\tslot", Attribute::Strength, 1.0f);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        // ASCII 32 (space, just inside lower printable limit) does not throw
        assert((mods.set("item slot 1", Attribute::Strength, 1.0f)));

        // ASCII 126 ('~', just inside upper printable limit) does not throw
        assert((mods.set("item~slot", Attribute::Strength, 1.0f)));

        // ASCII 127 (DEL, control character just above 126) throws
        threw = false;
        try {
            mods.set(std::string("item\x7f"), Attribute::Strength, 1.0f);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        // Extended ASCII byte 128 (0x80) throws
        threw = false;
        try {
            mods.set(std::string("item\x80"), Attribute::Strength, 1.0f);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        // Extended ASCII byte 255 (0xff) throws
        threw = false;
        try {
            mods.set(std::string("item\xff"), Attribute::Strength, 1.0f);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }

    // Source validation in remove: invalid sources throw, valid absent sources return false without throwing.
    {
        AttributeModifiers mods;
        bool threw = false;
        try {
            mods.remove("");
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        const std::string source_129(129, 'x');
        threw = false;
        try {
            mods.remove(source_129);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            mods.remove(std::string("bad\x1f"));
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            mods.remove(std::string("bad\x7f"));
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            mods.remove(std::string("bad\x80"));
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        // Valid sources just inside limits do not throw and return false on absent source
        assert((!mods.remove("a")));
        const std::string source_128(128, 'y');
        assert((!mods.remove(source_128)));
        assert((!mods.remove("item slot")));
        assert((!mods.remove("item~slot")));
    }

    // Attribute index bounds in set: indices 0 through 5 are accepted, index 6 and beyond throw.
    {
        AttributeModifiers mods;
        // Edge just inside limit: Attribute::Mentality (index 5) does not throw
        assert((mods.set("src", Attribute::Mentality, 2.0f)));

        // Edge just outside limit: index 6 throws
        bool threw = false;
        try {
            mods.set("src", static_cast<Attribute>(6), 2.0f);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            mods.set("src", static_cast<Attribute>(7), 2.0f);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            mods.set("src", static_cast<Attribute>(-1), 2.0f);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
    }

    // Finite number check in set: NaN and infinities throw, finite values succeed.
    {
        AttributeModifiers mods;
        bool threw = false;
        try {
            mods.set("src", Attribute::Strength, std::numeric_limits<float>::quiet_NaN());
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            mods.set("src", Attribute::Strength, std::numeric_limits<float>::infinity());
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            mods.set("src", Attribute::Strength, -std::numeric_limits<float>::infinity());
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        // Finite whole float does not throw
        assert((mods.set("src", Attribute::Strength, 1.0f)));
    }

    // Whole attribute points requirement in set: non-integers throw, positive, negative, and zero integers succeed.
    {
        AttributeModifiers mods;
        bool threw = false;
        try {
            mods.set("src", Attribute::Strength, 0.5f);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            mods.set("src", Attribute::Strength, -0.5f);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            mods.set("src", Attribute::Strength, 0.1f);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            mods.set("src", Attribute::Strength, 1.0001f);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        threw = false;
        try {
            mods.set("src", Attribute::Strength, -10.001f);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        // Whole points (positive, negative, zero) do not throw
        assert((mods.set("src", Attribute::Strength, 4.0f)));
        assert((mods.set("src", Attribute::Dexterity, -10.0f)));
        assert(!(mods.set("src", Attribute::Constitution, 0.0f)));   // whole, so no throw; already 0 in a source that exists, so nothing changed: false
    }

    // State transitions, return values, and empty() tracking across set and remove operations.
    {
        AttributeModifiers mods;
        assert((mods.empty()));

        // Setting 0 on an absent source returns false and leaves modifiers empty
        assert((!mods.set("helm", Attribute::Strength, 0.0f)));
        assert((mods.empty()));

        // Setting a non-zero value on an absent source returns true and makes modifiers non-empty
        assert((mods.set("helm", Attribute::Strength, 5.0f)));
        assert((!mods.empty()));

        // Setting the identical value on the same source and attribute returns false
        assert((!mods.set("helm", Attribute::Strength, 5.0f)));
        assert((!mods.empty()));

        // Setting an unconfigured attribute to 0 on an existing source returns false
        assert((!mods.set("helm", Attribute::Dexterity, 0.0f)));
        assert((!mods.empty()));

        // Modifying an existing attribute to a different non-zero value returns true
        assert((mods.set("helm", Attribute::Strength, 8.0f)));
        assert((!mods.empty()));

        // Setting a second attribute to non-zero returns true
        assert((mods.set("helm", Attribute::Dexterity, 3.0f)));
        assert((!mods.empty()));

        // Zeroing one attribute while another remains non-zero returns true but does not erase source
        assert((mods.set("helm", Attribute::Strength, 0.0f)));
        assert((!mods.empty()));

        // Zeroing the remaining non-zero attribute erases the source and empties modifiers
        assert((mods.set("helm", Attribute::Dexterity, 0.0f)));
        assert((mods.empty()));

        // Setting 0 on the now-erased source returns false again
        assert((!mods.set("helm", Attribute::Dexterity, 0.0f)));
        assert((mods.empty()));

        // Removing an absent source returns false
        assert((!mods.remove("helm")));

        // Adding a source and removing it returns true and restores empty state
        assert((mods.set("boots", Attribute::Constitution, 2.0f)));
        assert((!mods.empty()));
        assert((mods.remove("boots")));
        assert((mods.empty()));
        assert((!mods.remove("boots")));
    }

    // Clearing across all six attribute indices erases the source only when every attribute reaches zero.
    {
        AttributeModifiers mods;
        assert((mods.set("multi", Attribute::Strength, 1.0f)));
        assert((mods.set("multi", Attribute::Dexterity, 2.0f)));
        assert((mods.set("multi", Attribute::Constitution, 3.0f)));
        assert((mods.set("multi", Attribute::Intelligence, 4.0f)));
        assert((mods.set("multi", Attribute::Wisdom, 5.0f)));
        assert((mods.set("multi", Attribute::Mentality, 6.0f)));
        assert((!mods.empty()));

        // Zeroing indices 0 through 4 keeps source active due to index 5 (Mentality)
        assert((mods.set("multi", Attribute::Strength, 0.0f)));
        assert((!mods.empty()));
        assert((mods.set("multi", Attribute::Dexterity, 0.0f)));
        assert((!mods.empty()));
        assert((mods.set("multi", Attribute::Constitution, 0.0f)));
        assert((!mods.empty()));
        assert((mods.set("multi", Attribute::Intelligence, 0.0f)));
        assert((!mods.empty()));
        assert((mods.set("multi", Attribute::Wisdom, 0.0f)));
        assert((!mods.empty()));

        // Zeroing the final index 5 erases the source
        assert((mods.set("multi", Attribute::Mentality, 0.0f)));
        assert((mods.empty()));
    }

    // Multiple sources coexisting and erasing independently without interfering with each other.
    {
        AttributeModifiers mods;
        assert((mods.set("source_1", Attribute::Strength, 10.0f)));
        assert((mods.set("source_2", Attribute::Strength, 20.0f)));
        assert((!mods.empty()));

        // Zeroing source_1 erases source_1, but source_2 keeps modifiers non-empty
        assert((mods.set("source_1", Attribute::Strength, 0.0f)));
        assert((!mods.empty()));

        // Removing source_2 empties the modifiers
        assert((mods.remove("source_2")));
        assert((mods.empty()));
    }

    // Applying empty modifiers returns base attributes unchanged and leaves the base object unmodified.
    {
        const AttributeSet base(std::array<float, 6>{10.0f, 15.0f, 20.0f, 25.0f, 30.0f, 35.0f});
        const AttributeModifiers mods;
        assert((mods.empty()));

        const AttributeSet applied = mods.apply(base);
        assert((applied.get(Attribute::Strength) == 10.0f));
        assert((applied.get(Attribute::Dexterity) == 15.0f));
        assert((applied.get(Attribute::Constitution) == 20.0f));
        assert((applied.get(Attribute::Intelligence) == 25.0f));
        assert((applied.get(Attribute::Wisdom) == 30.0f));
        assert((applied.get(Attribute::Mentality) == 35.0f));

        // Base argument remains completely unmodified
        assert((base.get(Attribute::Strength) == 10.0f));
        assert((base.get(Attribute::Dexterity) == 15.0f));
        assert((base.get(Attribute::Constitution) == 20.0f));
        assert((base.get(Attribute::Intelligence) == 25.0f));
        assert((base.get(Attribute::Wisdom) == 30.0f));
        assert((base.get(Attribute::Mentality) == 35.0f));
    }

    // Applying a modifier to one attribute leaves all other five attributes unchanged.
    {
        const AttributeSet base(std::array<float, 6>{10.0f, 20.0f, 30.0f, 40.0f, 50.0f, 60.0f});
        AttributeModifiers mods;
        assert((mods.set("belt", Attribute::Constitution, 7.0f)));

        const AttributeSet applied = mods.apply(base);
        assert((applied.get(Attribute::Strength) == 10.0f));
        assert((applied.get(Attribute::Dexterity) == 20.0f));
        assert((applied.get(Attribute::Constitution) == 37.0f));
        assert((applied.get(Attribute::Intelligence) == 40.0f));
        assert((applied.get(Attribute::Wisdom) == 50.0f));
        assert((applied.get(Attribute::Mentality) == 60.0f));
    }

    // Multiple sources accumulate additively across all six attributes.
    {
        const AttributeSet base(std::array<float, 6>{10.0f, 10.0f, 10.0f, 10.0f, 10.0f, 10.0f});
        AttributeModifiers mods;
        // Source 1: positive additions
        assert((mods.set("helm", Attribute::Strength, 2.0f)));
        assert((mods.set("helm", Attribute::Dexterity, 3.0f)));
        assert((mods.set("helm", Attribute::Constitution, 4.0f)));
        assert((mods.set("helm", Attribute::Intelligence, 5.0f)));
        assert((mods.set("helm", Attribute::Wisdom, 6.0f)));
        assert((mods.set("helm", Attribute::Mentality, 7.0f)));

        // Source 2: mixed additions and subtractions
        assert((mods.set("ring", Attribute::Strength, 5.0f)));
        assert((mods.set("ring", Attribute::Dexterity, -2.0f)));
        assert((mods.set("ring", Attribute::Constitution, 1.0f)));
        assert((mods.set("ring", Attribute::Wisdom, -3.0f)));
        assert((mods.set("ring", Attribute::Mentality, 4.0f)));

        const AttributeSet applied = mods.apply(base);
        // Strength: 10 + 2 + 5 = 17
        assert((applied.get(Attribute::Strength) == 17.0f));
        // Dexterity: 10 + 3 - 2 = 11
        assert((applied.get(Attribute::Dexterity) == 11.0f));
        // Constitution: 10 + 4 + 1 = 15
        assert((applied.get(Attribute::Constitution) == 15.0f));
        // Intelligence: 10 + 5 + 0 = 15 (untouched by ring)
        assert((applied.get(Attribute::Intelligence) == 15.0f));
        // Wisdom: 10 + 6 - 3 = 13
        assert((applied.get(Attribute::Wisdom) == 13.0f));
        // Mentality: 10 + 7 + 4 = 21
        assert((applied.get(Attribute::Mentality) == 21.0f));
    }

    // Insertion order does not matter: sources inserted in different orders yield identical attribute values.
    {
        const AttributeSet base(std::array<float, 6>{12.0f, 14.0f, 16.0f, 18.0f, 20.0f, 22.0f});
        AttributeModifiers order_a;
        assert((order_a.set("alpha", Attribute::Strength, 3.0f)));
        assert((order_a.set("alpha", Attribute::Wisdom, 7.0f)));
        assert((order_a.set("beta", Attribute::Strength, 5.0f)));
        assert((order_a.set("beta", Attribute::Wisdom, -2.0f)));
        assert((order_a.set("gamma", Attribute::Dexterity, 4.0f)));

        AttributeModifiers order_b;
        assert((order_b.set("gamma", Attribute::Dexterity, 4.0f)));
        assert((order_b.set("beta", Attribute::Wisdom, -2.0f)));
        assert((order_b.set("alpha", Attribute::Wisdom, 7.0f)));
        assert((order_b.set("beta", Attribute::Strength, 5.0f)));
        assert((order_b.set("alpha", Attribute::Strength, 3.0f)));

        const AttributeSet res_a = order_a.apply(base);
        const AttributeSet res_b = order_b.apply(base);

        // Hand-calculated expected values:
        // Strength: 12 + 3 + 5 = 20
        assert((res_a.get(Attribute::Strength) == 20.0f));
        assert((res_b.get(Attribute::Strength) == 20.0f));
        // Dexterity: 14 + 4 = 18
        assert((res_a.get(Attribute::Dexterity) == 18.0f));
        assert((res_b.get(Attribute::Dexterity) == 18.0f));
        // Constitution: 16 (untouched)
        assert((res_a.get(Attribute::Constitution) == 16.0f));
        assert((res_b.get(Attribute::Constitution) == 16.0f));
        // Intelligence: 18 (untouched)
        assert((res_a.get(Attribute::Intelligence) == 18.0f));
        assert((res_b.get(Attribute::Intelligence) == 18.0f));
        // Wisdom: 20 + 7 - 2 = 25
        assert((res_a.get(Attribute::Wisdom) == 25.0f));
        assert((res_b.get(Attribute::Wisdom) == 25.0f));
        // Mentality: 22 (untouched)
        assert((res_a.get(Attribute::Mentality) == 22.0f));
        assert((res_b.get(Attribute::Mentality) == 22.0f));
    }

    // Comment citation (src/world/attribute_modifiers.h:8-13): StatTesting_Torso carries -10 on all six, total below zero is floored at zero.
    {
        const AttributeSet base(std::array<float, 6>{5.0f, 10.0f, 15.0f, 0.0f, 8.0f, 12.0f});
        AttributeModifiers mods;
        assert((mods.set("StatTesting_Torso", Attribute::Strength, -10.0f)));
        assert((mods.set("StatTesting_Torso", Attribute::Dexterity, -10.0f)));
        assert((mods.set("StatTesting_Torso", Attribute::Constitution, -10.0f)));
        assert((mods.set("StatTesting_Torso", Attribute::Intelligence, -10.0f)));
        assert((mods.set("StatTesting_Torso", Attribute::Wisdom, -10.0f)));
        assert((mods.set("StatTesting_Torso", Attribute::Mentality, -10.0f)));

        const AttributeSet applied = mods.apply(base);
        // Strength: 5 - 10 = -5 floored to 0
        assert((applied.get(Attribute::Strength) == 0.0f));
        // Dexterity: 10 - 10 = 0
        assert((applied.get(Attribute::Dexterity) == 0.0f));
        // Constitution: 15 - 10 = 5 (above zero)
        assert((applied.get(Attribute::Constitution) == 5.0f));
        // Intelligence: 0 - 10 = -10 floored to 0
        assert((applied.get(Attribute::Intelligence) == 0.0f));
        // Wisdom: 8 - 10 = -2 floored to 0
        assert((applied.get(Attribute::Wisdom) == 0.0f));
        // Mentality: 12 - 10 = 2 (above zero)
        assert((applied.get(Attribute::Mentality) == 2.0f));
    }

    // Total overflow check in apply: totals exceeding max float throw, totals within float range succeed.
    {
        AttributeModifiers mods;
        assert((mods.set("overflow_source", Attribute::Strength, 1.0e38f)));

        // Just outside limit: 3.0e38 + 1.0e38 = 4.0e38 > max float (~3.4028235e38) throws
        const AttributeSet base_overflow(std::array<float, 6>{3.0e38f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f});
        bool threw = false;
        try {
            mods.apply(base_overflow);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);

        // Just inside limit: 2.0e38 + 1.0e38 = 3.0e38 < max float succeeds
        const AttributeSet base_safe(std::array<float, 6>{2.0e38f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f});
        const AttributeSet safe_out = mods.apply(base_safe);
        assert((safe_out.get(Attribute::Strength) == static_cast<float>(double(2.0e38f) + double(1.0e38f))));
    }

    // Constness and idempotence: calling apply on a const instance repeatedly produces identical results without altering state.
    {
        AttributeModifiers mods;
        assert((mods.set("cloak", Attribute::Wisdom, 5.0f)));
        const AttributeModifiers& const_mods = mods;
        const AttributeSet base(std::array<float, 6>{10.0f, 10.0f, 10.0f, 10.0f, 10.0f, 10.0f});

        const AttributeSet run1 = const_mods.apply(base);
        const AttributeSet run2 = const_mods.apply(base);
        assert((run1.get(Attribute::Wisdom) == 15.0f));
        assert((run2.get(Attribute::Wisdom) == 15.0f));
        assert((!const_mods.empty()));
    }

    std::cout << "attribute modifiers: all checks passed\n";
    return 0;
}
