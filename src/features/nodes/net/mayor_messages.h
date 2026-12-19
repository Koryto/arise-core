#pragma once
// A node's mayor message at runtime (protocol notes, "888 -> 232 MayorMessage"): the mayor's 888
// (ServerSetMayorMessage) is checked, stored and kept in memory; the node summary (232, NodeLevelService) reads the
// text and the edit window back from here, the connections that already hold the node's summary are sent the new one,
// and the node's citizens get retail's "New Mayor Message!" callout.
//
// The stored rows are read once, in the constructor, through the sink; every answer is built from them, so a restart
// loses nothing. Nothing here touches a socket or the database: both go through IMayorMessageSink, which GameServer
// implements with a private relay (docs/code-conventions.md).
//
// Threads: every call is made under the server's client_mu_ (the receive path's RPC dispatch, the node-level service).
#include "features/nodes/data/mayor_message.h"
#include "net/connection/client_state.h"
#include "net/connection/connection_ref.h"
#include "protocol/emit/bunch_writer.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

class IMayorMessageSink {
public:
    virtual ~IMayorMessageSink() = default;

    /// Every stored message, by node (MayorMessageStore::load_all). Throws when the store cannot answer.
    virtual std::map<int64_t, aoc::world::MayorMessage> load_all() = 0;
    /// Stores one node's message (MayorMessageStore::save). Throws when the store cannot take it.
    virtual void save(int64_t node, const aoc::world::MayorMessage& message) = 0;
    /// The node's display name ("Kal Torhum"), empty for a node the city catalog does not know.
    virtual std::string node_name(int64_t node) = 0;
    /// The connections of `node`'s mayor and citizens, each once.
    virtual std::vector<ConnectionRef> citizens(int64_t node) = 0;
    /// One reliable RPC or property field on the connection's PlayerController channel; false when not sent.
    virtual bool send_controller_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                     uint32_t field_index, const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// `node`'s message changed: its summary goes again to every connection that holds it, `except_key`'s excluded
    /// (the editor's own client asks again by itself, in the bunch of its 888).
    virtual void message_changed(int64_t node, const std::string& except_key) = 0;
    /// Wall-clock seconds since 1970, the unit of NextMayorMessageEditTime.
    virtual int64_t unix_seconds() = 0;
};

class MayorMessages {
public:
    /// The sink outlives the component. A `load_all` that throws leaves every node without a message and refuses every
    /// 888 for the life of the object -- a stored row this server never read must not be shadowed by one it accepts now
    /// (NodeTaxes' rule).
    explicit MayorMessages(IMayorMessageSink& sink);

    /// An 888 (parameter at `pos`, ending at absolute bit `bit_count`) from a connection whose stored mayor node is
    /// `mayor_node` (0: not a mayor): only that node's message may be set. Refused, with one log line and nothing to the
    /// client, when the sender is no mayor, the parameter cannot be read, the text holds a control character or is too
    /// long (mayor_message_problem), the last edit is less than the cooldown ago or the store cannot take it. Taken: the
    /// row is stored, then the cache follows, the connections holding the node's summary are sent it and the node's
    /// citizens get the callout.
    void set(const std::string& client_key, int64_t mayor_node, const uint8_t* data, size_t bit_count, size_t pos);

    /// The node's message and the time of its last edit, nullptr for a node that never had one.
    const aoc::world::MayorMessage* get(int64_t node) const;

private:
    void announce(int64_t node, const std::string& node_name);

    IMayorMessageSink& sink_;
    std::map<int64_t, aoc::world::MayorMessage> stored_;
    bool unavailable_ = false;
};

}  // namespace aoc::net
