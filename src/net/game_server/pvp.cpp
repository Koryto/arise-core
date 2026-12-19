// Out-of-line GameServer members split from pvp.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "config/dev_settings.h"
#include "features/live_rates/data/live_rates.h"

uint64_t GameServer::PvpRelay::alignment_named(std::string_view name) {
    const auto* record = server.relationship_catalog().alignment(name);
    return record ? record->id : 0;
}

std::optional<aoc::pvp::AlignmentRules> GameServer::PvpRelay::rules_of(std::string_view name) {
    const auto* record = server.relationship_catalog().alignment(name);
    if (!record) return std::nullopt;
    return aoc::pvp::AlignmentRules{record->flagging_actions, record->removal_timer};
}

double GameServer::PvpRelay::synchronized_seconds() { return server.synchronized_seconds(); }

bool GameServer::PvpRelay::send_own(const std::string& key) { return server.pvp_send_own(key); }

bool GameServer::PvpRelay::send_controller_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) {
    auto* cs = server.clients_.find(key);
    return cs && !cs->bot && server.send_controller_rpc(*cs, cs->addr, key, field, parameters).has_value();
}

size_t GameServer::PvpRelay::send_views(const std::string& char_id, const aoc::world::PvpAlignment& pvp) {
    return server.remote_players_.pvp_changed(server.clients_, char_id, pvp);
}

// The character record keeps them (WorldState::set_corruption writes before it publishes); the owner's stats carry
// `Corruption` (design/stat-definitions.json), so the connection's state goes out again.
bool GameServer::PvpRelay::store_corruption(const std::string& char_id, float corruption, float blight) {
    try {
        if (!server.character_states_.set_corruption(char_id, corruption, blight)) return false;
    } catch (const std::exception& error) {
        spdlog::warn("[PvP] Corruption of {} could not be written: {}", char_id, error.what());
        return false;
    }
    std::vector<std::string> keys;
    for (const auto& [key, cs] : server.clients_)
        if (cs.char_id == char_id && !cs.bot) keys.push_back(key);
    for (const auto& key : keys)
        if (auto* cs = server.clients_.find(key)) server.replicate_character_state(*cs, cs->addr, key);
    return true;
}


/// The own pawn's alignments: PlayerPawn_C's starting ones, each with the empty instance, then `Instigator` naming
/// the character (`own_alignments`: a Summoner's pet matches its owner on it, and Ally-only skills need that), with
/// the character's PvP tier in place (PvpFlags::apply), and SportFisher with the player's guid once a bite gave it
/// (sport_fishing.inl; nothing takes it away again). What the login, the guild (which adds GuildMember), every
/// resend and the pet's inherited half send: the container is replicated whole, so a list without one of these
/// would take it from the client.
std::vector<aoc::protocol::emit::Alignment> GameServer::pawn_alignments(const std::string& client_key) {
    std::vector<aoc::protocol::emit::Alignment> out;
    const auto* starting = alignment_catalog().player();
    if (!starting) return out;
    const auto* cs = clients_.find(client_key);
    if (!cs) {
        for (const auto record : starting->alignments) out.push_back({record, {}});
        return out;
    }
    out = own_alignments(cs->char_id);
    std::vector<aoc::protocol::emit::AlignmentTimer> timers;
    pvp_flags_.apply(cs->char_id, out, timers);
    // A party member's group (#536): Party, or Raid, with the GroupGuid as its instance, after the tier and the
    // node, before the GuildMember the guild adds (INVITE pkt 284, guild INV pkt 557; docs/party-system.md).
    if (const auto group = party_alignment_of(cs->char_id)) out.push_back({group->record, {group->guid}});
    if (cs->sport_fishing.fisher_alignment_sent)
        if (const auto* catalog = sport_catalog())
            out.push_back({catalog->sport_fisher_alignment(), {character_guid_words(cs->char_id)}});
    // The caravan events the character is in (CaravanEvent's alignment_added): Event_Attacker or Event_Defender with the event's InstanceGuid,
    // last of the pawn's own, before the GuildMember the guild adds (the retail attacker's container, docs/caravans-kill.md "Alignment containers").
    // Two characters are enemies when a pair meets on the SAME instance (RelationshipCatalog::meets), so this list is what the pair permissions read.
    out.insert(out.end(), cs->event_alignments.begin(), cs->event_alignments.end());
    // The node wars the character is flagged in now (NodeWarService::alignments, docs/node-wars.md): NodeWarInstigator or
    // NodeWarRecipient with the war's guid, whose War_Enemy relationship lets the two sides harm each other.
    if (node_wars_) {
        const auto wars = node_wars_->alignments(client_key);
        out.insert(out.end(), wars.begin(), wars.end());
    }
    // The duel the character is fighting (DuelService::alignments, docs/duels.md "The PvP permission"): Duel with the instigator's CharacterGuid, whose Duel -> Duel
    // Hostile lets the two harm each other whatever their tier. After Party, as in the captured containers (frames 595 and 598).
    const auto duel = duels_.alignments(cs->char_id);
    out.insert(out.end(), duel.begin(), duel.end());
    return out;
}


/// The group `char_id` is in, as its alignment: `Party` with the party's GroupGuid as the instance (retail's own pawn,
/// INVITE pkt 284: Party[3a675517-...] beside the 300 that created that party), `Raid` for a raid (INFERRED: no capture
/// holds one; the tank's crowd-control rules already name it so, game_server_prepared_immunity.cpp). None in no announced party.
std::optional<aoc::world::PlayerBodyGroup> GameServer::party_alignment_of(const std::string& char_id) {
    const auto view = party_service_.view_of(char_id);
    if (!view) return std::nullopt;
    const auto* record = relationship_catalog().alignment(
        view->type == aoc::protocol::emit::PartyRpcCodec::kGroupTypeRaid ? "Raid" : "Party");
    if (!record) return std::nullopt;
    return aoc::world::PlayerBodyGroup{record->id, view->guid};
}


/// After the party frame told `client_key` its group (IPartySink::send_group, every join, leave, kick, promotion and
/// disband): when its group alignment changed, its own AlignmentComponent goes again whole (`pvp_send_own`, which holds
/// it from `pawn_alignments`) and so do the other players' views of its body (`RemotePlayers::group_changed`).
void GameServer::refresh_party_alignment(const std::string& client_key) {
    const auto* cs = clients_.find(client_key);
    if (!cs || cs->bot || cs->char_id.empty()) return;
    const auto group = party_alignment_of(cs->char_id);
    auto& sent = party_alignment_sent_[cs->char_id];
    if (sent == group) return;
    sent = group;
    if (!group) party_alignment_sent_.erase(cs->char_id);
    const auto char_id = cs->char_id;
    const bool own = pvp_send_own(client_key);
    const auto views = remote_players_.group_changed(clients_, char_id, group);
    spdlog::info("[Party] {}'s group alignment {} (own container {}, {} view(s))", char_id,
                 group ? "is set" : "is taken off", own ? "sent" : "not sent yet", views);
}


