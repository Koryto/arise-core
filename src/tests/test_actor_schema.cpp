// Hand-traces find_by_name's (component_index, property_index) pairs and validate()'s exact violation text: a schema is pure data, so every index and every message is derivable from the source alone.
#include "protocol/schema/actor_schema.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>
#include <utility>

using aoc::protocol::schema::ActorSchema;
using aoc::protocol::schema::ActorType;
using aoc::protocol::schema::ComponentSchema;
using aoc::protocol::schema::PropEncodingHints;
using aoc::protocol::schema::PropertySchema;
using aoc::protocol::schema::PropType;

namespace {

// A property with only the two fields the searches key on; everything else
// keeps its in-class default.
PropertySchema prop(uint32_t handle, const char* name) {
    PropertySchema p;
    p.handle = handle;
    p.name = name;
    return p;
}

ComponentSchema comp(const char* class_name) {
    ComponentSchema c;
    c.class_name = class_name;
    return c;
}

size_t newlines(const std::string& s) {
    size_t n = 0;
    for (const char ch : s) if (ch == '\n') ++n;
    return n;
}

// The fixture both search tests share.  Declaration order is the order
// find_by_name walks, so the indices below are the loop counters themselves.
ActorSchema build_fixture() {
    ActorSchema s;
    s.type = ActorType::Pawn;
    s.class_name = "AocPawn";

    // root: index 0 "Alpha", 1 "Beta", 2 "Shared" (shadows CompOne's "Shared")
    s.root_properties.push_back(prop(1, "Alpha"));
    s.root_properties.push_back(prop(2, "Beta"));
    s.root_properties.push_back(prop(3, "Shared"));

    // component 0 is empty — the inner loop must run zero times and the
    // outer loop must keep going
    s.components.push_back(comp("CompZero"));

    // component 1: "Delta" at 0, "Shared" at 1
    ComponentSchema one = comp("CompOne");
    one.class_path = "/Script/GameSystemsPlugin.CharacterAppearanceComponent";
    one.class_netguid = 0x0123456789abcdefull;
    one.properties.push_back(prop(4, "Delta"));
    one.properties.push_back(prop(5, "Shared"));
    s.components.push_back(std::move(one));

    // component 2: "Foxtrot" at 0
    ComponentSchema two = comp("CompTwo");
    two.default_blueprint_path = "/Game/BP/CompTwo";
    two.properties.push_back(prop(6, "Foxtrot"));
    two.properties.push_back(prop(7, "Tail"));
    s.components.push_back(std::move(two));

    return s;
}

} // namespace

