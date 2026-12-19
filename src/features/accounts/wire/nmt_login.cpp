#include "features/accounts/wire/nmt_login.h"

#include "protocol/wire/packet_reader.h"

#include <utility>

namespace aoc::accounts {

namespace {
// Retail strings are 2 to 47 characters; 256 bounds what a hostile client makes us read (read_fstring rejects a longer count).
constexpr int kMaxFieldChars = 256;
}  // namespace

std::optional<NmtLogin> parse_nmt_login(const uint8_t* body, size_t size) {
    if (body == nullptr) return std::nullopt;
    protocol::wire::PacketReader reader(body, size);
    NmtLogin login;
    // protocol notes ClientResponse, URL (client_routine, FString)
    auto response = reader.read_fstring(kMaxFieldChars);
    if (!response) return std::nullopt;
    auto url = reader.read_fstring(kMaxFieldChars);
    if (!url) return std::nullopt;
    login.client_response = std::move(*response);
    login.url = std::move(*url);
    // :449: FUniqueNetIdRepl (client_routine): flags byte, then the string
    if (reader.remaining_bits() < 8) return std::nullopt;
    if (reader.read_uint8() != kNullIdFlags) return login;
    auto unique_id = reader.read_fstring(kMaxFieldChars);
    if (!unique_id) return std::nullopt;
    login.unique_id = std::move(*unique_id);
    // :450 (OnlinePlatformName) follows and is not read.
    if (reader.overflowed()) return std::nullopt;
    return login;
}

}  // namespace aoc::accounts