/// The caravan events `char_id` is in, as the alignments its body carries (`PlayerBodyLook::events`): what a new open of its body draws. Of the
/// connection that played it last, as RemotePlayers picks one per character; none for a character no connection plays.
std::vector<aoc::world::PlayerBodyGroup> GameServer::event_alignments_of(const std::string& char_id) {
    const ClientState* found = nullptr;
    std::string found_key;
    for (const auto& [key, cs] : clients_) {
        if (cs.bot || cs.char_id != char_id) continue;
        if (!found || cs.last_activity > found->last_activity) {
            found = &cs;
            found_key = key;
        }
    }
    std::vector<aoc::world::PlayerBodyGroup> out;
    if (!found) return out;
    for (const auto& alignment : found->event_alignments)
        if (alignment.instances.size() == 1) out.push_back({alignment.record_id, alignment.instances.front()});
    // And the node wars it is flagged in (docs/node-wars.md), one entry per war, so another player's client reads the pair.
    if (node_wars_)
        for (const auto& alignment : node_wars_->alignments(found_key))
            for (const auto& instance : alignment.instances) out.push_back({alignment.record_id, instance});
    // And the duel it is fighting, with the instance timer its container carries (captured_duel_alignments_view_duel_f598).
    const auto duel = duels_.alignments(char_id);
    const auto duel_timers = duels_.timers(char_id);
    for (const auto& alignment : duel)
        for (const auto& instance : alignment.instances) {
            aoc::world::PlayerBodyGroup entry{alignment.record_id, instance};
            for (const auto& timer : duel_timers)
                if (timer.record_id == alignment.record_id) {
                    entry.timer_set_at = timer.set_at;
                    entry.timer_key = timer.key;
                }
            out.push_back(entry);
        }
    return out;
}


/// After CaravanEvent put an alignment on `client_key`'s character or took one off (caravans.inl): its own AlignmentComponent goes again whole
/// (`pvp_send_own`, which holds the list from `pawn_alignments`) and so do the other players' views of its body (`RemotePlayers::events_changed`), as
/// `refresh_party_alignment` does for a group. Not to a bot, nor to a character no connection plays.
void GameServer::refresh_event_alignments(const std::string& client_key) {
    const auto* cs = clients_.find(client_key);
    if (!cs || cs->bot || cs->char_id.empty()) return;
    const auto char_id = cs->char_id;
    const bool own = pvp_send_own(client_key);
    const auto views = remote_players_.events_changed(clients_, char_id, event_alignments_of(char_id));
    spdlog::info("[CaravanEvent] {}'s event alignments are {} (own container {}, {} view(s))", char_id, cs->event_alignments.size(),
                 own ? "sent" : "not sent yet", views);
}


/// The instance timers that go with `pawn_alignments`: Combatant's while the character is flagged, none otherwise.
std::vector<aoc::protocol::emit::AlignmentTimer> GameServer::pawn_alignment_timers(const std::string& client_key) {
    std::vector<aoc::protocol::emit::Alignment> list;
    std::vector<aoc::protocol::emit::AlignmentTimer> timers;
    if (const auto* cs = clients_.find(client_key)) {
        pvp_flags_.apply(cs->char_id, list, timers);
        // The Duel alignment's own timer (key kDuelTimerKey), beside Combatant's if both stand.
        const auto duel = duels_.timers(cs->char_id);
        timers.insert(timers.end(), duel.begin(), duel.end());
    }
    return timers;
}


/// The own pawn's AlignmentComponent again, whole: the guild's list when guilds are on (GuildMember with it), the
/// pawn's otherwise. Not before the login sent it (that one carries the tier already), never to a bot.
bool GameServer::pvp_send_own(const std::string& client_key) {
    namespace emit = aoc::protocol::emit;
    auto* cs = clients_.find(client_key);
    if (!cs || cs->bot || !cs->alignments_sent) return false;
    const auto alignments = guild_service_ ? guild_service_->alignments(client_key, cs->char_id) : pawn_alignments(client_key);
    const bool sent = send_pawn_blocks(*cs, cs->addr, client_key,
                                       emit::AlignmentCodec::alignments_block(alignment_component_guid(client_key),
                                                                              alignments, pawn_alignment_timers(client_key)));
    // Its pet inherits the list: it goes again with it (`refresh_pet_alignment`). Only when the owner's went: a
    // caller retries a `false` (`caravan_offer_restore_pending_`), and the pet's goes with that retry.
    // Its ship's (`refresh_ship_alignment`) and mount's (`refresh_mount_alignment`, #1980) inherit the same list.
    if (sent) {
        refresh_pet_alignment(client_key);
        refresh_ship_alignment(client_key, false);
        refresh_mount_alignment(client_key);
    }
    return sent;
}

/// The summoned pet inherits its owner's alignments (`pet_alignment_block`, AlignmentCodec::owned_creature): the
/// Party group, the PvP flag, caravan events, duels and node wars among them (`pawn_alignments`). Each time the owner's
/// own container goes again whole (`pvp_send_own`), its pet's AlignmentComponent does too, to its owner on the pet's
/// channel and to every client holding a current view of it; a view still opening takes the current list when it opens
/// (`sync_pet_actor_views`). Without it a pet summoned before its owner joined a party stays its new party members'
/// enemy on their screens. The server's own permissions already follow the owner (`pair_permissions`,
/// `pet_side_for`). Returns the sends made.
size_t GameServer::refresh_pet_alignment(const std::string& client_key) {
    auto* cs = clients_.find(client_key);
    if (!cs || cs->bot || !cs->active_pet) return 0;
    const auto& pet = *cs->active_pet;
    const auto actor = pet.actor.ObjectId;
    const auto generation = pet_effects_.generation(actor);
    const auto block = pet_alignment_block(pet.actor, pet.owner, pawn_alignments(client_key));
    size_t sent = send_on_mount_channel(*cs, client_key, pet.channel, block) ? 1 : 0;
    for (auto& [key, viewer] : clients_) {
        if (key == client_key || viewer.bot) continue;
        const auto at = viewer.pet_actor_views.find(actor);
        if (at == viewer.pet_actor_views.end()) continue;
        const auto& view = at->second;
        if (!view.known(generation)) continue;
        if (send_on_mount_channel(viewer, key, viewer.population_channels.channel_of(actor), block)) ++sent;
    }
    return sent;
}


/// A ship's AlignmentComponent block as it stands now (net/boats/ship_open.h, ship_alignment_block): its owner's live list
/// inherited -- the very list the owner's own pawn carries (`pvp_send_own`): tier, a zone's Combatant, party, guild, events,
/// duels -- and its own Combatant while a lawless zone holds it (`settle_ship_zones`) and Instigator. docs/boats.md 4.3.
aoc::protocol::emit::BunchWriter GameServer::ship_alignment_block_of(const std::string& owner_key, const aoc::net::ActiveBoat& boat) {
    const auto* cs = clients_.find(owner_key);
    const auto owner = !cs ? std::vector<aoc::protocol::emit::Alignment>{}
                       : guild_service_ ? guild_service_->alignments(owner_key, cs->char_id) : pawn_alignments(owner_key);
    return aoc::net::boats::ship_alignment_block(boat.ship->actor, owner, boat.character_guid, boat.zone_combatant);
}

