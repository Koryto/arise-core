#pragma once
// A node's tax table at runtime (docs/node-taxes.md, "Server"): the mayor's 530 (ServerGetNodeTaxTable) is
// answered with the node's whole table (259), a 918 (ServerSetTaxOverride) from the node's mayor is clamped,
// persisted and announced with the NODE/TaxRatesUpdated callout, and the crafting stations ask which rate a
// station's class pays (`station_tax`, what the 192 carries and what a craft charges).
//
// The table is design data plus the mayor's stored rows (NodeTaxTable, NodeTaxStore): the stored rows are read
// once, in the constructor, through the sink; every answer is built from them, so a reopened panel shows what
// the mayor set and a restart loses nothing. Nothing here touches a socket or the database: both go through
// INodeTaxSink, which GameServer implements with a private relay (docs/code-conventions.md).
//
// Threads: every call is made under the server's client_mu_ (the receive path's RPC dispatch, the crafting
// components), the same as NodePlots.
#include "features/nodes/data/node_tax_table.h"
#include "net/connection/client_state.h"
#include "net/connection/connection_ref.h"
#include "protocol/emit/bunch_writer.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

class INodeTaxSink {
public:
    virtual ~INodeTaxSink() = default;

    /// Every stored override, by node (NodeTaxStore::load_all). Throws when the store cannot answer.
    virtual std::map<int64_t, aoc::world::NodeTaxTable::Overrides> load_overrides() = 0;
    /// Stores one row (NodeTaxStore::save). Throws when the store cannot take it.
    virtual void save_override(int64_t node, const aoc::world::NodeTaxOverride& row) = 0;
    /// The node's display name ("Kal Torhum"), empty for a node the city catalog does not know.
    virtual std::string node_name(int64_t node) = 0;
    /// The connections of `node`'s mayor and citizens, each once.
    virtual std::vector<ConnectionRef> citizens(int64_t node) = 0;
    /// One reliable RPC or property field on the connection's PlayerController channel; false when not sent.
    virtual bool send_controller_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                     uint32_t field_index, const aoc::protocol::emit::BunchWriter& parameters) = 0;
};

class NodeTaxes {
public:
    /// Both outlive the component. A `load_overrides` that throws leaves every node on the defaults and refuses
    /// every 918 for the life of the object -- a stored row this server never read must not be shadowed by one
    /// it accepts now (NodePlots' rule).
    NodeTaxes(aoc::world::NodeTaxTable table, INodeTaxSink& sink);

    /// A 530 (parameters at `pos`, ending at absolute bit `bit_count`): the node's table as a 259 to the
    /// requester, whoever it is. A parameter that cannot be read, or a node with no name, is logged and gets no answer.
    void answer_request(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const uint8_t* data,
                        size_t bit_count, size_t pos);

    /// Send the same 259 table to one client after its vendor or trader window opens.
    void send_table(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, int64_t node);

    /// A 535 from a client: send one 238 for the requested record at the named node.
    void answer_details_request(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const uint8_t* data, size_t bit_count, size_t pos);

    /// The only design tax record is shared by all tags; a record request resolves to the root's effective rate.
    std::optional<aoc::protocol::emit::RuntimeTaxDetails> tax_for_record(int64_t node, int64_t record) const;

    /// A 918 from a connection whose stored mayor node is `mayor_node` (0: not a mayor). Only that node's
    /// table may be edited. Each row's tax is clamped to the slider's range and stored with its bUseOverride;
    /// a row's flat and owning percent are ignored (the client sends them back unchanged); a row for a tag
    /// outside the table is skipped. When a row was taken, the mayor and every connected citizen of the node
    /// get the TaxRatesUpdated callout. Every refusal is one log line and nothing to the client.
    void set_override(const std::string& client_key, int64_t mayor_node, const uint8_t* data, size_t bit_count,
                      size_t pos);

    /// The entry in force for a station of `class_path` at `node`: the station class's tag, or the root for a
    /// class without one (NodeTaxTable::effective). A world station standing outside any node (`node == 0`,
    /// e.g. Befallen Forge / Befallen Anvil whose CacheDB tax_tag is "None") pays 0% tax.
    aoc::protocol::emit::RuntimeTaxDetails station_tax(int64_t node, const std::string& class_path) const;

    /// The entry in force for `tag` at `node` (NodeTaxTable::effective: the tag's own override, else the nearest overriding
    /// parent's, else the default), or the root's for a tag the table does not hold. A settlement's cut of a crate sale reads
    /// NodeTax.TradeTax by it (world/treasury_income.h, round 18 bug 5).
    aoc::protocol::emit::RuntimeTaxDetails tag_tax(int64_t node, const std::string& tag) const;

    /// The node's table, for the tests and the log: every row in retail order.
    std::vector<aoc::protocol::emit::NodeTaxEntry> rows(int64_t node) const;

private:
    const aoc::world::NodeTaxTable::Overrides& overrides(int64_t node) const;
    void announce(int64_t node, const std::string& node_name);

    aoc::world::NodeTaxTable table_;
    INodeTaxSink& sink_;
    std::map<int64_t, aoc::world::NodeTaxTable::Overrides> stored_;
    bool unavailable_ = false;
};

}  // namespace aoc::net
