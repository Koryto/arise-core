#include "features/combat/net/hit_transaction.h"
#include "world/character.h"
#include "protocol/emit/hit_confirmation_codec.h"

#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace aoc;
namespace emit = protocol::emit;

struct Body {
    float health = 200, stamina = 0, shield = 0;
    bool guarding = false;
};

combat::NativeHitEvent admitted(std::vector<uint64_t> actors = {1, 2, 3}) {
    combat::NativeHitEvent hit;
    hit.instigator_actor = 10;
    hit.source_actor = 11;
    for (const auto actor : actors) {
        combat::NativeHitTarget row;
        row.actor = actor;
        row.valid = true;
        hit.targets.push_back(std::move(row));
    }
    return hit;
}

struct Sink final : net::IHitTransactionSink {
    std::map<uint64_t, Body> bodies{{1, {}}, {2, {}}, {3, {100, 10, 20, true}}, {4, {}}};
    std::map<uint64_t, uint64_t> protectors{{1, 3}, {2, 3}};
    std::map<uint64_t, float> retained{{1, .7f}, {2, .7f}};
    std::map<uint64_t, int> applications;
    std::vector<std::string> order;
    std::vector<size_t> committed_original_indices;
    std::vector<combat::NativeHitTarget> committed_requests;
    std::vector<uint64_t> child_actors;
    std::optional<size_t> unknown_original, unknown_redirect;
    std::set<size_t> original_misses, redirect_misses;
    std::map<uint64_t, uint64_t> incoming_kills;
    std::set<uint64_t> rejected_at_apply;
    std::vector<uint64_t> admission_checks;
    std::vector<uint64_t> target_phases, spawn_fire_checks;
    bool permit_null_target = false;
    std::optional<size_t> invalid_prepared_actor;
    bool source_known = true, duplicate_share = false, payload_mismatch = false;
    bool illegal_redirect_payload = false;
    float source_power = 100, frozen_power = 0;
    size_t expected_prepares = 0, prepared_originals = 0;
    int mutations = 0, freezes = 0, owner_calls = 0, reaction_calls = 0, child_calls = 0, views = 0;

    void read_price() const { assert(mutations == 0); }

    bool freeze_source(const combat::NativeHitEvent& hit) override {
        read_price();
        ++freezes;
        order.push_back("freeze");
        frozen_power = source_power;
        expected_prepares = std::count_if(hit.targets.begin(), hit.targets.end(), [](const auto& row) {
            return !(row.flags & emit::kHitMiss);
        });
        return source_known;
    }

    net::PreparedHitTarget price(combat::NativeHitTarget row, float ratio, bool redirect) {
        read_price();
        const auto& body = bodies.at(row.actor);
        const bool guarded = body.guarding && body.stamina > 0;
        if (guarded) row.flags |= emit::kHitBlock | emit::kHitActiveBlock;
        const float health = -frozen_power * (guarded ? .5f : 1.f) * ratio;
        row.stat_mods = {{world::kHealthStat, health}};
        if (guarded) row.stat_mods.emplace_back(world::kStaminaStat, -10.f * ratio);
        net::PreparedHitTarget result{std::move(row)};
        if (!redirect) {
            net::PreparedHitPayload payload;
            payload.actor = result.requested.actor;
            payload.hit_record = 99;
            payload.applications.push_back({123, "prepared effect", 1});
            result.payload = std::move(payload);
        }
        return result;
    }

    std::optional<net::PreparedHitTarget> prepare_original(
        size_t index, const combat::NativeHitEvent& hit) override {
        read_price();
        order.push_back("original " + std::to_string(index));
        ++prepared_originals;
        if (unknown_original == index) return std::nullopt;
        auto row = hit.targets.at(index);
        assert(!(row.flags & emit::kHitMiss)); // known Miss bypasses this method
        if (original_misses.contains(index)) {
            row.flags |= emit::kHitMiss;
            return net::PreparedHitTarget{std::move(row)};
        }
        if (!row.valid) return net::PreparedHitTarget{std::move(row)};
        auto result = price(std::move(row), 1.f, false);
        if (invalid_prepared_actor == index) ++result.requested.actor;
        if (payload_mismatch) ++result.payload->actor;
        return result;
    }

