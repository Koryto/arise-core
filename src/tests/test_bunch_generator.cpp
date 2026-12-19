// The pull-based bunch generator interface, tick context, and generated bunch contract.
#include "net/bunch_generator.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using aoc::BunchGenerator;
using aoc::GeneratedBunch;
using aoc::TickContext;

namespace {

class LifecycleTrackerGenerator final : public BunchGenerator {
public:
    explicit LifecycleTrackerGenerator(bool* destroyed_flag)
        : destroyed_flag_(destroyed_flag) {}
    ~LifecycleTrackerGenerator() override {
        if (destroyed_flag_) {
            *destroyed_flag_ = true;
        }
    }

    std::string_view name() const override { return "lifecycle_tracker"; }
    uint32_t channel() const override { return 1; }

    std::optional<GeneratedBunch> tick(const TickContext&) override {
        return std::nullopt;
    }

private:
    bool* destroyed_flag_ = nullptr;
};

class QuiescentTestGenerator final : public BunchGenerator {
public:
    explicit QuiescentTestGenerator(uint32_t ch = 0) : channel_(ch) {}

    std::string_view name() const override { return "quiescent"; }
    uint32_t channel() const override { return channel_; }

    std::optional<GeneratedBunch> tick(const TickContext&) override {
        return std::nullopt;
    }

private:
    uint32_t channel_ = 0;
};

class PacedCadenceGenerator final : public BunchGenerator {
public:
    PacedCadenceGenerator(uint32_t ch, uint64_t interval_ms)
        : channel_(ch), interval_ms_(interval_ms) {}

    std::string_view name() const override { return "paced"; }
    uint32_t channel() const override { return channel_; }

    std::optional<GeneratedBunch> tick(const TickContext& ctx) override {
        if (ctx.session_ms < next_emit_ms_) {
            return std::nullopt;
        }

        GeneratedBunch b;
        b.channel = channel_;
        b.bit_count = 8;
        b.payload.push_back(static_cast<uint8_t>(emitted_count_));

        next_emit_ms_ = ctx.session_ms + interval_ms_;
        ++emitted_count_;
        return b;
    }

    uint32_t emitted_count() const { return emitted_count_; }
    uint64_t next_emit_ms() const { return next_emit_ms_; }

private:
    uint32_t channel_ = 0;
    uint64_t interval_ms_ = 500;
    uint64_t next_emit_ms_ = 0;
    uint32_t emitted_count_ = 0;
};

class SingleShotRecordedGenerator final : public BunchGenerator {
public:
    SingleShotRecordedGenerator(uint32_t ch,
                                uint64_t emit_at_ms,
                                std::vector<uint8_t> payload,
                                uint32_t bit_count)
        : channel_(ch),
          emit_at_ms_(emit_at_ms),
          payload_(std::move(payload)),
          bit_count_(bit_count) {}

    std::string_view name() const override { return "single_shot"; }
    uint32_t channel() const override { return channel_; }

    std::optional<GeneratedBunch> tick(const TickContext& ctx) override {
        if (emitted_) {
            return std::nullopt;
        }
        if (ctx.session_ms < emit_at_ms_) {
            return std::nullopt;
        }

        GeneratedBunch b;
        b.channel = channel_;
        b.b_control = false;
        b.b_reliable = false;
        b.b_partial = false;
        b.b_has_exports = false;
        b.b_has_must_map = false;
        b.b_is_replication_paused = false;
        b.ch_name = "";
        b.payload = payload_;
        b.bit_count = bit_count_;

        emitted_ = true;
        return b;
    }

    bool has_emitted() const { return emitted_; }

private:
    uint32_t channel_ = 0;
    uint64_t emit_at_ms_ = 0;
    std::vector<uint8_t> payload_;
    uint32_t bit_count_ = 0;
    bool emitted_ = false;
};

class BitPackingGenerator final : public BunchGenerator {
public:
    BitPackingGenerator(uint32_t ch, uint8_t prop_id, uint32_t sip_val, uint8_t flags)
        : channel_(ch), prop_id_(prop_id), sip_val_(sip_val), flags_(flags) {}

