// Included inside GameServer (game_server.h), after quest_spawns.inl.
//
// The world work of world/creature_alignments.h (#46 round 4, step 10): what a dialogue's AssignAlignment and
// UnassignAlignment do to the NPC that speaks. The component keeps the alignments a creature holds once a dialogue has
// changed them and decides what each action does; this tells it a creature's class alignments and logs what the change
// came to for a player.
//
// * Where it enters Hostility. `player_relationship_of(npc, definition)` (npc_attacks.inl) asks `creature_alignments_`
//   whether the creature's alignments were changed and, if so, hands the alignments it holds now to
//   aoc::world::player_relationship_of -- the function the class-level `player_relationship` runs -- so the swing pass,
//   the taunt, a player's zone and a guard's protection all read the same Hostility for the creature the class would
//   have given. NPC-vs-NPC (`npc_friends`, the guards' own checks) stay on the class's alignments.
// * Reset. `forget_creature_ai` (npc_movement.inl) forgets the creature's changes with the rest of its state; a
//   respawn (`respawn_at_home`), a reroll, a despawn and a death run it.
// * The client is told (#46 round 5). A change writes the creature's alignment container again to every
//   connection that watches the creature (`send_creature_alignments`); a creature that is restored where its channel stays
//   open (`CreatureAlignments::restore`: the death branch of `tick_npc_attacks`, `respawn_at_home`) sends its class's; and
//   an open carries the list it holds (`tick_monster_population`, NpcEmitter::build_monster_payload). A GM spawn's and a
//   plot's service NPC's open still carries the class's. That the client redraws on the rewritten container is INFERRED
//   (docs/creature-alignments.md).
// Logged "[Alignment] ...".

/// The sink of `creature_alignments_`: thin forwards to the members below, as QuestSpawnRelay is to quest_spawns.inl.
struct CreatureAlignmentRelay final : aoc::world::ICreatureAlignmentSink {
    GameServer& server;
    explicit CreatureAlignmentRelay(GameServer& owner) : server(owner) {}
    std::optional<aoc::world::RelationshipSide> class_side(uint64_t actor) override { return server.creature_class_side(actor); }
    void changed(uint64_t actor, const aoc::world::RelationshipSide& before,
                 const aoc::world::RelationshipSide& now) override {
        server.creature_alignments_changed(actor, before, now);
    }
};
CreatureAlignmentRelay creature_alignment_relay_{*this};
aoc::world::CreatureAlignments creature_alignments_{creature_alignment_relay_};

/// The alignments the creature spawned with: its spawn's and its class's (`spawn_side`), for a creature that has one.
std::optional<aoc::world::RelationshipSide> creature_class_side(uint64_t actor) {
    const auto* npc = npc_combat().find(actor);
    if (!npc || !npc->monster_definition) return std::nullopt;
    return aoc::world::spawn_side(*npc->monster_definition, npc->spawn_alignments);
}

/// What a creature is to a player, said in a word for the log: the relationship's name and what the creature does with
/// it.
std::string creature_alignments_words(const aoc::world::RelationshipSide& side) {
    const auto found = aoc::world::player_relationship_of(relationship_catalog(), side,
                                                          aoc::world::player_side(alignment_catalog()));
    if (!found.defined) return "undefined (it fights as it did before there were relationships)";
    return fmt::format("{} ({})", found.to_player->name,
                       found.hostility.starts     ? "it starts fights"
                       : found.hostility.finishes ? "it only fights back"
                                                  : "it never fights one");
}

/// The creature's alignments changed: its relationship to a player, before and now. Nothing is cached per actor, so
/// the next combat tick asks `player_relationship_of` again and reads the new answer; the client is sent the new list.
void creature_alignments_changed(uint64_t actor, const aoc::world::RelationshipSide& before,
                                 const aoc::world::RelationshipSide& now) {
    const auto* npc = npc_combat().find(actor);
    spdlog::info("[Alignment] {} ({:#x}) was {} to a player; it is {}", npc ? npc->id : std::string("?"), actor,
                 creature_alignments_words(before), creature_alignments_words(now));
    if (npc) send_creature_alignments(*npc, now.alignments);
}

/// The creature's alignments, written again to every connection that watches it (`watching`: it is open there, on a
/// channel): the whole container, as retail resends a player's on every change (docs/pvp-flag.md), in the block of the
/// creature's AlignmentComponent -- component 0, actor + 6 -- with the creature's server id and randomizer, shaped like
/// `send_npc_in_combat`. A connection that does not watch it is sent nothing: it is given the list by its open.
void send_creature_alignments(const aoc::world::NpcCombatant& npc, const std::vector<uint64_t>& alignments) {
    namespace emit = aoc::protocol::emit;
    const emit::FIntrepidNetworkGUID component{npc.actor_guid + aoc::net::NpcEmitter::component_offset(0), npc.server_id,
                                               npc.randomizer};
    // The identity its open writes into the Instigator, and CharacterInfo: the actor's own GUID.
    const auto identity = aoc::world::npc_guid_words(npc.actor_guid, npc.server_id, npc.randomizer);
    const auto block = emit::AlignmentCodec::creature_alignments_block(
        component, alignments, aoc::world::MonsterDefinition::kInstigatorAlignment, identity);
    size_t told = 0;
    for (auto& [client_key, cs] : clients_) {
        const auto channel = watching(cs, npc);
        if (!channel) continue;
        if (send_reliable_blocks(cs, cs.addr, client_key, channel, block)) ++told;
        else spdlog::warn("[Alignment] {}'s alignments could not be sent to {}", npc.id, client_key);
    }
    spdlog::info("[Alignment] {} ({:#x}) holds {} alignment(s); sent to the {} connection(s) that watch it", npc.id,
                 npc.actor_guid, alignments.size(), told);
}

/// One AssignAlignment or UnassignAlignment of a story dialogue, run: the text for the log.
std::string creature_alignment_run(const aoc::world::StoryAlignmentRequest& request) {
    const auto* record = relationship_catalog().alignment(request.alignment);
    const std::string alignment = record ? record->name : std::string("an alignment the design data lacks");
    if (!request.actor)
        return fmt::format("{} {} ({:#x}): the talk has no NPC to name; nothing changed",
                           request.assign ? "AssignAlignment" : "UnassignAlignment", alignment, request.alignment);
    return alignment + ": " +
           (request.assign ? creature_alignments_.assign(request.actor, request.alignment)
                           : creature_alignments_.unassign(request.actor, request.alignment));
}
