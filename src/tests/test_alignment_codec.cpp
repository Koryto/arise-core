// The AlignmentComponent's Alignments container, checked against the retail
// capture (docs/abilities.md, docs/npc-actor-open-format.md).
#include "protocol/actors/npc_templates/goblin_languid_goblin.h"
#include "protocol/actors/npc_templates/node_villager_m.h"
#include "protocol/emit/alignment_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <iostream>

using aoc::protocol::emit::Alignment;
using aoc::protocol::emit::AlignmentCodec;

namespace {
// The record ids the live client holds for the two captured NPCs.
constexpr uint64_t kNpcPlayerEnemy = 0x5429e45b7982001eULL;
constexpr uint64_t kNpcQuestgiver = 0x5429e45b79cb001fULL;
constexpr uint64_t kInstigator = 0x5429e51308810000ULL;
constexpr uint64_t kPlayer = 0x5429e45921710000ULL;
constexpr uint64_t kNonCombatant = 0x5429e458e6d70009ULL;

// Each captured NPC's Instigator instance is its own actor guid.
constexpr std::array<uint32_t, 4> kGoblinInstance{0x0fe0cc83u, 0xdde8424cu, 0x945c55b1u, 0x032c63fcu};
constexpr std::array<uint32_t, 4> kVillagerInstance{0x27d33f1bu, 0xbf664352u, 0xa8d49e8au, 0x60c13da2u};

void expect_capture(const char* label, const uint8_t* captured, size_t bits,
                    uint64_t class_alignment, const std::array<uint32_t, 4>& instance) {
    const auto properties = AlignmentCodec::alignments_properties(
        {{class_alignment, {}}, {kInstigator, {instance}}});
    assert(properties.bit_pos() == bits);
    for (size_t bit = 0; bit < bits; ++bit)
        assert(((properties.data()[bit >> 3] >> (bit & 7)) & 1) == ((captured[bit >> 3] >> (bit & 7)) & 1));
    std::printf("test_alignment_codec: %s rebuilt bit for bit (%zu bits)\n", label, bits);
    // The creature's list builder gives the same bits from the class's alignment and the creature's identity, with or
    // without the Instigator in the list it is handed (a held list ends with it).
    for (const auto& records : {std::vector<uint64_t>{class_alignment}, std::vector<uint64_t>{class_alignment, kInstigator}}) {
        const auto rebuilt = AlignmentCodec::alignments_properties(AlignmentCodec::creature_alignments(records, kInstigator, instance));
        assert(rebuilt.bit_pos() == bits);
        for (size_t bit = 0; bit < bits; ++bit)
            assert(((rebuilt.data()[bit >> 3] >> (bit & 7)) & 1) == ((captured[bit >> 3] >> (bit & 7)) & 1));
    }
}
}  // namespace

int main() {
    namespace goblin = aoc::protocol::actors::npc_templates::detail_goblin_languid_goblin;
    namespace villager = aoc::protocol::actors::npc_templates::detail_node_villager_m;
    // The two captured AlignmentComponent blocks are the only proof of the
    // container's shape, so the codec has to reproduce them exactly.
    expect_capture("goblin", goblin::kComponent0, 529, kNpcPlayerEnemy, kGoblinInstance);
    expect_capture("villager", villager::kComponent0, 529, kNpcQuestgiver, kVillagerInstance);

    // What the server sends a player: the two alignments its blueprint names,
    // each with the all-zero instance the class alignment uses in the capture.
    const auto player = AlignmentCodec::alignments_properties({{kPlayer, {}}, {kNonCombatant, {}}});
    assert(player.bit_pos() == AlignmentCodec::properties_bits(2));
    assert(player.bit_pos() == 529);
    size_t pos = 1;
    assert(ue5::read_sip(player.data(), 128, pos) == AlignmentCodec::kAlignments);
    assert(ue5::read_bits(player.data(), 128, pos, 32) == 2);
    for (const auto record : {kPlayer, kNonCombatant}) {
        assert(ue5::read_bits(player.data(), 128, pos, 64) == record);
        assert(ue5::read_bits(player.data(), 128, pos, 32) == 1);
        assert(ue5::read_bits(player.data(), 128, pos, 64) == 0 && ue5::read_bits(player.data(), 128, pos, 64) == 0);
    }
    assert(ue5::read_bits(player.data(), 128, pos, 32) == 0); // no instance timers
    assert(ue5::read_sip(player.data(), 128, pos) == 0 && pos == player.bit_pos());

    // The block header: the stably named subobject plus the stream's length.
    const auto block = AlignmentCodec::alignments_block(0x100007f, {{kPlayer, {}}, {kNonCombatant, {}}});
    assert(block.bit_pos() == 2 + 128 + 1 + 16 + player.bit_pos());
    bool rejected = false;
    try { AlignmentCodec::alignments_block(0, {{kPlayer, {}}}); } catch (const std::invalid_argument&) { rejected = true; }
    assert(rejected);
    rejected = false;
    try { AlignmentCodec::alignments_properties({{0, {}}}); } catch (const std::invalid_argument&) { rejected = true; }
    assert(rejected);

    // A creature's list: the records in the order given, none of them the Instigator, which is written once, last, with
    // the creature's identity. The block that carries it needs a component to address.
    {
        constexpr std::array<uint32_t, 4> identity{1, 2, 3, 4};
        const auto list = AlignmentCodec::creature_alignments({kInstigator, kNpcPlayerEnemy, kNpcQuestgiver, kInstigator}, kInstigator, identity);
        assert(list.size() == 3 && list[0].record_id == kNpcPlayerEnemy && list[0].instances.empty() &&
               list[1].record_id == kNpcQuestgiver && list[1].instances.empty() &&
               list[2].record_id == kInstigator && list[2].instances.size() == 1 && list[2].instances[0] == identity);
        // A creature holding nothing is still itself.
        const auto alone = AlignmentCodec::creature_alignments({}, kInstigator, identity);
        assert(alone.size() == 1 && alone[0].record_id == kInstigator);
        const auto creature_block = AlignmentCodec::creature_alignments_block({0x100007f + 6, 60, 7}, {kNpcQuestgiver}, kInstigator, identity);
        assert(creature_block.bit_pos() == 2 + 128 + 1 + 16 + AlignmentCodec::properties_bits(2));
        rejected = false;
        try { AlignmentCodec::creature_alignments_block({}, {kNpcQuestgiver}, kInstigator, identity); }
        catch (const std::invalid_argument&) { rejected = true; }
        assert(rejected);
    }

    std::cout << "test_alignment_codec: ok\n";
    return 0;
}
