#pragma once
// The friends system is not built (docs/friends.md). Until it is, the five friend RPCs the client may send get one chat line back, so the
// player is told instead of left with a button that does nothing (#191).

#include "net/rpc/net_function_table.h"

#include <chrono>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace aoc::friends {

class FriendsNotice {
public:
    /// The line the player reads. Status, the category the server's other refusals use ("You are sending messages too quickly.",
    /// game_server_console.inl:86).
    static constexpr const char* kText = "Friends are not available yet.";

    /// The client's friend RPCs, AAoCPlayerController functions; the fields are 117 (kAoCPlayerControllerBase) + position in
    /// net_function_table.inc, which test_friends_notice checks against the generated table by name.
    ///   ServerSendFriendRequest     837  (net_function_table.inc:810; prod log "[C>S-RPC] ... field 837")
    ///   ServerAcceptFriendRequest   376  (net_function_table.inc:349)
    ///   ServerDeclineFriendRequest  460  (net_function_table.inc:433)
    ///   ServerRemoveFriend          775  (net_function_table.inc:748)
    ///   ServerToggleIgnoreFriendRequests 980 (net_function_table.inc:953)
    /// Signatures: client type layout, `AAoCPlayerController::<name>` (Send(FString), Accept(FString),
    /// Decline(FString), Remove(FGuid), ToggleIgnore()). The payload is never read: the dispatcher advances past each RPC's declared bits.
    static constexpr uint32_t kFields[] = {376, 460, 775, 837, 980};

    static bool handles(uint32_t field) {
        for (const uint32_t f : kFields)
            if (f == field) return true;
        return false;
    }

    /// Whether this connection is owed the line now: one per kInterval, so a player who hammers the button gets one line, not a screenful.
    /// Entries older than kInterval are dropped on every call, so the map holds only connections that asked within the window.
    /// Called under the receive thread's client lock, like the rest of the inbound dispatch.
    bool should_say(const std::string& client_key, std::chrono::steady_clock::time_point now) {
        for (auto it = last_.begin(); it != last_.end();)
            it = now - it->second >= kInterval ? last_.erase(it) : std::next(it);
        return last_.emplace(client_key, now).second;
    }

    static constexpr std::chrono::seconds kInterval{5};

private:
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> last_;
};

}  // namespace aoc::friends
