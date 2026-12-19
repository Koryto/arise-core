#pragma once
#include "protocol/emit/bunch_writer.h"
#include <vector>

namespace aoc::net {
// Connection-local open progress. Keep exactly the same snapshot after a
// partial transport failure: retry only the unsent fragment, on the same
// channel/sequence. Datagram loss after send is handled by ReliableResend.
struct PopulationDelivery {
    std::vector<protocol::emit::BunchWriter> fragments;
    size_t next = 0;
    bool opened = false;
    // This channel carried this actor before: the player has walked back to
    // something that was unloaded. Decided when the fragments are built, read
    // when they all land, because delivery can span several ticks.
    bool reopen = false;

    template <typename Send> bool deliver(Send send) {
        if (opened) return true;
        if (fragments.empty()) return false;
        while (next < fragments.size()) {
            if (!send(fragments[next])) return false;
            ++next;
        }
        opened = true;
        fragments.clear();
        return true;
    }
};
} // namespace aoc::net