    std::optional<net::PreparedHitRedirects> prepare_redirects(
        size_t index, const std::vector<net::PreparedHitTarget>& originals) override {
        read_price();
        assert(prepared_originals == expected_prepares);
        order.push_back("redirect " + std::to_string(index));
        if (unknown_redirect == index) return std::nullopt;
        const auto actor = originals.at(index).requested.actor;
        net::PreparedHitRedirects result;
        if (const auto ratio = retained.find(actor); ratio != retained.end())
            result.retained_ratio = ratio->second;
        if (const auto protector = protectors.find(actor); protector != protectors.end()) {
            combat::NativeHitTarget row;
            row.actor = protector->second;
            row.valid = true;
            row.flags = emit::kHitRedirect;
            auto share = redirect_misses.contains(index)
                ? net::PreparedHitTarget{std::move(row)}
                : price(std::move(row), 1.f - result.retained_ratio, true);
            if (redirect_misses.contains(index)) share.requested.flags |= emit::kHitMiss;
            if (illegal_redirect_payload) {
                net::PreparedHitPayload payload;
                payload.actor = share.requested.actor;
                payload.applications.push_back({123, "forbidden redirect effect", 1});
                share.payload = std::move(payload);
            }
            result.shares.push_back(std::move(share));
            if (duplicate_share) result.shares.push_back(result.shares.front());
        }
        return result;
    }

    bool admit_application(const net::PreparedHitTarget& target) override {
        admission_checks.push_back(target.requested.actor);
        order.push_back("admit " + std::to_string(target.requested.actor));
        // These fixture attack records require live actual components.
        // Another native record may explicitly permit a null target.
        return (!target.requested.valid ? permit_null_target : bodies.at(target.requested.actor).health > 0)
            && !rejected_at_apply.contains(target.requested.actor);
    }

    net::CommittedHitTarget commit(const net::PreparedHitTarget& target) override {
        assert(prepared_originals == expected_prepares);
        assert(views == 0 && owner_calls == 0 && reaction_calls == 0 && child_calls == 0);
        target_phases.push_back(target.requested.actor);
        order.push_back("target " + std::to_string(target.requested.actor));
        // This represents the native per-target phase, not a fabricated
        // stat/nonstat application for an accepted Miss or null component.
        if (!target.requested.valid || (target.requested.flags & emit::kHitMiss)) {
            spawn_fire_checks.push_back(target.requested.actor);
            order.push_back("spawn/fire " + std::to_string(target.requested.actor));
            return {};
        }
        ++mutations;
        order.push_back("commit " + std::to_string(target.requested.actor));
        committed_original_indices.push_back(target.original_index);
        committed_requests.push_back(target.requested);
        auto& body = bodies.at(target.requested.actor);
        net::CommittedHitTarget result;
        for (const auto& [stat, value] : target.requested.stat_mods) {
            float effective = 0;
            if (stat == world::kHealthStat) {
                const float shielded = std::min(body.shield, -value);
                body.shield -= shielded;
                const auto before = body.health;
                body.health = std::max(0.f, body.health + value + shielded);
                effective = body.health - before;
                if (before > 0 && body.health == 0) result.flags |= emit::kHitLethal;
            } else if (stat == world::kStaminaStat) {
                const auto before = body.stamina;
                body.stamina = std::max(0.f, body.stamina + value);
                effective = body.stamina - before;
            }
            result.effective_stat_mods.emplace_back(stat, effective);
        }
        // Model an accepted row's synchronous incoming reaction BEFORE
        // the payload. All prices are already frozen; later admission
        // must observe this death even when the later row is a Miss.
        if (const auto killed = incoming_kills.find(target.requested.actor); killed != incoming_kills.end())
            bodies.at(killed->second).health = 0;
        if (target.payload) {
            for (const auto& effect : target.payload->applications)
                applications[target.requested.actor] += effect.stacks;
        }
        spawn_fire_checks.push_back(target.requested.actor);
        order.push_back("spawn/fire " + std::to_string(target.requested.actor));
        return result;
    }

    std::optional<world::EffectTargetView> live_view(uint64_t actor) override {
        assert(owner_calls == 0 && reaction_calls == 0 && child_calls == 0);
        ++views;
        order.push_back("view " + std::to_string(actor));
        world::EffectTargetView view;
        view.health = bodies.at(actor).health;
        view.max_health = 200;
        return view;
    }

