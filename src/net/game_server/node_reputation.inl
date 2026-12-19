// Included inside GameServer (game_server.h), after warehouse.inl.
//
// OwnerInfo's NodeToPlayerReputation (field 13, protocol notes "NodeToPlayerReputation"): whatever the client does
// not hold of the character's reputation with the nodes, on the chain features/nodes/net/node_reputation_replication.h
// keeps -- the whole map once the pawn's OwnerInfo is out and the pawn is up, then each change. Reliable, as the wallet's.
// False when a send failed, which leaves it owed.
bool replicate_reputation(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                          const aoc::world::CharacterSnapshot& state) {
    if (!cs.owner_info_exported || !cs.character_replication.ready() || state.identity.id.empty()) return true;
    std::string sent;
    const bool ok = node_reputations_.replicate(
        cs.reputation, state.identity.id, owner_info_guid(client_key),
        [&](const aoc::protocol::emit::BunchWriter& block) { return send_pawn_blocks(cs, addr, client_key, block); }, &sent);
    if (!ok)
        spdlog::warn("[Reputation] The reputation of {} could not be sent; it goes out on the next heartbeat",
                     state.identity.name);
    else if (!sent.empty())
        spdlog::info("[Reputation] {} reputation of {} sent (OwnerInfo NodeToPlayerReputation)", sent, state.identity.name);
    return ok;
}