/// A fish tank's, radar's or potion launcher's block, `part` its actor's ObjectId: none when it is none of them.
/// It hangs on the ship's own list alone, never on the owner's (pkt2701, pkt2705; BP_PotionLauncherBase).
std::optional<aoc::protocol::emit::BunchWriter> GameServer::ship_part_alignment_block(const aoc::net::ActiveBoat& boat,
                                                                                      uint64_t part) const {
    const auto block = [&](const aoc::net::BoatActor& at, bool tank) {
        return aoc::net::boats::part_alignment_block(at.actor, tank, at.character_guid, at.zone_combatant,
                                                     boat.character_guid, boat.zone_combatant);
    };
    for (const auto& tank : boat.tanks)
        if (tank.actor.actor.ObjectId == part) return block(tank.actor, true);
    for (const auto& weapon : boat.weapons)
        if (weapon.actor.actor.ObjectId == part) return block(weapon.actor, false);
    return std::nullopt;
}

/// The owner's ship is a character that inherits its owner's alignments (ABaseNavalVehicle : ABaseVehicle : ABaseCharacter
/// with an AlignmentComponent, docs/client type layout client type layout; retail's Corsair open carries the owner's whole
/// list, pkt2669): each time the owner's own container goes again (`pvp_send_own`), the ship's goes again whole, to its owner
/// on the boat channel and to every viewer holding it (ShipView, its parts sent). `parts`: its tanks' and radar's too, whose
/// lists change only with the ship's zone (`settle_ship_zones`). A view that opens later takes the current lists when its
/// parts go (`sync_ship_views`, `sync_ship_parts`). INFERRED: no capture re-sends a ship's container, so
/// AOC_SHIP_ALIGNMENT_REFRESH_OFF=1 stops every such send. Returns the sends made. #1784.
size_t GameServer::refresh_ship_alignment(const std::string& client_key, bool parts) {
    if (aoc::config::dev_settings::flag("AOC_SHIP_ALIGNMENT_REFRESH_OFF")) return 0;
    auto* cs = clients_.find(client_key);
    if (!cs || cs->bot || !cs->active_boat) return 0;
    const auto& boat = *cs->active_boat;
    if (boat.phase != aoc::net::BoatPhase::Afloat || !boat.ship) return 0;
    const auto ship = boat.ship->actor.ObjectId;
    const auto block = ship_alignment_block_of(client_key, boat);
    size_t sent = send_on_mount_channel(*cs, client_key, boat.ship->channel, block) ? 1 : 0;
    if (parts) {
        for (const auto& tank : boat.tanks)
            if (const auto part = ship_part_alignment_block(boat, tank.actor.actor.ObjectId))
                sent += send_on_mount_channel(*cs, client_key, tank.actor.channel, *part) ? 1 : 0;
        for (const auto& weapon : boat.weapons)
            if (const auto part = ship_part_alignment_block(boat, weapon.actor.actor.ObjectId))
                sent += send_on_mount_channel(*cs, client_key, weapon.actor.channel, *part) ? 1 : 0;
    }
    for (auto& [key, viewer] : clients_) {
        if (key == client_key || viewer.bot) continue;
        const auto at = viewer.ship_views.find(ship);
        if (at == viewer.ship_views.end() || !at->second.known(boat.block_base) || !at->second.extras_sent) continue;
        sent += send_on_mount_channel(viewer, key, viewer.population_channels.channel_of(ship), block) ? 1 : 0;
        if (!parts) continue;
        for (const auto& shown : at->second.parts)
            if (shown.opened && shown.port_sent)
                if (const auto part = ship_part_alignment_block(boat, shown.actor))
                    sent += send_on_mount_channel(viewer, key, viewer.population_channels.channel_of(shown.actor), *part) ? 1 : 0;
    }
    return sent;
}

/// The summoned mount inherits its owner's live alignments (`summoned_mount_alignment_block`, AlignmentCodec::owned_creature,
/// docs/mounts.md:1475, #1980): PvP tier, lawless-zone Combatant, Party/Raid, Guild, caravan events, node wars, and duels.
/// Each time the owner's own AlignmentComponent goes again whole (`pvp_send_own` or `guild_send_state`), the mount's
/// AlignmentComponent goes again to its owner on the mount's channel and to every observer holding a completed view of it
/// (`remote_mount_views`), and the kept `ActiveMount::summon` copy is updated so late observers open it with current
/// alignments too. Without this, clients see enemy mounts as friendly/untargetable ("Invalid target") in open sea and PvP.
/// Returns the sends made.
size_t GameServer::refresh_mount_alignment(const std::string& client_key) {
    static_assert(aoc::net::kMountInstigatorAlignment == aoc::world::MonsterDefinition::kInstigatorAlignment);
    auto* cs = clients_.find(client_key);
    if (!cs || cs->bot || !cs->active_mount || !cs->active_mount->summon) return 0;
    auto& mount = *cs->active_mount;
    const auto owner_alignments =
        guild_service_ ? guild_service_->alignments(client_key, cs->char_id) : pawn_alignments(client_key);
    if (owner_alignments.empty()) return 0;
    auto updated = std::make_shared<aoc::net::SummonedMount>(*mount.summon);
    updated->owner_alignments = owner_alignments;
    mount.summon = std::move(updated);
    const auto actor = mount.actor.ObjectId;
    const auto block = aoc::net::summoned_mount_alignment_block(mount.actor, mount.summon->creature_guid, mount.owner,
                                                                owner_alignments);
    size_t sent = send_on_mount_channel(*cs, client_key, mount.channel, block) ? 1 : 0;
    for (auto& [key, viewer] : clients_) {
        if (key == client_key || viewer.bot) continue;
        const auto at = viewer.remote_mount_views.find(actor);
        if (at == viewer.remote_mount_views.end() || !at->second.opened) continue;
        const auto channel = viewer.population_channels.channel_of(actor);
        if (!channel) continue;
        if (send_on_mount_channel(viewer, key, channel, block)) ++sent;
    }
    return sent;
}

