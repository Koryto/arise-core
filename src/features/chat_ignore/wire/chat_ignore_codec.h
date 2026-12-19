#pragma once

#include "protocol/emit/bunch_writer.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::chat_ignore {

enum class Action { Add, Remove };

struct Request {
    Action action = Action::Add;
    std::string name;
};

// The changed slots of an ordinary replicated FString array are one-based.
struct NameChange {
    uint16_t index = 0;
    std::string name;
};

class ChatIgnoreCodec {
public:
    // Controller catalog and captured requests, docs/chat-ignore.md.
    static constexpr uint32_t kServerIgnoreCharacter = 690;
    static constexpr uint32_t kServerRemoveIgnoreCharacter = 776;
    static constexpr uint32_t kClientHandleChatResponse = 164;
    // OwnerInfo +0x6A8; native registration and frames29680/29983, same doc.
    static constexpr uint32_t kIgnoredCharacterNames = 81;

    static bool handles(uint32_t field);

    // [position,payload_end) is the complete RPC parameter range, within the
    // actual data_len bytes. A missing/default name is the empty string.
    // Unknown fields, trailing bits and malformed/truncated values return nullopt.
    static std::optional<Request> read_request(uint32_t field, const uint8_t* data,
                                               size_t data_len, size_t payload_end,
                                               size_t position);

    // A complete replacement writes every slot; a delta can append/change slots
    // or truncate the array. The caller supplies the complete resulting length.
    static aoc::protocol::emit::BunchWriter ignored_names_properties(const std::vector<std::string>& names);
    static aoc::protocol::emit::BunchWriter ignored_names_delta(uint16_t length,
                                                               const std::vector<NameChange>& changes);
    // The captured AddedToIgnore / RemovedFromIgnore notification.
    static aoc::protocol::emit::BunchWriter response_parameters(bool ignored, const std::string& name);
};

}  // namespace aoc::chat_ignore
