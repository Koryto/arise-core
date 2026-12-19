// ============================================================================
//  features/duels/net/game_server_duels.cpp -- GameServer's duels
//
//  The members game_server.h declares for them (docs/duels.md "What this server does"). What the rules are (features/duels/data/duel_rules.h) and what is
//  decided from them (features/duels/net/duel_service.h) are not here; this file is the door to the connections (`DuelRelay`, the service's sink) and
//  `duel_health_floor`, the one place the rest of the server asks a duel a question about health.
//
//  The DuelCenter is a population-channel actor per duelist's connection, as a world event's reward chest is (net/game_server/dynamic_event_chests.inl):
//  a NetGUID block of its own ("duel:<guid>", given back at the end), a channel from the connection's pool, the open delivered over as many ticks as the
//  connection takes, the close kept for resend. It is opened to the two duelists only.
// ============================================================================
#include "net/game_server/game_server.h"  // first: winsock order on Windows

#include "features/duels/wire/duel_center_emitter.h"
#include "net/npc/population_delivery.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/world_attunements_codec.h"

#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace {
namespace duels = aoc::duels;
namespace emit = aoc::protocol::emit;

/// A duel's guid as a map key and in the NetGUID block's name.
std::string guid_key(const duels::Guid& guid) { return emit::guid_text(guid); }
}  // namespace

/// One duel's DuelCenter and what each of its two connections holds of it.
struct GameServer::DuelRelay::State {
    struct View {
        aoc::net::PopulationDelivery delivery;
        uint32_t channel = 0;
        bool caught_up = false;   ///< The updates that came before the open was whole (SyncBeginTime, bIsActive) have been sent.
    };
    struct Centre {
        duels::DuelCenterPlacement placement;   ///< `owner` is per connection and set when a view is built.
        std::string block_key;
        Player instigator, recipient;
        std::optional<double> sync_begin;
        bool active = false;
        std::map<std::string, View> views;      ///< By connection.
    };
    std::map<std::string, Centre> centres;      ///< By guid_key.
};

GameServer::DuelRelay::DuelRelay(GameServer& owner) : server(owner), state_(std::make_unique<State>()) {}
GameServer::DuelRelay::~DuelRelay() = default;

// ---- Lookups ----

std::optional<aoc::duels::IDuelSink::Player> GameServer::DuelRelay::player_by_key(const std::string& client_key) {
    // A real, seated player on a bootstrapped connection: a bot does not duel. The guid is the one the wire names the player by.
    const auto* cs = server.clients_.find(client_key);
    if (!cs || cs->bot || cs->char_id.empty()) return std::nullopt;
    const auto name = server.character_states_.name_of(client_key);
    if (!name || name->empty()) return std::nullopt;
    const auto guid = emit::CharacterGuidCodec::parse(cs->char_id);
    if (!guid || *guid == duels::Guid{}) return std::nullopt;
    return Player{client_key, cs->char_id, *name, *guid};
}

std::optional<aoc::duels::IDuelSink::Player> GameServer::DuelRelay::player_by_name(const std::string& name) {
    // The party's lookup, a whisper's target: the ASCII-folded name of a seated character on a real connection.
    const auto found = server.party_relay_.player_by_name(name);
    if (!found) return std::nullopt;
    return player_by_key(found->key);
}

aoc::duels::IDuelSink::Standing GameServer::DuelRelay::standing(const std::string& client_key) {
    Standing out;
    if (const auto state = server.character_states_.snapshot(client_key)) {
        out.dead = state->dead;
        out.health = state->health.current;
        out.max_health = state->health.maximum;
    }
    if (const auto* cs = server.clients_.find(client_key); cs && cs->position_current) out.position = *cs->position_current;
    return out;
}

double GameServer::DuelRelay::synchronized_seconds() { return server.synchronized_seconds(); }

aoc::duels::Guid GameServer::DuelRelay::new_guid() {
    // Random words in the shape of a version-4 guid, never the zero guid (as TradeRelay::new_guid; util/random_hex.h).
    duels::Guid guid{};
    for (auto& word : guid) word = static_cast<uint32_t>(aoc::util::random_seed64());
    guid[1] = (guid[1] & 0xFFFF0FFFu) | 0x00004000u;
    guid[2] = (guid[2] & 0x3FFFFFFFu) | 0x80000000u;
    return guid;
}

