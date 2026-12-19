#include "features/combat/net/hit_confirmation_cohort.h"

#undef NDEBUG
#include <cassert>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace emit = aoc::protocol::emit;
using Codec = emit::HitConfirmationCodec;
using Cohort = aoc::net::HitConfirmationCohort;

std::vector<uint8_t> bytes_of_hex(const std::string& hex) {
    std::vector<uint8_t> out;
    for (size_t at = 0; at < hex.size(); at += 2)
        out.push_back(static_cast<uint8_t>(std::stoul(hex.substr(at, 2), nullptr, 16)));
    return out;
}

void rejected(const std::function<void()>& call) {
    bool threw = false;
    try { call(); } catch (const std::exception&) { threw = true; }
    assert(threw);
}

emit::HitInstance one(emit::HitInstance header, emit::HitTarget target) {
    header.target = std::move(target);
    header.additional_targets.clear();
    return header;
}

// wire fixture cb283618, classes/tank/aoc_tank_ability_rotation_20260212_142315.pcap,
// blob2469595d43e686af79d5bea323c8afab9b867b88, frame407/channel3/field171.
// Captured originals must reconstruct their complete native FHitInst byte for
// byte, not one new instance for each actor.
const auto kInciting = bytes_of_hex(
    "a1f4c6368ee92954795681b14e630000b72c55ddf1b78c1978565eac4e6300000000000036b513000000000034000000241d5ef3"
    "36b513000000000034000000241d5ef3029ea80300000000801900000059e1e73124b6f8b6477794608c446e8bf4e890200abf868"
    "7664464a0134a783740f7f5df296265440030e71fb74a5472dba4ed9fb067e51feb340600e0dd4d27ecdd4d270c000000000000"
    "00000044a20e00000000006600000064859fc7aaae8af68ce15182e1a046e719a54382ea5861ca9e4e9181e0a8270e1324c77f3a7"
    "d57603b789b7f3541ec8e6d67d07fc29e957facd318008077379db077379d30000000000000000000080000000000000000");
}