    std::string_view name() const override { return "bit_packer"; }
    uint32_t channel() const override { return channel_; }

    std::optional<GeneratedBunch> tick(const TickContext&) override {
        GeneratedBunch b;
        b.channel = channel_;

        uint8_t buf[64] = {};
        size_t bit_off = 0;

        ue5::write_bits(buf, sizeof(buf), bit_off, prop_id_, 8);
        ue5::write_sip(buf, sizeof(buf), bit_off, sip_val_);
        ue5::write_bits(buf, sizeof(buf), bit_off, flags_ & 0x1F, 5);

        b.bit_count = static_cast<uint32_t>(bit_off);
        const size_t byte_count = (bit_off + 7) / 8;
        b.payload.assign(buf, buf + byte_count);

        return b;
    }

private:
    uint32_t channel_ = 0;
    uint8_t prop_id_ = 0;
    uint32_t sip_val_ = 0;
    uint8_t flags_ = 0;
};

} // namespace

int main() {
    // Group 1: Static type assertions and interface traits.
    static_assert(std::is_abstract_v<BunchGenerator>);
    static_assert(std::has_virtual_destructor_v<BunchGenerator>);
    static_assert(std::is_same_v<decltype(TickContext::tick_index), uint64_t>);
    static_assert(std::is_same_v<decltype(TickContext::session_ms), uint64_t>);
    static_assert(std::is_same_v<decltype(TickContext::out_seq_preview), uint16_t>);
    static_assert(std::is_same_v<decltype(TickContext::last_client_ack), uint16_t>);
    static_assert(std::is_same_v<decltype(GeneratedBunch::channel), uint32_t>);
    static_assert(std::is_same_v<decltype(GeneratedBunch::b_control), bool>);
    static_assert(std::is_same_v<decltype(GeneratedBunch::b_ctrl_open), bool>);
    static_assert(std::is_same_v<decltype(GeneratedBunch::b_close), bool>);
    static_assert(std::is_same_v<decltype(GeneratedBunch::close_reason), uint32_t>);
    static_assert(std::is_same_v<decltype(GeneratedBunch::b_is_replication_paused), bool>);
    static_assert(std::is_same_v<decltype(GeneratedBunch::b_reliable), bool>);
    static_assert(std::is_same_v<decltype(GeneratedBunch::b_has_exports), bool>);
    static_assert(std::is_same_v<decltype(GeneratedBunch::b_has_must_map), bool>);
    static_assert(std::is_same_v<decltype(GeneratedBunch::b_partial), bool>);
    static_assert(std::is_same_v<decltype(GeneratedBunch::b_partial_initial), bool>);
    static_assert(std::is_same_v<decltype(GeneratedBunch::b_partial_cef), bool>);
    static_assert(std::is_same_v<decltype(GeneratedBunch::b_partial_final), bool>);
    static_assert(std::is_same_v<decltype(GeneratedBunch::ch_name), std::string>);
    static_assert(std::is_same_v<decltype(GeneratedBunch::payload), std::vector<uint8_t>>);
    static_assert(std::is_same_v<decltype(GeneratedBunch::bit_count), uint32_t>);
    static_assert(std::is_same_v<decltype(&BunchGenerator::name),
                                 std::string_view (BunchGenerator::*)() const>);
    static_assert(std::is_same_v<decltype(&BunchGenerator::channel),
                                 uint32_t (BunchGenerator::*)() const>);
    static_assert(std::is_same_v<decltype(&BunchGenerator::tick),
                                 std::optional<GeneratedBunch> (BunchGenerator::*)(const TickContext&)>);

    // Group 2: TickContext default construction initialization.
    {
        TickContext ctx;
        assert(ctx.tick_index == 0);
        assert(ctx.session_ms == 0);
        assert(ctx.out_seq_preview == 0);
        assert(ctx.last_client_ack == 0);
    }

    // Group 3: TickContext's field widths: a tick counter and a session clock of 64 bits, and a sequence preview and an ack that hold
    // 0x3FFF (a packet sequence is 14 bits) and 0xFFFF.
    {
        TickContext ctx;
        ctx.tick_index = UINT64_MAX;
        ctx.session_ms = UINT64_MAX;
        ctx.out_seq_preview = 0x3FFF;
        ctx.last_client_ack = 0x3FFF;
        assert(ctx.tick_index == UINT64_MAX);
        assert(ctx.session_ms == UINT64_MAX);
        assert(ctx.out_seq_preview == 0x3FFF);
        assert(ctx.last_client_ack == 0x3FFF);

        ctx.out_seq_preview = UINT16_MAX;
        ctx.last_client_ack = UINT16_MAX;
        assert(ctx.out_seq_preview == UINT16_MAX);
        assert(ctx.last_client_ack == UINT16_MAX);
    }

    // Group 4: GeneratedBunch default construction and initial field values.
    {
        GeneratedBunch b;
        assert(b.channel == 0);
        assert(!b.b_control);
        assert(!b.b_ctrl_open);
        assert(!b.b_close);
        assert(b.close_reason == 0);
        assert(!b.b_is_replication_paused);
        assert(!b.b_reliable);
        assert(!b.b_has_exports);
        assert(!b.b_has_must_map);
        assert(!b.b_partial);
        assert(!b.b_partial_initial);
        assert(!b.b_partial_cef);
        assert(!b.b_partial_final);
        assert(b.ch_name.empty());
        assert((b.ch_name == ""));
        assert(b.payload.empty());
        assert(b.payload.size() == 0);
        assert(b.bit_count == 0);
    }

    // Group 5: Mathematical relationship for payload sizing across bit_count boundaries.
    {
        auto needed_bytes = [](uint32_t bits) -> size_t {
            return (static_cast<size_t>(bits) + 7) / 8;
        };

        assert(needed_bytes(0) == 0);
        assert(needed_bytes(1) == 1);
        assert(needed_bytes(7) == 1);
        assert(needed_bytes(8) == 1);
        assert(needed_bytes(9) == 2);
        assert(needed_bytes(15) == 2);
        assert(needed_bytes(16) == 2);
        assert(needed_bytes(17) == 3);
        assert(needed_bytes(24) == 3);
        assert(needed_bytes(25) == 4);
        assert(needed_bytes(8060) == 1008);
        assert(needed_bytes(8224) == 1028);

        GeneratedBunch b;
        b.bit_count = 17;
        b.payload = std::vector<uint8_t>(2, 0);
        assert(b.payload.size() < needed_bytes(b.bit_count));

        b.payload = std::vector<uint8_t>(3, 0);
        assert(b.payload.size() >= needed_bytes(b.bit_count));

        b.payload = std::vector<uint8_t>(4, 0);
        assert(b.payload.size() >= needed_bytes(b.bit_count));
    }

    // Group 6: Polymorphic lifecycle and virtual destructor dispatch on BunchGenerator.
    {
        bool destroyed = false;
        {
            std::unique_ptr<BunchGenerator> gen =
                std::make_unique<LifecycleTrackerGenerator>(&destroyed);
            assert(gen->name() == "lifecycle_tracker");
            assert(gen->channel() == 1);
            TickContext ctx;
            auto bunch = gen->tick(ctx);
            assert(!bunch.has_value());
            assert(!destroyed);
        }
        assert(destroyed);
    }

    // Group 7: Quiescent generator contract returning nullopt across multiple ticks.
    {
        QuiescentTestGenerator gen(0);
        assert(gen.name() == "quiescent");
        assert(gen.channel() == 0);

        for (uint64_t i = 0; i < 5; ++i) {
            TickContext ctx;
            ctx.tick_index = i;
            ctx.session_ms = i * 100;
            auto result = gen.tick(ctx);
            assert(!result.has_value());
            assert(result == std::nullopt);
        }
    }

    // Group 8: session_ms wall-clock pacing generator state and boundary evaluation.
    {
        PacedCadenceGenerator gen(2, 500);
        assert(gen.channel() == 2);
        assert(gen.name() == "paced");
        assert(gen.emitted_count() == 0);

        TickContext ctx;

        // Step 1: session_ms = 0 -> emits bunch #0
        ctx.tick_index = 0;
        ctx.session_ms = 0;
        auto b0 = gen.tick(ctx);
        assert(b0.has_value());
        assert(b0->channel == 2);
        assert(b0->bit_count == 8);
        assert(b0->payload.size() >= 1);
        assert(b0->payload[0] == 0);
        assert(gen.emitted_count() == 1);
        assert(gen.next_emit_ms() == 500);

        // Step 2: session_ms = 250 (< 500) -> quiescent
        ctx.tick_index = 1;
        ctx.session_ms = 250;
        auto b1 = gen.tick(ctx);
        assert(!b1.has_value());
        assert(gen.emitted_count() == 1);

        // Step 3: session_ms = 499 (just inside limit: 499 < 500) -> quiescent
        ctx.tick_index = 2;
        ctx.session_ms = 499;
        auto b2 = gen.tick(ctx);
        assert(!b2.has_value());
        assert(gen.emitted_count() == 1);

        // Step 4: session_ms = 500 (exact boundary: 500 >= 500) -> emits bunch #1
        ctx.tick_index = 3;
        ctx.session_ms = 500;
        auto b3 = gen.tick(ctx);
        assert(b3.has_value());
        assert(b3->channel == 2);
        assert(b3->bit_count == 8);
        assert(b3->payload.size() >= 1);
        assert(b3->payload[0] == 1);
        assert(gen.emitted_count() == 2);
        assert(gen.next_emit_ms() == 1000);

        // Step 5: session_ms = 501 (just outside limit: 501 < 1000) -> quiescent
        ctx.tick_index = 4;
        ctx.session_ms = 501;
        auto b4 = gen.tick(ctx);
        assert(!b4.has_value());
        assert(gen.emitted_count() == 2);

        // Step 6: session_ms = 999 (just inside limit: 999 < 1000) -> quiescent
        ctx.tick_index = 5;
        ctx.session_ms = 999;
        auto b5 = gen.tick(ctx);
        assert(!b5.has_value());
        assert(gen.emitted_count() == 2);

        // Step 7: session_ms = 1000 (exact boundary: 1000 >= 1000) -> emits bunch #2
        ctx.tick_index = 6;
        ctx.session_ms = 1000;
        auto b6 = gen.tick(ctx);
        assert(b6.has_value());
        assert(b6->channel == 2);
        assert(b6->payload[0] == 2);
        assert(gen.emitted_count() == 3);
        assert(gen.next_emit_ms() == 1500);
    }

    // Group 9: Single-shot recorded generator latching state and emit_at_ms boundary.
    {
        std::vector<uint8_t> payload = {0xAA, 0xBB, 0xCC};
        SingleShotRecordedGenerator gen(5, 1200, payload, 20);
        assert(gen.channel() == 5);
        assert(gen.name() == "single_shot");
        assert(!gen.has_emitted());

        TickContext ctx;

        // Step 1: session_ms = 500 (< 1200) -> nullopt
        ctx.tick_index = 0;
        ctx.session_ms = 500;
        assert(!gen.tick(ctx).has_value());
        assert(!gen.has_emitted());

        // Step 2: session_ms = 1199 (just inside limit: 1199 < 1200) -> nullopt
        ctx.tick_index = 1;
        ctx.session_ms = 1199;
        assert(!gen.tick(ctx).has_value());
        assert(!gen.has_emitted());

        // Step 3: session_ms = 1200 (exact boundary) -> emits bunch
        ctx.tick_index = 2;
        ctx.session_ms = 1200;
        auto maybe_bunch = gen.tick(ctx);
        assert(maybe_bunch.has_value());
        assert(gen.has_emitted());
        assert(maybe_bunch->channel == 5);
        assert(!maybe_bunch->b_control);
        assert(!maybe_bunch->b_reliable);
        assert(!maybe_bunch->b_partial);
        assert(!maybe_bunch->b_has_exports);
        assert(!maybe_bunch->b_has_must_map);
        assert(!maybe_bunch->b_is_replication_paused);
        assert(maybe_bunch->ch_name.empty());
        assert(maybe_bunch->bit_count == 20);
        assert((maybe_bunch->payload == std::vector<uint8_t>{0xAA, 0xBB, 0xCC}));

        // Step 4: session_ms = 1201 (just outside limit: already emitted) -> nullopt
        ctx.tick_index = 3;
        ctx.session_ms = 1201;
        assert(!gen.tick(ctx).has_value());
        assert(gen.has_emitted());

        // Step 5: session_ms = 5000 -> remains permanently silent
        ctx.tick_index = 4;
        ctx.session_ms = 5000;
        assert(!gen.tick(ctx).has_value());
        assert(gen.has_emitted());
    }

    // Group 10: Outbound builder channel validation rule.
    {
        auto validate_channel = [](const BunchGenerator& g, const GeneratedBunch& b) {
            return b.channel == g.channel();
        };

        QuiescentTestGenerator gen(10);
        GeneratedBunch matching;
        matching.channel = 10;
        assert(validate_channel(gen, matching));

        GeneratedBunch mismatched_low;
        mismatched_low.channel = 9;
        assert(!validate_channel(gen, mismatched_low));

        GeneratedBunch mismatched_high;
        mismatched_high.channel = 11;
        assert(!validate_channel(gen, mismatched_high));

        GeneratedBunch zero_channel;
        zero_channel.channel = 0;
        assert(!validate_channel(gen, zero_channel));
    }

    // Group 11: D1 scope invariants and refusal of unsupported flags.
    {
        auto conforms_to_d1 = [](const GeneratedBunch& b) {
            if (b.b_control || b.b_reliable || b.b_partial ||
                b.b_has_exports || b.b_has_must_map || b.b_is_replication_paused) {
                return false;
            }
            if (!b.ch_name.empty()) {
                return false;
            }
            return true;
        };

        GeneratedBunch clean;
        clean.channel = 1;
        clean.bit_count = 8;
        clean.payload = std::vector<uint8_t>{0x01};
        assert(conforms_to_d1(clean));

        GeneratedBunch ctrl = clean;
        ctrl.b_control = true;
        assert(!conforms_to_d1(ctrl));

        GeneratedBunch rel = clean;
        rel.b_reliable = true;
        assert(!conforms_to_d1(rel));

        GeneratedBunch part = clean;
        part.b_partial = true;
        assert(!conforms_to_d1(part));

        GeneratedBunch exp = clean;
        exp.b_has_exports = true;
        assert(!conforms_to_d1(exp));

        GeneratedBunch mm = clean;
        mm.b_has_must_map = true;
        assert(!conforms_to_d1(mm));

        GeneratedBunch rep_paused = clean;
        rep_paused.b_is_replication_paused = true;
        assert(!conforms_to_d1(rep_paused));

        GeneratedBunch named = clean;
        named.ch_name = "ActorChannel";
        assert(!conforms_to_d1(named));
    }

    // Group 12: LSB-first bit packing in payload and decoding with ue5 primitives.
    {
        BitPackingGenerator gen(3, 0x2A, 300, 0x15);
        TickContext ctx;
        auto maybe_bunch = gen.tick(ctx);
        assert(maybe_bunch.has_value());
        const auto& bunch = *maybe_bunch;

        assert(bunch.bit_count == 29);
        assert(bunch.payload.size() >= (29 + 7) / 8);
        assert(bunch.payload.size() == 4);

        const uint8_t* data = bunch.payload.data();
        const size_t len = bunch.payload.size();
        size_t at = 0;

        assert(ue5::read_bits(data, len, at, 8) == 0x2A);
        assert(at == 8);

        assert(ue5::read_sip(data, len, at) == 300);
        assert(at == 24);

        assert(ue5::read_bits(data, len, at, 5) == 0x15);
        assert(at == 29);

        assert(at == bunch.bit_count);
    }

    std::cout << "test_bunch_generator: all tests passed\n";
    return 0;
}
