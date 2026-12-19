#ifdef NDEBUG
#undef NDEBUG
#endif
#include "features/nodes/wire/node_summary_codec.h"
#include "net/rpc/net_function_table.h"
#include <cassert>
#include <iostream>
using aoc::net::rpc::NetFunctionTable;
int main() {
    // The five indices seen live that anchor the APlayerController block
    // (docs/classnetcache-field-index.md, "The APlayerController block starts
    // at 19"): the ClientRestart this server sends, and four the client sends,
    // each carrying its own function's parameters -- the pawn ClientRestart
    // named, none, one level and a counted array of levels.
    assert(NetFunctionTable::find(45)->name == "ClientRestart");
    assert(NetFunctionTable::find(73)->name == "ServerAcknowledgePossession");
    assert(NetFunctionTable::find(87)->name == "ServerShortTimeout");
    assert(NetFunctionTable::find(92)->name == "ServerUpdateLevelVisibility");
    assert(NetFunctionTable::find(93)->name == "ServerUpdateMultipleLevelsVisibility");
    assert(NetFunctionTable::find(73)->owner == "APlayerController");
    assert(NetFunctionTable::find(73)->net_server);
    // Block boundaries: nothing below the base, and the AoC class's own 19
    // replicated properties (98-116) between the two blocks.
    assert(!NetFunctionTable::find(18));
    assert(NetFunctionTable::find(19)->name == "BroadcastRPC");
    assert(NetFunctionTable::find(97)->name == "ServerViewSelf");
    assert(!NetFunctionTable::find(98) && !NetFunctionTable::find(116));
    assert(NetFunctionTable::find(117)->owner == "AAoCPlayerController");
    assert(NetFunctionTable::find(117)->name == "ActivateSiegeDeclarationAbility");
    // Anchors of the 117 base: live class cache and a captured client request.
    assert(NetFunctionTable::find(237)->name == "ClientReceiveStoragePayload");
    assert(NetFunctionTable::find(236)->name == "ClientReceiveStorageEvent");
    assert(NetFunctionTable::find(808)->name == "ServerRequestStorageEvent");
    // ClientInitializeCharacter: 117 + 56 = 173 (docs/classnetcache-field-index.md
    // "ClientInitializeCharacter's FieldNetIndex" -- not itself capture-confirmed,
    // but the value this table's own arithmetic derives. 142, which some
    // emitters still default to, is refuted rather than merely unanchored: a
    // live dispatch of 142 landed on ClientDebugNpc, not this function
    // (src/net/game_server/game_server_world_entry.inl:245-246), exactly
    // what this table gives for index 25 (117 + 25 = 142).
    assert(NetFunctionTable::find(173)->name == "ClientInitializeCharacter");
    assert(NetFunctionTable::index_of("ClientInitializeCharacter", NetFunctionTable::Cache::Controller) == 173);
    // Foliage gathering: the client's 945 (every gathering capture) and the
    // server's 175 (Lance "Player HARVEST Tree ASH Adult.pcap" pkt 191,
    // docs/gathering-wire.md "Interrupt: 175").
    assert(NetFunctionTable::index_of("ServerStartInteractionWithFoliage", NetFunctionTable::Cache::Controller) == 945);
    assert(NetFunctionTable::index_of("ClientInterruptInteractionWithFoliage", NetFunctionTable::Cache::Controller) ==
           175);
    assert(NetFunctionTable::find(1024)->name == "UnregisterWithEACServer");
    assert(!NetFunctionTable::find(1025));
    // The GM commands are one contiguous run; both ends are ServerGM*, and the
    // indices just outside it are not.
    assert(NetFunctionTable::find(544)->name == "ServerGMAddActiveRelicSlotsToNode");
    assert(NetFunctionTable::find(677)->name == "ServerGMWhatTimeIsIt");
    assert(NetFunctionTable::is_gm_command(544) && NetFunctionTable::is_gm_command(677));
    assert(!NetFunctionTable::is_gm_command(543) && !NetFunctionTable::is_gm_command(678));
    // The relic dispatcher uses these constants and this predicate. The
    // generated table's source line numbers selected unrelated functions;
    // check the native names and both sides of that routing regression.
    using RelicCodec = aoc::protocol::emit::NodeSummaryCodec;
    struct RelicRpc {
        uint32_t field;
        uint32_t native_field;
        const char* name;
    };
    const RelicRpc relic_rpcs[] = {
        {RelicCodec::kTakeNodeRelicActionField, 963, "ServerTakeNodeRelicAction"},
        {RelicCodec::kGMAddActiveRelicSlotsField, 544, "ServerGMAddActiveRelicSlotsToNode"},
        {RelicCodec::kGMGiveNodeARelicField, 600, "ServerGMGiveNodeARelic"},
        {RelicCodec::kGMRemoveAllRelicsField, 625, "ServerGMRemoveAllRelicsFromNode"},
        {RelicCodec::kGMRemoveRelicTypeField, 633, "ServerGMRemoveRelicTypeFromNode"},
        {RelicCodec::kGMRequestSpawnRelicOrCrateField, 638, "ServerGMRequestSpawnRelicOrCrate"},
    };
    for (const auto& rpc : relic_rpcs) {
        assert(rpc.field == rpc.native_field);
        const auto native = NetFunctionTable::find(rpc.field);
        assert(native && native->name == rpc.name && native->net_server && native->net_reliable);
        assert(NetFunctionTable::index_of(rpc.name, NetFunctionTable::Cache::Controller) == rpc.field);
        assert(RelicCodec::handles_relic_rpc(rpc.native_field));
    }
    struct UnrelatedRpc { uint32_t field; const char* name; };
    const UnrelatedRpc unrelated_rpcs[] = {
        {936, "ServerSpawnGatherableActor"},
        {517, "ServerForceBuildingMaintainance"},
        {573, "ServerGMDemotePlayerFromSiegeTeamOfficer"},
        {596, "ServerGMGetNodeData"},
        {604, "ServerGMGrantNodeWarToken"},
        {609, "ServerGMIncrementWorldVariable"},
    };
    for (const auto& rpc : unrelated_rpcs) {
        const auto native = NetFunctionTable::find(rpc.field);
        assert(native && native->name == rpc.name);
        assert(!RelicCodec::handles_relic_rpc(rpc.field));
    }
    int gm = 0;
    for (uint32_t i = 0; i < 1200; ++i) if (NetFunctionTable::is_gm_command(i)) ++gm;
    assert(gm == 134); // 137 ServerGM* exist; three carry no Net flag
    // A client-bound function names itself but flags the decode as suspect.
    assert(!NetFunctionTable::find(45)->net_server);
    assert(NetFunctionTable::describe(92) == "APlayerController::ServerUpdateLevelVisibility");
    assert(NetFunctionTable::describe(1025) == "unknown FieldNetIndex 1025");
    assert(NetFunctionTable::describe(45).find("decode is suspect") != std::string::npos);
    std::cout << "ClassNetCache field index table matches the anchored blocks\n";
}
