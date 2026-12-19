#pragma once
// The entries of a work queue that belong to one connection, taken out of it.
//
// For the queues whose items carry the `client_key` they will be sent to: the
// lingering-zone actor queue (`GameServer::zone_actors_`) and the GM spawn
// book's (`GmSpawnBook::forget_connection`, net/npc/gm_spawn_book.h). A
// same-port reconnect within the drain's window would otherwise be sent an
// actor open meant for the connection before it, on a channel it never agreed
// to. Kept apart from connection_teardown.h, which brings in the client table
// and the world state, so that the small libraries that hold such a queue do
// not have to.
#include <algorithm>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace aoc::net {

/// Every item of `queue` whose `client_key` is `key`, moved out of it and
/// returned, the rest left in their order. A stable partition rather than
/// `remove_if`: the tail past the returned iterator is only well defined as
/// "the elements that failed the predicate" under partition, which is what
/// the move out of it needs.
template <typename Item>
std::vector<Item> take_connection(std::vector<Item>& queue, const std::string& key) {
    std::vector<Item> taken;
    auto keep = std::stable_partition(queue.begin(), queue.end(),
                                      [&](const Item& item) { return item.client_key != key; });
    std::move(keep, queue.end(), std::back_inserter(taken));
    queue.erase(keep, queue.end());
    return taken;
}

}  // namespace aoc::net