/// A harmful act on a player: whoever struck turns Combatant, when the victim's alignment flags an attack, and is told
/// whom they hit (`PvpFlags::acted`, docs/pvp-flag.md "What this server does"). `striker_actor` is the actor the act is
/// attributed to, the one the damage is: only a character's counts. A creature's blow, and a zone or effect no
/// character owns, flag no one. A pet's blow arrives with its owner as the striker (`land_pet_hit`), as its damage is
/// the owner's, so it flags the owner. Nor does striking oneself (Tank Delay Pain, a self-cast). The victim is not
/// tested for being dead: a killing blow flags too, and every road that lands a blow refuses a dead victim before it.
/// Called with client_mu_ held.
void GameServer::note_player_harm(uint64_t striker_actor, const std::string& victim_key) {
    note_player_act(striker_actor, victim_key, aoc::pvp::TargetingIntention::Harm);
    // Pet versus player (`pet_pvp`, docs/summoner.md): every harm a player does another passes here, a pet's own blow
    // too (its owner is the striker). The victim's pet answers the striker (`pet_defends`: not Passive, not fighting
    // already), and the striker's pet in Assist stance joins its owner (`pet_assists`), each only on a player its own
    // owner may harm (`pet_player_foe`).
    if (!aoc::live_rates::pet_pvp_on()) return;
    pet_defends(victim_key, striker_actor);
    if (const auto striker_key = client_of_actor(striker_actor); striker_key && *striker_key != victim_key)
        pet_assists(*striker_key, character_actor(victim_key));
}


/// A helpful act on another player: an effect for allies that landed on them (`land_effects`). The same flag as a
/// harmful one, when the helped one's alignment flags a Support (a Combatant's or a Corrupted's, not a NonCombatant's),
/// and the controller is told with Support. Called with client_mu_ held.
void GameServer::note_player_help(uint64_t helper_actor, const std::string& helped_key) {
    note_player_act(helper_actor, helped_key, aoc::pvp::TargetingIntention::Support);
}


/// The body of `char_id` as `watcher`'s client holds it, which is not the pawn guid their own connection knows
/// (RemotePlayers::body_of); none when that client has no open view of it, and the RPC parameter is left null.
std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> GameServer::pvp_body_seen_by(const ClientState& watcher, const std::string& char_id) {
    if (const auto* body = remote_players_.body_of(char_id)) {
        const auto view = watcher.remote_player_views.find(body->ObjectId);
        if (view != watcher.remote_player_views.end() && view->second.opened) return *body;
    }
    return std::nullopt;
}


/// The one body of the two: the actor must be a character, other than the one acted on, and both must have a session.
void GameServer::note_player_act(uint64_t actor, const std::string& other_key, aoc::pvp::TargetingIntention intention) {
    const auto character = actor ? character_effects_.character_of(actor) : std::nullopt;
    const auto actor_key = character ? caster_of(*character) : std::nullopt;
    if (!actor_key || *actor_key == other_key) return;
    const auto* acting = clients_.find(*actor_key);
    const auto* other = clients_.find(other_key);
    if (!acting || !other) return;
    // Within an active duel nothing flags: the Duel alignment's flagging_actions is 0 (design/character-relationships.json:596; docs/duels.md "The PvP permission").
    if (duels_.fighting(acting->char_id, other->char_id)) return;
    // Opposing citizens flagged against each other in a node war (NodeWarInstigator / NodeWarRecipient) also have
    // flagging_actions 0 on harmful acts (design/character-relationships.json:717, 742; docs/node-wars.md).
    if (intention == aoc::pvp::TargetingIntention::Harm && node_wars_ && node_wars_->opponents(*actor_key, other_key)) return;
    const auto target = pvp_body_seen_by(*acting, other->char_id);
    const auto name = character_states_.read(*actor_key, [](const auto& sheet) { return sheet.identity().name; });
    pvp_flags_.acted(*actor_key, acting->char_id, name.value_or(acting->char_id), other->char_id, target, intention);
    end_respawn_protection_if_flagged(*actor_key);
}


/// A character took something from another player's ash pile: they turn Combatant, whatever the owner's tier or presence
/// (`PvpFlags::took_from_pile`, docs/player-death-ashes.md R2). `owner_char_id` is the pile's owner, who may be offline;
/// their body goes into the notice when the taker's client holds one, and the parameter is null otherwise. Called with
/// client_mu_ held, once an item has left the pile: a take the pile refused is not reported.
void GameServer::note_pile_take(const std::string& taker_key, const std::string& owner_char_id) {
    const auto* taker = clients_.find(taker_key);
    if (!taker || taker->char_id.empty()) return;
    const auto name = character_states_.read(taker_key, [](const auto& sheet) { return sheet.identity().name; });
    pvp_flags_.took_from_pile(taker_key, taker->char_id, name.value_or(taker->char_id), owner_char_id,
                              pvp_body_seen_by(*taker, owner_char_id));
    end_respawn_protection_if_flagged(taker_key);
}

/// The break-open of a crate (ICD_CargoActor input 1, bIsFlaggingAction) is done: the breaker turns Combatant as retail's
/// do at that moment, the container alone and no NotifyFlaggingReason (`PvpFlags::flagging_interaction`; Lance "Player
/// OPEN Crate crowbar" pkt837, CoA pkt855). Called with client_mu_ held.
void GameServer::note_flagging_interaction(const std::string& client_key) {
    const auto* actor = clients_.find(client_key);
    if (!actor || actor->char_id.empty()) return;
    const auto name = character_states_.read(client_key, [](const auto& sheet) { return sheet.identity().name; });
    pvp_flags_.flagging_interaction(client_key, actor->char_id, name.value_or(actor->char_id));
    end_respawn_protection_if_flagged(client_key);
}


/// Whether a kill between these two characters charges no Corruption, whatever the victim's tier: the opposing sides of
/// one event (an Attacker and a Defender holding the same instance, the caravan PvP event; the records are the design's,
/// asked by name, and a design that lacks one gives 0 and the normal rules run), two citizens flagged against each other
/// in a node war (NodeWarService::opponents, docs/node-wars.md), and the two sides of an active duel (Duel -> Duel is
/// Hostile with flagging_actions 0, design/character-relationships.json:585-596; docs/duels.md "The PvP permission":
/// "nothing in the duel flags either player"). One rule for a player's kill and a mount's (#1799: a duelist who killed
/// the opponent's mount was made Corrupted).
bool GameServer::kill_is_sanctioned(const std::string& killer_key, const std::string& victim_key) {
    namespace rules = aoc::pvp::corruption_rules;
    if (rules::event_opponents(pawn_alignments(killer_key), pawn_alignments(victim_key),
                               pvp_relay_.alignment_named(rules::kEventAttackerAlignment),
                               pvp_relay_.alignment_named(rules::kEventDefenderAlignment)))
        return true;
    if (node_wars_ && node_wars_->opponents(killer_key, victim_key).has_value()) return true;
    const auto* killer = clients_.find(killer_key);
    const auto* victim = clients_.find(victim_key);
    return killer && victim && duels_.fighting(killer->char_id, victim->char_id);
}


