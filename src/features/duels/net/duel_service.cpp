#include "features/duels/net/duel_service.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace aoc::duels {

namespace {

bool is_zero(const Guid& guid) { return guid == Guid{}; }

double distance_cm(const std::array<double, 3>& a, const std::array<double, 3>& b) {
    return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
}

// A health within this of the floor is at it: the floor is a float and the vital's own arithmetic rounds.
constexpr float kFloorSlack = 0.5f;

}  // namespace

// ---- RPCs ----

void DuelService::on_rpc(const std::string& client_key, uint32_t field, const uint8_t* data, size_t end, size_t pos) {
    switch (field) {
        case DuelRpcCodec::kServerRequestDuel:
            if (const auto name = DuelRpcCodec::request_name(data, end, pos)) return request(client_key, *name);
            break;
        case DuelRpcCodec::kServerAcceptDuel:
            if (const auto guid = DuelRpcCodec::guid(data, end, pos)) return accept(client_key, *guid);
            break;
        case DuelRpcCodec::kServerDeclineDuel:
            if (const auto guid = DuelRpcCodec::guid(data, end, pos)) return decline(client_key, *guid);
            break;
        case DuelRpcCodec::kServerForfeitDuel:
            if (const auto guid = DuelRpcCodec::guid(data, end, pos)) return forfeit(client_key, *guid);
            break;
        default: return;
    }
    spdlog::warn("[Duel] {} from {}, {} bits, does not decode: dropped", field, client_key, end - pos);
}

std::list<DuelService::Duel>::iterator DuelService::duel_of_key(const std::string& client_key) {
    return std::find_if(duels_.begin(), duels_.end(), [&](const Duel& duel) { return duel.index_of_key(client_key) != kNobody; });
}

std::list<DuelService::Duel>::const_iterator DuelService::duel_of_character(const std::string& character_id) const {
    return std::find_if(duels_.begin(), duels_.end(), [&](const Duel& duel) { return duel.index_of_character(character_id) != kNobody; });
}

void DuelService::request(const std::string& client_key, const std::string& name) {
    const auto asker = sink_.player_by_key(client_key);
    if (!asker) {
        spdlog::warn("[Duel] a request from {} ignored: no seated player on that connection", client_key);
        return;
    }
    const auto refuse = [&](const char* why) {
        spdlog::info("[Duel] {}'s request for \"{}\" refused: {}", asker->name, name, why);
    };
    const auto asked = sink_.player_by_name(name);
    if (asked && asked->key == asker->key) return refuse("it names the requester");
    if (!asked) return refuse("no such player");
    if (duel_of_key(asker->key) != duels_.end() || duel_of_key(asked->key) != duels_.end()) return refuse("one of the two is already in a duel");
    const auto now = sink_.now();
    const auto here = sink_.standing(asker->key);
    const auto there = sink_.standing(asked->key);
    if (here.dead || there.dead) return refuse("one of the two is dead");
    if (const auto last = last_request_.find(asker->character_id);
        last != last_request_.end() && now - last->second < std::chrono::duration<double>(kRequestCooldownSeconds))
        return refuse("the requester asked within the request cooldown");
    if (!here.position || !there.position || distance_cm(*here.position, *there.position) > kMostRequestDistanceCm)
        return refuse("out of range (or a position is unknown)");

    Duel duel;
    duel.guid = sink_.new_guid();
    duel.who = {*asker, *asked};
    // The centre: the midpoint of the two in x and y, below the mean of their z (docs/duels.md "The DuelCenter").
    duel.centre = {((*here.position)[0] + (*there.position)[0]) / 2, ((*here.position)[1] + (*there.position)[1]) / 2,
                   ((*here.position)[2] + (*there.position)[2]) / 2 - kCenterZOffsetCm};
    duel.expires = now + kInviteTimeout;
    last_request_[asker->character_id] = now;
    duels_.push_back(duel);
    spdlog::info("[Duel] {} asks {} to a duel", asker->name, asked->name);
    // The requester's DuelGuid at the request (frame 168), then the centre to both (frame 170).
    sink_.send_duel_guid(asker->key, duel.guid);
    sink_.open_center({duel.guid, duel.who[0], duel.who[1], duel.centre});
}

void DuelService::accept(const std::string& client_key, const Guid& guid) {
    const auto found = duel_of_key(client_key);
    if (found == duels_.end() || found->guid != guid || found->phase != Phase::Invited || found->index_of_key(client_key) != 1) {
        spdlog::info("[Duel] an accept from {} ignored: no invite of that guid for it", client_key);
        return;
    }
    // The accept: SyncBeginTime on the centre and the recipient's DuelGuid, in one frame (frame 264).
    found->phase = Phase::Countdown;
    found->countdown_ends = sink_.now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(kStartSeconds));
    sink_.center_sync_begin(found->guid, sink_.synchronized_seconds());
    sink_.send_duel_guid(found->who[1].key, found->guid);
    spdlog::info("[Duel] {} accepts {}'s duel: it begins in {:.0f} s", found->who[1].name, found->who[0].name, kStartSeconds);
}

