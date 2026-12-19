#pragma once
// NMT_Login as the client sends it, parsed for the one field a device ban needs: the UniqueId (docs/nmt-login-wire.md).
// After the 8-bit message type the body is FString ClientResponse, FString URL, FUniqueNetIdRepl UniqueId, FString OnlinePlatformName
// (protocol notes). The input is the bytes after the type byte, as game_server_inbound.cpp collects them.
// The platform name behind the UniqueId is not read: the device ban does not need it, and a malformed one must not cost a valid id.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace aoc::accounts {

struct NmtLogin {
    std::string client_response;
    std::string url;
    // The UniqueId's string (an FUniqueNetIdRepl with the NULL type: "<host>-<32hex>"). Empty when the encoding-flags byte is not the one
    // value seen on the wire (kNullIdFlags): the layout behind an unseen flag is unknown.
    std::string unique_id;
};

// The flags byte of an FUniqueNetIdRepl in front of its string: 0x08 in every capture (retail frame 1398 and our server's log). The meaning
// (UE5: low 3 bits flags, high 5 bits the type hash, 1 = NULL) is not confirmed: client_routine is not dumped.
inline constexpr uint8_t kNullIdFlags = 0x08;

// nullopt on any short or malformed read. Never throws, never reads past `size`.
std::optional<NmtLogin> parse_nmt_login(const uint8_t* body, size_t size);

}  // namespace aoc::accounts
