// ============================================================================
//  features/wars/net/game_server_node_wars.cpp -- GameServer's node war alignments
//
//  What a change of a connection's war flags sends (docs/node-wars.md "PvP: alignments, not a flag"). The rules of who is
//  flagged are NodeWarService's (features/wars/net/node_war_service.h); its hooks are node_wars.inl's.
// ============================================================================
#include "net/game_server/game_server.h"  // first: winsock order on Windows

#include <spdlog/spdlog.h>

/// Three sends, as a caravan event's alignments go and then one more:
///  - its own AlignmentComponent, whole (`pvp_send_own`, which holds the list from `pawn_alignments`, the war ones in it);
///  - the other players' views of its body (`RemotePlayers::events_changed`, the list `event_alignments_of` gives);
///  - its own client's views of every body that carries a war alignment, re-read (`RemotePlayers::reread_alignments`).
///    The client works out its relationship to a body when that body's alignments arrive, not when its own do: a
///    player flagged after the enemy's body last changed -- the second of two flagged in one pass, or one who walks
///    into the war's ZOI where the enemy already stands -- kept seeing that enemy friendly and could not target it,
///    while the enemy, whose client got the newcomer's body after its own flag, could (#1195).
void GameServer::refresh_war_alignments(const std::string& client_key) {
    const auto* cs = clients_.find(client_key);
    if (!cs || cs->bot || cs->char_id.empty()) return;
    const auto char_id = cs->char_id;
    const bool own = pvp_send_own(client_key);
    const auto views = remote_players_.events_changed(clients_, char_id, event_alignments_of(char_id));
    const auto reread = node_wars_ ? remote_players_.reread_alignments(clients_, client_key, node_wars_->alignment_records()) : 0;
    spdlog::info("[NodeWar] {}'s war alignments are {} (own container {}, {} view(s), {} body(ies) re-read)", char_id,
                 node_wars_ ? node_wars_->alignments(client_key).size() : 0, own ? "sent" : "not sent yet", views, reread);
}
