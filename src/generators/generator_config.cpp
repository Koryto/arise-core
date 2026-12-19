// SPDX-License-Identifier: Proprietary
#include "generators/generators.h"

#include <cstdint>
#include <cstddef>
#include <exception>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace aoc::generators {
namespace {

bool read_unsigned(const nlohmann::json& entry, const char* key,
                   uint64_t maximum, uint64_t& result) {
    const auto field = entry.find(key);
    if (field == entry.end()) return true;
    if (!field->is_number_integer()) return false;
    if (field->is_number_unsigned()) {
        const auto value = field->get<uint64_t>();
        if (value > maximum) return false;
        result = value;
        return true;
    }
    const auto value = field->get<int64_t>();
    if (value < 0 || static_cast<uint64_t>(value) > maximum) return false;
    result = static_cast<uint64_t>(value);
    return true;
}

} // namespace

std::vector<std::unique_ptr<BunchGenerator>> load_generator_entries(
    const nlohmann::json& entries) {
    std::vector<std::unique_ptr<BunchGenerator>> generators;
    if (!entries.is_array()) {
        spdlog::warn("[GEN] entries is not an array — no generators registered");
        return generators;
    }

    for (size_t index = 0; index < entries.size(); ++index) {
        try {
            const auto& entry = entries[index];
            if (!entry.is_object()) {
                spdlog::warn("[GEN] entry {} is not an object — skipped", index);
                continue;
            }

            uint64_t channel = 0;
            if (!read_unsigned(entry, "channel", std::numeric_limits<uint32_t>::max(), channel)) {
                spdlog::warn("[GEN] entry {} has invalid channel — skipped", index);
                continue;
            }
            const std::string name = entry.value("generator", std::string{});
            std::unique_ptr<BunchGenerator> generator;
            if (name == "noop") {
                generator = make_noop_generator(static_cast<uint32_t>(channel));
            } else if (name == "recorded") {
                const std::string payload_hex = entry.value("payload_hex", std::string{});
                uint64_t bit_count = 0;
                uint64_t emit_at_ms = 0;
                if (!read_unsigned(entry, "bit_count", std::numeric_limits<uint32_t>::max(), bit_count) ||
                    !read_unsigned(entry, "emit_at_ms", std::numeric_limits<uint64_t>::max(), emit_at_ms)) {
                    spdlog::warn("[GEN] entry {} has invalid bit_count or emit_at_ms — skipped", index);
                    continue;
                }
                const std::string label = entry.value("ch_name", std::string{});

                // Strip spaces, tabs, colons and hyphens; consume two hex digits per byte.
                std::vector<uint8_t> payload;
                payload.reserve(payload_hex.size() / 2);
                uint8_t nyb = 0;
                bool have = false;
                bool bad = false;
                for (char c : payload_hex) {
                    if (c == ' ' || c == '\t' || c == ':' || c == '-') continue;
                    uint8_t value;
                    if      (c >= '0' && c <= '9') value = static_cast<uint8_t>(c - '0');
                    else if (c >= 'a' && c <= 'f') value = static_cast<uint8_t>(10 + c - 'a');
                    else if (c >= 'A' && c <= 'F') value = static_cast<uint8_t>(10 + c - 'A');
                    else { bad = true; break; }
                    if (!have) { nyb = value; have = true; }
                    else { payload.push_back(static_cast<uint8_t>((nyb << 4) | value)); have = false; }
                }
                if (bad || have || bit_count == 0 ||
                    payload.size() < (bit_count + 7) / 8) {
                    spdlog::warn("[GEN] entry {} ch={} recorded generator: bad config "
                                 "(hex='{}' bytes={} bit_count={}) — skipped",
                                 index, channel, payload_hex, payload.size(), bit_count);
                    continue;
                }
                generator = make_recorded_generator(
                    static_cast<uint32_t>(channel), std::move(payload),
                    static_cast<uint32_t>(bit_count), emit_at_ms, label);
                spdlog::info("[GEN] Registered recorded ch={} label='{}' bits={} emit_at_ms={}",
                             channel, label, bit_count, emit_at_ms);
            } else {
                spdlog::warn("[GEN] entry {}: unknown generator '{}' for ch={} — skipped",
                             index, name, channel);
                continue;
            }
            if (generator) {
                if (name != "recorded")
                    spdlog::info("[GEN] Registered generator '{}' on ch={}", name, channel);
                generators.push_back(std::move(generator));
            }
        } catch (const std::exception& error) {
            spdlog::warn("[GEN] entry {} is malformed: {} — skipped", index, error.what());
        }
    }
    return generators;
}

} // namespace aoc::generators
