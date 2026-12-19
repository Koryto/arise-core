#include "features/nodes/net/node_taxes.h"

#include "net/connection/callout_send.h"

#include <spdlog/spdlog.h>


namespace aoc::net {

namespace emit = aoc::protocol::emit;

NodeTaxes::NodeTaxes(aoc::world::NodeTaxTable table, INodeTaxSink& sink) : table_(std::move(table)), sink_(sink) {
    try {
        stored_ = sink_.load_overrides();
    } catch (const std::exception& ex) {
        unavailable_ = true;
        spdlog::warn("[NodeTaxes] Stored tax tables unavailable ({}); serving the defaults, refusing every 918", ex.what());
    }
}

const aoc::world::NodeTaxTable::Overrides& NodeTaxes::overrides(int64_t node) const {
    static const aoc::world::NodeTaxTable::Overrides none;
    const auto it = stored_.find(node);
    return it == stored_.end() ? none : it->second;
}

std::vector<emit::NodeTaxEntry> NodeTaxes::rows(int64_t node) const { return table_.rows(overrides(node)); }

emit::RuntimeTaxDetails NodeTaxes::station_tax(int64_t node, const std::string& class_path) const {
    if (!node) return {table_.defaults().record, 0, 0.0f, 0.0f, true, true};
    return table_.effective(overrides(node), table_.station_tag(class_path).value_or(table_.root()));
}

emit::RuntimeTaxDetails NodeTaxes::tag_tax(int64_t node, const std::string& tag) const {
    return table_.effective(overrides(node), table_.known(tag) ? tag : table_.root());
}

std::optional<emit::RuntimeTaxDetails> NodeTaxes::tax_for_record(int64_t node, int64_t record) const {
    if (sink_.node_name(node).empty() || record != table_.defaults().record) return std::nullopt;
    return table_.effective(overrides(node), table_.root());
}

void NodeTaxes::answer_request(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               const uint8_t* data, size_t bit_count, size_t pos) {
    const auto node = emit::NodeTaxCodec::read_tax_request(data, bit_count, pos);
    if (!node) {
        spdlog::warn("[NodeTaxes] {}: 530 refused, the parameter cannot be read", client_key);
        return;
    }
    send_table(cs, addr, client_key, *node);
}

void NodeTaxes::send_table(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, int64_t node) {
    if (sink_.node_name(node).empty()) {
        spdlog::warn("[NodeTaxes] {}: 530 refused, {:#x} is not a node", client_key, static_cast<uint64_t>(node));
        return;
    }
    const auto reply = emit::NodeTaxCodec::tax_details_reply({node, rows(node)});
    if (!sink_.send_controller_rpc(cs, addr, client_key, emit::NodeTaxCodec::kReplyField, reply))
        spdlog::warn("[NodeTaxes] The table of {:#x} could not be sent to {}", static_cast<uint64_t>(node), client_key);
    else
        spdlog::info("[NodeTaxes] {:#x} table -> {}", static_cast<uint64_t>(node), client_key);
}

void NodeTaxes::answer_details_request(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                       const uint8_t* data, size_t bit_count, size_t pos) {
    const auto request = emit::NodeTaxCodec::read_details_request(data, bit_count, pos);
    if (!request) {
        spdlog::warn("[NodeTaxes] {}: 535 refused, the parameters cannot be read", client_key);
        return;
    }
    const auto tax = tax_for_record(request->node, request->record);
    if (!tax) {
        spdlog::warn("[NodeTaxes] {}: 535 refused, node {:#x} or record {:#x} is unknown", client_key,
                     static_cast<uint64_t>(request->node), static_cast<uint64_t>(request->record));
        return;
    }
    if (!sink_.send_controller_rpc(cs, addr, client_key, emit::NodeTaxCodec::kDetailsReplyField,
                                   emit::NodeTaxCodec::details_reply(*tax)))
        spdlog::warn("[NodeTaxes] Tax details of {:#x} could not be sent to {}",
                     static_cast<uint64_t>(request->node), client_key);
}

void NodeTaxes::set_override(const std::string& client_key, int64_t mayor_node, const uint8_t* data, size_t bit_count,
                             size_t pos) {
    const auto details = emit::NodeTaxCodec::read_set_tax_override(data, bit_count, pos);
    if (!details) {
        spdlog::warn("[NodeTaxes] {}: 918 refused, the parameter cannot be read", client_key);
        return;
    }
    if (unavailable_) {
        spdlog::warn("[NodeTaxes] {}: 918 refused, the stored tax tables are unavailable", client_key);
        return;
    }
    if (!mayor_node || details->node != mayor_node) {
        spdlog::warn("[NodeTaxes] {}: 918 for {:#x} refused, the sender is {}", client_key,
                     static_cast<uint64_t>(details->node),
                     mayor_node ? fmt::format("the mayor of {:#x}", static_cast<uint64_t>(mayor_node)) : "not a mayor");
        return;
    }
    const auto node_name = sink_.node_name(mayor_node);
    if (node_name.empty()) {
        spdlog::warn("[NodeTaxes] {}: 918 refused, {:#x} is not a node", client_key, static_cast<uint64_t>(mayor_node));
        return;
    }
    size_t taken = 0;
    for (const auto& entry : details->entries) {
        if (!table_.known(entry.tag)) {
            spdlog::warn("[NodeTaxes] {}: 918 row \"{}\" skipped, not a tag of the table", client_key, entry.tag);
            continue;
        }
        // Min / Max of TaxDefaultValue (design/node-tax-tags.json "defaults"). Min is held as the word the client's slider sends for its lowest
        // position, 0x3dcccccc, one ulp under 0.1f (NodeTaxTable::load, docs/node-taxes.md "Defaults"): the clamp leaves that position as it
        // arrived, and the table's check (migration 102) stores it.
        const auto tax = table_.clamp(entry.tax_percent);
        if (!tax) {
            spdlog::warn("[NodeTaxes] {}: 918 row \"{}\" skipped, the tax is not a number", client_key, entry.tag);
            continue;
        }
        const aoc::world::NodeTaxOverride row{entry.tag, *tax, entry.use_override};
        try {
            sink_.save_override(mayor_node, row);
        } catch (const std::exception& ex) {
            spdlog::warn("[NodeTaxes] {}: 918 row \"{}\" refused, it could not be stored: {}", client_key, entry.tag, ex.what());
            continue;
        }
        stored_[mayor_node][entry.tag] = row;
        ++taken;
        spdlog::info("[NodeTaxes] {:#x} \"{}\": tax {:.4f}, override {}", static_cast<uint64_t>(mayor_node), entry.tag, *tax,
                     entry.use_override);
    }
    if (taken) announce(mayor_node, node_name);
}

void NodeTaxes::announce(int64_t node, const std::string& node_name) {
    // Retail answers a 918 with one callout to the mayor (docs/node-taxes.md "What retail does on a 918"); that it
    // reaches the citizens too is an inference (only the mayor's own was captured).
    for (const auto& [client_key, cs] : sink_.citizens(node)) {
        if (cs->callouts.full()) continue;
        const auto stamp = new_callout_stamp();
        const auto callout = emit::NodeTaxCodec::rates_updated_callout(node_name, stamp.ticks, stamp.key);
        if (!send_callout(*cs, client_key, callout,
                          [&](ClientState& to, const std::string& key, uint32_t field, const emit::BunchWriter& p) {
                              return sink_.send_controller_rpc(to, to.addr, key, field, p);
                          }))
            spdlog::warn("[NodeTaxes] The tax callout could not be sent to {}", client_key);
    }
}

}  // namespace aoc::net