    void owner_hits(const combat::NativeHitEvent& hit) override {
        assert(++owner_calls == 1 && reaction_calls == 0 && child_calls == 0);
        assert(target_phases.size() == hit.targets.size());
        assert(spawn_fire_checks == target_phases);
        order.push_back("owner");
        for (const auto& row : hit.targets)
            if (row.valid) assert(row.view && row.view->health == bodies.at(row.actor).health);
        // A source buff granted by OwnerHits affects the next hit. It cannot
        // reprice a later original or a shared protector in this hit.
        source_power *= 2;
    }
    void hit_reactions(const combat::NativeHitEvent&) override {
        assert(owner_calls == 1 && ++reaction_calls == 1 && child_calls == 0);
        order.push_back("reactions");
    }
    void dispatch_recursive_hits(const std::vector<net::PreparedHitTarget>& rows,
                           const combat::NativeHitEvent& hit) override {
        assert(owner_calls == 1 && reaction_calls == 1 && ++child_calls == 1);
        assert(rows.size() == hit.targets.size());
        order.push_back("recursive");
        child_actors = hit.reaction_actors();
    }
};

void near(float actual, float expected) { assert(std::abs(actual - expected) < .0001f); }

void untouched(const Sink& sink) {
    assert(sink.mutations == 0 && sink.applications.empty());
    assert(sink.target_phases.empty() && sink.spawn_fire_checks.empty());
    assert(sink.owner_calls == 0 && sink.reaction_calls == 0 && sink.child_calls == 0 && sink.views == 0);
    assert(sink.source_power == 100 && sink.bodies.at(3).stamina == 10);
}
}