/// A player was brought down by a character: the killer takes Corruption when the dead one was a NonCombatant, unless the
/// kill is sanctioned (`kill_is_sanctioned`: an event's, a node war's or a duel's two sides; `PvpFlags::killed`,
/// docs/pvp-corruption.md). Called where the death is decided
/// and BEFORE `settle_player_death`,
/// which takes Combatant off the dead one: the tier read here is the tier they died in. `killer_actor` is the actor the
/// kill is attributed to, as for `note_player_harm`: a character's counts (a pet's kill reaches it as its owner's),
/// a creature's or a zone nobody owns does not, nor does a character who killed themselves. Called with client_mu_ held.
void GameServer::note_player_kill(uint64_t killer_actor, const std::string& victim_key) {
    const auto character = killer_actor ? character_effects_.character_of(killer_actor) : std::nullopt;
    const auto killer_key = character ? caster_of(*character) : std::nullopt;
    if (!killer_key || *killer_key == victim_key) return;
    const auto* killer = clients_.find(*killer_key);
    const auto* victim = clients_.find(victim_key);
    if (!killer || !victim) return;
    const auto killer_state = character_states_.snapshot(*killer_key);
    const auto victim_state = character_states_.snapshot(victim_key);
    if (!killer_state || !victim_state) return;
    // A node war's kill is also the war's: a point for the killer's node.
    const bool war_opponents = node_wars_ && node_wars_->opponents(*killer_key, victim_key).has_value();
    const float corruption_before = pvp_flags_.held(killer->char_id).corruption;
    pvp_flags_.killed(*killer_key, killer->char_id, killer_state->identity.name, pvp_flags_.state(victim->char_id).tier,
                      killer_state->identity.level, victim_state->identity.level,
                      pvp_body_seen_by(*killer, victim->char_id), kill_is_sanctioned(*killer_key, victim_key));
    if (war_opponents) node_wars_->kill(*killer_key, victim_key);
    {
        const double now_s = synchronized_seconds();
        const double grace_s = aoc::balance::corruption_ex_ally_grace_seconds();
        const auto* kg = guild_registry_.guild_of(killer->char_id);
        const auto* vg = guild_registry_.guild_of(victim->char_id);
        const std::optional<aoc::pvp::GroupGuid> k_guild = kg ? std::optional<aoc::pvp::GroupGuid>(kg->guid) : std::nullopt;
        const std::optional<aoc::pvp::GroupGuid> v_guild = vg ? std::optional<aoc::pvp::GroupGuid>(vg->guid) : std::nullopt;
        aoc::pvp::CorruptedKillCredit credit;
        credit.killer_char_id = killer->char_id;
        credit.killer_account_id = killer->account;
        credit.killer_level = killer_state->identity.level;
        credit.killer_party_guid = party_service_.group_guid_of(killer->char_id);
        credit.same_account = !killer->account.empty() && killer->account == victim->account;
        credit.same_party = party_service_.same_group(killer->char_id, victim->char_id);
        credit.same_guild = k_guild.has_value() && v_guild.has_value() && *k_guild == *v_guild;
        credit.friends_with_victim = friends_.are_friends(killer->char_id, victim->char_id);
        credit.recent_ex_ally = recent_allies_.were_recent_allies(
            killer->char_id, victim->char_id, k_guild, v_guild, now_s, grace_s);
        credit.at_seconds = now_s;
        last_death_kill_credit_[victim->char_id] = std::move(credit);
    }
    if (telemetry_.on(aoc::telemetry::Family::Combat)) telemetry_.pvp_kill(killer->char_id, victim->char_id, static_cast<int64_t>(pvp_flags_.state(victim->char_id).tier), killer_state->identity.level, victim_state->identity.level, corruption_before, pvp_flags_.held(killer->char_id).corruption);
}

void GameServer::record_pvp_damage_for_assist(const std::string& attacker_key, const std::string& victim_key,
                                              double damage) {
    if (!aoc::balance::corruption_anti_laundering_enabled() || !(damage > 0.0) || attacker_key == victim_key) return;
    const auto* attacker = clients_.find(attacker_key);
    const auto* victim = clients_.find(victim_key);
    if (!attacker || !victim || attacker->char_id.empty() || victim->char_id.empty()) return;
    const auto lvl = character_states_.read(attacker_key, [](const auto& c) { return c.identity().level; });
    hostile_assists_.record_damage(victim->char_id, attacker->char_id, attacker->account, lvl.value_or(0), damage,
                                   synchronized_seconds(), aoc::balance::corruption_hostile_assist_window_seconds());
}

void GameServer::latch_death_kill_credit(const ClientState& victim_cs, const std::string& victim_key,
                                         const std::string& victim_char_id,
                                         std::chrono::steady_clock::time_point died_at, uint32_t victim_level) {
    if (victim_char_id.empty()) return;
    if (const auto it = settled_death_credit_.find(victim_char_id);
        it != settled_death_credit_.end() && it->second.died_at == died_at)
        return;
    const double max_hp = character_states_.read(victim_key, [](const auto& c) {
        return static_cast<double>(c.health().maximum);
    }).value_or(0.0);
    settled_death_credit_[victim_char_id] = {died_at, resolve_death_kill_credit(victim_cs, victim_char_id, max_hp, victim_level)};
}

std::optional<aoc::pvp::CorruptedKillCredit> GameServer::resolve_death_kill_credit(const ClientState& victim_cs,
                                                                                   const std::string& victim_char_id,
                                                                                   double victim_max_health,
                                                                                   uint32_t victim_level) {
    const double now_s = synchronized_seconds();
    const double window_s = aoc::balance::corruption_hostile_assist_window_seconds();
    const double grace_s = aoc::balance::corruption_ex_ally_grace_seconds();
    const uint32_t max_gap = aoc::balance::corruption_hostile_max_level_gap();
    const auto* vg = guild_registry_.guild_of(victim_char_id);
    const std::optional<aoc::pvp::GroupGuid> v_guild = vg ? std::optional<aoc::pvp::GroupGuid>(vg->guid) : std::nullopt;

    // A qualifying unrelated last-hit wins outright; an ally/same-account/out-of-range last-hit must NOT shadow
    // a real bounty hunter sitting in `hostile_assists_`.
    if (const auto it = last_death_kill_credit_.find(victim_char_id); it != last_death_kill_credit_.end()) {
        if (now_s >= it->second.at_seconds && (now_s - it->second.at_seconds) <= (std::max)(window_s, 10.0) &&
            aoc::pvp::qualifies_for_hostile_death_cleanse(&it->second, victim_level, max_gap))
            return it->second;
    }
    const auto assist = hostile_assists_.top_unrelated_assist(
        victim_char_id, victim_max_health, now_s, window_s, aoc::balance::corruption_hostile_assist_min_damage_ratio(),
        [&](const aoc::pvp::HostileAssistTracker::Entry& e) {
            if (!victim_cs.account.empty() && e.attacker_account_id == victim_cs.account) return false;
            if (party_service_.same_group(e.attacker_char_id, victim_char_id)) return false;
            const auto* ag = guild_registry_.guild_of(e.attacker_char_id);
            const std::optional<aoc::pvp::GroupGuid> a_guild =
                ag ? std::optional<aoc::pvp::GroupGuid>(ag->guid) : std::nullopt;
            if (a_guild && v_guild && *a_guild == *v_guild) return false;
            if (friends_.are_friends(e.attacker_char_id, victim_char_id)) return false;
            if (recent_allies_.were_recent_allies(e.attacker_char_id, victim_char_id, a_guild, v_guild, now_s, grace_s))
                return false;
            if (max_gap > 0 && victim_level > 0) {
                const uint32_t lo = (std::min)(e.attacker_level, victim_level);
                const uint32_t hi = (std::max)(e.attacker_level, victim_level);
                if (hi - lo > max_gap) return false;
            }
            return true;
        });
    if (!assist) return std::nullopt;
    aoc::pvp::CorruptedKillCredit credit;
    credit.killer_char_id = assist->attacker_char_id;
    credit.killer_account_id = assist->attacker_account_id;
    credit.killer_level = assist->attacker_level;
    credit.killer_party_guid = party_service_.group_guid_of(assist->attacker_char_id);
    credit.at_seconds = assist->last_hit_seconds;
    return credit;
}