std::vector<std::string> GameServer::DuelRelay::players_near(const std::array<double, 3>& centre, double radius_cm) {
    std::vector<std::string> out;
    for (const auto& [key, cs] : server.clients_) {
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id.empty() || !cs.position_current) continue;
        const auto& at = *cs.position_current;
        const double dx = at[0] - centre[0], dy = at[1] - centre[1], dz = at[2] - centre[2];
        if (std::sqrt(dx * dx + dy * dy + dz * dz) <= radius_cm) out.push_back(key);
    }
    return out;
}

// ---- The DuelCenter ----

void GameServer::DuelRelay::open_center(const Center& center) {
    auto& centres = state_->centres;
    const auto name = guid_key(center.duel);
    State::Centre entry;
    entry.block_key = "duel:" + name;
    const auto allocation = server.allocate_player_block(entry.block_key);
    if (!allocation.is_valid()) {
        spdlog::warn("[Duel] the DuelCenter of {} is not opened: no NetGUID block for it", name);
        return;
    }
    auto& p = entry.placement;
    p.actor = aoc::net::NpcEmitter::mint(allocation, 0, false).actor;
    p.x_cm = center.location[0];
    p.y_cm = center.location[1];
    p.z_cm = center.location[2];
    p.instance = center.duel;
    p.participants = {duels::DuelParticipantState{0, center.instigator.guid}, duels::DuelParticipantState{1, center.recipient.guid}};
    if (const auto why = duels::DuelCenterEmitter::refusal(p); !why.empty()) {
        server.native_pc_allocator_.release_player_block(entry.block_key);
        spdlog::warn("[Duel] the DuelCenter of {} is not opened: {}", name, why);
        return;
    }
    entry.instigator = center.instigator;
    entry.recipient = center.recipient;
    auto& stored = centres.emplace(name, std::move(entry)).first->second;
    for (const auto& who : {stored.instigator, stored.recipient}) stored.views[who.key];
    pump();
}

void GameServer::DuelRelay::pump() {
    for (auto& [name, centre] : state_->centres) {
        for (const auto& who : {centre.instigator, centre.recipient}) {
            auto view = centre.views.find(who.key);
            auto* cs = server.clients_.find(who.key);
            if (view == centre.views.end() || !cs || cs->bot || cs->phase < ClientState::CONNECTED) continue;
            auto& v = view->second;
            if (!v.delivery.opened) {
                const auto actor = centre.placement.actor.ObjectId;
                if (v.delivery.fragments.empty()) {
                    if (!cs->population_channels.may_open(actor)) continue;
                    const auto channel = server.acquire_channel(*cs, actor);
                    if (!channel) continue;   // every index is in use or closing: the next pass asks again
                    // Owner and Instigator are the requester's pawn as THIS connection knows it: its own pawn for the requester (frame 170); for the recipient the body
                    // it holds of the requester, none before it has seen one (INFERRED).
                    auto placement = centre.placement;
                    if (who.key == centre.instigator.key) {
                        const auto pawn = server.pawn_reference(who.key);
                        placement.owner = {pawn.object_id, pawn.server_id, pawn.randomizer};
                    } else if (const auto* body = server.remote_players_.body_of(centre.instigator.character_id)) {
                        placement.owner = *body;
                    }
                    try {
                        const auto sequence = server.next_open_sequence(*cs, channel, v.delivery.reopen);
                        // Every open carries the export section: the package map is per connection, and frame 170 lacked it only because that client already held the class.
                        v.delivery.fragments = duels::DuelCenterEmitter::build_open(placement, channel, sequence, /*with_exports=*/true);
                        v.channel = channel;
                    } catch (const std::exception& error) {
                        spdlog::error("[Duel] the DuelCenter of {} could not be opened for {}: {}", name, who.key, error.what());
                        server.release_channel(*cs, actor);
                        continue;
                    }
                }
                if (!server.deliver_open(*cs, who.key, v.channel, v.delivery)) {
                    spdlog::warn("[Duel] the DuelCenter of {} to {} paused after {} fragments; retry next tick", name, who.key, v.delivery.next);
                    continue;
                }
                spdlog::info("[Duel] the DuelCenter of {} opens for {} ch={} actor={:#x}", name, who.key, v.channel, actor);
            }
            // What came while the open was still going out: a view that opens late is told the state as it stands (the open itself has neither h24 nor h25).
            if (!v.caught_up) {
                v.caught_up = true;
                if (centre.sync_begin)
                    server.send_reliable_blocks(*cs, cs->addr, who.key, v.channel, duels::DuelCenterEmitter::sync_begin_time(*centre.sync_begin));
                if (centre.active) server.send_reliable_blocks(*cs, cs->addr, who.key, v.channel, duels::DuelCenterEmitter::active());
            }
        }
    }
}

