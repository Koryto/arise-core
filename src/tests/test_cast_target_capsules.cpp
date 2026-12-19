// Mend's homing projectiles need UPrimitiveComponent targets, including
// when they return to the caster. wire fixture cb283618 mend.pcap f1168 names
// target1699270/70/4169808564 beside instigator1699246/70/4169808564.
// The current SDK declares UAbilityInst::Targets as primitive components
// (client type layout); a bare pawn is not a replacement.
#include "features/combat/net/cast_target_capsules.h"

#include "protocol/emit/intrepid_netguid.h"
#include "protocol/wire/ue5_primitives.h"

#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace emit = aoc::protocol::emit;

struct Sink final : aoc::net::ICastTargetCapsuleSink {
    struct Sent {
        std::string viewer;
        emit::BunchWriter bytes;
    };
    uint64_t next = 0x02000000;
    bool allocate_ok = true;
    bool send_ok = true;
    int allocations = 0;
    std::map<std::string, uint64_t> blocks;
    std::vector<std::string> released;
    std::vector<Sent> sent;

    uint64_t allocate_capsule_block(const std::string& key) override {
        ++allocations;
        if (!allocate_ok) return 0;
        const auto [where, inserted] = blocks.try_emplace(key, next);
        if (inserted) next += 256;  // NetGuidAllocator's monotonic block stride.
        return where->second;
    }
    void release_capsule_block(const std::string& key) override {
        assert(blocks.erase(key) == 1);
        released.push_back(key);
    }
    bool send_capsule_export(const std::string& viewer, const emit::BunchWriter& exports) override {
        sent.push_back({viewer, exports});
        return send_ok;
    }
};

bool same(const emit::ObjectReference& a, const emit::ObjectReference& b) {
    return a.object_id == b.object_id && a.server_id == b.server_id && a.randomizer == b.randomizer;
}

void check_export(const emit::BunchWriter& bytes, const emit::ObjectReference& capsule,
                   const emit::ObjectReference& pawn) {
    size_t at = 0;
    const auto u = [&](size_t bits) { return ue5::read_bits(bytes.data(), bytes.byte_size(), at, bits); };
    const auto ref = [&]() {
        const auto value = emit::read_intrepid_guid(bytes.data(), bytes.byte_size(), at);
        return emit::ObjectReference{value.ObjectId, value.ServerId, value.Randomizer};
    };
    assert(u(1) == 0);  // PackageMapExporter: no RepLayout exports.
    assert(u(32) == 1);
    assert(same(ref(), capsule));
    // Existing PlayerBody::build_open -> NpcEmitter::build_class_payload
    // named component shape, npc_emitter.cpp:589-598. No guessed checksum.
    assert(u(8) == 0x03);  // HasPath | NoLoad.
    assert(same(ref(), pawn));
    assert(u(8) == 0x06);  // Bare actor outer, no path/checksum bytes follow.
    const std::string expected = "CollisionCylinder";
    assert(u(32) == expected.size() + 1);
    for (const unsigned char ch : expected) assert(u(8) == ch);
    assert(u(8) == 0);
    assert(at == bytes.bit_pos());  // No class, checksum, terminator or property tail.
}
}  // namespace

