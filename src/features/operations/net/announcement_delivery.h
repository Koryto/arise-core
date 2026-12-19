#pragma once
// An announcement reaches both the screen and the chat backlog. One delivery failing must not suppress the other.
#include "net/connection/client_state.h"
#include <cstddef>

namespace aoc::operations {

template <class Clients, class SendCallout, class SendChat>
size_t deliver_announcement(Clients& clients, SendCallout send_callout, SendChat send_chat) {
    size_t reached = 0;
    for (auto& [key, client] : clients) {
        if (client.phase < ClientState::CONNECTED || !client.world_bootstrap_complete || client.bot) continue;
        const bool screen = send_callout(client, key);
        const bool chat = send_chat(client, key);
        if (screen || chat) ++reached;
    }
    return reached;
}

}
