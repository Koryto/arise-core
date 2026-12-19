// A default-constructed NetFunctionTable::Entry must report both flags false
// (the declared defaults), and the pawn/ability blocks must answer reliable()
// and describe() from the generated rows rather than from those defaults.
#include "net/rpc/net_function_table.h"
#include <iostream>
#include <string>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
using aoc::net::rpc::NetFunctionTable;
using Cache = NetFunctionTable::Cache;
using Entry = NetFunctionTable::Entry;

int main() {
    // Entry's own declaration (net_function_table.h:37-38) defaults both flags
    // to false. in_block() always fills all four members, so the defaults are
    // only observable on an Entry the caller builds itself -- which is exactly
    // what a sender wanting a client-bound, unreliable entry does.
    {
        Entry defaulted;
        assert(!defaulted.net_server);
        assert(!defaulted.net_reliable);
    }
    {
        Entry value_initialized{};
        assert(!value_initialized.net_server);
        assert(!value_initialized.net_reliable);
    }
    // The two flags are independent: naming both in one aggregate init gives
    // the pair the caller wrote, not the pair the defaults carry.
    {
        const Entry client_unreliable{"Owner", "Name", false, false};
        assert(!client_unreliable.net_server);
        assert(!client_unreliable.net_reliable);
        const Entry server_reliable{"Owner", "Name", true, true};
        assert(server_reliable.net_server);
        assert(server_reliable.net_reliable);
    }
    // A found entry takes both flags from its generated row, so its
    // net_server/net_reliable can never be the struct default for a row whose
    // generated values differ from it.
    assert(!NetFunctionTable::find(45)->net_server);
    assert(NetFunctionTable::find(45)->net_reliable);
    assert(NetFunctionTable::reliable(45) == true);
    assert(NetFunctionTable::reliable(1025) == std::nullopt);
    // Pawn block: base 84, 109 rows (generated table's kPlayerCharacterBase and
    // kPlayerCharacterFunctions), so 84..192 answer and 193 does not. 84 is
    // AddCheaterHeat (row 0), 192 TeleportToClosestSpawn (row 108) -- both
    // {false, true} in the generated rows.
    assert(NetFunctionTable::find(84, Cache::Pawn)->name == "AddCheaterHeat");
    assert(NetFunctionTable::find(192, Cache::Pawn)->name == "TeleportToClosestSpawn");
    assert(!NetFunctionTable::find(193, Cache::Pawn));
    assert(NetFunctionTable::find(84, Cache::Pawn)->owner == "APlayerCharacter");
    assert(!NetFunctionTable::find(84, Cache::Pawn)->net_server);
    assert(NetFunctionTable::find(84, Cache::Pawn)->net_reliable);
    // The pawn block and the controller block overlap: 84 is pawn row 0 and
    // controller row 65, so the cache argument, not the number, picks the
    // class. find(84) with no cache is APlayerController row 65 --
    // 19 + 65 = 84, counting the generated rows from BroadcastRPC at line 7
    // of net_function_table.inc, which makes row 65 the 66th entry there:
    // ServerSendLatestAsyncPhysicsTimestamp {true, false}. ServerNotifyLoadedWorld
    // is the entry before ServerPause, i.e. row 62, so index 81 -- not 84.
    assert(NetFunctionTable::find(84)->name == "ServerSendLatestAsyncPhysicsTimestamp");
    assert(NetFunctionTable::find(84)->owner == "APlayerController");
    // That row is {true, false}: server-direction and unreliable, and its
    // index is inside the pawn block too, so the two flags on the same
    // number 84 disagree between the caches.
    assert(NetFunctionTable::find(84)->net_server);
    assert(!NetFunctionTable::find(84)->net_reliable);
    assert(NetFunctionTable::reliable(84) == false);
    assert(NetFunctionTable::describe(84) == "APlayerController::ServerSendLatestAsyncPhysicsTimestamp");
    // The row one before it, 19 + 62 = 81, is ServerNotifyLoadedWorld, and it
    // is {true, true} -- so at adjacent indices the same block answers the
    // opposite reliable() and describe() verdicts.
    assert(NetFunctionTable::find(81)->name == "ServerNotifyLoadedWorld");
    assert(NetFunctionTable::reliable(81) == true);
    assert(NetFunctionTable::find(81)->net_reliable);
    assert(NetFunctionTable::find(82)->name == "ServerPause");
    assert(NetFunctionTable::reliable(82) == true);
    assert(NetFunctionTable::find(83)->name == "ServerRestartPlayer");
    assert(NetFunctionTable::reliable(83) == true);
    // 99..116 is inside the pawn block (84..192) yet inside neither controller
    // block (19..97 and 117..1024), so the two caches disagree there.
    assert(NetFunctionTable::find(99, Cache::Pawn)->name == "ClientOpenNodeSiegeDeclarationPanel");
    assert(!NetFunctionTable::find(99, Cache::Controller));
    // 193 is outside the pawn block but inside the AAoC one (117..1024), so it
    // goes the other way: a controller hit and a pawn miss on the same number.
    assert(NetFunctionTable::find(193, Cache::Controller)->owner == "AAoCPlayerController");
    assert(!NetFunctionTable::find(193, Cache::Pawn));
    // Respawn is pawn row 59, and 84 + 59 = 143 by the table's own arithmetic.
    assert(NetFunctionTable::index_of("Respawn", Cache::Pawn) == 143);
    assert(NetFunctionTable::find(143, Cache::Pawn)->name == "Respawn");
    assert(NetFunctionTable::find(143, Cache::Pawn)->net_server);
    assert(NetFunctionTable::describe(143, Cache::Pawn) == "APlayerCharacter::Respawn");
    // AddCheaterHeat's row is {false, true}: client-bound, so describe flags
    // the decode, and reliable() still reports the generated transport flag.
    assert(NetFunctionTable::describe(84, Cache::Pawn).find("decode is suspect") != std::string::npos);
    assert(NetFunctionTable::reliable(84, Cache::Pawn) == true);
    assert(NetFunctionTable::index_of("AddCheaterHeat", Cache::Pawn) == 84);
    // AbilityComponent block: base 6, 24 rows, so 6..29 answer and 30 does not.
    // Row 0 is AbilityDebugDrawBox_Multicast {false, true}; row 23 (index 29)
    // is ShowServerHitVerification_Client {false, true}.
    assert(NetFunctionTable::find(6, Cache::AbilityComponent)->name == "AbilityDebugDrawBox_Multicast");
    assert(NetFunctionTable::find(29, Cache::AbilityComponent)->name == "ShowServerHitVerification_Client");
    assert(!NetFunctionTable::find(30, Cache::AbilityComponent));
    assert(NetFunctionTable::find(6, Cache::AbilityComponent)->owner == "UAoCAbilityComponent");
    // ProxyMulticastHitConfirmation is row 15 (6 + 15 = 21) at {false, false}:
    // an unreliable row in a block whose other 23 rows are reliable, and the
    // one place a wrong net_reliable default would show through reliable().
    assert(NetFunctionTable::find(21, Cache::AbilityComponent)->name == "ProxyMulticastHitConfirmation");
    assert(!NetFunctionTable::find(21, Cache::AbilityComponent)->net_reliable);
    assert(NetFunctionTable::reliable(21, Cache::AbilityComponent) == false);
    assert(NetFunctionTable::describe(21, Cache::AbilityComponent).find("decode is suspect") != std::string::npos);
    // Its neighbour, RequestHitVerification_Server (row 16, 6 + 16 = 22), is
    // {true, true}, so the same block answers both directions at adjacent
    // indices and a single flag default cannot cover both.
    assert(NetFunctionTable::find(22, Cache::AbilityComponent)->name == "RequestHitVerification_Server");
    assert(NetFunctionTable::find(22, Cache::AbilityComponent)->net_server);
    assert(NetFunctionTable::reliable(22, Cache::AbilityComponent) == true);
    assert(NetFunctionTable::describe(22, Cache::AbilityComponent) == "UAoCAbilityComponent::RequestHitVerification_Server");
    // ServerNotifyLocationUpdated is row 20 (6 + 20 = 26) at {true, false}: a
    // server-direction function that is unreliable, so is_gm_command is false
    // for a name no other call site would treat as a GM command.
    assert(NetFunctionTable::find(26, Cache::AbilityComponent)->name == "ServerNotifyLocationUpdated");
    assert(NetFunctionTable::find(26, Cache::AbilityComponent)->net_server);
    assert(!NetFunctionTable::find(26, Cache::AbilityComponent)->net_reliable);
    assert(NetFunctionTable::reliable(26, Cache::AbilityComponent) == false);
    assert(NetFunctionTable::describe(26, Cache::AbilityComponent) == "UAoCAbilityComponent::ServerNotifyLocationUpdated");
    assert(NetFunctionTable::index_of("ServerNotifyLocationUpdated", Cache::AbilityComponent) == 26);
    assert(NetFunctionTable::reliable(30, Cache::AbilityComponent) == std::nullopt);
    assert(NetFunctionTable::describe(30, Cache::AbilityComponent) == "unknown FieldNetIndex 30");
    // LevelingComponent block: base 7, three rows, so 7..9 answer and 6 and 10 do not
    // (net_function_table.inc kLevelingComponentBase; the base is anchored on
    // ServerDemoteCertification arriving as field 9 in the fishing demote capture, pkt383).
    assert(NetFunctionTable::find(7, Cache::LevelingComponent)->name == "InterServerAwardXpType");
    assert(!NetFunctionTable::find(7, Cache::LevelingComponent)->net_server);
    assert(NetFunctionTable::find(8, Cache::LevelingComponent)->name == "SendDeltaDataToClient");
    assert(NetFunctionTable::find(9, Cache::LevelingComponent)->name == "ServerDemoteCertification");
    assert(NetFunctionTable::find(9, Cache::LevelingComponent)->net_server);
    assert(NetFunctionTable::find(9, Cache::LevelingComponent)->owner == "ULevelingComponent");
    assert(!NetFunctionTable::find(6, Cache::LevelingComponent));
    assert(!NetFunctionTable::find(10, Cache::LevelingComponent));
    assert(NetFunctionTable::index_of("ServerDemoteCertification", Cache::LevelingComponent) == 9);
    assert(NetFunctionTable::index_of("ServerTriggerAbility", Cache::LevelingComponent) == std::nullopt);
    assert(NetFunctionTable::reliable(9, Cache::LevelingComponent) == true);
    assert(NetFunctionTable::describe(9, Cache::LevelingComponent) == "ULevelingComponent::ServerDemoteCertification");
    // The controller's 267 is ClientShowDemoteCertConfirmation (pkt298 of the same capture).
    assert(NetFunctionTable::index_of("ClientShowDemoteCertConfirmation", Cache::Controller) == 267);
    // is_gm_command reads the controller cache only, so nothing past the
    // AAoCPlayerController block is a GM command even at a large index.
    assert(!NetFunctionTable::is_gm_command(1200));
    assert(!NetFunctionTable::is_gm_command(2000));
    std::cout << "NetFunctionTable edge cases: Entry defaults, pawn/ability/leveling blocks, reliable()\n";
    return 0;
}
