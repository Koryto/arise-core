#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace aoc::net::rpc {

// One net function in a class's FClassNetCache block, with the two flags a
// sender has to honour. `net_server` marks the client->server direction: a
// NetClient function can never legitimately arrive inbound, so naming one is a
// sign the index was decoded wrong. `net_reliable` is the transport -- a
// function without it travels as an unreliable bunch, and a client handed the
// other form is entitled to treat it as a different message and ignore it.
struct NetFunctionEntry {
    const char* name;
    bool net_server;
    bool net_reliable;
};

namespace generated {
#include "net/rpc/net_function_table.inc"
}

// Maps a decoded FieldNetIndex back to the RPC it selects. The blocks are
// contiguous per class, so this is a range check rather than a search.
//
// The APlayerController base (19) is anchored on five indices seen live and
// the AAoCPlayerController base (117) on two; docs/classnetcache-field-index.md
// carries the evidence for both, and what a wrong base would look like in the
// logs.
class NetFunctionTable {
public:
    struct Entry {
        std::string_view owner;
        std::string_view name;
        bool net_server = false;
        bool net_reliable = false;
    };

    // Which class cache a field index is read against: the controller
    // channel, the pawn channel, or a component addressed as a subobject.
    // The index spaces overlap, so the caller has to say which one it means.
    enum class Cache { Controller, Pawn, AbilityComponent, LevelingComponent };

    static std::optional<Entry> find(uint32_t field_index, Cache cache = Cache::Controller) {
        switch (cache) {
        case Cache::Pawn:
            return in_block(field_index, generated::kPlayerCharacterBase,
                            generated::kPlayerCharacterFunctions,
                            std::size(generated::kPlayerCharacterFunctions), "APlayerCharacter");
        case Cache::AbilityComponent:
            return in_block(field_index, generated::kAoCAbilityComponentBase,
                            generated::kAoCAbilityComponentFunctions,
                            std::size(generated::kAoCAbilityComponentFunctions), "UAoCAbilityComponent");
        case Cache::LevelingComponent:
            return in_block(field_index, generated::kLevelingComponentBase,
                            generated::kLevelingComponentFunctions,
                            std::size(generated::kLevelingComponentFunctions), "ULevelingComponent");
        case Cache::Controller:
            break;
        }
        if (auto entry = in_block(field_index, generated::kPlayerControllerBase,
                                  generated::kPlayerControllerFunctions,
                                  std::size(generated::kPlayerControllerFunctions),
                                  "APlayerController"))
            return entry;
        return in_block(field_index, generated::kAoCPlayerControllerBase,
                        generated::kAoCPlayerControllerFunctions,
                        std::size(generated::kAoCPlayerControllerFunctions),
                        "AAoCPlayerController");
    }
    // The field index of one function, so call sites name what they mean
    // instead of carrying a number. Returns nullopt for an unknown name.
    static std::optional<uint32_t> index_of(std::string_view name, Cache cache) {
        const auto* entries = generated::kPlayerCharacterFunctions;
        size_t count = std::size(generated::kPlayerCharacterFunctions);
        uint32_t base = generated::kPlayerCharacterBase;
        if (cache == Cache::AbilityComponent) {
            entries = generated::kAoCAbilityComponentFunctions;
            count = std::size(generated::kAoCAbilityComponentFunctions);
            base = generated::kAoCAbilityComponentBase;
        } else if (cache == Cache::LevelingComponent) {
            entries = generated::kLevelingComponentFunctions;
            count = std::size(generated::kLevelingComponentFunctions);
            base = generated::kLevelingComponentBase;
        } else if (cache == Cache::Controller) {
            entries = generated::kAoCPlayerControllerFunctions;
            count = std::size(generated::kAoCPlayerControllerFunctions);
            base = generated::kAoCPlayerControllerBase;
        }
        for (size_t i = 0; i < count; ++i)
            if (name == entries[i].name) return base + static_cast<uint32_t>(i);
        return std::nullopt;
    }

    // Whether a function travels reliably, so a sender asks the table instead
    // of hardcoding the answer per call site. Unknown names report nullopt
    // rather than guessing: reliable is the common case -- 34 of the 1120
    // functions are not -- and guessing it for one of those is how a message
    // goes quietly unread.
    static std::optional<bool> reliable(uint32_t field_index, Cache cache = Cache::Controller) {
        const auto entry = find(field_index, cache);
        if (!entry) return std::nullopt;
        return entry->net_reliable;
    }

    static std::string describe(uint32_t field_index, Cache cache = Cache::Controller) {
        const auto entry = find(field_index, cache);
        if (!entry) return "unknown FieldNetIndex " + std::to_string(field_index);
        std::string text(entry->owner);
        text += "::";
        text += entry->name;
        if (!entry->net_server) text += " (client-bound — decode is suspect)";
        return text;
    }

    // GM commands are the ServerGM* run inside AAoCPlayerController's block.
    static bool is_gm_command(uint32_t field_index) {
        const auto entry = find(field_index);
        return entry && entry->net_server && entry->name.rfind("ServerGM", 0) == 0;
    }

private:
    static std::optional<Entry> in_block(uint32_t field_index, uint32_t base,
                                         const NetFunctionEntry* entries, size_t count,
                                         std::string_view owner) {
        if (field_index < base || field_index - base >= count) return std::nullopt;
        const auto& entry = entries[field_index - base];
        return Entry{owner, entry.name, entry.net_server, entry.net_reliable};
    }
};
}