void DuelService::decline(const std::string& client_key, const Guid& guid) {
    const auto found = duel_of_key(client_key);
    if (found == duels_.end() || found->guid != guid || found->phase != Phase::Invited || found->index_of_key(client_key) != 1) {
        spdlog::info("[Duel] a decline from {} ignored: no invite of that guid for it", client_key);
        return;
    }
    end(found, kNobody, Result::Cancelled, {}, found->who[1].name + " declines");
}

void DuelService::forfeit(const std::string& client_key, const Guid& guid) {
    if (is_zero(guid)) {
        spdlog::info("[Duel] a forfeit from {} names no duel (the zero guid): ignored", client_key);
        return;
    }
    const auto found = duel_of_key(client_key);
    if (found == duels_.end() || found->guid != guid) {
        spdlog::info("[Duel] a forfeit from {} ignored: it names no duel of that player", client_key);
        return;
    }
    const size_t mine = found->index_of_key(client_key);
    if (found->phase == Phase::Active) end(found, 1 - mine, Result::Forfeit, {}, found->who[mine].name + " forfeits");
    else end(found, kNobody, Result::Cancelled, {}, found->who[mine].name + " withdraws before the start");
}

// ---- The pass ----

void DuelService::activate(Duel& duel) {
    duel.phase = Phase::Active;
    duel.activated = sink_.now();
    duel.stamp = sink_.synchronized_seconds();
    for (size_t i = 0; i < 2; ++i) {
        const auto standing = sink_.standing(duel.who[i].key);
        duel.armed[i] = standing.max_health > 0 && standing.health > static_cast<float>(kLoserHealthRatio) * standing.max_health + kFloorSlack;
    }
    // Frame 595 is the requester's own alignments, then frame 598 the centre's bIsActive and the recipient's: that order.
    sink_.alignments_changed(duel.who[0].key);
    sink_.center_active(duel.guid);
    sink_.alignments_changed(duel.who[1].key);
    sink_.on_duel_started(duel.who[0].key, duel.who[1].key);
    spdlog::info("[Duel] {} and {} are fighting", duel.who[0].name, duel.who[1].name);
}

bool DuelService::check_health_defeat(std::list<Duel>::iterator found, size_t i, const IDuelSink::Standing& standing) {
    Duel& duel = *found;
    if (standing.max_health <= 0) return false;
    const float floor = static_cast<float>(kLoserHealthRatio) * standing.max_health;
    if (standing.health > floor + kFloorSlack) {
        duel.armed[i] = true;
        return false;
    }
    if (!duel.armed[i]) return false;
    end(found, 1 - i, Result::WinLoss, {}, duel.who[i].name + " is brought down");
    return true;
}

bool DuelService::settle_health(const std::string& client_key) {
    const auto found = duel_of_key(client_key);
    if (found == duels_.end() || found->phase != Phase::Active) return false;
    const size_t i = found->index_of_key(client_key);
    return check_health_defeat(found, i, sink_.standing(found->who[i].key));
}

void DuelService::tick(Clock::time_point now) {
    for (auto it = duels_.begin(); it != duels_.end();) {
        const auto found = it++;
        Duel& duel = *found;
        if (duel.phase == Phase::Invited) {
            if (now >= duel.expires) end(found, kNobody, Result::Cancelled, {}, "the invite ran out");
            continue;
        }
        if (duel.phase == Phase::Countdown) {
            if (now >= duel.countdown_ends) activate(duel);
            continue;
        }
        if (now - duel.activated >= std::chrono::duration<double>(kMaxDurationSeconds)) {
            end(found, kNobody, Result::TimeOut, {}, "it ran out of time");
            continue;
        }
        bool done = false;
        for (size_t i = 0; i < 2 && !done; ++i) {
            const auto standing = sink_.standing(duel.who[i].key);
            // Brought down to the floor: the last blow, as a lethal one is in retail (frame 1694). The loser is held there, not killed.
            if (check_health_defeat(found, i, standing)) {
                done = true;
                continue;
            }
            // Too far from the centre for too long: Flee.
            if (standing.position && distance_cm(*standing.position, duel.centre) > kFleeDistanceCm) {
                if (!duel.outside_since[i]) duel.outside_since[i] = now;
                if (now - *duel.outside_since[i] >= std::chrono::duration<double>(kFleeCountdownSeconds)) {
                    end(found, 1 - i, Result::Flee, {}, duel.who[i].name + " fled");
                    done = true;
                }
            } else {
                duel.outside_since[i].reset();
            }
        }
    }
    for (auto it = last_request_.begin(); it != last_request_.end();)
        it = now - it->second >= std::chrono::duration<double>(kRequestCooldownSeconds) ? last_request_.erase(it) : std::next(it);
}

// ---- Endings ----

