#ifdef NDEBUG
#undef NDEBUG
#endif
#include "features/tutorials/net/tutorials.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/wire/packet_reader.h"
#include <cassert>
#include <map>
#include <numeric>
#include <stdexcept>

using namespace aoc::tutorials;
namespace emit = aoc::protocol::emit;
namespace {
struct Sink final : ITutorialSink {
    TutorialPlayer current{"alice", {444, 0, 0}, {222, 60, 1234}};
    std::map<std::string, std::vector<int64_t>> stored;
    std::vector<std::vector<int64_t>> sent;
    int loads = 0, writes = 0, exports = 0, attempts = 0;
    bool read_fails = false, write_fails = false, commit_then_throw = false, export_ok = true, send_ok = true;
    std::optional<TutorialPlayer> player(const std::string&) override { return current; }
    std::vector<int64_t> load(const std::string& id) override {
        ++loads;
        if (read_fails) throw std::runtime_error("test read failure");
        return stored[id];
    }
    std::vector<int64_t> complete(const std::string& id, const std::vector<int64_t>& ids) override {
        ++writes;
        if (write_fails) throw std::runtime_error("test write failure");
        auto after = completed_tutorials(stored[id], ids);
        stored[id] = after;
        if (commit_then_throw) throw std::runtime_error("test ambiguous COMMIT");
        return after;
    }
    bool export_component(const std::string&, const emit::BunchWriter&) override { ++exports; return export_ok; }
    bool send_component(const std::string&, const emit::BunchWriter& block) override {
        ++attempts;
        if (!send_ok) return false;
        aoc::protocol::wire::PacketReader r(block.data(), block.byte_size(), block.bit_pos());
        assert(r.read_bit() == 1 && r.read_bit() == 0);
        assert(r.read_uint64() == current.component.ObjectId && r.read_uint32() == 0 && r.read_uint32() == 0);
        assert(r.read_bit() == 1);
        const auto size = r.read_sip();
        assert(size && *size == r.remaining_bits());
        assert(r.read_bit() == 0 && r.read_sip() == TutorialCodec::kCompletedHandle);
        const auto count = r.read_uint16();
        std::vector<int64_t> ids;
        for (uint16_t i = 0; i < count; ++i) {
            assert(r.read_sip() == i + 1);
            ids.push_back(static_cast<int64_t>(r.read_uint64()));
        }
        assert(r.read_sip() == 0 && r.read_sip() == 0 && !r.overflowed() && r.pos() == block.bit_pos());
        assert(ids == stored[current.character]); // No acknowledgement before the store committed.
        sent.push_back(std::move(ids));
        return true;
    }
};
emit::BunchWriter report(const TutorialPlayer& player, const std::vector<int64_t>& ids, bool by_path = false) {
    emit::BunchWriter parameters;
    parameters.write_bit(!ids.empty());
    if (!ids.empty()) {
        parameters.write_uint16(static_cast<uint16_t>(ids.size()));
        for (const auto id : ids) parameters.write_uint64(static_cast<uint64_t>(id));
    }
    emit::BunchWriter fields;
    fields.write_serialize_int(TutorialCodec::kRemoveField, TutorialCodec::kFieldBound);
    fields.write_sip(parameters.bit_pos());
    fields.write_bit_range(parameters.data(), 0, parameters.bit_pos());
    emit::BunchWriter out;
    out.write_bit(0); out.write_bit(0);
    emit::write_intrepid_guid(out, by_path ? emit::FIntrepidNetworkGUID{1, 0, 0} : player.component);
    if (by_path) {
        out.write_uint8(5);
        emit::write_intrepid_guid(out, player.controller);
        out.write_fstring_ansi(TutorialCodec::kPath);
        out.write_uint32(TutorialCodec::kChecksum);
    }
    out.write_sip(fields.bit_pos()); out.write_bit_range(fields.data(), 0, fields.bit_pos());
    return out;
}
bool call(Tutorials& service, Sink& sink, const std::vector<int64_t>& ids, Tutorials::Clock::time_point now, bool path = false) {
    const auto packet = report(sink.current, ids, path);
    return service.on_block("key", packet.data(), packet.byte_size(), 2, packet.bit_pos(), now);
}
}
int main() {
    const auto now = Tutorials::Clock::time_point{} + std::chrono::seconds(100);
    Sink sink;
    sink.stored["alice"] = {7, 4};
    Tutorials service(sink);
    service.tick("key", now);
    assert(sink.sent == std::vector<std::vector<int64_t>>({{7, 4}}) && sink.exports == 1);
    assert(call(service, sink, {4, 9, 0, -3, 9, 6}, now));
    assert(sink.stored["alice"] == std::vector<int64_t>({7, 4, 9, 6}) && sink.writes == 1);
    const auto delivered = sink.sent.size();
    assert(call(service, sink, {9, 6, 0, -1}, now));
    assert(sink.writes == 1 && sink.sent.size() == delivered);

    sink.send_ok = false;
    assert(call(service, sink, {8}, now));
    assert(sink.sent.size() == delivered && sink.stored["alice"].back() == 8);
    sink.send_ok = true;
    service.tick("key", now);
    assert(sink.sent.back() == sink.stored["alice"] && sink.exports == 1);

    sink.write_fails = true;
    const auto old = sink.stored["alice"];
    const auto old_sent = sink.sent.size();
    assert(call(service, sink, {11}, now));
    assert(sink.stored["alice"] == old && sink.sent.size() == old_sent);
    // First stat delivery can finish after a report was accepted while its store was down. It resets delivery, not progress.
    service.reset_delivery("key");
    service.tick("key", now + std::chrono::seconds(4));
    assert(sink.stored["alice"] == old);
    sink.write_fails = false;
    service.tick("key", now + std::chrono::seconds(5));
    assert(sink.stored["alice"].back() == 11 && sink.sent.back() == sink.stored["alice"] && sink.exports == 2);

    sink.commit_then_throw = true;
    const auto writes = sink.writes;
    assert(call(service, sink, {12}, now + std::chrono::seconds(6)));
    assert(sink.stored["alice"].back() == 12 && sink.sent.back().back() == 11);
    sink.commit_then_throw = false;
    service.tick("key", now + std::chrono::seconds(11));
    assert(sink.writes == writes + 1 && sink.sent.back().back() == 12); // The readback found the ambiguous commit.

    service.forget("key");
    sink.export_ok = false;
    const auto attempts = sink.attempts;
    service.tick("key", now + std::chrono::seconds(12));
    assert(sink.attempts == attempts);
    sink.export_ok = true;
    service.tick("key", now + std::chrono::seconds(12));
    assert(sink.sent.back() == sink.stored["alice"]);
    sink.current.character = "bob";
    sink.read_fails = true;
    const auto loads = sink.loads;
    service.tick("key", now + std::chrono::seconds(13));
    service.tick("key", now + std::chrono::seconds(14));
    assert(sink.loads == loads + 1 && sink.sent.back().back() == 12);
    assert(call(service, sink, {21}, now + std::chrono::seconds(14), true)); // Keep the report through an initial read outage.
    sink.read_fails = false;
    service.tick("key", now + std::chrono::seconds(18));
    assert(sink.sent.back() == std::vector<int64_t>({21}));

    // Default-GUID reports identify their controller/path; an assigned GUID is accepted only after our export.
    service.forget("key");
    assert(call(service, sink, {23}, now + std::chrono::seconds(19), true));
    assert(sink.stored["bob"] == std::vector<int64_t>({21, 23}));
    auto foreign = sink.current;
    foreign.controller.Randomizer += 1;
    const auto wrong = report(foreign, {24}, true);
    assert(!service.on_block("key", wrong.data(), wrong.byte_size(), 2, wrong.bit_pos(), now));
    assert(sink.stored["bob"] == std::vector<int64_t>({21, 23}));

    sink.current.character = "full";
    sink.stored["full"].resize(kMaxCompleted - 1);
    std::iota(sink.stored["full"].begin(), sink.stored["full"].end(), int64_t{1});
    service.tick("key", now + std::chrono::seconds(20));
    const auto before = sink.stored["full"];
    assert(call(service, sink, {9000, 9001}, now + std::chrono::seconds(20)));
    assert(sink.stored["full"] == before); // The whole report was refused, including its first otherwise-fitting id.
    assert(call(service, sink, {9000}, now + std::chrono::seconds(20)));
    assert(sink.stored["full"].size() == kMaxCompleted && sink.stored["full"].back() == 9000);
}