aoc::pvp::CorruptedPileVerdict GameServer::corrupted_pile_verdict(const ClientState& looter_cs,
                                                                  const std::string& looter_char_id,
                                                                  const LootPileEntry& entry) {
    if (!entry.pile.owner_corrupted() || !aoc::balance::corruption_ally_loot_block_enabled())
        return aoc::pvp::CorruptedPileVerdict::Allowed;
    const auto& owner = entry.pile.owner_character_id();
    const aoc::pvp::CorruptedPileMeta meta = entry.corrupted_meta.value_or(aoc::pvp::CorruptedPileMeta{});
    const double now_s = synchronized_seconds();
    const double grace_s = aoc::balance::corruption_ex_ally_grace_seconds();
    const auto* lg = guild_registry_.guild_of(looter_char_id);
    const auto* og = guild_registry_.guild_of(owner);
    const std::optional<aoc::pvp::GroupGuid> l_guild = lg ? std::optional<aoc::pvp::GroupGuid>(lg->guid) : std::nullopt;
    const std::optional<aoc::pvp::GroupGuid> o_guild = og ? std::optional<aoc::pvp::GroupGuid>(og->guid) : std::nullopt;

    aoc::pvp::CorruptedPileLooter looter;
    looter.char_id = looter_char_id;
    looter.account_id = looter_cs.account;
    looter.guild_guid = l_guild;
    looter.party_guid = party_service_.group_guid_of(looter_char_id);
    looter.same_party_as_owner = party_service_.same_group(looter_char_id, owner);
    looter.same_guild_as_owner = l_guild.has_value() && o_guild.has_value() && *l_guild == *o_guild;
    looter.friends_with_owner = friends_.are_friends(looter_char_id, owner);
    looter.recent_ex_ally_of_owner = recent_allies_.were_recent_allies(
        looter_char_id, owner, l_guild, o_guild.has_value() ? o_guild : meta.owner_guild_guid, now_s, grace_s);
    looter.same_party_as_killer =
        !meta.killer_char_id.empty() && party_service_.same_group(looter_char_id, meta.killer_char_id);
    return aoc::pvp::evaluate_corrupted_pile_loot(owner, meta, looter, now_s, true,
                                                  aoc::balance::corruption_killer_loot_priority_seconds());
}


/// The connection's own flag wears off when its alignment record's RemovalTimer has run out (`PvpFlags::expire`).
/// Asked on every upkeep pass, so the unflagged character, nearly all of them, costs one lookup.
void GameServer::expire_pvp_flag(const ClientState& cs, const std::string& client_key) {
    if (cs.char_id.empty()) return;
    if (pvp_flags_.state(cs.char_id).tier != aoc::pvp::PvpTier::NonCombatant) {
        const auto name = character_states_.read(client_key, [](const auto& sheet) { return sheet.identity().name; });
        pvp_flags_.expire(client_key, cs.char_id, name.value_or(cs.char_id));
    }
    if (!aoc::balance::corruption_blight_decay_enabled()) return;
    const auto held = pvp_flags_.held(cs.char_id);
    if (held.corruption > 0.0f || !(held.blight > 0.0f)) {
        last_blight_tick_at_.erase(cs.char_id);
        return;
    }
    const double now_s = synchronized_seconds();
    if (now_s >= next_corruption_guard_prune_s_) {
        next_corruption_guard_prune_s_ = now_s + 60.0;
        recent_allies_.prune(now_s, aoc::balance::corruption_ex_ally_grace_seconds());
        hostile_assists_.prune(now_s, aoc::balance::corruption_hostile_assist_window_seconds());
        cleanse_cooldowns_.prune(now_s, aoc::balance::corruption_same_killer_cleanse_cooldown_seconds());
    }
    auto& last = last_blight_tick_at_[cs.char_id];
    if (last <= 0.0 || now_s < last) {
        last = now_s;
        return;
    }
    const double raw_elapsed = now_s - last;
    if (raw_elapsed < 60.0) return;
    // Cap per-tick decay to 120s so an unexpected disconnect/clock jump can never drain offline Blight.
    const double elapsed = (std::min)(raw_elapsed, 120.0);
    last = now_s;
    const auto name = character_states_.read(client_key, [](const auto& sheet) { return sheet.identity().name; });
    pvp_flags_.tick_online_blight_decay(client_key, cs.char_id, name.value_or(cs.char_id), elapsed);
}

std::optional<GameServer::PvpCommandSubject> GameServer::pvp_command_subject(const ChatCommandInvocation& in, const std::string& client_key) {
    std::string key = client_key;
    std::optional<aoc::world::CharacterSnapshot> who;
    if (in.size() == 2) {
        // A reconnect the reaper has not taken yet leaves two connections of the character: the one
        // active last is the live one (RemotePlayers::refresh_subjects picks the same).
        const auto wanted = aoc::world::fold_name(in.arguments[1]);
        const ClientState* best = nullptr;
        for (const auto& [other_key, other] : clients_) {
            if (other.phase < ClientState::CONNECTED || other.char_id.empty()) continue;
            if (best && other.last_activity <= best->last_activity) continue;
            auto state = character_states_.snapshot(other_key);
            if (state && aoc::world::fold_name(state->identity.name) == wanted) {
                key = other_key;
                who = std::move(state);
                best = &other;
            }
        }
        if (!who) {
            in.reply("No character named " + in.arguments[1] + " is online");
            return std::nullopt;
        }
    } else {
        who = character_states_.snapshot(client_key);
    }
    const auto* cs = clients_.find(key);
    if (!who || !cs) {
        in.reply("No character session");
        return std::nullopt;
    }
    return PvpCommandSubject{std::move(key), std::move(*who), cs};
}