int main() {
    const auto captured = Codec::decode(kInciting.data(), kInciting.size());
    assert(captured.additional_targets.size() == 1);
    const auto first = one(captured, captured.target);
    const auto second = one(captured, captured.additional_targets.front());
    {
        Cohort cohort(captured.instance);
        cohort.add_original("owner", first);
        cohort.add_original("owner", second);
        const auto sent = cohort.take();
        assert(sent.size() == 1 && sent.front().viewer == "owner");
        assert(Codec::bytes_of(sent.front().hit) == kInciting);
        assert(cohort.empty());
        rejected([&] { cohort.add_original("owner", first); });
        rejected([&] { (void)cohort.take(); });
    }

    // Native original array order survives interleaved admission. Redirects
    // append after ALL originals, including separate entries to one protector.
    // Requested/effective values, shields, miss flags and hit mods come from
    // actual admission; collection does not price or normalize them.
    auto share = first;
    share.target.component = {900, 73, 123};
    share.target.flags = emit::kHitRedirect | emit::kHitBlock;
    share.target.stat_mods = {{101, -50.f, -10.f}, {102, -3.f, -2.f}};
    share.target.hit_mods = {{103, {900, 73, 123}}};
    auto missed_share = share;
    missed_share.target.flags = emit::kHitRedirect | emit::kHitMiss;
    missed_share.target.stat_mods.clear();
    missed_share.target.hit_mods.clear();
    {
        Cohort cohort(captured.instance);
        cohort.add_original("owner", first);
        cohort.append_redirect("owner", share);
        cohort.add_original("owner", second);
        cohort.append_redirect("owner", missed_share);

        // A second connection has its own already resolved source references
        // and prediction header. It sees only the targets explicitly admitted
        // for it, while the cohort instance id remains the same.
        auto remote_second = second;
        remote_second.instigator = {501, 22, 89};
        remote_second.source = {502, 22, 90};
        remote_second.unnamed_first = false;
        remote_second.unnamed_second = true;
        auto remote_share = one(remote_second, share.target);
        cohort.append_redirect("remote", remote_share);
        cohort.add_original("remote", remote_second);
        const auto sent = cohort.take();
        assert(sent.size() == 2);
        const auto& own = sent[0].hit;
        assert(sent[0].viewer == "owner" && own.instance == captured.instance);
        assert(own.target.component.ObjectId == first.target.component.ObjectId);
        assert(own.additional_targets.size() == 3);
        assert(own.additional_targets[0].component.ObjectId == second.target.component.ObjectId);
        assert(own.additional_targets[1].component.ObjectId == 900);
        assert(own.additional_targets[2].component.ObjectId == 900);
        assert(own.additional_targets[1].stat_mods[0].value == -50.f);
        assert(own.additional_targets[1].stat_mods[0].effective == -10.f);
        assert(own.additional_targets[1].stat_mods[1].record == 102);
        assert(own.additional_targets[1].hit_mods[0].owner.Randomizer == 123);
        assert(own.additional_targets[2].flags == (emit::kHitRedirect | emit::kHitMiss));
        assert(own.additional_targets[2].stat_mods.empty());
        const auto& remote = sent[1].hit;
        assert(sent[1].viewer == "remote" && remote.instance == own.instance);
        assert(remote.instigator.ObjectId == 501 && remote.source.ObjectId == 502);
        assert(!remote.unnamed_first && remote.unnamed_second);
        assert(remote.target.component.ObjectId == second.target.component.ObjectId);
        assert(remote.additional_targets.size() == 1);
        const auto raw = Codec::bytes_of(own);
        const auto decoded = Codec::decode(raw.data(), raw.size());
        assert(decoded.additional_targets.size() == 3);
        assert(Codec::bytes_of(decoded) == raw);
    }

    // Header changes cannot silently fold a recursive child or another
    // actual hit into this instance, even when it names the same target.
    {
        Cohort cohort(captured.instance);
        cohort.add_original("owner", first);
        const auto changed = [&](const std::function<void(emit::HitInstance&)>& mutate) {
            auto other = second;
            mutate(other);
            rejected([&] { cohort.add_original("owner", other); });
        };
        changed([](auto& hit) { ++hit.instance; });
        changed([](auto& hit) { ++hit.source_type; });
        changed([](auto& hit) { ++hit.source_record; });
        changed([](auto& hit) { ++hit.hit_record; });
        changed([](auto& hit) { hit.pvp_force = !hit.pvp_force; });
        changed([](auto& hit) { ++hit.instigator.ObjectId; });
        changed([](auto& hit) { ++hit.instigator.ServerId; });
        changed([](auto& hit) { ++hit.instigator.Randomizer; });
        changed([](auto& hit) { ++hit.source.ObjectId; });
        changed([](auto& hit) { ++hit.source.ServerId; });
        changed([](auto& hit) { ++hit.source.Randomizer; });
        changed([](auto& hit) { hit.unnamed_first = !hit.unnamed_first; });
        changed([](auto& hit) { hit.unnamed_second = !hit.unnamed_second; });
        changed([&](auto& hit) { hit.additional_targets = {first.target}; });
        changed([](auto& hit) { hit.target.flags |= emit::kHitRedirect; });
        rejected([&] { cohort.append_redirect("owner", second); });
        rejected([&] { cohort.add_original("", second); });
        auto foreign = second;
        ++foreign.hit_record;
        rejected([&] { cohort.add_original("another viewer", foreign); });
        const auto sent = cohort.take();
        assert(sent.size() == 1 && sent[0].hit.additional_targets.empty());
        assert(Codec::bytes_of(sent[0].hit) == Codec::bytes_of(first));
    }

    // Native bound is forty entries, including shares. A rejected forty-first
    // leaves the accepted cohort intact; another scope cannot inherit it.
    {
        Cohort cohort(captured.instance);
        cohort.add_original("owner", first);
        for (size_t index = 1; index < Codec::kMaxTargets; ++index)
            cohort.append_redirect("owner", share);
        rejected([&] { cohort.add_original("owner", second); });
        const auto sent = cohort.take();
        assert(sent.front().hit.additional_targets.size() == 39);
        assert(!Codec::bytes_of(sent.front().hit).empty());
        Cohort next(captured.instance + 1);
        assert(next.empty() && next.take().empty());
    }

    // A visible protector can have a target even if no original recipient is
    // visible. Null source/primitive references remain literal input, and a
    // zero input instance adopts the explicitly allocated canonical id.
    {
        Cohort cohort(captured.instance);
        auto visible = missed_share;
        visible.instance = 0;
        visible.source = {};
        visible.target.component = {};
        cohort.append_redirect("protector", visible);
        const auto sent = cohort.take();
        assert(sent.size() == 1 && sent[0].hit.instance == captured.instance);
        assert(sent[0].hit.source.is_default() && sent[0].hit.target.component.is_default());
        assert(sent[0].hit.additional_targets.empty());
    }
}