int main() {
    using aoc::net::CastTargetCapsules;
    const emit::ObjectReference pawn{0x01000002, 60, 1913438484};
    Sink sink;
    CastTargetCapsules visuals(sink);

    // Owning capsule identity depends on its pawn/viewer, never an ability's class.
    assert(!visuals.own_capsule("", pawn));
    assert(!visuals.own_capsule("viewer-a", {}));
    assert(sink.allocations == 0 && sink.sent.empty());

    // A failed allocation neither exports nor leaves a fake successful ref.
    sink.allocate_ok = false;
    assert(!visuals.own_capsule("viewer-a", pawn));
    assert(sink.sent.empty() && sink.blocks.empty());
    sink.allocate_ok = true;

    // The send fails before a target may reference it. Retry must export
    // the same reserved object instead of minting a new capsule each cast.
    sink.send_ok = false;
    assert(!visuals.own_capsule("viewer-a", pawn));
    assert(sink.blocks.size() == 1 && sink.sent.size() == 1);
    const auto reserved = sink.blocks.begin()->second;
    const emit::ObjectReference expected{reserved, pawn.server_id, pawn.randomizer};
    assert(reserved != pawn.object_id && reserved / 256 != pawn.object_id / 256);
    check_export(sink.sent.back().bytes, expected, pawn);
    const auto attempts = sink.allocations;
    sink.send_ok = true;
    const auto self = visuals.own_capsule("viewer-a", pawn);
    assert(self && same(*self, expected));
    assert(sink.allocations == attempts && sink.sent.size() == 2);
    assert(sink.sent[0].bytes.bit_pos() == sink.sent[1].bytes.bit_pos());
    assert(sink.sent[0].bytes.bytes() == sink.sent[1].bytes.bytes());
    assert(visuals.own_capsule("viewer-a", pawn));
    assert(sink.sent.size() == 2);  // One successful export for this pawn/view.

    // Another viewer is independently exported; forgetting A never retires B.
    const auto other = visuals.own_capsule("viewer-b", pawn);
    assert(other && other->object_id != self->object_id && sink.blocks.size() == 2);
    check_export(sink.sent.back().bytes, *other, pawn);
    visuals.forget("viewer-a");
    assert(sink.blocks.size() == 1 && sink.released.size() == 1);
    visuals.forget("viewer-a");
    assert(sink.released.size() == 1);
    const auto rejoined = visuals.own_capsule("viewer-a", pawn);
    assert(rejoined && rejoined->object_id != self->object_id);

    // A new pawn, server or salt is a new binding, even if the object ID
    // stayed the same. The old capsule must never resolve under its owner.
    auto rotated = pawn;
    rotated.randomizer += 1;
    const auto old_a = *rejoined;
    const auto new_a = visuals.own_capsule("viewer-a", rotated);
    assert(new_a && new_a->object_id != old_a.object_id);
    check_export(sink.sent.back().bytes, *new_a, rotated);
    rotated.server_id += 1;
    const auto next_a = visuals.own_capsule("viewer-a", rotated);
    assert(next_a && next_a->object_id != new_a->object_id);
    check_export(sink.sent.back().bytes, *next_a, rotated);
    rotated.object_id += 256;
    const auto next_pawn = visuals.own_capsule("viewer-a", rotated);
    assert(next_pawn && next_pawn->object_id != next_a->object_id);
    check_export(sink.sent.back().bytes, *next_pawn, rotated);

    // Real teardown clears successful and unsent reservations alike.
    sink.send_ok = false;
    assert(!visuals.own_capsule("viewer-c", pawn));
    assert(sink.blocks.size() == 3);
    visuals.clear();
    assert(sink.blocks.empty());
    const auto releases = sink.released.size();
    visuals.clear();
    assert(sink.released.size() == releases);
    // Every class uses the same native owner primitive and export shape.
    Sink shared;
    CastTargetCapsules shared_visuals(shared);
    for (const std::string viewer : {"Bard", "Cleric", "Fighter", "Mage", "Ranger", "Rogue", "Summoner", "Tank"}) {
        const auto capsule = shared_visuals.own_capsule(viewer, pawn);
        assert(capsule && capsule->object_id != pawn.object_id);
        check_export(shared.sent.back().bytes, *capsule, pawn);
        assert(shared_visuals.own_capsule(viewer, pawn));
    }
    assert(shared.allocations == 8 && shared.sent.size() == 8);
    shared_visuals.clear();
    assert(shared.blocks.empty() && shared.released.size() == 8);
    std::cout << "test_cast_target_capsules: all assertions passed\n";
}
