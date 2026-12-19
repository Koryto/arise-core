// FriendsNotice (features/friends/net/friends_notice.h): the five friend RPCs' controller fields agree with the generated function table by name
// (net_function_table.inc is generated from client type layout), nothing else is claimed, and the per-connection rate limit
// lets one line through per interval.
#undef NDEBUG
#include "features/friends/net/friends_notice.h"

#include <cassert>
#include <iostream>

using aoc::friends::FriendsNotice;
using aoc::net::rpc::NetFunctionTable;
using Clock = std::chrono::steady_clock;

int main() {
    const char* names[] = {"ServerAcceptFriendRequest", "ServerDeclineFriendRequest", "ServerRemoveFriend", "ServerSendFriendRequest",
                           "ServerToggleIgnoreFriendRequests"};
    for (const char* name : names) {
        const auto field = NetFunctionTable::index_of(name, NetFunctionTable::Cache::Controller);
        assert(field.has_value() && FriendsNotice::handles(*field));
    }
    // The issue's prod log: "field 837 (AAoCPlayerController::ServerSendFriendRequest)".
    assert(NetFunctionTable::index_of("ServerSendFriendRequest", NetFunctionTable::Cache::Controller) == 837u);
    assert(std::size(FriendsNotice::kFields) == std::size(names));
    // Neighbours are not ours: the party's 378 (ServerInviteToGroup's sibling range) and the node summary's 806.
    assert(!FriendsNotice::handles(806) && !FriendsNotice::handles(378) && !FriendsNotice::handles(0));

    FriendsNotice notice;
    const auto t0 = Clock::now();
    assert(notice.should_say("a", t0));
    assert(!notice.should_say("a", t0 + std::chrono::seconds(1)));
    assert(notice.should_say("b", t0 + std::chrono::seconds(1)));            // another connection is its own
    assert(!notice.should_say("a", t0 + std::chrono::seconds(4)));
    assert(notice.should_say("a", t0 + FriendsNotice::kInterval + std::chrono::seconds(1)));  // the window passed
    std::cout << "test_friends_notice: ok\n";
}