/// `!pvp combatant|noncombatant|corrupted [player]`: the GM's switch for the flag, on the caller or on an online
/// character by name. A GM command, so it is core (decision d0928-133050-3), not behind AOC_DEV_TOOLS.
/// `!corruption <amount> [player]`: the GM's setter for Corruption (the client has SetCorruption); Blight stays.
void GameServer::add_pvp_commands(ChatCommandTable& table, const std::string& client_key) {
    table.add({"!pvp", "combatant|noncombatant|corrupted [player]",
               "sets your PvP flag, or an online player's: Combatant (purple), Corrupted (red) or back to NonCombatant, "
               "as retail's alignment, which the damage rule reads: a Combatant or Corrupted player may be harmed (docs/pvp-flag.md)",
               [this, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto tier = in.empty() ? std::nullopt : aoc::pvp::tier_named(in.arguments[0]);
                   if (!tier || in.size() > 2) return in.reply("Usage: !pvp combatant|noncombatant|corrupted [player]");
                   const auto subject = pvp_command_subject(in, client_key);
                   if (!subject) return;
                   const auto& who = subject->state;
                   const auto outcome = pvp_flags_.set(subject->key, subject->cs->char_id, who.identity.name, *tier);
                   end_respawn_protection_if_flagged(subject->key);
                   if (!outcome.refused.empty()) return in.reply("Refused: " + outcome.refused);
                   if (!outcome.changed && *tier != aoc::pvp::PvpTier::Combatant)
                       return in.reply(who.identity.name + " is already " + std::string(aoc::pvp::tier_name(*tier)));
                   in.reply(who.identity.name + " is " + std::string(aoc::pvp::tier_name(*tier)) +
                            (outcome.changed ? "" : " (timer refreshed)") + ": own pawn " +
                            (outcome.own_sent ? "sent" : "not sent") + ", " + std::to_string(outcome.views) + " view(s)" +
                            (outcome.reason_sent ? ", flagged message sent" : ""));
               }});
    table.add({"!corruption", "<amount> [player]",
               "sets your Corruption, or an online player's, to the amount (0 clears it): above 0 the player is Corrupted "
               "(red), at 0 a Corrupted one is a NonCombatant again; Blight stays (docs/pvp-corruption.md)",
               [this, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto amount = in.decimal(0);
                   if (!amount || *amount < 0 || in.size() > 2)
                       return in.reply("Usage: !corruption <amount from 0 up> [player]");
                   const auto subject = pvp_command_subject(in, client_key);
                   if (!subject) return;
                   const auto& who = subject->state;
                   const auto outcome = pvp_flags_.set_corruption(subject->key, subject->cs->char_id, who.identity.name,
                                                                  static_cast<float>(*amount));
                   if (!outcome.refused.empty()) return in.reply("Refused: " + outcome.refused);
                   in.reply(who.identity.name + " holds " + std::to_string(outcome.corruption) + " Corruption (Blight " +
                            std::to_string(outcome.blight) + "), " +
                            std::string(aoc::pvp::tier_name(pvp_flags_.state(subject->cs->char_id).tier)));
                   end_respawn_protection_if_flagged(subject->key);
               }});
}

/// Emberspring_PVPOptInProtection requires !IsCombatant && !IsCorrupted (design/effect-records.json), so it ends as soon as
/// its holder is flagged, by whatever road: a PvP act, a pile take, a crate's break-open, the two admin tier commands, a
/// lawless zone's hold and a world-event run's hold. The one place that ends it: the road gives the flag first, and this
/// reads the tier the change left. A holder who is still NonCombatant keeps it. `release`, not `revoke`: the buff is put
/// on (`apply_respawn_protection`, the owner's key as instigator), not granted, and `revoke` refuses everything that is
/// not a granted passive.
void GameServer::end_respawn_protection_if_flagged(const std::string& client_key) {
    const auto* cs = clients_.find(client_key);
    if (!cs || cs->char_id.empty()) return;
    if (pvp_flags_.state(cs->char_id).tier == aoc::pvp::PvpTier::NonCombatant) return;
    effects().release(character_actor(client_key), aoc::world::kEmberspringPvpOptInProtection, client_key,
                      aoc::world::EffectClock::now());
}

/// The owner's PvP tier, as the respawn buff's requirement asks it. A missing session answers false for both (the buff
/// then has no owner to land on).
bool GameServer::respawn_owner_is_combatant(const std::string& client_key) {
    const auto* cs = clients_.find(client_key);
    if (!cs || cs->char_id.empty()) return false;
    return pvp_flags_.state(cs->char_id).tier == aoc::pvp::PvpTier::Combatant;
}

bool GameServer::respawn_owner_is_corrupted(const std::string& client_key) {
    const auto* cs = clients_.find(client_key);
    if (!cs || cs->char_id.empty()) return false;
    return pvp_flags_.state(cs->char_id).tier == aoc::pvp::PvpTier::Corrupted;
}

/// bUnflagCombatants: a combatant who stands up at a granting spawn is a NonCombatant before the buff is asked for. A
/// corrupted owner is left red, and so is a Combatant a zone or a world-event run holds (`PvpFlags::respawn_unflag`).
void GameServer::unflag_respawn_combatant(const std::string& client_key) {
    const auto* cs = clients_.find(client_key);
    if (!cs || cs->char_id.empty()) return;
    const auto name = character_states_.read(client_key, [](const auto& sheet) { return sheet.identity().name; });
    pvp_flags_.respawn_unflag(client_key, cs->char_id, name.value_or(cs->char_id));
}

bool GameServer::apply_respawn_protection(const std::string& client_key, uint64_t effect_id) {
    const auto actor = character_actor(client_key);
    if (!actor || !effect_id) return false;
    return effects().put_on_caster(client_key, actor, 0, effect_id, "", aoc::world::EffectClock::now());
}

bool GameServer::should_cleanse_corruption_on_death(const ClientState& victim_cs, const std::string& victim_key,
                                                    const std::string& victim_char_id, const std::string& victim_name,
                                                    uint32_t victim_level) {
    if (!aoc::balance::corruption_hostile_cleanse_only()) return true;
    const float held_corruption = pvp_flags_.held(victim_char_id).corruption;
    if (!(held_corruption > 0.0f)) return true;
    std::optional<aoc::pvp::CorruptedKillCredit> credit;
    if (const auto latched = settled_death_credit_.find(victim_char_id); latched != settled_death_credit_.end()) {
        credit = latched->second.credit;
    } else {
        const double max_hp = character_states_.read(victim_key, [](const auto& c) {
            return static_cast<double>(c.health().maximum);
        }).value_or(0.0);
        credit = resolve_death_kill_credit(victim_cs, victim_char_id, max_hp, victim_level);
    }
    const bool allow = aoc::pvp::qualifies_for_hostile_death_cleanse(
        credit ? &*credit : nullptr, victim_level, aoc::balance::corruption_hostile_max_level_gap());
    if (!allow) {
        spdlog::info("[PvP][AntiLaunder] {} died with Corruption {} to non-hostile/ally source: Corruption NOT cleansed",
                     victim_name, held_corruption);
        return false;
    }
    const double cd_s = aoc::balance::corruption_same_killer_cleanse_cooldown_seconds();
    if (credit && cd_s > 0.0 &&
        cleanse_cooldowns_.on_cooldown(victim_char_id, credit->killer_account_id, credit->killer_char_id,
                                       synchronized_seconds(), cd_s)) {
        spdlog::info("[PvP][AntiLaunder] {} died with Corruption {} to repeat killer {} within {:.0f}s cooldown: Corruption NOT cleansed",
                     victim_name, held_corruption, credit->killer_char_id, cd_s);
        return false;
    }
    return true;
}

