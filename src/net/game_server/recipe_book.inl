// Included inside GameServer (game_server.h), after node_reputation.inl.
//
// OwnerInfo's PlayerKnownRecipeIds (handle 60, docs/crafting.md "Learning a recipe"): the character's recipe book, the
// whole list, once the pawn's OwnerInfo is out and the pawn is up, and again whenever a learn changed it. The book is
// CharacterPersistence's (read at login, no craft reads the database); what the client was last sent is
// cs.known_recipes. False when a send failed, which leaves it owed.
bool replicate_known_recipes(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                             const aoc::world::CharacterSnapshot& state) {
    if (!cs.owner_info_exported || !cs.character_replication.ready() || state.identity.id.empty()) return true;
    const auto& book = stored_.known_recipes(state.identity.id);
    if (!cs.known_recipes.due(book)) return true;
    if (!send_pawn_blocks(cs, addr, client_key,
                          aoc::protocol::emit::OwnerInfoCodec::known_recipes_block(owner_info_guid(client_key), book))) {
        spdlog::warn("[Recipes] The recipe book of {} could not be sent; it goes out on the next heartbeat",
                     state.identity.name);
        return false;
    }
    cs.known_recipes.sent(book);
    spdlog::info("[Recipes] {} recipes of {} sent (OwnerInfo PlayerKnownRecipeIds)", book.size(), state.identity.name);
    return true;
}
