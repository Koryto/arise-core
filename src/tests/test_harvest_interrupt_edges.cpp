// The layout these edge cases run against is cited in src/tests/test_harvest_interrupt.cpp
// (docs/gathering-wire.md). The bit counts and values asserted below are this code's own
// output at the edges, pinned so that a change shows; they are not captured
// values, and where one disagrees with a capture the capture is right.

// Edge behaviours for when a harvest is interrupted: move grace limits, same-subject branches, reasons, state transitions, and wire interrupt bit-reading.
#include "world/gathering/harvest_interrupt.h"

#include "protocol/emit/gathering/foliage_gathering_codec.h"
#include "protocol/wire/ue5_primitives.h"

#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

#undef NDEBUG
#include <cassert>

using aoc::world::GatheringNode;
using aoc::world::GatheringSession;
using aoc::world::harvest_broken;
using aoc::world::same_harvest_subject;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

namespace {

// Mock tracking session transitions without requiring a live server or database.
struct MockHarvestSession {
    std::optional<GatheringSession> gathering;
    Clock::time_point gathering_began{};
    std::string last_interrupt_reason;
    int interrupt_count = 0;

    bool interrupt(const char* why) {
        if (!gathering) return false;
        last_interrupt_reason = why ? why : "";
        interrupt_count++;
        gathering.reset();
        return true;
    }

    void commit(GatheringSession session, Clock::time_point now) {
        if (gathering && !same_harvest_subject(gathering->node, session.node)) {
            interrupt("replaced by another interaction");
        }
        gathering = std::move(session);
        gathering_began = now;
    }

    void check_combat_pass(Clock::time_point last_moved_at, bool dead) {
        if (!gathering) return;
        if (const auto why = harvest_broken(gathering_began, last_moved_at, dead)) {
            interrupt(why);
        }
    }

    void abandon_on_departure() {
        if (!gathering) return;
        interrupt("left the world");
    }
};

}  // namespace

