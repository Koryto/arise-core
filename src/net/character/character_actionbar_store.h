#pragma once
// The action bar a character last had (docs/abilities.md).
//
// Same shape as the skill and preference stores: one JSON file for the
// server, keyed by the immutable character id, written through a temporary
// file. In retail this lives next to equipment and backpack in the character
// persistence payload, so it belongs to the character, not to the session.
#include "protocol/emit/actionbar_codec.h"
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::net {

class CharacterActionbarStore {
public:
    using Slot = aoc::protocol::emit::ActionbarSlot;

    explicit CharacterActionbarStore(std::filesystem::path path) : path_(std::move(path)) {}

    std::vector<Slot> load(const std::string& id);

    void save(const std::string& id, const std::vector<Slot>& slots);

private:
    static std::string text(uint64_t value);
    static uint64_t number(const nlohmann::json& entry, const char* key) {
        const auto value = entry.value(key, std::string{});
        return value.empty() ? 0 : std::stoull(value, nullptr, 0);
    }
    nlohmann::json read() const;
    std::filesystem::path path_;
    std::mutex mutex_;
};
}
