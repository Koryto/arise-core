#pragma once
// A client RPC block whose handler threw (#1224). GameServer::dispatch_client_rpcs (net/game_server/game_server.cpp) runs the
// handlers of each block it walks through `run_guarded`: what they throw, a `std::exception` or not, is caught there, counted
// in arise_rpc_handler_failures_total (`ServerMetrics::rpc_handler_failures`) and logged, and the walk goes on with the next
// block. Before, the throw left the whole datagram for the receive loop's catch: the rest of the reliable bunch was lost for
// good (its channel sequence already taken, so the client's resend was dropped as already run), the rest of the packet with
// it (later bunches, the moves, the packet's ack and everything handle_game_data does after its bunches), and the server's
// own failure was filed under the player as a [Suspect] malformed packet. That catch stays, for decoders that cannot read
// a packet (docs/anticheat.md, "Transport and chat").
//
// Test: test_combat_delivery_rpc_handler_failure (src/tests/rpc_handler_failure_witness.inc).
#include <cstdint>
#include <exception>
#include <string_view>
#include <utility>

#include "net/rpc/net_function_table.h"

namespace aoc::net::rpc {

/// What the log line says of a throw that is not a `std::exception`.
inline constexpr std::string_view kNotStdException = "an exception that is not a std::exception";

/// One actor block's handler threw `what`: counted, and logged as "[RPC] ch=<channel> field <field> (<describe>) from
/// <client_key> threw: <what>" for the first twenty failures of the process and every thousandth after (`log_this_one`).
void actor_handler_failed(std::string_view client_key, uint32_t channel, uint32_t field, NetFunctionTable::Cache cache,
                          std::string_view what);
/// The same for a block addressed to a component (a sub-object), whose field the dispatch does not read:
/// "[RPC] ch=<channel> component block from <client_key> threw: <what>".
void component_handler_failed(std::string_view client_key, uint32_t channel, std::string_view what);

/// Runs one block's `handlers` and says whether they ran through. A throw of any kind is caught and handed to
/// `failed(what)`, so the caller goes on with the next block.
template <class Handlers, class Failed>
bool run_guarded(Handlers&& handlers, Failed&& failed) {
    try {
        std::forward<Handlers>(handlers)();
        return true;
    } catch (const std::exception& error) {
        failed(std::string_view(error.what()));
    } catch (...) {
        failed(kNotStdException);
    }
    return false;
}

}  // namespace aoc::net::rpc