void GameServer::DuelRelay::center_sync_begin(const duels::Guid& duel, double seconds) {
    const auto found = state_->centres.find(guid_key(duel));
    if (found == state_->centres.end()) return;
    auto& centre = found->second;
    centre.sync_begin = seconds;
    const auto block = duels::DuelCenterEmitter::sync_begin_time(seconds);
    for (auto& [key, view] : centre.views)
        if (view.delivery.opened && view.caught_up)
            if (auto* cs = server.clients_.find(key)) server.send_reliable_blocks(*cs, cs->addr, key, view.channel, block);
}

void GameServer::DuelRelay::center_active(const duels::Guid& duel) {
    const auto found = state_->centres.find(guid_key(duel));
    if (found == state_->centres.end()) return;
    auto& centre = found->second;
    centre.active = true;
    const auto block = duels::DuelCenterEmitter::active();
    for (auto& [key, view] : centre.views)
        if (view.delivery.opened && view.caught_up)
            if (auto* cs = server.clients_.find(key)) server.send_reliable_blocks(*cs, cs->addr, key, view.channel, block);
}

void GameServer::DuelRelay::close_center(const duels::Guid& duel) {
    const auto found = state_->centres.find(guid_key(duel));
    if (found == state_->centres.end()) return;
    auto& centre = found->second;
    const auto actor = centre.placement.actor.ObjectId;
    for (auto& [key, view] : centre.views) {
        auto* cs = server.clients_.find(key);
        if (!cs || !view.channel) continue;   // the connection is gone, or never got a channel: nothing to let go
        // Reason 0, Destroyed (frame 1694's close); what was sent is kept for resend, and the channel goes back to the pool.
        if (view.delivery.opened || view.delivery.next > 0) server.close_or_abandon_population_channel(*cs, key, view.channel, actor);
        else server.release_channel(*cs, actor);
    }
    server.native_pc_allocator_.release_player_block(centre.block_key);
    state_->centres.erase(found);
}

// ---- The characters ----

void GameServer::DuelRelay::send_duel_guid(const std::string& client_key, const duels::Guid& guid) {
    auto* cs = server.clients_.find(client_key);
    if (!cs) return;
    if (!cs->bot) {
        // The player's own DuelGuid (frame 168): PlayerInfo, stably named at bootstrap, the player block's base + 21 as the trade flag and the breath are sent.
        const auto block = emit::WorldAttunementsCodec::player_info_block(server.allocate_player_block(client_key).base + 21,
                                                                          emit::WorldAttunementsCodec::duel_guid(guid));
        if (!server.send_pawn_blocks(*cs, cs->addr, client_key, block))
            spdlog::warn("[Duel] The DuelGuid of {} could not be sent to it", client_key);
    }
    // And the same on its body in every other player's view (frame 264's second bunch).
    if (!cs->char_id.empty()) server.remote_players_.duel_guid_changed(server.clients_, cs->char_id, guid);
}

void GameServer::DuelRelay::alignments_changed(const std::string& client_key) {
    // As `refresh_war_alignments`: the own container whole (`pawn_alignments` holds the duel's), and the other players' views of the body (`event_alignments_of`).
    const auto* cs = server.clients_.find(client_key);
    if (!cs || cs->bot || cs->char_id.empty()) return;
    const auto char_id = cs->char_id;
    const bool own = server.pvp_send_own(client_key);
    const auto views = server.remote_players_.events_changed(server.clients_, char_id, server.event_alignments_of(char_id));
    spdlog::info("[Duel] {}'s alignments changed (own container {}, {} view(s))", char_id, own ? "sent" : "not sent yet", views);
}