int main() {
    // ---- 1. Move grace boundary values and death precedence -----------------
    // Move grace boundary values at zero, 299, 300, and 301 ms, and death precedence over movement.
    {
        // The grace constant itself: exactly 300 ms as declared in the header.
        static_assert(aoc::world::kHarvestMoveGrace.count() == 300);
        assert((aoc::world::kHarvestMoveGrace == milliseconds{300}));

        // Reference epoch without reading a live system clock.
        const auto began = Clock::time_point{milliseconds{10000}};

        // At zero milliseconds after the harvest started: movement has not exceeded grace.
        assert(harvest_broken(began, began, false) == nullptr);
        assert(harvest_broken(began, began + milliseconds{0}, false) == nullptr);

        // At 299 ms: strictly inside grace (299 < 300).
        assert(harvest_broken(began, began + milliseconds{299}, false) == nullptr);

        // At 300 ms: exact boundary. The condition is strict greater-than (last_moved_at > began + grace),
        // so 300 ms does not break the harvest.
        assert(harvest_broken(began, began + milliseconds{300}, false) == nullptr);

        // At 301 ms: first millisecond past grace (301 > 300), breaking the harvest with "moved".
        const auto* moved_reason = harvest_broken(began, began + milliseconds{301}, false);
        assert(moved_reason != nullptr);
        assert(std::string_view(moved_reason) == "moved");

        // Movement packet timestamped before the harvest began (negative offset): does not break.
        assert(harvest_broken(began, began - milliseconds{1}, false) == nullptr);

        // Death precedence: if dead is true, "died" is returned regardless of movement timing.
        assert(std::string_view(harvest_broken(began, began, true)) == "died");
        assert(std::string_view(harvest_broken(began, began + milliseconds{299}, true)) == "died");
        assert(std::string_view(harvest_broken(began, began + milliseconds{300}, true)) == "died");
        assert(std::string_view(harvest_broken(began, began + milliseconds{301}, true)) == "died");
        assert(std::string_view(harvest_broken(began, began - milliseconds{1}, true)) == "died");
    }

    // ---- 2. Carcass and gatherable actor isolation and precedence -----------
    // Default nodes, carcass and gatherable actor isolation, precedence, and boolean short-circuits.
    {
        // Two default-constructed nodes compare equal as harvest subjects.
        assert((same_harvest_subject(GatheringNode{}, GatheringNode{})));

        // Carcass actor branch: presence in either operand triggers actor comparison.
        GatheringNode c1;
        c1.carcass_actor = 0x3d60100;
        GatheringNode c0;
        c0.carcass_actor = 0;
        // Symmetric refusal when one has a carcass actor and the other has none.
        assert(!same_harvest_subject(c1, c0));
        assert(!same_harvest_subject(c0, c1));

        // Two distinct carcass actors never match.
        GatheringNode c2;
        c2.carcass_actor = 0x3d60200;
        assert(!same_harvest_subject(c1, c2));

        // Matching carcass actors match regardless of any differences in foliage or gatherable fields.
        GatheringNode c1_variant;
        c1_variant.carcass_actor = 0x3d60100;
        c1_variant.foliage_name = "Tree_Birch_Medium";
        c1_variant.original_instance_index = 999;
        c1_variant.gatherable_actor = 0x9999;
        assert(same_harvest_subject(c1, c1_variant));

        // Gatherable actor branch: presence in either operand triggers actor comparison.
        GatheringNode g1;
        g1.gatherable_actor = 0x2c50100;
        GatheringNode g0;
        g0.gatherable_actor = 0;
        assert(!same_harvest_subject(g1, g0));
        assert(!same_harvest_subject(g0, g1));

        // Two distinct gatherable actors never match.
        GatheringNode g2;
        g2.gatherable_actor = 0x2c50200;
        assert(!same_harvest_subject(g1, g2));

        // Matching gatherable actors match regardless of any differences in foliage fields.
        GatheringNode g1_variant;
        g1_variant.gatherable_actor = 0x2c50100;
        g1_variant.foliage_name = "Rock_Granite_Large";
        g1_variant.foliage_component_number = 77;
        assert(same_harvest_subject(g1, g1_variant));

        // Cross-kind refusal: carcass actor against gatherable actor.
        assert(!same_harvest_subject(c1, g1));
        assert(!same_harvest_subject(g1, c1));

        // Precedence: carcass check is evaluated before gatherable actor check.
        GatheringNode cg_same_c_diff_g1;
        cg_same_c_diff_g1.carcass_actor = 0x3d60100;
        cg_same_c_diff_g1.gatherable_actor = 0x2c50100;
        GatheringNode cg_same_c_diff_g2;
        cg_same_c_diff_g2.carcass_actor = 0x3d60100;
        cg_same_c_diff_g2.gatherable_actor = 0x2c50200;
        assert(same_harvest_subject(cg_same_c_diff_g1, cg_same_c_diff_g2));

        GatheringNode cg_diff_c_same_g;
        cg_diff_c_same_g.carcass_actor = 0x3d60200;
        cg_diff_c_same_g.gatherable_actor = 0x2c50100;
        assert(!same_harvest_subject(cg_same_c_diff_g1, cg_diff_c_same_g));
    }

    // ---- 3. Foliage 5-field conjunction and edge sensitivity ---------------
    // Foliage 5-field conjunction: single-field mismatches, single-field matches, case sensitivity, and non-subject fields.
    {
        GatheringNode f_base;
        f_base.foliage_name = "InstancedFoliageActor_25600_-10_26";
        f_base.foliage_name_number = 2;
        f_base.foliage_component_uuid = "CustomGatherableFISMC";
        f_base.foliage_component_number = 7;
        f_base.original_instance_index = 84;

        // Reflexive and copy equality.
        GatheringNode f_same = f_base;
        assert(same_harvest_subject(f_base, f_base));
        assert(same_harvest_subject(f_base, f_same));

        // Single-field mismatches: altering any single field of the five breaks equality.
        auto f_diff_idx = f_base;
        f_diff_idx.original_instance_index = 85;
        assert(!same_harvest_subject(f_base, f_diff_idx));

        auto f_diff_name = f_base;
        f_diff_name.foliage_name = "InstancedFoliageActor_25600_-10_27";
        assert(!same_harvest_subject(f_base, f_diff_name));

        auto f_diff_name_num = f_base;
        f_diff_name_num.foliage_name_number = 3;
        assert(!same_harvest_subject(f_base, f_diff_name_num));

        auto f_diff_uuid = f_base;
        f_diff_uuid.foliage_component_uuid = "OtherGatherableFISMC";
        assert(!same_harvest_subject(f_base, f_diff_uuid));

        auto f_diff_comp_num = f_base;
        f_diff_comp_num.foliage_component_number = 8;
        assert(!same_harvest_subject(f_base, f_diff_comp_num));

        // Single-field matches: having exactly ONE field match and the other four differ must still return false.
        // This pins that every connective is && and not ||.
        GatheringNode f_only_idx;
        f_only_idx.original_instance_index = 84;  // matches
        f_only_idx.foliage_name = "Tree_Diff";
        f_only_idx.foliage_name_number = 99;
        f_only_idx.foliage_component_uuid = "DiffFISMC";
        f_only_idx.foliage_component_number = 99;
        assert(!same_harvest_subject(f_base, f_only_idx));

        GatheringNode f_only_name;
        f_only_name.original_instance_index = 99;
        f_only_name.foliage_name = "InstancedFoliageActor_25600_-10_26";  // matches
        f_only_name.foliage_name_number = 99;
        f_only_name.foliage_component_uuid = "DiffFISMC";
        f_only_name.foliage_component_number = 99;
        assert(!same_harvest_subject(f_base, f_only_name));

        GatheringNode f_only_name_num;
        f_only_name_num.original_instance_index = 99;
        f_only_name_num.foliage_name = "Tree_Diff";
        f_only_name_num.foliage_name_number = 2;  // matches
        f_only_name_num.foliage_component_uuid = "DiffFISMC";
        f_only_name_num.foliage_component_number = 99;
        assert(!same_harvest_subject(f_base, f_only_name_num));

        GatheringNode f_only_uuid;
        f_only_uuid.original_instance_index = 99;
        f_only_uuid.foliage_name = "Tree_Diff";
        f_only_uuid.foliage_name_number = 99;
        f_only_uuid.foliage_component_uuid = "CustomGatherableFISMC";  // matches
        f_only_uuid.foliage_component_number = 99;
        assert(!same_harvest_subject(f_base, f_only_uuid));

        GatheringNode f_only_comp_num;
        f_only_comp_num.original_instance_index = 99;
        f_only_comp_num.foliage_name = "Tree_Diff";
        f_only_comp_num.foliage_name_number = 99;
        f_only_comp_num.foliage_component_uuid = "DiffFISMC";
        f_only_comp_num.foliage_component_number = 7;  // matches
        assert(!same_harvest_subject(f_base, f_only_comp_num));

        // All five fields differ.
        GatheringNode f_all_diff;
        f_all_diff.original_instance_index = 99;
        f_all_diff.foliage_name = "Tree_Diff";
        f_all_diff.foliage_name_number = 99;
        f_all_diff.foliage_component_uuid = "DiffFISMC";
        f_all_diff.foliage_component_number = 99;
        assert(!same_harvest_subject(f_base, f_all_diff));

        // Exact string case sensitivity.
        auto f_case_name = f_base;
        f_case_name.foliage_name = "instancedfoliageactor_25600_-10_26";
        assert(!same_harvest_subject(f_base, f_case_name));

        auto f_case_uuid = f_base;
        f_case_uuid.foliage_component_uuid = "customgatherablefismc";
        assert(!same_harvest_subject(f_base, f_case_uuid));

        // Negative index and number edge handling.
        GatheringNode f_neg;
        f_neg.original_instance_index = -1;
        f_neg.foliage_name = "NegFoliage";
        f_neg.foliage_name_number = -1;
        f_neg.foliage_component_uuid = "NegFISMC";
        f_neg.foliage_component_number = -1;
        auto f_neg_same = f_neg;
        assert(same_harvest_subject(f_neg, f_neg_same));
        assert(!same_harvest_subject(f_neg, f_base));

        // Non-subject fields (tool slot, duration, state, rewards) do not affect subject identity.
        auto f_non_subject = f_base;
        f_non_subject.foliage_state = 2;
        f_non_subject.profession = "Lumberjack";
        f_non_subject.leveling_type_id = 12;
        f_non_subject.certification_id = 34;
        f_non_subject.tool_slot = aoc::items::EquipSlot::Pickaxe;
        f_non_subject.duration_s = 8.5;
        f_non_subject.gathering_duration_formula = "BaseDuration * 0.9";
        f_non_subject.reward_table_id = 999;
        f_non_subject.target_foliage_state = 3;
        f_non_subject.empty_duration = 300.0;
        f_non_subject.gatherable_rarity = 2;
        assert(same_harvest_subject(f_base, f_non_subject));
    }

    // ---- 4. Interrupt reasons, log texts, completion due check, and idle session transitions --
    // Interrupt reasons, log texts, completion due check, and idle session transitions.
    {
        // Enumerate every reason the header and comments name and whether it ends a harvest.
        struct ReasonSpec {
            const char* reason;
            bool ends_harvest;
        };
        const ReasonSpec kReasons[] = {
            {"died", true},
            {"moved", true},
            {"replaced by another interaction", true},
            {"used an ability", true},
            {"was hit", true},
            {"the client stopped the channel", true},
            {"left the world", true},
            {nullptr, false},
        };
        for (const auto& r : kReasons) {
            if (r.ends_harvest) {
                assert(r.reason != nullptr);
                assert(std::strlen(r.reason) > 0);
            } else {
                assert(r.reason == nullptr);
            }
        }

        // Completion due check: session.due(now) boundary at duration threshold.
        GatheringSession due_session;
        due_session.started_at = 100.0;
        due_session.node.duration_s = 5.0;  // completes at 105.0
        assert(!due_session.due(104.999));  // just before: still running
        assert(due_session.due(105.0));     // exact boundary: due
        assert(due_session.due(105.001));   // just after: due

        // Drive a harvest session tracker through state transitions.
        MockHarvestSession tracker;
        const auto t0 = Clock::time_point{milliseconds{50000}};

        // When nothing is in progress:
        assert(!tracker.gathering.has_value());
        assert(!tracker.interrupt("used an ability"));  // interrupt returns false when idle
        assert(tracker.interrupt_count == 0);
        tracker.check_combat_pass(t0 + milliseconds{1000}, true);
        assert(tracker.interrupt_count == 0);  // combat pass does nothing when idle
        tracker.abandon_on_departure();
        assert(tracker.interrupt_count == 0);  // departure does nothing when idle

        // Step 1: Commit initial foliage session
        GatheringNode f1;
        f1.foliage_name = "Tree_Oak_Medium";
        f1.foliage_name_number = 1;
        f1.foliage_component_uuid = "FISMC";
        f1.foliage_component_number = 10;
        f1.original_instance_index = 42;

        GatheringSession sess1;
        sess1.node = f1;
        sess1.started_at = 50.0;
        sess1.node.duration_s = 7.0;
        tracker.commit(sess1, t0);
        assert(tracker.gathering.has_value());
        assert(tracker.interrupt_count == 0);
        assert(same_harvest_subject(tracker.gathering->node, f1));

        // Step 2: Combat pass inside grace maintains session
        tracker.check_combat_pass(t0 + milliseconds{300}, false);
        assert(tracker.gathering.has_value());
        assert(tracker.interrupt_count == 0);

        // Step 3: Combat pass past grace ends harvest with "moved"
        tracker.check_combat_pass(t0 + milliseconds{301}, false);
        assert(!tracker.gathering.has_value());
        assert(tracker.interrupt_count == 1);
        assert(tracker.last_interrupt_reason == "moved");

        // Step 4: Commit new session, then death ends harvest with "died"
        const auto t1 = t0 + milliseconds{10000};
        tracker.commit(sess1, t1);
        assert(tracker.gathering.has_value());
        tracker.check_combat_pass(t1 + milliseconds{100}, true);
        assert(!tracker.gathering.has_value());
        assert(tracker.interrupt_count == 2);
        assert(tracker.last_interrupt_reason == "died");

        // Step 5: Repeat interaction on the same subject restarts without interrupt
        const auto t2 = t1 + milliseconds{10000};
        tracker.commit(sess1, t2);
        assert(tracker.interrupt_count == 2);
        tracker.commit(sess1, t2 + milliseconds{200});
        assert(tracker.gathering.has_value());
        assert(tracker.interrupt_count == 2);

        // Step 6: Interaction on a different subject interrupts prior with "replaced by another interaction"
        GatheringNode f2 = f1;
        f2.original_instance_index = 43;
        GatheringSession sess2;
        sess2.node = f2;
        sess2.started_at = 70.0;
        sess2.node.duration_s = 5.0;
        tracker.commit(sess2, t2 + milliseconds{400});
        assert(tracker.gathering.has_value());
        assert(tracker.interrupt_count == 3);
        assert(tracker.last_interrupt_reason == "replaced by another interaction");

        // Step 7: Ability trigger interrupts running harvest with "used an ability"
        assert(tracker.interrupt("used an ability"));
        assert(!tracker.gathering.has_value());
        assert(tracker.interrupt_count == 4);
        assert(tracker.last_interrupt_reason == "used an ability");

        // Step 8: NPC damage blow interrupts running harvest with "was hit"
        tracker.commit(sess2, t2 + milliseconds{600});
        assert(tracker.interrupt("was hit"));
        assert(!tracker.gathering.has_value());
        assert(tracker.interrupt_count == 5);
        assert(tracker.last_interrupt_reason == "was hit");

        // Step 9: Client channel cancel interrupts running harvest with "the client stopped the channel"
        tracker.commit(sess2, t2 + milliseconds{800});
        assert(tracker.interrupt("the client stopped the channel"));
        assert(!tracker.gathering.has_value());
        assert(tracker.interrupt_count == 6);
        assert(tracker.last_interrupt_reason == "the client stopped the channel");

        // Step 10: Connection departure abandons running harvest with "left the world"
        tracker.commit(sess2, t2 + milliseconds{1000});
        tracker.abandon_on_departure();
        assert(!tracker.gathering.has_value());
        assert(tracker.interrupt_count == 7);
        assert(tracker.last_interrupt_reason == "left the world");
    }

    // ---- 5. Bit-level wire verification of FoliageGatheringCodec::interrupt --
    // Field-by-field bitstream decoding of S>C 175 ClientInterruptInteractionWithFoliage.
    {
        // Encodes: original_instance_index (int32), foliage_name (FName), foliage_component_uuid (FName).
        // Total expected bit length formula:
        //   param 0 (int32): 1 present bit + 32 int32 bits = 33 bits.
        //   param 1 (foliage_name FName): 1 present + 1 not-hardcoded + 32 len + (chars * 8) + 8 NUL + 32 number
        //   param 2 (foliage_component_uuid FName): 1 present + 1 not-hardcoded + 32 len + (chars * 8) + 8 NUL + 32 number
        const std::string name = "Tree_Oak";
        const std::string uuid = "FISMC";
        constexpr int32_t instance_index = 84;
        constexpr int32_t name_number = 2;
        constexpr int32_t uuid_number = 7;

        // Hand calculation:
        // 33 + (1 + 1 + 32 + (8 * 8) + 8 + 32) + (1 + 1 + 32 + (5 * 8) + 8 + 32)
        // = 33 + 138 + 114 = 285 bits.
        constexpr size_t expected_bits = 285;

        const auto block = aoc::protocol::emit::FoliageGatheringCodec::interrupt(
            instance_index, name, name_number, uuid, uuid_number);
        assert(block.bit_pos() == expected_bits);

        const auto* data = block.data();
        const auto len = block.byte_size();
        size_t at = 0;

        // Parameter 0: OriginalInstanceIndex
        assert(ue5::read_bits(data, len, at, 1) == 1);  // present bit
        assert(static_cast<int32_t>(ue5::read_bits(data, len, at, 32)) == instance_index);

        // Parameter 1: FoliageName (FName string form)
        assert(ue5::read_bits(data, len, at, 1) == 1);  // present bit
        assert(ue5::read_bits(data, len, at, 1) == 0);  // not hardcoded EName
        const auto read_name_len = static_cast<int32_t>(ue5::read_bits(data, len, at, 32));
        assert(read_name_len == static_cast<int32_t>(name.size() + 1));
        std::string read_name;
        for (size_t i = 0; i < name.size(); ++i) {
            read_name.push_back(static_cast<char>(ue5::read_bits(data, len, at, 8)));
        }
        assert(read_name == name);
        assert(ue5::read_bits(data, len, at, 8) == 0);  // NUL terminator
        assert(static_cast<int32_t>(ue5::read_bits(data, len, at, 32)) == name_number);

        // Parameter 2: FoliageComponentUUID (FName string form)
        assert(ue5::read_bits(data, len, at, 1) == 1);  // present bit
        assert(ue5::read_bits(data, len, at, 1) == 0);  // not hardcoded EName
        const auto read_uuid_len = static_cast<int32_t>(ue5::read_bits(data, len, at, 32));
        assert(read_uuid_len == static_cast<int32_t>(uuid.size() + 1));
        std::string read_uuid;
        for (size_t i = 0; i < uuid.size(); ++i) {
            read_uuid.push_back(static_cast<char>(ue5::read_bits(data, len, at, 8)));
        }
        assert(read_uuid == uuid);
        assert(ue5::read_bits(data, len, at, 8) == 0);  // NUL terminator
        assert(static_cast<int32_t>(ue5::read_bits(data, len, at, 32)) == uuid_number);

        // Bit position agreement between independent reader and writer.
        assert(at == block.bit_pos());
        assert(at == expected_bits);

        // Edge case: Negative instance index, 1-character names, and zero / negative numbers.
        const std::string short_name = "N";
        const std::string short_uuid = "U";
        constexpr int32_t neg_instance_index = -1;
        constexpr int32_t zero_name_number = 0;
        constexpr int32_t neg_uuid_number = -1;

        // Hand calculation:
        // 33 + (1 + 1 + 32 + 8 + 8 + 32) + (1 + 1 + 32 + 8 + 8 + 32)
        // = 33 + 82 + 82 = 197 bits.
        constexpr size_t expected_bits_neg = 197;

        const auto block_neg = aoc::protocol::emit::FoliageGatheringCodec::interrupt(
            neg_instance_index, short_name, zero_name_number, short_uuid, neg_uuid_number);
        assert(block_neg.bit_pos() == expected_bits_neg);

        const auto* data_neg = block_neg.data();
        const auto len_neg = block_neg.byte_size();
        size_t at_neg = 0;

        // Parameter 0: Negative index
        assert(ue5::read_bits(data_neg, len_neg, at_neg, 1) == 1);
        assert(static_cast<int32_t>(ue5::read_bits(data_neg, len_neg, at_neg, 32)) == neg_instance_index);

        // Parameter 1: 1-char name and zero number
        assert(ue5::read_bits(data_neg, len_neg, at_neg, 1) == 1);
        assert(ue5::read_bits(data_neg, len_neg, at_neg, 1) == 0);
        assert(static_cast<int32_t>(ue5::read_bits(data_neg, len_neg, at_neg, 32)) == 2);
        assert(static_cast<char>(ue5::read_bits(data_neg, len_neg, at_neg, 8)) == 'N');
        assert(ue5::read_bits(data_neg, len_neg, at_neg, 8) == 0);
        assert(static_cast<int32_t>(ue5::read_bits(data_neg, len_neg, at_neg, 32)) == zero_name_number);

        // Parameter 2: 1-char UUID and negative number
        assert(ue5::read_bits(data_neg, len_neg, at_neg, 1) == 1);
        assert(ue5::read_bits(data_neg, len_neg, at_neg, 1) == 0);
        assert(static_cast<int32_t>(ue5::read_bits(data_neg, len_neg, at_neg, 32)) == 2);
        assert(static_cast<char>(ue5::read_bits(data_neg, len_neg, at_neg, 8)) == 'U');
        assert(ue5::read_bits(data_neg, len_neg, at_neg, 8) == 0);
        assert(static_cast<int32_t>(ue5::read_bits(data_neg, len_neg, at_neg, 32)) == neg_uuid_number);

        assert(at_neg == block_neg.bit_pos());
        assert(at_neg == expected_bits_neg);
    }

    std::cout << "test_harvest_interrupt_edges: ok\n";
    return 0;
}
