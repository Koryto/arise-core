// Holds the bodies moved out of replay_property_patcher.h.
// The header's own file comment explains the thing.
#include "protocol/tools/replay_property_patcher.h"

#include <cstring>
#include <utility>

namespace aoc::protocol::tools {

void ReplayPropertyPatcher::add_raw(std::string name,
                                    std::vector<uint8_t> needle,
                                    std::vector<uint8_t> replacement,
                                    int expected_hits) {
        if (needle.size() != replacement.size()) {
            // Silently skip — guard against caller bugs
            return;
        }
        rules_.push_back({std::move(name), std::move(needle),
                          std::move(replacement), expected_hits, true});
}

void ReplayPropertyPatcher::add_int32(std::string name, int32_t captured, int32_t new_val,
                                      int expected_hits) {
        std::vector<uint8_t> n(4), r(4);
        std::memcpy(n.data(), &captured, 4);
        std::memcpy(r.data(), &new_val,  4);
        add_raw(std::move(name), std::move(n), std::move(r), expected_hits);
}

void ReplayPropertyPatcher::add_uint32(std::string name, uint32_t captured, uint32_t new_val,
                                       int expected_hits) {
        std::vector<uint8_t> n(4), r(4);
        std::memcpy(n.data(), &captured, 4);
        std::memcpy(r.data(), &new_val,  4);
        add_raw(std::move(name), std::move(n), std::move(r), expected_hits);
}

void ReplayPropertyPatcher::add_float(std::string name, float captured, float new_val,
                                      int expected_hits) {
        std::vector<uint8_t> n(4), r(4);
        std::memcpy(n.data(), &captured, 4);
        std::memcpy(r.data(), &new_val,  4);
        add_raw(std::move(name), std::move(n), std::move(r), expected_hits);
}

void ReplayPropertyPatcher::add_int32_anchored(std::string name,
                                               const std::vector<uint8_t>& anchor_prefix,
                                               int32_t captured,
                                               int32_t new_val,
                                               const std::vector<uint8_t>& anchor_suffix,
                                               int expected_hits) {
        std::vector<uint8_t> n, r;
        n.reserve(anchor_prefix.size() + 4 + anchor_suffix.size());
        r.reserve(n.capacity());
        n.insert(n.end(), anchor_prefix.begin(), anchor_prefix.end());
        r.insert(r.end(), anchor_prefix.begin(), anchor_prefix.end());
        uint8_t cbuf[4], nbuf[4];
        std::memcpy(cbuf, &captured, 4);
        std::memcpy(nbuf, &new_val,  4);
        n.insert(n.end(), cbuf, cbuf + 4);
        r.insert(r.end(), nbuf, nbuf + 4);
        n.insert(n.end(), anchor_suffix.begin(), anchor_suffix.end());
        r.insert(r.end(), anchor_suffix.begin(), anchor_suffix.end());
        add_raw(std::move(name), std::move(n), std::move(r), expected_hits);
}

size_t ReplayPropertyPatcher::enabled_rule_count() const {
        size_t n = 0;
        for (auto& r : rules_) if (r.enabled) ++n;
        return n;
}

std::string ReplayPropertyPatcher::format_report(const std::vector<PatchReport>& rps) {
        std::string out;
        for (const auto& r : rps) {
            out += "  ";
            out += r.name;
            out += ": ";
            out += std::to_string(r.applied_count);
            out += " patch(es)";
            if (!r.sanity_ok) {
                out += " [SANITY WARN: ";
                out += r.note;
                out += "]";
            } else if (!r.note.empty()) {
                out += " [";
                out += r.note;
                out += "]";
            }
            out += "\n";
        }
        return out;
}

}  // namespace aoc::protocol::tools
