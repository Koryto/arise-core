// Default state, member invariants, copy/move semantics, and completion logic for ParsedPacket and ParsedBunch.
#include "protocol/wire/bunch_types.h"

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#undef NDEBUG
#include <cassert>

using aoc::protocol::wire::ParsedBunch;
using aoc::protocol::wire::ParsedPacket;

int main() {
    // ── ParsedPacket member defaults ────────────────────────────────────────
    // Default-constructed ParsedPacket initializes all scalar fields to 0/false and containers to empty.
    const ParsedPacket default_pkt;
    assert(default_pkt.seq == 0);
    assert(default_pkt.ack_seq == 0);
    assert(default_pkt.hist_word_count == 0);
    assert(default_pkt.history.empty());
    assert(default_pkt.history.size() == 0);
    assert(default_pkt.has_pkt_info == false);
    assert(default_pkt.jitter_ms == 0);
    assert(default_pkt.has_srv_frame == false);
    assert(default_pkt.frame_time_byte == 0);
    assert(default_pkt.custom_field == 0);
    assert(default_pkt.inner_start_bit == 0);
    assert(default_pkt.inner_end_bit == 0);
    assert(default_pkt.bunches.empty());
    assert(default_pkt.bunches.size() == 0);

    // ── ParsedBunch member defaults ─────────────────────────────────────────
    // Default-constructed ParsedBunch initializes all scalar fields to 0/false and strings to empty.
    const ParsedBunch default_bunch;
    assert(default_bunch.is_control == false);
    assert(default_bunch.is_open == false);
    assert(default_bunch.is_close == false);
    assert(default_bunch.close_reason == 0);
    assert(default_bunch.is_paused == false);
    assert(default_bunch.is_reliable == false);

    assert(default_bunch.channel == 0);
    assert(default_bunch.channel_name.empty());
    assert(default_bunch.channel_name.size() == 0);

    assert(default_bunch.channel_name_hardcoded == false);
    assert(default_bunch.channel_name_ename_index == 0);
    assert(default_bunch.channel_name_fstring.empty());
    assert(default_bunch.channel_name_fstring.size() == 0);
    assert(default_bunch.channel_name_fname_number == 0);

    assert(default_bunch.has_package_map_exports == false);
    assert(default_bunch.has_must_map_guids == false);
    assert(default_bunch.is_partial == false);
    assert(default_bunch.partial_initial == false);
    assert(default_bunch.partial_has_comp_export == false);
    assert(default_bunch.partial_final == false);

    assert(default_bunch.ch_sequence == 0);
    assert(default_bunch.ch_sequence_bit_offset == 0);

    assert(default_bunch.bunch_data_bits == 0);
    assert(default_bunch.data_start_bit == 0);
    assert(default_bunch.header_bits == 0);

    // A default bunch has is_partial == false, which is complete by definition (!is_partial).
    assert(default_bunch.is_complete_bunch() == true);

    // ── is_complete_bunch() 16-combination truth table ──────────────────────
    struct TruthTableRow {
        bool is_partial;
        bool partial_initial;
        bool partial_final;
        bool partial_has_comp_export;
        bool expected_complete;
    };

    // Truth table derived from: !is_partial || (partial_initial && partial_final)
    // partial_has_comp_export does not participate in the formula, so flipping it never changes the outcome.
    const TruthTableRow kTruthTable[16] = {
        // is_partial = false: always complete (!false == true) regardless of fragment flags
        { false, false, false, false, true  },
        { false, false, false, true,  true  },
        { false, false, true,  false, true  },
        { false, false, true,  true,  true  },
        { false, true,  false, false, true  },
        { false, true,  false, true,  true  },
        { false, true,  true,  false, true  },
        { false, true,  true,  true,  true  },

        // is_partial = true: complete iff both initial AND final flags are set
        { true,  false, false, false, false },
        { true,  false, false, true,  false },
        { true,  false, true,  false, false },
        { true,  false, true,  true,  false },
        { true,  true,  false, false, false },
        { true,  true,  false, true,  false },
        { true,  true,  true,  false, true  },
        { true,  true,  true,  true,  true  },
    };

    // Pin is_complete_bunch across all 16 combinations and prove partial_has_comp_export has no effect.
    for (size_t i = 0; i < 16; ++i) {
        const auto& row = kTruthTable[i];
        ParsedBunch b;
        b.is_partial = row.is_partial;
        b.partial_initial = row.partial_initial;
        b.partial_final = row.partial_final;
        b.partial_has_comp_export = row.partial_has_comp_export;

        assert(b.is_complete_bunch() == row.expected_complete);

        // Flipped comp_export must yield the identical outcome
        b.partial_has_comp_export = !row.partial_has_comp_export;
        assert(b.is_complete_bunch() == row.expected_complete);
    }

    // ── is_complete_bunch() branch edge cases ───────────────────────────────
    // Non-partial bunch is complete even when neither initial nor final are set.
    ParsedBunch edge_np;
    edge_np.is_partial = false;
    edge_np.partial_initial = false;
    edge_np.partial_final = false;
    assert(edge_np.is_complete_bunch() == true);

    // Partial bunch with neither initial nor final set is incomplete.
    ParsedBunch edge_mid;
    edge_mid.is_partial = true;
    edge_mid.partial_initial = false;
    edge_mid.partial_final = false;
    assert(edge_mid.is_complete_bunch() == false);

    // Partial bunch with only initial set is incomplete.
    ParsedBunch edge_init;
    edge_init.is_partial = true;
    edge_init.partial_initial = true;
    edge_init.partial_final = false;
    assert(edge_init.is_complete_bunch() == false);

    // Partial bunch with only final set is incomplete.
    ParsedBunch edge_fin;
    edge_fin.is_partial = true;
    edge_fin.partial_initial = false;
    edge_fin.partial_final = true;
    assert(edge_fin.is_complete_bunch() == false);

    // Partial bunch with both initial and final set is complete.
    ParsedBunch edge_both;
    edge_both.is_partial = true;
    edge_both.partial_initial = true;
    edge_both.partial_final = true;
    assert(edge_both.is_complete_bunch() == true);

    // ── ParsedPacket copy independence ──────────────────────────────────────
    // Mutating a copied ParsedPacket's vectors and scalar members does not affect the original.
    ParsedPacket orig_pkt;
    orig_pkt.seq = 1001;
    orig_pkt.ack_seq = 500;
    orig_pkt.hist_word_count = 2;
    orig_pkt.history = std::vector<uint32_t>{0x11112222, 0x33334444};
    orig_pkt.has_pkt_info = true;
    orig_pkt.jitter_ms = 45;
    orig_pkt.has_srv_frame = true;
    orig_pkt.frame_time_byte = 127;
    orig_pkt.custom_field = 0x0000FFFF12345678ULL;
    orig_pkt.inner_start_bit = 32;
    orig_pkt.inner_end_bit = 1024;

    ParsedBunch orig_bunch_item;
    orig_bunch_item.channel = 4;
    orig_bunch_item.channel_name = "VoiceChannel";
    orig_pkt.bunches.push_back(orig_bunch_item);

    ParsedPacket copy_pkt = orig_pkt;

    // Verify copy received all fields verbatim before mutation
    assert(copy_pkt.seq == 1001);
    assert(copy_pkt.ack_seq == 500);
    assert(copy_pkt.hist_word_count == 2);
    assert(copy_pkt.history.size() == 2);
    assert(copy_pkt.history[0] == 0x11112222);
    assert(copy_pkt.history[1] == 0x33334444);
    assert(copy_pkt.has_pkt_info == true);
    assert(copy_pkt.jitter_ms == 45);
    assert(copy_pkt.has_srv_frame == true);
    assert(copy_pkt.frame_time_byte == 127);
    assert(copy_pkt.custom_field == 0x0000FFFF12345678ULL);
    assert(copy_pkt.inner_start_bit == 32);
    assert(copy_pkt.inner_end_bit == 1024);
    assert(copy_pkt.bunches.size() == 1);
    assert(copy_pkt.bunches[0].channel == 4);
    assert(copy_pkt.bunches[0].channel_name == "VoiceChannel");

    // Mutate copy's containers and scalar fields
    copy_pkt.seq = 9999;
    copy_pkt.ack_seq = 8888;
    copy_pkt.hist_word_count = 10;
    copy_pkt.history.push_back(0x55556666);
    copy_pkt.history[0] = 0x99999999;
    copy_pkt.has_pkt_info = false;
    copy_pkt.jitter_ms = 0;
    copy_pkt.has_srv_frame = false;
    copy_pkt.frame_time_byte = 0;
    copy_pkt.custom_field = 0;
    copy_pkt.inner_start_bit = 0;
    copy_pkt.inner_end_bit = 0;
    copy_pkt.bunches.clear();

    // Verify the original ParsedPacket remains completely unmodified
    assert(orig_pkt.seq == 1001);
    assert(orig_pkt.ack_seq == 500);
    assert(orig_pkt.hist_word_count == 2);
    assert(orig_pkt.history.size() == 2);
    assert(orig_pkt.history[0] == 0x11112222);
    assert(orig_pkt.history[1] == 0x33334444);
    assert(orig_pkt.has_pkt_info == true);
    assert(orig_pkt.jitter_ms == 45);
    assert(orig_pkt.has_srv_frame == true);
    assert(orig_pkt.frame_time_byte == 127);
    assert(orig_pkt.custom_field == 0x0000FFFF12345678ULL);
    assert(orig_pkt.inner_start_bit == 32);
    assert(orig_pkt.inner_end_bit == 1024);
    assert(orig_pkt.bunches.size() == 1);
    assert(orig_pkt.bunches[0].channel == 4);
    assert(orig_pkt.bunches[0].channel_name == "VoiceChannel");

    // ── ParsedBunch copy independence ───────────────────────────────────────
    // Mutating a copied ParsedBunch's strings and scalar members does not affect the original.
    ParsedBunch orig_b;
    orig_b.is_control = true;
    orig_b.is_open = true;
    orig_b.is_close = false;
    orig_b.close_reason = 0;
    orig_b.is_paused = false;
    orig_b.is_reliable = true;
    orig_b.channel = 1;
    orig_b.channel_name = "Control";
    orig_b.channel_name_hardcoded = false;
    orig_b.channel_name_ename_index = 0;
    orig_b.channel_name_fstring = "CustomChannelName";
    orig_b.channel_name_fname_number = 42;
    orig_b.has_package_map_exports = true;
    orig_b.has_must_map_guids = false;
    orig_b.is_partial = false;
    orig_b.partial_initial = false;
    orig_b.partial_has_comp_export = false;
    orig_b.partial_final = false;
    orig_b.ch_sequence = 12;
    orig_b.ch_sequence_bit_offset = 128;
    orig_b.bunch_data_bits = 512;
    orig_b.data_start_bit = 64;
    orig_b.header_bits = 48;

    ParsedBunch copy_b = orig_b;

    // Mutate the copy's strings and fields
    copy_b.channel_name = "MutatedName";
    copy_b.channel_name_fstring = "MutatedFString";
    copy_b.channel = 99;
    copy_b.ch_sequence = 999;
    copy_b.is_reliable = false;

    // Verify the original ParsedBunch strings and fields remain unaffected
    assert(orig_b.is_control == true);
    assert(orig_b.is_open == true);
    assert(orig_b.is_close == false);
    assert(orig_b.close_reason == 0);
    assert(orig_b.is_paused == false);
    assert(orig_b.is_reliable == true);
    assert(orig_b.channel == 1);
    assert(orig_b.channel_name == "Control");
    assert(orig_b.channel_name_hardcoded == false);
    assert(orig_b.channel_name_ename_index == 0);
    assert(orig_b.channel_name_fstring == "CustomChannelName");
    assert(orig_b.channel_name_fname_number == 42);
    assert(orig_b.has_package_map_exports == true);
    assert(orig_b.has_must_map_guids == false);
    assert(orig_b.is_partial == false);
    assert(orig_b.partial_initial == false);
    assert(orig_b.partial_has_comp_export == false);
    assert(orig_b.partial_final == false);
    assert(orig_b.ch_sequence == 12);
    assert(orig_b.ch_sequence_bit_offset == 128);
    assert(orig_b.bunch_data_bits == 512);
    assert(orig_b.data_start_bit == 64);
    assert(orig_b.header_bits == 48);

    // ── ParsedPacket move semantics ─────────────────────────────────────────
    // Moved-from ParsedPacket retains its scalar members while containers are moved.
    ParsedPacket move_src;
    move_src.seq = 2048;
    move_src.ack_seq = 1024;
    move_src.hist_word_count = 3;
    move_src.history = std::vector<uint32_t>{10, 20, 30};
    move_src.has_pkt_info = true;
    move_src.jitter_ms = 80;
    move_src.has_srv_frame = true;
    move_src.frame_time_byte = 250;
    move_src.custom_field = 0xCAFEBABEDEADULL;
    move_src.inner_start_bit = 72;
    move_src.inner_end_bit = 1440;

    ParsedBunch b_in_src;
    b_in_src.channel = 2;
    move_src.bunches.push_back(b_in_src);

    ParsedPacket move_dst = std::move(move_src);

    // Destination received all scalar values and containers
    assert(move_dst.seq == 2048);
    assert(move_dst.ack_seq == 1024);
    assert(move_dst.hist_word_count == 3);
    assert(move_dst.history.size() == 3);
    assert(move_dst.history[0] == 10);
    assert(move_dst.history[1] == 20);
    assert(move_dst.history[2] == 30);
    assert(move_dst.has_pkt_info == true);
    assert(move_dst.jitter_ms == 80);
    assert(move_dst.has_srv_frame == true);
    assert(move_dst.frame_time_byte == 250);
    assert(move_dst.custom_field == 0xCAFEBABEDEADULL);
    assert(move_dst.inner_start_bit == 72);
    assert(move_dst.inner_end_bit == 1440);
    assert(move_dst.bunches.size() == 1);
    assert(move_dst.bunches[0].channel == 2);

    // Moved-from source keeps its scalar members
    assert(move_src.seq == 2048);
    assert(move_src.ack_seq == 1024);
    assert(move_src.hist_word_count == 3);
    assert(move_src.has_pkt_info == true);
    assert(move_src.jitter_ms == 80);
    assert(move_src.has_srv_frame == true);
    assert(move_src.frame_time_byte == 250);
    assert(move_src.custom_field == 0xCAFEBABEDEADULL);
    assert(move_src.inner_start_bit == 72);
    assert(move_src.inner_end_bit == 1440);

    // Containers in the moved-from source are left in an empty state
    assert(move_src.history.empty());
    assert(move_src.bunches.empty());

    // ── ParsedPacket move assignment ────────────────────────────────────────
    // Moved-from source in move assignment also keeps its scalar members.
    ParsedPacket assign_src;
    assign_src.seq = 3000;
    assign_src.ack_seq = 2999;
    assign_src.custom_field = 0x112233445566ULL;
    assign_src.history = std::vector<uint32_t>{99};

    ParsedPacket assign_dst;
    assign_dst = std::move(assign_src);

    assert(assign_dst.seq == 3000);
    assert(assign_dst.ack_seq == 2999);
    assert(assign_dst.custom_field == 0x112233445566ULL);
    assert(assign_dst.history.size() == 1);
    assert(assign_dst.history[0] == 99);

    assert(assign_src.seq == 3000);
    assert(assign_src.ack_seq == 2999);
    assert(assign_src.custom_field == 0x112233445566ULL);
    assert(assign_src.history.empty());

    // ── ParsedBunch move semantics ──────────────────────────────────────────
    // Moved-from ParsedBunch retains its scalar members.
    ParsedBunch bunch_move_src;
    bunch_move_src.is_control = true;
    bunch_move_src.is_open = true;
    bunch_move_src.is_close = true;
    bunch_move_src.close_reason = 7;
    bunch_move_src.is_paused = true;
    bunch_move_src.is_reliable = true;
    bunch_move_src.channel = 5;
    bunch_move_src.channel_name = "ChannelToMove";
    bunch_move_src.channel_name_hardcoded = true;
    bunch_move_src.channel_name_ename_index = 102;
    bunch_move_src.channel_name_fstring = "FStringToMove";
    bunch_move_src.channel_name_fname_number = 3;
    bunch_move_src.has_package_map_exports = true;
    bunch_move_src.has_must_map_guids = true;
    bunch_move_src.is_partial = true;
    bunch_move_src.partial_initial = true;
    bunch_move_src.partial_has_comp_export = true;
    bunch_move_src.partial_final = true;
    bunch_move_src.ch_sequence = 55;
    bunch_move_src.ch_sequence_bit_offset = 256;
    bunch_move_src.bunch_data_bits = 1024;
    bunch_move_src.data_start_bit = 120;
    bunch_move_src.header_bits = 64;

    ParsedBunch bunch_move_dst = std::move(bunch_move_src);

    assert(bunch_move_dst.channel == 5);
    assert(bunch_move_dst.channel_name == "ChannelToMove");
    assert(bunch_move_dst.channel_name_fstring == "FStringToMove");

    // Scalars in moved-from ParsedBunch are retained
    assert(bunch_move_src.is_control == true);
    assert(bunch_move_src.is_open == true);
    assert(bunch_move_src.is_close == true);
    assert(bunch_move_src.close_reason == 7);
    assert(bunch_move_src.is_paused == true);
    assert(bunch_move_src.is_reliable == true);
    assert(bunch_move_src.channel == 5);
    assert(bunch_move_src.channel_name_hardcoded == true);
    assert(bunch_move_src.channel_name_ename_index == 102);
    assert(bunch_move_src.channel_name_fname_number == 3);
    assert(bunch_move_src.has_package_map_exports == true);
    assert(bunch_move_src.has_must_map_guids == true);
    assert(bunch_move_src.is_partial == true);
    assert(bunch_move_src.partial_initial == true);
    assert(bunch_move_src.partial_has_comp_export == true);
    assert(bunch_move_src.partial_final == true);
    assert(bunch_move_src.ch_sequence == 55);
    assert(bunch_move_src.ch_sequence_bit_offset == 256);
    assert(bunch_move_src.bunch_data_bits == 1024);
    assert(bunch_move_src.data_start_bit == 120);
    assert(bunch_move_src.header_bits == 64);

    std::cout << "test_bunch_types: all assertions passed\n";
    return 0;
}