void DuelService::forget(const std::string& client_key) {
    const auto found = duel_of_key(client_key);
    if (found == duels_.end()) return;
    const size_t mine = found->index_of_key(client_key);
    if (found->phase == Phase::Active) end(found, 1 - mine, Result::WinLoss, client_key, found->who[mine].name + " disconnects");
    else end(found, kNobody, Result::Cancelled, client_key, found->who[mine].name + " disconnects before the start");
}

void DuelService::died(const std::string& client_key) {
    const auto found = duel_of_key(client_key);
    if (found == duels_.end()) return;
    const size_t mine = found->index_of_key(client_key);
    if (found->phase == Phase::Active) end(found, 1 - mine, Result::WinLoss, {}, found->who[mine].name + " dies");
    else end(found, kNobody, Result::Cancelled, {}, found->who[mine].name + " dies before the start");
}

protocol::emit::Callout DuelService::won_callout(const Player& winner, const Player& loser) const {
    protocol::emit::Callout callout;
    callout.localized_table = std::string(kWonTable);
    callout.localized_key = std::string(kWonKey);
    callout.format_args = {{std::string(kWinnerArgument), winner.name}, {std::string(kLoserArgument), loser.name}};
    callout.type = kWonCalloutType;
    callout.chat_category = kWonChatCategory;
    return callout;
}

void DuelService::end(std::list<Duel>::iterator found, size_t winner, Result how, const std::string& gone, const std::string& why) {
    // The duel is gone from the registry before the sink is called: the alignments the sink reads back no longer have Duel in them.
    const Duel duel = std::move(*found);
    duels_.erase(found);
    static constexpr const char* kResults[] = {"win", "forfeit", "flee", "time out", "cancelled"};
    spdlog::info("[Duel] {} and {}: {} ({})", duel.who[0].name, duel.who[1].name, why, kResults[static_cast<size_t>(how)]);
    const bool was_active = duel.phase == Phase::Active;
    // Retail's order (frame 1694 and 1695): the centre closes, then the callout, then each player's state.
    sink_.close_center(duel.guid);
    if (winner != kNobody) {
        const auto callout = won_callout(duel.who[winner], duel.who[1 - winner]);
        std::vector<std::string> told = sink_.players_near(duel.centre, kResultBroadcastRadiusCm);
        for (const auto& player : duel.who)
            if (std::find(told.begin(), told.end(), player.key) == told.end()) told.push_back(player.key);
        for (const auto& key : told)
            if (key != gone) sink_.send_callout(key, callout);
    }
    if (was_active) sink_.clear_pvp_combat(duel.who[0].key, duel.who[1].key);
    // The loser first: frame 1694 is the requester's view of the recipient, frame 1695 its own, and the recipient lost.
    std::array<size_t, 2> order{0, 1};
    if (winner == 0) order = {1, 0};
    for (const size_t i : order) {
        const auto& who = duel.who[i];
        if (who.key == gone) continue;
        if (was_active) sink_.alignments_changed(who.key);
        sink_.send_duel_guid(who.key, Guid{});
        // Nobody dies: the loser keeps a tenth of its health (EndOfDuelHealthRecoveryPercentage, frame 1694).
        if (was_active && winner != kNobody && i != winner) sink_.recover_health(who.key, kLoserHealthRatio);
    }
}

// ---- Queries ----

bool DuelService::in_duel(const std::string& character_id) const { return duel_of_character(character_id) != duels_.end(); }

bool DuelService::fighting(const std::string& a, const std::string& b) const {
    const auto found = duel_of_character(a);
    return found != duels_.end() && found->phase == Phase::Active && found->index_of_character(b) != kNobody && a != b;
}

bool DuelService::active(const std::string& character_id) const {
    const auto found = duel_of_character(character_id);
    return found != duels_.end() && found->phase == Phase::Active;
}

std::vector<protocol::emit::Alignment> DuelService::alignments(const std::string& character_id) const {
    const auto found = duel_of_character(character_id);
    if (found == duels_.end() || found->phase != Phase::Active) return {};
    // The instance is the instigator's CharacterGuid on both fighters (docs/duels.md "The PvP permission").
    return {{kDuelAlignmentRecord, {found->who[0].guid}}};
}

std::vector<protocol::emit::AlignmentTimer> DuelService::timers(const std::string& character_id) const {
    const auto found = duel_of_character(character_id);
    if (found == duels_.end() || found->phase != Phase::Active) return {};
    return {{found->stamp, kDuelAlignmentRecord,
             protocol::emit::alignment_timer_key(kDuelAlignmentRecord, found->who[0].guid)}};
}

std::optional<DuelService::View> DuelService::view_of(const std::string& client_key) const {
    for (const Duel& duel : duels_) {
        const size_t mine = duel.index_of_key(client_key);
        if (mine == kNobody) continue;
        return View{duel.phase, duel.guid, duel.who[mine], duel.who[1 - mine], mine == 0};
    }
    return std::nullopt;
}

}  // namespace aoc::duels