void GameServer::record_cleanse_cooldown_on_death(const std::string& victim_char_id) {
    if (!(aoc::balance::corruption_same_killer_cleanse_cooldown_seconds() > 0.0)) return;
    const auto it = settled_death_credit_.find(victim_char_id);
    if (it == settled_death_credit_.end() || !it->second.credit) return;
    const auto& c = *it->second.credit;
    cleanse_cooldowns_.record(victim_char_id, c.killer_account_id, c.killer_char_id, synchronized_seconds());
}

void GameServer::stamp_corrupted_pile_meta(const std::string& pile_id, const std::string& owner_char_id) {
    LootPileEntry* target = nullptr;
    for (auto& [actor, entry] : loot_piles_) {
        if (entry.id == pile_id) {
            target = &entry;
            break;
        }
    }
    if (!target) return;
    const double now_s = synchronized_seconds();
    const double window_s = aoc::balance::corruption_hostile_assist_window_seconds();
    const uint32_t max_gap = aoc::balance::corruption_hostile_max_level_gap();
    aoc::pvp::CorruptedPileMeta meta;
    meta.created_at_seconds = now_s;
    if (const auto* og = guild_registry_.guild_of(owner_char_id)) meta.owner_guild_guid = og->guid;
    meta.owner_party_guid = party_service_.group_guid_of(owner_char_id);
    const ClientState* owner_cs = nullptr;
    std::string owner_key;
    for (const auto& [k, c] : clients_) {
        if (c.char_id != owner_char_id) continue;
        if (!owner_cs || c.last_activity > owner_cs->last_activity) {
            owner_cs = &c;
            owner_key = k;
        }
    }
    uint32_t victim_level = 0;
    std::optional<aoc::pvp::CorruptedKillCredit> credit;
    if (owner_cs) {
        meta.owner_account_id = owner_cs->account;
        const auto info = character_states_.read(owner_key, [](const auto& s) {
            return std::pair<double, uint32_t>{static_cast<double>(s.health().maximum), s.identity().level};
        });
        victim_level = info ? info->second : 0;
        if (const auto latched = settled_death_credit_.find(owner_char_id); latched != settled_death_credit_.end())
            credit = latched->second.credit;
        else
            credit = resolve_death_kill_credit(*owner_cs, owner_char_id, info ? info->first : 0.0, victim_level);
    } else if (const auto latched = settled_death_credit_.find(owner_char_id); latched != settled_death_credit_.end()) {
        credit = latched->second.credit;
    } else if (const auto cit = last_death_kill_credit_.find(owner_char_id); cit != last_death_kill_credit_.end()) {
        if (now_s >= cit->second.at_seconds && (now_s - cit->second.at_seconds) <= (std::max)(window_s, 10.0))
            credit = cit->second;
    }
    if (credit && aoc::pvp::qualifies_for_hostile_death_cleanse(&*credit, victim_level, victim_level > 0 ? max_gap : 0)) {
        meta.killer_char_id = credit->killer_char_id;
        meta.killer_party_guid = credit->killer_party_guid;
    }
    target->corrupted_meta = std::move(meta);
}

aoc::pvp::CombatLogoutLingerPolicy GameServer::combat_logout_linger_policy() {
    namespace dev = aoc::config::dev_settings;
    aoc::pvp::CombatLogoutLingerPolicy policy;
    policy.enabled = !dev::flag("AOC_COMBAT_LOGOUT_LINGER_OFF");
    policy.pvp_linger = std::chrono::seconds(dev::uint("AOC_PVP_LOGOUT_LINGER_SECONDS"));
    policy.corrupted_linger = std::chrono::seconds(dev::uint("AOC_CORRUPTED_LOGOUT_LINGER_SECONDS"));
    const auto base = (std::max)(policy.corrupted_linger, policy.pvp_linger);
    policy.max_linger = base * 2;
    return policy;
}

bool GameServer::arm_combat_logout_linger(ClientState& cs, const std::string& client_key,
                                          std::chrono::steady_clock::time_point now) {
    if (!config_.native_mode || is_relay_mode() || cs.bot || cs.gm_disconnect_requested) return false;
    if (cs.phase < ClientState::CONNECTED || !cs.position_current || cs.char_id.empty()) return false;
    const auto seat = character_states_.read(client_key, [](const aoc::world::Character& character) {
        return std::pair<std::string, bool>{character.identity().name, character.dead()};
    });
    if (!seat) return false;
    const auto pvp = pvp_flags_.state(cs.char_id);
    const aoc::pvp::CombatLogoutTrigger trigger{
        .in_pvp_combat = cs.pvp_combat.active(now),
        .combatant = pvp.tier == aoc::pvp::PvpTier::Combatant,
        .corrupted = pvp.tier == aoc::pvp::PvpTier::Corrupted,
        .dead = seat->second || cs.player_death.shown_dead(),
    };
    const bool was_active = cs.logout_linger.active();
    const auto armed = cs.logout_linger.begin(now, trigger, combat_logout_linger_policy());
    if (armed > std::chrono::seconds{0} && !was_active) {
        spdlog::info("[PvP] {} ({}) disconnected while {}: lingering in world for {}s",
                     seat->first, cs.char_id, cs.logout_linger.reason(), armed.count());
    }
    return cs.logout_linger.lingering(now);
}

bool GameServer::is_corrupted_for_service_refusal(const std::string& client_key) const {
    if (!aoc::balance::corruption_refuse_services_enabled()) return false;
    const auto* cs = clients_.find(client_key);
    if (!cs || cs->bot || cs->char_id.empty()) return false;
    return pvp_flags_.state(cs->char_id).tier == aoc::pvp::PvpTier::Corrupted ||
           pvp_flags_.held(cs->char_id).corruption > 0.0f;
}

std::optional<std::string> GameServer::corrupted_service_refusal(const std::string& client_key,
                                                                 std::string_view activity) const {
    if (!is_corrupted_for_service_refusal(client_key)) return std::nullopt;
    return "You cannot " + std::string(activity) + " while Corrupted.";
}

std::optional<std::string> GameServer::corrupted_drop_return_refusal(const std::string& receiver_client_key,
                                                                     const aoc::items::ItemInstance& item) const {
    if (!aoc::balance::corruption_drop_return_block_enabled()) return std::nullopt;
    const auto* cs = clients_.find(receiver_client_key);
    if (!cs || cs->account.empty()) return std::nullopt;
    if (!aoc::pvp::corrupted_drop_return_blocked(item.custom_data, cs->account, true)) return std::nullopt;
    spdlog::info("[PvP][AntiLaunder] account {} ({}) blocked from reclaiming Corrupted-dropped item {}",
                 cs->account, cs->char_id, item.id);
    return std::string("You cannot reclaim an item dropped while Corrupted.");
}
