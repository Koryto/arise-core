// SimulationActor pins: defaults, the property forwarders to the runtime, and copy and move.
#include "world/simulation/simulation_actor.h"
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <utility>
#include <vector>
#undef NDEBUG
#include <cassert>

using aoc::protocol::schema::ActorType;
using aoc::protocol::schema::PropType;
using aoc::protocol::emit::SchemaValue;
using aoc::world::simulation::SimulationActor;

int main() {
    // ── 1. Defaults of a fresh SimulationActor ──
    // Default-constructed actor has zeroed identity, static world type, empty ownership, and zero timestamps.
    {
        SimulationActor actor;
        assert(actor.netguid == 0ULL);
        assert(actor.type == ActorType::StaticWorld);
        assert(actor.owner_client_key.empty());
        assert(actor.owner_client_key == "");
        assert(actor.spawned_at_ms == 0ULL);
        assert(actor.last_modified_ms == 0ULL);
        assert(actor.last_damage_source_netguid == 0ULL);
        assert(actor.tick_counter == 0U);

        // Embedded ActorRuntime inside fresh SimulationActor is default-initialized.
        assert(actor.runtime.netguid == 0ULL);
        assert(actor.runtime.type == ActorType::StaticWorld);
        assert(actor.runtime.root_values.empty());
        assert(actor.runtime.component_values.empty());
        assert(actor.runtime.actor_netguid == 0ULL);
        assert(actor.runtime.actor_server_id == 0U);
        assert(actor.runtime.actor_randomizer == 0U);
        assert(actor.runtime.archetype_netguid == 0ULL);
        assert(actor.runtime.archetype_server_id == 0U);
        assert(actor.runtime.archetype_randomizer == 0U);
        assert(actor.runtime.level_netguid == 0ULL);
        assert(actor.runtime.level_server_id == 0U);
        assert(actor.runtime.level_randomizer == 0U);
        assert(actor.runtime.spawn_location.x == 0.0f);
        assert(actor.runtime.spawn_location.y == 0.0f);
        assert(actor.runtime.spawn_location.z == 0.0f);
        assert(actor.runtime.spawn_rotation.pitch == 0);
        assert(actor.runtime.spawn_rotation.yaw == 0);
        assert(actor.runtime.spawn_rotation.roll == 0);
        assert(!actor.runtime.serialize_location);
        assert(!actor.runtime.serialize_rotation);
        assert(!actor.runtime.serialize_scale);
        assert(!actor.runtime.serialize_velocity);
        assert(!actor.runtime.quantize_location);
        assert(actor.runtime.location_scaled_x == 0);
        assert(actor.runtime.location_scaled_y == 0);
        assert(actor.runtime.location_scaled_z == 0);
        assert(actor.runtime.location_max_bits == 24);

        // Accessors on an empty actor return nullptr for both present and absent queries.
        assert(actor.get_root(0U) == nullptr);
        assert(actor.get_root(1U) == nullptr);
        assert(actor.get_root(13U) == nullptr);
        assert(actor.get_root(std::numeric_limits<uint32_t>::max()) == nullptr);
        assert(actor.get_component(0, 0U) == nullptr);
        assert(actor.get_component(1, 1U) == nullptr);
        assert(actor.get_component(2, 5U) == nullptr);
        assert(actor.get_component(std::numeric_limits<int>::max(), std::numeric_limits<uint32_t>::max()) == nullptr);
    }

    // ── 2. Root property forwarders: set_root and get_root ──
    // Storing root properties populates runtime.root_values and retrieves exact variant values.
    {
        SimulationActor actor;

        // Ordinary root property: handle 13 (CharacterArchetype), uint32 value 17748.
        actor.set_root(13U, SchemaValue::make_u32(17748U));
        const auto* r13 = actor.get_root(13U);
        assert(r13 != nullptr);
        assert(r13->type == PropType::UInt32);
        assert(r13->u == 17748ULL);
        assert(actor.runtime.root_values.size() == 1ULL);
        assert(actor.runtime.root_values.count(13U) == 1ULL);

        // Absent handle returns nullptr while present handle remains valid.
        assert(actor.get_root(12U) == nullptr);
        assert(actor.get_root(14U) == nullptr);
        assert(actor.get_root(0U) == nullptr);

        // Second root property: handle 3 (bIsGM), boolean false.
        actor.set_root(3U, SchemaValue::make_bool(false));
        const auto* r3 = actor.get_root(3U);
        assert(r3 != nullptr);
        assert(r3->type == PropType::Bool);
        assert(r3->b == false);
        assert(actor.runtime.root_values.size() == 2ULL);
        assert(actor.runtime.root_values.count(3U) == 1ULL);

        // Overwrite existing handle in-place: bIsGM false -> true.
        actor.set_root(3U, SchemaValue::make_bool(true));
        r3 = actor.get_root(3U);
        assert(r3 != nullptr);
        assert(r3->type == PropType::Bool);
        assert(r3->b == true);
        assert(actor.runtime.root_values.size() == 2ULL);
        assert(actor.get_root(13U)->u == 17748ULL);

        // Boundary root handles: handle 0 (min) and handle UINT32_MAX (max).
        actor.set_root(0U, SchemaValue::make_u64(0ULL));
        const auto* r0 = actor.get_root(0U);
        assert(r0 != nullptr);
        assert(r0->type == PropType::UInt64);
        assert(r0->u == 0ULL);

        const uint32_t kMaxHandle = std::numeric_limits<uint32_t>::max();
        actor.set_root(kMaxHandle, SchemaValue::make_u64(std::numeric_limits<uint64_t>::max()));
        const auto* rMax = actor.get_root(kMaxHandle);
        assert(rMax != nullptr);
        assert(rMax->type == PropType::UInt64);
        assert(rMax->u == std::numeric_limits<uint64_t>::max());
        assert(actor.get_root(kMaxHandle - 1U) == nullptr);
        assert(actor.runtime.root_values.size() == 4ULL);

        // Const member function access verification.
        const SimulationActor& const_actor = actor;
        const auto* const_r13 = const_actor.get_root(13U);
        assert(const_r13 != nullptr);
        assert(const_r13->u == 17748ULL);
        assert(const_actor.get_root(999U) == nullptr);
    }

    // ── 3. Component property forwarders: set_component and get_component ──
    // Storing component properties computes composite key (component_index << 32 | handle).
    {
        SimulationActor actor;

        // Ordinary component property: component 2, handle 1 (CharacterName), FString.
        actor.set_component(2, 1U, SchemaValue::make_fstring("Hatemost"));
        const auto* c2_1 = actor.get_component(2, 1U);
        assert(c2_1 != nullptr);
        assert(c2_1->type == PropType::FString);
        assert(c2_1->str == "Hatemost");

        // Verify mathematical key construction in runtime.component_values: (comp << 32) | handle.
        const uint64_t expected_key_2_1 = (static_cast<uint64_t>(2) << 32) | 1ULL;
        assert(actor.runtime.component_values.size() == 1ULL);
        assert(actor.runtime.component_values.count(expected_key_2_1) == 1ULL);
        assert(actor.runtime.component_values.at(expected_key_2_1).str == "Hatemost");

        // Absent lookups: wrong handle, wrong component, swapped arguments.
        assert(actor.get_component(2, 2U) == nullptr);
        assert(actor.get_component(1, 1U) == nullptr);
        assert(actor.get_component(3, 1U) == nullptr);
        assert(actor.get_component(0, 1U) == nullptr);
        assert(actor.get_component(1, 2U) == nullptr);

        // Component 0 with handle 0: key must be 0ULL.
        actor.set_component(0, 0U, SchemaValue::make_i32(-42));
        const auto* c0_0 = actor.get_component(0, 0U);
        assert(c0_0 != nullptr);
        assert(c0_0->type == PropType::Int32);
        assert(c0_0->i == -42);
        assert(actor.runtime.component_values.count(0ULL) == 1ULL);
        assert(actor.runtime.component_values.size() == 2ULL);

        // Isolation: component (0, 0) does not collide with or create root handle 0.
        assert(actor.get_root(0U) == nullptr);
        actor.set_root(0U, SchemaValue::make_u32(999U));
        assert(actor.get_root(0U)->u == 999ULL);
        assert(actor.get_component(0, 0U)->i == -42);

        // Overwrite component property in-place: rename Hatemost -> Hatemost_V2.
        actor.set_component(2, 1U, SchemaValue::make_fstring("Hatemost_V2"));
        c2_1 = actor.get_component(2, 1U);
        assert(c2_1 != nullptr);
        assert(c2_1->str == "Hatemost_V2");
        assert(actor.runtime.component_values.size() == 2ULL);
        assert(actor.runtime.component_values.at(expected_key_2_1).str == "Hatemost_V2");

        // Boundary component indices and handles: INT_MAX component with UINT32_MAX handle.
        const int kMaxComp = std::numeric_limits<int>::max();
        const uint32_t kMaxHandle = std::numeric_limits<uint32_t>::max();
        actor.set_component(kMaxComp, kMaxHandle, SchemaValue::make_float(3.14159f));
        const auto* cMax = actor.get_component(kMaxComp, kMaxHandle);
        assert(cMax != nullptr);
        assert(cMax->type == PropType::Float);
        assert(cMax->f == 3.14159f);

        const uint64_t max_comp_key = (static_cast<uint64_t>(kMaxComp) << 32) | static_cast<uint64_t>(kMaxHandle);
        assert(actor.runtime.component_values.count(max_comp_key) == 1ULL);
        assert(actor.get_component(kMaxComp - 1, kMaxHandle) == nullptr);
        assert(actor.get_component(kMaxComp, kMaxHandle - 1U) == nullptr);

        // Const member function access verification for get_component.
        const SimulationActor& const_actor = actor;
        const auto* const_c = const_actor.get_component(2, 1U);
        assert(const_c != nullptr);
        assert(const_c->str == "Hatemost_V2");
        assert(const_actor.get_component(2, 999U) == nullptr);
    }

    // ── 4. Comprehensive SchemaValue variants through SimulationActor ──
    // Root and component helpers preserve variant discriminators and payloads across all supported types.
    {
        SimulationActor actor;

        // Numeric variants: UInt8, UInt16, UInt64, Float, NetGUID.
        actor.set_root(1U, SchemaValue::make_u8(255U));
        actor.set_root(2U, SchemaValue::make_u16(65535U));
        actor.set_root(3U, SchemaValue::make_u64(123456789012345ULL));
        actor.set_root(4U, SchemaValue::make_float(12.5f));
        actor.set_root(5U, SchemaValue::make_netguid(0x01000000000000AAULL));

        assert(actor.get_root(1U)->type == PropType::UInt8 && actor.get_root(1U)->u == 255ULL);
        assert(actor.get_root(2U)->type == PropType::UInt16 && actor.get_root(2U)->u == 65535ULL);
        assert(actor.get_root(3U)->type == PropType::UInt64 && actor.get_root(3U)->u == 123456789012345ULL);
        assert(actor.get_root(4U)->type == PropType::Float && actor.get_root(4U)->f == 12.5f);
        assert(actor.get_root(5U)->type == PropType::NetGUID && actor.get_root(5U)->netguid == 0x01000000000000AAULL);

        // Geometric variants: FVector and FRotator.
        actor.set_root(6U, SchemaValue::make_fvector(100.0f, -200.5f, 50.25f));
        const auto* rVec = actor.get_root(6U);
        assert(rVec != nullptr);
        assert(rVec->type == PropType::FVector);
        assert(rVec->vec.x == 100.0f && rVec->vec.y == -200.5f && rVec->vec.z == 50.25f);

        actor.set_root(7U, SchemaValue::make_frotator(512, -1024, 256));
        const auto* rRot = actor.get_root(7U);
        assert(rRot != nullptr);
        assert(rRot->type == PropType::FRotator);
        assert(rRot->rot.pitch == 512 && rRot->rot.yaw == -1024 && rRot->rot.roll == 256);

        // Byte payload variants: empty bytes, populated ByteArray, CustomDelta.
        actor.set_component(1, 10U, SchemaValue::make_bytes(std::vector<uint8_t>{}));
        const auto* cEmptyBytes = actor.get_component(1, 10U);
        assert(cEmptyBytes != nullptr);
        assert(cEmptyBytes->type == PropType::ByteArray);
        assert(cEmptyBytes->bytes.empty());

        actor.set_component(1, 11U, SchemaValue::make_bytes(std::vector<uint8_t>{0x11, 0x22, 0x33, 0x44}));
        const auto* cBytes = actor.get_component(1, 11U);
        assert(cBytes != nullptr);
        assert(cBytes->type == PropType::ByteArray);
        assert((cBytes->bytes == std::vector<uint8_t>{0x11, 0x22, 0x33, 0x44}));

        actor.set_component(1, 12U, SchemaValue::make_custom_delta(std::vector<uint8_t>{0xAA, 0xBB}));
        const auto* cDelta = actor.get_component(1, 12U);
        assert(cDelta != nullptr);
        assert(cDelta->type == PropType::CustomDelta);
        assert((cDelta->bytes == std::vector<uint8_t>{0xAA, 0xBB}));
    }

    // ── 5. Copy and Move semantics ──
    // Copy preserves state independently; move transfers ownership of property maps.
    {
        SimulationActor src;
        src.netguid = 0x010000A1ULL;
        src.type = ActorType::Pawn;
        src.owner_client_key = "owner_alice";
        src.spawned_at_ms = 1200ULL;
        src.last_modified_ms = 1250ULL;
        src.last_damage_source_netguid = 0x02000099ULL;
        src.tick_counter = 45U;
        src.set_root(10U, SchemaValue::make_u32(777U));
        src.set_component(2, 5U, SchemaValue::make_fstring("PawnAppearance"));

        // Copy constructor creates an exact independent copy.
        SimulationActor copied = src;
        assert(copied.netguid == 0x010000A1ULL);
        assert(copied.type == ActorType::Pawn);
        assert(copied.owner_client_key == "owner_alice");
        assert(copied.spawned_at_ms == 1200ULL);
        assert(copied.last_modified_ms == 1250ULL);
        assert(copied.last_damage_source_netguid == 0x02000099ULL);
        assert(copied.tick_counter == 45U);
        assert(copied.get_root(10U) != nullptr && copied.get_root(10U)->u == 777ULL);
        assert(copied.get_component(2, 5U) != nullptr && copied.get_component(2, 5U)->str == "PawnAppearance");

        // Mutating the copy does not alter the source.
        copied.netguid = 0x010000B2ULL;
        copied.owner_client_key = "owner_bob";
        copied.set_root(10U, SchemaValue::make_u32(888U));
        copied.set_component(2, 5U, SchemaValue::make_fstring("PawnAppearance_Modified"));

        assert(src.netguid == 0x010000A1ULL);
        assert(src.owner_client_key == "owner_alice");
        assert(src.get_root(10U)->u == 777ULL);
        assert(src.get_component(2, 5U)->str == "PawnAppearance");

        // Copy assignment produces an independent copy.
        SimulationActor assigned;
        assigned = src;
        assert(assigned.netguid == 0x010000A1ULL);
        assert(assigned.get_root(10U)->u == 777ULL);
        assert(assigned.get_component(2, 5U)->str == "PawnAppearance");

        // Move constructor transfers property maps to new instance.
        SimulationActor moved = std::move(copied);
        assert(moved.netguid == 0x010000B2ULL);
        assert(moved.owner_client_key == "owner_bob");
        assert(moved.get_root(10U) != nullptr && moved.get_root(10U)->u == 888ULL);
        assert(moved.get_component(2, 5U) != nullptr && moved.get_component(2, 5U)->str == "PawnAppearance_Modified");

        // Move assignment transfers property maps.
        SimulationActor move_assigned;
        move_assigned = std::move(moved);
        assert(move_assigned.netguid == 0x010000B2ULL);
        assert(move_assigned.get_root(10U) != nullptr && move_assigned.get_root(10U)->u == 888ULL);
        assert(move_assigned.get_component(2, 5U) != nullptr && move_assigned.get_component(2, 5U)->str == "PawnAppearance_Modified");
    }

    std::cout << "simulation actor: defaults, lifecycle, bookkeeping, and runtime delegation\n";
    return 0;
}
