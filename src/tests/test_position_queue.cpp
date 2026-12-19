// The position writer's queue (net/character/position_queue.h): the latest position per character, and nothing else
// is coalesced. No database needed.
#include "net/character/position_queue.h"

#include <iostream>
#include <stdexcept>
#include <string>

using aoc::net::CharacterPosition;
using aoc::net::PositionQueue;

namespace {
void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}
}  // namespace

int main() {
    try {
        PositionQueue queue;
        check(queue.take().empty(), "a new queue is empty");

        // A newer position replaces an older unwritten one; another character's is its own entry.
        check(queue.put("anna", "verra", {1, 2, 3}), "a valid position is queued");
        check(queue.put("anna", "verra", {4, 5, 6}), "a second one for the same character is queued");
        check(queue.put("bert", "verra", {7, 8, 9}), "another character is queued");
        check(queue.size() == 2, "two characters, two entries");
        auto taken = queue.take();
        check(taken.size() == 2 && taken.at("anna").position == CharacterPosition({4, 5, 6}), "the newer position won");
        check(taken.at("bert").position == CharacterPosition({7, 8, 9}), "the other character is untouched");
        check(queue.size() == 0 && queue.take().empty(), "the swap leaves the queue empty");
        std::cout << "  [ok] the newest position per character wins and the swap empties the queue\n";

        // A failed write goes back, but not over a position that arrived meanwhile.
        queue.put("anna", "verra", {10, 10, 10});            // arrived while the write of {4,5,6} was running
        queue.requeue(std::move(taken));                       // that write failed
        auto again = queue.take();
        check(again.at("anna").position == CharacterPosition({10, 10, 10}), "the requeue kept the newer value");
        check(again.at("bert").position == CharacterPosition({7, 8, 9}), "the requeue returned what had no newer one");
        std::cout << "  [ok] a requeue keeps a newer arrival\n";

        // One character's entry, for the logout.
        queue.requeue(std::move(again));
        const auto one = queue.take_one("bert");
        check(one && one->world == "verra", "take_one returns the entry");
        check(!queue.take_one("bert") && queue.size() == 1, "and removes only that one");
        std::cout << "  [ok] take_one removes a single character\n";

        // What PositionStore::save refuses never enters.
        check(!queue.put("", "verra", {1, 2, 3}), "no id");
        check(!queue.put("carl", "", {1, 2, 3}), "no world");
        check(!queue.put("carl", "verra", {1e9, 0, 0}), "an outlandish position");
        check(queue.size() == 1, "nothing of that was queued");
        std::cout << "  [ok] an invalid report is refused\n";
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_position_queue passed\n";
    return 0;
}
