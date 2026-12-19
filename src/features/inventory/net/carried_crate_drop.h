#pragma once
// A carried crate comes off the back once and becomes a ground crate once.
// A lost database reply leaves that transfer pending until an authoritative
// inventory and ownership read proves whether the removal committed. Pending
// transfers belong to the server, not a connection, pawn or death ledger.
#include "items/inventory.h"
#include "protocol/net_guid_allocator.h"
#include "world/dropped_crates.h"

#include <chrono>
#include <map>
#include <optional>
#include <string>

namespace aoc::net {

struct CarriedCrateDropRequest {
    std::string owner_id, name, class_name;
    aoc::items::ItemInstance item;
    aoc::world::CrateLanding landing;
    aoc::protocol::PlayerNetGuidBlock allocation;
    std::string guid_key, via;
    bool died = false;
};

struct CarriedCrateRemoval {
    std::optional<aoc::items::InventorySnapshot> after;
    bool outcome_unknown = false;
    std::string why;
    // A definite refusal a fresh read can clear: another writer's revision got there first (AR002).
    bool stale = false;
};

struct CarriedCrateRead {
    std::optional<aoc::items::InventorySnapshot> inventory;
    // Missing means the ownership registry could not be read. A false answer
    // is proof only alongside the exact inventory removal in the same snapshot.
    std::optional<bool> instance_registered;
    // The registration the registry holds is the crate's own row of
    // item.ground_crates, which a durable removal writes in its transaction
    // and whose insert registers the crate (#646, migration 190): after a
    // commit the crate is registered, by that row. Only meaningful with
    // instance_registered true; a registration anywhere else (another
    // owner's bags, another table) leaves this false.
    bool registered_by_ground_row = false;
};

struct CarriedCrateDropResult {
    enum class State { NotPending, Dropped, StillCarried, Unresolved };
    State state = State::NotPending;
    std::optional<aoc::items::InventorySnapshot> after;
    std::string why;
    // StillCarried with nothing committed, for a reason a later try can clear:
    // a read proved an unknown removal outcome uncommitted, or the removal met
    // another writer's revision. A definite refusal leaves this false.
    bool try_again = false;
};

class ICarriedCrateDropSink {
public:
    virtual ~ICarriedCrateDropSink() = default;
    virtual CarriedCrateRemoval remove_carried(const CarriedCrateDropRequest& request) = 0;
    virtual CarriedCrateRead reread_carried(const CarriedCrateDropRequest& request) = 0;
    // True immediately after insertion. A false answer or exception must mean
    // no ground insertion; notifications and logging belong to notify_published.
    virtual bool publish_ground(const CarriedCrateDropRequest& request) = 0;
    virtual void release_allocation(const CarriedCrateDropRequest& request) = 0;
    virtual void notify_published(const CarriedCrateDropRequest& request,
                                  const aoc::items::InventorySnapshot& before,
                                  const aoc::items::InventorySnapshot& after) = 0;
};

class CarriedCrateDrop {
public:
    using TimePoint = std::chrono::steady_clock::time_point;
    explicit CarriedCrateDrop(ICarriedCrateDropSink& sink) : sink_(sink) {}
    CarriedCrateDropResult begin(const CarriedCrateDropRequest& request,
                                 const aoc::items::InventorySnapshot& before, TimePoint now);
    CarriedCrateDropResult retry(const std::string& owner_id, TimePoint now);
    void tick(TimePoint now);
    bool pending(const std::string& owner_id) const { return pending_.contains(owner_id); }
    // Allow the one initial removal, then pin proof until publication/refusal.
    bool writes_blocked(const std::string& owner_id) const;

private:
    struct Pending {
        CarriedCrateDropRequest request;
        aoc::items::InventorySnapshot before, expected;
        TimePoint next_retry;
        bool removing = true;
    };
    using PendingIterator = std::map<std::string, Pending>::iterator;
    CarriedCrateDropResult publish(PendingIterator transfer,
                                   aoc::items::InventorySnapshot after, TimePoint now);
    CarriedCrateDropResult unresolved(PendingIterator transfer, TimePoint now, std::string why);
    CarriedCrateDropResult still_carried(PendingIterator transfer, std::string why, bool try_again);
    void release(const CarriedCrateDropRequest& request) noexcept;

    ICarriedCrateDropSink& sink_;
    // All calls run under GameServer::client_mu_. No connection teardown erases
    // this state: an unread store must not discard the original crate candidate.
    std::map<std::string, Pending> pending_;
};

}  // namespace aoc::net