int main() {
    // ── Defaults: every field the rest of the module reads must start where
    // the header says, on a default-constructed value of each type.
    {
        const PropertySchema p;
        assert(p.handle == 0u);
        assert(p.name.empty());
        assert(p.type == PropType::UInt32);   // header default
        assert(p.hints.fvector_scale == 100.0f);   // "UE5 FVector_NetQuantize default"
        assert(p.hints.fvector_bits == 20);        // "bits per component"
        assert(p.hints.fstring_max_chars == 512);
        assert(p.hints.serialize_int_max == 0u);
        assert(p.is_rep_notify == false);
        assert(p.is_server_only == false);

        const ComponentSchema c;
        assert(c.class_name.empty());
        assert(c.default_blueprint_path.empty());
        assert(c.class_path.empty());
        assert(c.class_netguid == 0ull);
        assert(c.properties.empty());

        const ActorSchema s;
        assert(s.type == ActorType::StaticWorld);
        assert(s.class_name.empty());
        assert(s.default_blueprint_path.empty());
        assert(s.archetype_netguid == 0ull);
        assert(s.level_netguid == 0ull);
        assert(s.root_properties.empty());
        assert(s.components.empty());

        const ActorSchema::PropLocation loc;
        assert(loc.component_index == -1);   // -1 = root
        assert(loc.property_index == -1);    // -1 = not found
        assert(loc.prop == nullptr);
    }

    // ── Enumerator ordinals: COUNT is the next value after GameState, and the
    // PropType list runs Bool(1 bit) .. CustomDelta with no gaps.
    {
        assert(static_cast<int>(ActorType::PlayerController) == 0);
        assert(static_cast<int>(ActorType::Pawn) == 1);
        assert(static_cast<int>(ActorType::PlayerState) == 2);
        assert(static_cast<int>(ActorType::NPC) == 3);
        assert(static_cast<int>(ActorType::Interactable) == 4);
        assert(static_cast<int>(ActorType::StaticWorld) == 5);
        assert(static_cast<int>(ActorType::GameState) == 6);
        assert(static_cast<int>(ActorType::COUNT) == 7);

        int next = 0;
        for (const PropType t : {PropType::Bool, PropType::UInt8, PropType::UInt16,
                                 PropType::UInt32, PropType::UInt64, PropType::Int8,
                                 PropType::Int16, PropType::Int32, PropType::Int64,
                                 PropType::Float, PropType::Double, PropType::FString,
                                 PropType::FName, PropType::FVector, PropType::FRotator,
                                 PropType::FQuat, PropType::NetGUID, PropType::ByteArray,
                                 PropType::CustomDelta}) {
            assert(static_cast<int>(t) == next);
            ++next;
        }
        assert(next == 19);   // Bool + 18 more
    }

    // ── Aggregate field order pins the layout the emitters read by name.
    {
        const PropEncodingHints h{1.5f, 4, 7, 9u};
        assert(h.fvector_scale == 1.5f);
        assert(h.fvector_bits == 4);
        assert(h.fstring_max_chars == 7);
        assert(h.serialize_int_max == 9u);

        const ComponentSchema c{"Cls", "/Game/BP", "/Script/Mod.C", 42ull};
        assert(c.class_name == "Cls");
        assert(c.default_blueprint_path == "/Game/BP");
        assert(c.class_path == "/Script/Mod.C");
        assert(c.class_netguid == 42ull);
    }

    // ── find_by_name: root first, then components in declaration order; the
    // returned prop points at the matched element itself.
    {
        const ActorSchema s = build_fixture();

        const auto alpha = s.find_by_name("Alpha");
        assert(alpha.component_index == -1);          // root marker
        assert(alpha.property_index == 0);            // root_properties[0]
        assert(alpha.prop == &s.root_properties[0]);
        assert(alpha.prop->handle == 1u);
        assert(alpha.prop->name == "Alpha");

        const auto beta = s.find_by_name("Beta");
        assert(beta.component_index == -1);
        assert(beta.property_index == 1);
        assert(beta.prop == &s.root_properties[1]);
        assert(beta.prop->type == PropType::UInt32);  // untouched default

        // A root property wins over a same-named component property: the root
        // loop returns before components are ever reached.
        const auto shared = s.find_by_name("Shared");
        assert(shared.component_index == -1);
        assert(shared.property_index == 2);
        assert(shared.prop == &s.root_properties[2]);
        assert(shared.prop->handle == 3u);

        // Empty component 0 is skipped, not mistaken for the end of the search.
        const auto delta = s.find_by_name("Delta");
        assert(delta.component_index == 1);
        assert(delta.property_index == 0);
        assert(delta.prop == &s.components[1].properties[0]);
        assert(delta.prop->handle == 4u);

        // Not reachable, because the root already answered "Shared".
        const auto one_shared = s.find_by_name("Shared");
        assert(one_shared.component_index != 1);

        const auto fox = s.find_by_name("Foxtrot");
        assert(fox.component_index == 2);             // last component, not 1
        assert(fox.property_index == 0);
        assert(fox.prop == &s.components[2].properties[0]);

        const auto tail = s.find_by_name("Tail");
        assert(tail.component_index == 2);
        assert(tail.property_index == 1);             // second slot in component 2
        assert(tail.prop == &s.components[2].properties[1]);

        // Miss: both indices are the not-found -1, never a stale hit.
        const auto missing = s.find_by_name("missing");
        assert(missing.component_index == -1);
        assert(missing.property_index == -1);
        assert(missing.prop == nullptr);

        // Nothing in the fixture is named "".
        const auto blank = s.find_by_name("");
        assert(blank.component_index == -1);
        assert(blank.property_index == -1);
        assert(blank.prop == nullptr);

        // Case-sensitive equality, not a prefix or substring match.
        assert(s.find_by_name("Alph").prop == nullptr);
        assert(s.find_by_name("alpha").prop == nullptr);
        assert(s.find_by_name("Alphaa").prop == nullptr);

        // The search is const and does not disturb the schema.
        assert(s.root_properties.size() == 3u);
        assert(s.components.size() == 3u);
        assert(s.components[0].properties.empty());
        assert(s.components[1].properties.size() == 2u);
        assert(s.components[2].properties.size() == 2u);
    }

    // ── find_by_name edges: an empty name IS a name, the first duplicate in a
    // single container wins, and an empty schema misses everything.
    {
        ActorSchema dup;
        dup.class_name = "Dup";
        dup.root_properties.push_back(prop(1, "Twice"));
        dup.root_properties.push_back(prop(2, "Twice"));
        ComponentSchema c = comp("Inner");
        c.properties.push_back(prop(3, "Twice"));     // shadowed by both above
        dup.components.push_back(std::move(c));
        const auto first = dup.find_by_name("Twice");
        assert(first.component_index == -1);
        assert(first.property_index == 0);            // first occurrence, not 1
        assert(first.prop->handle == 1u);

        ActorSchema blank_names;
        blank_names.class_name = "Blanks";
        blank_names.root_properties.push_back(prop(1, ""));
        blank_names.root_properties.push_back(prop(2, "x"));
        ComponentSchema bc = comp("BlanksComp");
        bc.properties.push_back(prop(3, ""));
        blank_names.components.push_back(std::move(bc));
        const auto empty_name = blank_names.find_by_name("");
        assert(empty_name.component_index == -1);     // root wins over component 0
        assert(empty_name.property_index == 0);
        assert(empty_name.prop->name.empty());
        assert(empty_name.prop->handle == 1u);

        const ActorSchema nothing;
        const auto none = nothing.find_by_name("Alpha");
        assert(none.component_index == -1);
        assert(none.property_index == -1);
        assert(none.prop == nullptr);

        // A name that differs only in the last character still misses.
        assert(blank_names.find_by_name(" ").prop == nullptr);
    }

    // ── validate(): the exact text of each violation, and the fact that a
    // clean schema produces an empty string.
    {
        ActorSchema clean;
        clean.class_name = "AocPawn";
        clean.root_properties.push_back(prop(1, "A"));
        clean.root_properties.push_back(prop(2, "B"));
        clean.root_properties.push_back(prop(3, "C"));
        ComponentSchema c0 = comp("Zero");            // no properties at all
        clean.components.push_back(std::move(c0));
        ComponentSchema c1 = comp("Stats");
        c1.properties.push_back(prop(7, "Hp"));
        c1.properties.push_back(prop(8, "MaxHp"));
        clean.components.push_back(std::move(c1));
        // Same handle in the root and in a component is NOT a collision: the
        // two handle sets are per-container.
        // Handle reuse ACROSS components is legal too.
        ComponentSchema c2 = comp("Stats2");
        c2.properties.push_back(prop(7, "Mana"));
        clean.components.push_back(std::move(c2));

        const std::string ok = clean.validate();
        assert(ok.empty());
        assert(ok == "");
        assert(newlines(ok) == 0u);

        // Handle 0 is reserved for the terminator — one message, no collision
        // (it is the first insert into a fresh set).
        ActorSchema zero;
        zero.class_name = "Zero";
        zero.root_properties.push_back(prop(0, "BadZero"));
        assert(zero.validate() ==
               "root property 'BadZero' has handle=0 (reserved for terminator)\n");

        // A duplicate non-zero handle in the root: only the SECOND insert
        // fails, so exactly one line, naming the later property.
        ActorSchema dup_handle;
        dup_handle.class_name = "Dup";
        dup_handle.root_properties.push_back(prop(7, "Alpha"));
        dup_handle.root_properties.push_back(prop(8, "Beta"));
        dup_handle.root_properties.push_back(prop(7, "Gamma"));
        assert(dup_handle.validate() == "root property 'Gamma' handle 7 collides\n");

        // A duplicate handle=0 trips both checks: the two `if`s are not
        // `else if`, so the message carries both lines, in that order.
        ActorSchema two_zeros;
        two_zeros.class_name = "TwoZeros";
        two_zeros.root_properties.push_back(prop(0, "First"));
        two_zeros.root_properties.push_back(prop(0, "Second"));
        assert(two_zeros.validate() ==
               "root property 'First' has handle=0 (reserved for terminator)\n"
               "root property 'Second' has handle=0 (reserved for terminator)\n"
               "root property 'Second' handle 0 collides\n");
        assert(newlines(two_zeros.validate()) == 3u);

        // Component messages carry the owning component's class name.
        ActorSchema comp_zero;
        comp_zero.class_name = "CompZero";
        ComponentSchema cz = comp("StatsComponent");
        cz.properties.push_back(prop(11, "CurrentHealth"));
        cz.properties.push_back(prop(0, "Missing"));
        comp_zero.components.push_back(std::move(cz));
        assert(comp_zero.validate() ==
               "component 'StatsComponent' property 'Missing' has handle=0 "
               "(reserved for terminator)\n");

        ActorSchema comp_dup;
        comp_dup.class_name = "CompDup";
        ComponentSchema cd = comp("AbilityComponent");
        cd.properties.push_back(prop(42, "ActiveAbilities"));
        cd.properties.push_back(prop(42, "Passives"));
        comp_dup.components.push_back(std::move(cd));
        assert(comp_dup.validate() ==
               "component 'AbilityComponent' property 'Passives' handle 42 collides\n");

        // Handles are per component: the same handle in two components and in
        // the root is clean.
        ActorSchema shared;
        shared.class_name = "Shared";
        shared.root_properties.push_back(prop(9, "RootProp"));
        for (const char* cn : {"A", "B"}) {
            ComponentSchema s2 = comp(cn);
            s2.properties.push_back(prop(9, "Local"));
            s2.properties.push_back(prop(0, "AlsoLocal"));
            shared.components.push_back(std::move(s2));
        }
        const std::string shared_err = shared.validate();
        assert(shared_err ==
               "component 'A' property 'AlsoLocal' has handle=0 (reserved for terminator)\n"
               "component 'B' property 'AlsoLocal' has handle=0 (reserved for terminator)\n");

        // class_name empty is the last check and the only non-handle one; a
        // component with an empty class_name is never reported at all.
        ActorSchema no_class;
        no_class.root_properties.push_back(prop(1, "Only"));
        ComponentSchema nameless = comp("");
        nameless.properties.push_back(prop(1, "P"));
        no_class.components.push_back(std::move(nameless));
        assert(no_class.validate() == "class_name is empty\n");

        // Ordering: root collisions first, then components in declaration
        // order, then the class_name line last.
        ActorSchema all;
        all.root_properties.push_back(prop(0, "RootZero"));
        all.root_properties.push_back(prop(4, "DupA"));
        all.root_properties.push_back(prop(4, "DupB"));
        ComponentSchema s0 = comp("Stats");
        s0.properties.push_back(prop(9, "Hp"));
        s0.properties.push_back(prop(9, "MaxHp"));
        all.components.push_back(std::move(s0));
        ComponentSchema s1 = comp("");
        s1.properties.push_back(prop(0, "ZeroInComp"));
        all.components.push_back(std::move(s1));

        const std::string all_err = all.validate();
        assert(all_err ==
               "root property 'RootZero' has handle=0 (reserved for terminator)\n"
               "root property 'DupB' handle 4 collides\n"
               "component 'Stats' property 'MaxHp' handle 9 collides\n"
               "component '' property 'ZeroInComp' has handle=0 (reserved for terminator)\n"
               "class_name is empty\n");
        assert(newlines(all_err) == 5u);
        assert(all_err.find("class_name is empty\n") == all_err.size() - 20u);

        // Check 3 is a documented no-op: duplicate NAMES with distinct handles
        // are allowed, cross-container and within one container alike.
        ActorSchema dup_names;
        dup_names.class_name = "DupNames";
        dup_names.root_properties.push_back(prop(1, "Hp"));
        ComponentSchema dn = comp("Stats");
        dn.properties.push_back(prop(2, "Hp"));      // different container
        dn.properties.push_back(prop(3, "Hp"));      // same container
        dup_names.components.push_back(std::move(dn));
        dup_names.root_properties.push_back(prop(4, "Hp"));
        assert(dup_names.validate().empty());
    }

    // ── Round trip: the fixture is valid, and every property find_by_name
    // reports is a real element with the handle that element carries.
    {
        const ActorSchema s = build_fixture();
        const std::string names[] = {"Alpha", "Beta", "Shared", "Delta", "Foxtrot", "Tail"};
        const uint32_t handles[] = {1u, 2u, 3u, 4u, 6u, 7u};
        size_t found = 0;
        for (size_t i = 0; i < 6; ++i) {
            const auto loc = s.find_by_name(names[i]);
            assert(loc.prop != nullptr);
            assert(loc.prop->handle == handles[i]);
            assert(loc.prop->name == names[i]);
            if (loc.component_index == -1) {
                assert(&s.root_properties[static_cast<size_t>(loc.property_index)] == loc.prop);
            } else {
                assert(&s.components[static_cast<size_t>(loc.component_index)]
                            .properties[static_cast<size_t>(loc.property_index)] == loc.prop);
            }
            ++found;
        }
        assert(found == 6u);
        // Fixture handles are 1..7 across root + components, unique, so it passes.
        assert(s.validate().empty());
    }

    std::cout << "actor_schema: find_by_name walks root before components; "
                 "validate() flags handle=0, per-container collisions and empty class_name\n";
    return 0;
}
