#pragma once
// One connection as a component reads it from its sink: the client key and its state, never null. The node components
// (NodeLevelService, NodeTaxes, MayorMessages) each used to declare the same pair.
#include "net/connection/client_state.h"

#include <cstdint>
#include <string>
#include <vector>

namespace aoc::net {

struct ConnectionRef {
    std::string client_key;
    ClientState* client = nullptr;
};

/// The connections of `node`'s mayor and citizens, each once. `clients` iterates (key, ClientState&) pairs and
/// `roles_of(cs)` is the character's stored NodeRoles (mayor and citizen node).
template <class Clients, class RolesOf>
std::vector<ConnectionRef> citizens_of_node(Clients& clients, const RolesOf& roles_of, int64_t node) {
    std::vector<ConnectionRef> out;
    for (auto& [key, cs] : clients) {
        const auto roles = roles_of(cs);
        if (roles.mayor == node || roles.citizen == node) out.push_back({key, &cs});
    }
    return out;
}

}  // namespace aoc::net