int main() {
    // Three originals include the shared protector. Its original Guard cost
    // exhausts Stamina before either share is applied. Both shares retain
    // their independently prepared Guard price; shield/effective values are
    // measured at each commit. ALL source/Guard reads precede that mutation.
    {
        Sink sink;
        const auto hit = net::HitTransaction::apply(admitted(), sink);
        assert(hit && hit->targets.size() == 5);
        assert(hit->instigator_actor == 10 && hit->source_actor == 11);
        assert((sink.committed_original_indices == std::vector<size_t>{0, 1, 2, 0, 1}));
        assert((hit->reaction_actors() == std::vector<uint64_t>{1, 2, 3}));
        assert(hit->targets[3].actor == 3 && hit->targets[4].actor == 3);
        for (size_t index = 2; index < hit->targets.size(); ++index)
            assert((hit->targets[index].flags & (emit::kHitBlock | emit::kHitActiveBlock))
                == (emit::kHitBlock | emit::kHitActiveBlock));
        assert(hit->targets[3].flags & emit::kHitRedirect);
        near(hit->stat_value(world::kHealthStat), -220.f);
        near(*hit->effective_stat_value(world::kHealthStat), -200.f);
        near(*hit->effective_stat_value(world::kStaminaStat), -10.f);
        near(hit->stat_value(world::kStaminaStat), -16.f);
        near(sink.bodies.at(3).health, 40.f);
        assert(sink.bodies.at(3).stamina == 0);
        near(hit->targets[2].view->health, 40.f); // final live view, not its immediate post-original70
        assert((sink.applications == std::map<uint64_t, int>{{1, 1}, {2, 1}, {3, 1}}));
        assert(sink.owner_calls == 1 && sink.reaction_calls == 1 && sink.child_calls == 1);
        assert(sink.source_power == 200 && sink.freezes == 1);
        const auto first_commit = std::find(sink.order.begin(), sink.order.end(), "commit 1");
        assert(first_commit != sink.order.end());
        assert(std::find(first_commit, sink.order.end(), "original 2") == sink.order.end());
        assert(std::find(first_commit, sink.order.end(), "redirect 2") == sink.order.end());
        assert((sink.target_phases == std::vector<uint64_t>{1, 2, 3, 3, 3}));
        assert(sink.order[sink.order.size() - 3] == "owner");
        assert(sink.order[sink.order.size() - 2] == "reactions");
        assert(sink.order.back() == "recursive");
        const auto owner = std::find(sink.order.begin(), sink.order.end(), "owner");
        assert(owner != sink.order.end());
        assert(std::none_of(owner, sink.order.end(), [](const auto& item) {
            return item.starts_with("spawn/fire ");
        }));
    }

    // Every unknown original or late redirect price aborts before any pool,
    // effect, reaction or child mutation, including a prepared earlier row.
    for (size_t index = 0; index < 3; ++index) {
        Sink sink;
        sink.unknown_original = index;
        assert(!net::HitTransaction::apply(admitted(), sink));
        untouched(sink);
        Sink redirect;
        redirect.unknown_redirect = index;
        assert(!net::HitTransaction::apply(admitted(), redirect));
        untouched(redirect);
    }
    {
        Sink sink;
        sink.source_known = false;
        assert(!net::HitTransaction::apply(admitted(), sink));
        assert(sink.prepared_originals == 0);
        untouched(sink);
    }

    // Known and freshly priced Misses stay in the complete native array and
    // RecursiveHit dispatch. No unknown payload/redirect lookup or pool
    // cost is needed for them. Every accepted row still reaches the native
    // per-target Spawn/Fire phase. A redirected Miss is another raw target.
    {
        auto input = admitted();
        input.targets[0].flags = emit::kHitMiss | emit::kHitCrit;
        Sink sink;
        sink.unknown_original = 0;
        sink.unknown_redirect = 0;
        sink.original_misses.insert(1);
        const auto hit = net::HitTransaction::apply(input, sink);
        assert(hit && hit->targets.size() == 3 && sink.mutations == 1);
        assert(sink.prepared_originals == 2);
        assert(hit->targets[0].flags == (emit::kHitMiss | emit::kHitCrit));
        assert(hit->targets[0].stat_mods.empty() && hit->targets[1].stat_mods.empty());
        assert(hit->reaction_actors().size() == 3 && sink.child_actors.size() == 3);
        assert(sink.applications.size() == 1 && sink.applications.at(3) == 1);
        assert((sink.target_phases == std::vector<uint64_t>{1, 2, 3}));
        assert(sink.spawn_fire_checks == sink.target_phases);
        assert(hit->targets[0].effective_stat_mods.empty()
            && hit->targets[1].effective_stat_mods.empty());
    }
    {
        Sink sink;
        sink.redirect_misses.insert(0);
        const auto hit = net::HitTransaction::apply(admitted(), sink);
        assert(hit && hit->targets.size() == 5 && sink.mutations == 4);
        assert(hit->targets[3].flags == (emit::kHitRedirect | emit::kHitMiss));
        assert(hit->targets[3].stat_mods.empty());
        assert(hit->targets[3].effective_stat_mods.empty());
        assert(hit->reaction_actors().size() == 3);
        assert((sink.target_phases == std::vector<uint64_t>{1, 2, 3, 3, 3}));
        assert(sink.spawn_fire_checks == sink.target_phases);
    }

    // The final native count removes a zero-retained original after the
    // admitted share is prepared. Share order and original ancestry survive.
    {
        Sink sink;
        sink.retained[1] = 0;
        sink.retained[2] = 1;
        sink.protectors.erase(2);
        const auto hit = net::HitTransaction::apply(admitted({1, 2}), sink);
        assert(hit && hit->targets.size() == 2);
        assert(hit->targets[0].actor == 2 && hit->targets[1].actor == 3);
        assert((sink.committed_original_indices == std::vector<size_t>{1, 0}));
        assert((hit->reaction_actors() == std::vector<uint64_t>{2}));
        assert(!sink.applications.contains(1) && sink.applications.at(2) == 1);
    }

    // Native float remainder scales every requested original mod, including
    // Guard Stamina, exactly once. The payload is prepared once and applied
    // once rather than being priced again against depleted Stamina.
    {
        Sink sink;
        sink.source_power = 123.4567f;
        sink.protectors = {{3, 4}};
        sink.retained = {{3, .7f}};
        const auto hit = net::HitTransaction::apply(admitted({3}), sink);
        assert(hit && hit->targets.size() == 2);
        assert(hit->targets[0].stat_mods[0].second == (-123.4567f * .5f) * .7f);
        assert(hit->targets[0].stat_mods[1].second == -10.f * .7f);
        assert(sink.applications.at(3) == 1 && sink.prepared_originals == 1);
    }

    // This attack's apply gate drops invalid components. Duplicate actual
    // recipients remain ordered and distinct in the accepted array.
    {
        auto input = admitted({1, 4, 1});
        input.targets[1].valid = false;
        Sink sink;
        sink.protectors.clear();
        sink.retained.clear();
        const auto hit = net::HitTransaction::apply(input, sink);
        assert(hit && hit->targets.size() == 2 && hit->targets[1].valid);
        assert((hit->reaction_actors() == std::vector<uint64_t>{1}));
        assert(sink.mutations == 2 && sink.owner_calls == 1 && sink.child_calls == 1);
    }

    // Null components are not universally dropped: native EA25 asks the
    // actual record's requirement with null target. An explicit permitting
    // gate retains that raw row while still skipping its stat application.
    {
        auto input = admitted({4}); input.targets.front().valid = false;
        Sink sink; sink.protectors.clear(); sink.retained.clear(); sink.permit_null_target = true;
        const auto hit = net::HitTransaction::apply(input, sink);
        assert(hit && hit->targets.size() == 1 && !hit->targets.front().valid);
        assert(sink.mutations == 0 && sink.child_actors.empty());
        assert((sink.target_phases == std::vector<uint64_t>{4}));
        assert(sink.spawn_fire_checks == sink.target_phases);
        assert(hit->targets.front().effective_stat_mods.empty());
    }

    // Incoming reactions can kill later recipients after ALL preparation.
    // Miss never bypasses type/life/record admission in ApplyCreatedHit.
    for (const bool later_miss : {false, true}) {
        auto input = admitted({1, 2});
        if (later_miss) input.targets[1].flags = emit::kHitMiss;
        Sink sink; sink.protectors.clear(); sink.retained.clear(); sink.incoming_kills = {{1, 2}};
        const auto hit = net::HitTransaction::apply(input, sink);
        assert(hit && hit->targets.size() == 1 && hit->targets.front().actor == 1);
        assert((sink.admission_checks == std::vector<uint64_t>{1, 2}));
        assert((sink.child_actors == std::vector<uint64_t>{1}));
        assert(sink.mutations == 1 && !sink.applications.contains(2));
        assert((sink.target_phases == std::vector<uint64_t>{1}));
        assert(sink.spawn_fire_checks == sink.target_phases);
        near(hit->stat_value(world::kHealthStat), -100);
        assert(sink.owner_calls == 1 && sink.reaction_calls == 1 && sink.child_calls == 1);
    }

    // A protector killed by the first original's reaction loses its later
    // prepared shares. The original's already scaled request is retained;
    // delivery rejection does not restore its CreateHit redirect fraction.
    {
        Sink sink; sink.incoming_kills = {{1, 3}};
        const auto hit = net::HitTransaction::apply(admitted({1, 2}), sink);
        assert(hit && hit->targets.size() == 2 && sink.mutations == 2);
        assert((sink.admission_checks == std::vector<uint64_t>{1, 2, 3, 3}));
        near(hit->stat_value(world::kHealthStat), -140);
        assert((sink.child_actors == std::vector<uint64_t>{1, 2}));
    }

    // Known complete preparation followed by zero accepted rows is a
    // known empty event. Owner/full-hit callbacks still run once; child
    // dispatch sees zero rows and cannot revive rejected recipients.
    {
        Sink sink; sink.protectors.clear(); sink.retained.clear(); sink.rejected_at_apply = {1, 2};
        const auto hit = net::HitTransaction::apply(admitted({1, 2}), sink);
        assert(hit && hit->targets.empty());
        assert(sink.mutations == 0 && sink.views == 0 && sink.applications.empty());
        assert(sink.owner_calls == 1 && sink.reaction_calls == 1 && sink.child_calls == 1);
        assert(sink.child_actors.empty() && sink.source_power == 200);
        assert(sink.target_phases.empty() && sink.spawn_fire_checks.empty());
    }

    // Reject malformed plans before the first mutation. The Sink's optional
    // preparation result is the authority for all catalog/payload metadata.
    for (int malformed = 0; malformed < 7; ++malformed) {
        Sink sink;
        if (malformed == 0) sink.retained[1] = std::numeric_limits<float>::quiet_NaN();
        if (malformed == 1) sink.retained[1] = -1;
        if (malformed == 2) sink.retained[1] = 1.1f;
        if (malformed == 3) sink.duplicate_share = true;
        if (malformed == 4) sink.invalid_prepared_actor = 2;
        if (malformed == 5) sink.payload_mismatch = true;
        if (malformed == 6) sink.illegal_redirect_payload = true;
        assert(!net::HitTransaction::apply(admitted(), sink));
        untouched(sink);
    }
    {
        Sink sink;
        assert(!net::HitTransaction::apply(admitted({}), sink));
        assert(sink.freezes == 0);
        untouched(sink);
    }
    {
        auto input = admitted({1});
        input.targets.resize(41, input.targets.front());
        Sink sink;
        assert(!net::HitTransaction::apply(input, sink));
        assert(sink.freezes == 0);
        untouched(sink);
    }
    {
        Sink sink;
        auto input = admitted(std::vector<uint64_t>(21, 1)); //21 originals+21shares >40
        assert(!net::HitTransaction::apply(input, sink));
        untouched(sink);
    }
}