void GameServer::DuelRelay::recover_health(const std::string& client_key, double ratio) {
    auto* cs = server.clients_.find(client_key);
    const auto state = server.character_states_.snapshot(client_key);
    if (!cs || !state || state->dead) return;
    const float wanted = static_cast<float>(ratio) * state->health.maximum;
    if (state->health.current >= wanted) return;
    server.character_states_.set_current(state->identity.id, aoc::world::Vital::Health, wanted);
    server.replicate_character_state(*cs, cs->addr, client_key);
}

void GameServer::DuelRelay::clear_pvp_combat(const std::string& a_key, const std::string& b_key) {
    // bInPVPCombat off for both (frame 1694/1695) and the pair's personal hostility forgotten.
    for (const auto& key : {a_key, b_key}) {
        auto* cs = server.clients_.find(key);
        if (!cs) continue;
        cs->pvp_combat.clear();
        server.replicate_character_state(*cs, cs->addr, key);
    }
    const auto* a = server.clients_.find(a_key);
    const auto* b = server.clients_.find(b_key);
    if (a && b) server.pvp_hostility_.clear_pair(a->char_id, b->char_id);
}

void GameServer::DuelRelay::on_duel_started(const std::string& a_key, const std::string& b_key) {
    // Retail takes both duelists out of their party when the duel starts (f606, docs/duels.md "Party").
    // Our server keeps the party group intact, so strip standing beneficial effects placed by the opponent
    // or any other party member on each duelist (and their active pet) as the fight begins.
    const auto now = aoc::world::EffectClock::now();
    size_t stripped = 0;
    const auto strip_for = [&](const std::string& self_key, const std::string& opponent_key) {
        const auto* cs = server.clients_.find(self_key);
        if (!cs || cs->char_id.empty()) return;
        std::vector<uint64_t> actors;
        if (const uint64_t own = server.character_actor(self_key)) actors.push_back(own);
        if (cs->active_pet && server.pet_effects_.generation(cs->active_pet->actor.ObjectId))
            actors.push_back(cs->active_pet->actor.ObjectId);
        if (actors.empty()) return;
        std::vector<std::string> instigators{opponent_key};
        if (server.party_service_.has_parties()) {
            if (const auto members = server.party_service_.member_ids(cs->char_id)) {
                for (const auto& member_id : *members) {
                    if (member_id == cs->char_id) continue;
                    const auto member_key = server.caster_of(member_id);
                    if (!member_key || *member_key == self_key || *member_key == opponent_key) continue;
                    instigators.push_back(*member_key);
                }
            }
        }
        for (const uint64_t target_actor : actors)
            for (const auto& from : instigators)
                stripped += server.effects().release_beneficial_from(target_actor, from, now);
    };
    strip_for(a_key, b_key);
    strip_for(b_key, a_key);
    if (stripped > 0) {
        server.effects().expire(now);
        spdlog::info("[Duel] stripped {} standing party/opponent buff(s) at duel start ({} vs {})",
                     stripped, a_key, b_key);
    }
}

void GameServer::DuelRelay::send_callout(const std::string& client_key, const emit::Callout& callout) {
    server.send_stamped_callout(client_key, callout);
}

// ---- Health ----

float GameServer::duel_health_floor(const std::string& client_key, const std::string& striker_key) {
    // Asked on every player's blow on a player, so the answer for everyone not in a duel is two lookups and a scan of the duels, which are few. Only the
    // opponent's blow stops at the floor: held for any blow, two friends in a duel were unkillable by creatures and other players for its 600 s.
    const auto* cs = clients_.find(client_key);
    const auto* striker = striker_key.empty() ? nullptr : clients_.find(striker_key);
    if (!cs || !striker || cs->char_id.empty() || !duels_.fighting(cs->char_id, striker->char_id)) return 0.0f;
    const auto state = character_states_.snapshot(client_key);
    return state ? static_cast<float>(aoc::duels::kLoserHealthRatio) * state->health.maximum : 0.0f;
}
