#include "features/plots/net/construction_delivery.h"

#include "features/plots/wire/construction_codec.h"
#include "features/anticheat/data/rules.h"
#include "features/anticheat/data/suspect.h"
#include "net/connection/callout_send.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/guid_bool_map_codec.h"
#include "protocol/emit/home_attunement_codec.h"
#include "protocol/emit/vendor_codec.h"

#include <spdlog/spdlog.h>

#include <algorithm>

namespace aoc::net {

namespace emit = aoc::protocol::emit;

bool ConstructionDelivery::interact(ClientState& cs, const std::string& client_key, const uint8_t* data,
                                    size_t data_len, size_t pos, uint64_t payload_bits, Clock::time_point now) {
    const auto request = emit::HomeAttunementCodec::read_interact(data, data_len, pos, payload_bits);
    const auto scaffold = request ? actors_.scaffold_for_ic(request->interactable) : std::nullopt;
    if (!scaffold) return false;
    if (reach_cm_ > 0 && !aoc::anticheat::within_reach(cs.position_current, scaffold->at, reach_cm_)) {
        aoc::anticheat::report(aoc::anticheat::Kind::reach, client_key,
                               fmt::format("interacts with the scaffold of {:#x}/{:#x} from beyond {:.0f} cm",
                                           scaffold->node_plot.node, scaffold->node_plot.plot, reach_cm_));
        return true;
    }
    // The 78's ZoneID is the IC input pressed: none or 0 is UseConstructionCrate (F), 1 is
    // ConstructionNPC_Interaction "Construction Requirements" (V), whose ActionResponse opens the contribution
    // window (262 ClientShowBuildingContributionWindow; built from the SDK struct, no capture holds one). Only 0
    // delivers.
    if (const auto input = request->zone_id.value_or(0); input != kCrateInput) {
        auto window = plots_.contribution_window(scaffold->node_plot.node, scaffold->node_plot.plot);
        if (!window) {
            spdlog::info("[Construction] {} pressed input {} on the scaffold of {:#x}/{:#x}: no crate project runs "
                         "there", client_key, input, scaffold->node_plot.node, scaffold->node_plot.plot);
            return true;
        }
        window->npc = scaffold->actor;
        if (!sink_.send_controller_rpc(cs, client_key, emit::ConstructionCodec::kContributionWindowField,
                                       emit::ConstructionCodec::contribution_window(*window)))
            spdlog::warn("[Construction] contribution window could not be sent to {}", client_key);
        else
            spdlog::info("[Construction] contribution window (262) {:#x}/{:#x} building {:#x} end {} -> {}",
                         window->node, window->plot, window->building, window->end_time, client_key);
        return true;
    }
    const auto state = plots_.state(scaffold->node_plot.node, scaffold->node_plot.plot);
    if (plots_.missing_crates(state).empty()) {
        spdlog::info("[Construction] {} interacted with the scaffold of {:#x}/{:#x}: no crate project runs there",
                     client_key, scaffold->node_plot.node, scaffold->node_plot.plot);
        return true;
    }
    if (running_.count(client_key)) {
        spdlog::info("[Construction] {} already delivers a crate -- ignored", client_key);
        return true;
    }
    Channel run;
    run.scaffold = *scaffold;
    run.started = now;
    running_.emplace(client_key, std::move(run));
    spdlog::info("[Construction] {} starts delivering to {:#x}/{:#x} (scaffold {:#x})", client_key,
                 scaffold->node_plot.node, scaffold->node_plot.plot, scaffold->actor.ObjectId);
    return true;
}

void ConstructionDelivery::send_feed(ClientState& cs, const std::string& client_key, int64_t node, int64_t plot,
                                     int64_t building, int64_t item) {
    if (!sink_.send_controller_rpc(cs, client_key, emit::ConstructionCodec::kItemFeedField,
                                   emit::ConstructionCodec::item_feed(node, plot, building, item)))
        spdlog::warn("[Construction] contribution feed could not be sent to {}", client_key);
    else
        spdlog::info("[Construction] feed {:#x}/{:#x} item {:#x} -> {}", node, plot, item, client_key);
}

void ConstructionDelivery::answer_progress(ClientState& cs, const std::string& client_key, const uint8_t* data,
                                           size_t bit_count, size_t pos) {
    const auto request = emit::ConstructionCodec::read_progress_request(data, bit_count, pos);
    const auto reply = request ? plots_.progress_reply(request->node, request->plot) : std::nullopt;
    if (!reply) {
        spdlog::warn("[Construction] {}: 527 names no known plot", client_key);
        return;
    }
    if (!sink_.send_controller_rpc(cs, client_key, emit::ConstructionCodec::kProgressField,
                                   emit::ConstructionCodec::progress(*reply)))
        spdlog::warn("[Construction] progress of {:#x}/{:#x} could not be sent to {}", request->node, request->plot,
                     client_key);
    else
        spdlog::info("[Construction] progress of {:#x}/{:#x} -> {}: {} resource(s)", request->node, request->plot,
                     client_key, reply->progress.size());
}

void ConstructionDelivery::tick(::ClientTable& clients, Clock::time_point now) {
    for (auto it = running_.begin(); it != running_.end();) {
        auto& [client_key, run] = *it;
        auto* cs = clients.find(client_key);
        if (!cs || cs->phase < ClientState::CONNECTED) {
            it = running_.erase(it);  // gone: its view is closed with the connection
            continue;
        }
        bool done = false;
        if (!run.awake) {
            // f580 before f581: the start goes out ahead of the scaffold's wake reopen. The reopen re-fires the
            // IC's OnRep_InteractionInputData, which empties ChannelingAnimMontages and reloads it async
            // (protocol-ref); a start that lands after it finds the slot empty and plays nothing (protocol-ref).
            if (!run.channel_sent) {
                run.channel_sent = true;
                run.channel_sent_at = now;
                if (!sink_.send_channeling(*cs, client_key, run.scaffold.actor, true))
                    spdlog::warn("[Construction] channel start could not be sent to {}", client_key);
                else
                    spdlog::info("[Construction] channel start -> {}", client_key);
            }
            // Not in the same tick: retail's reopen follows the start one packet later (f580 -> f581), so the
            // client has played the montage before the reopen re-fires OnRep_InteractionInputData.
            if (now - run.channel_sent_at < kReopenAfterStart) {
                ++it;
                continue;
            }
            switch (actors_.wake(*cs, client_key, run.scaffold, run.channel)) {
            case PlotActors::Wake::Pending:
                if (now - run.started < kWakeTimeout) break;
                spdlog::warn("[Construction] {}: the scaffold {:#x} did not wake in time -- delivery dropped", client_key,
                             run.scaffold.actor.ObjectId);
                actors_.release(*cs, run.scaffold);
                done = true;
                break;
            case PlotActors::Wake::Failed:
                spdlog::warn("[Construction] {}: the scaffold {:#x} cannot be woken -- delivery dropped", client_key,
                             run.scaffold.actor.ObjectId);
                actors_.release(*cs, run.scaffold);
                done = true;
                break;
            case PlotActors::Wake::Ready:
                run.awake = true;
                run.started = now;  // the channel starts when the client can see it
                run.next_tick = now;
                break;
            }
        }
        if (run.awake && !done) {
            if (now - run.started >= kChannelDuration) {
                finish(*cs, client_key, run);
                done = true;
            } else if (now >= run.next_tick) {
                // The first update also clears InteractingPlayer (f588), the rest are the status alone (f592).
                const auto block = emit::ConstructionCodec::ic_update(
                    run.scaffold.ic, emit::ConstructionCodec::ic_status(run.updates), run.updates == 0);
                if (!sink_.send_channel_block(*cs, client_key, run.channel, block))
                    spdlog::warn("[Construction] IC update for {} could not be sent", client_key);
                ++run.updates;
                run.next_tick += kTickInterval;
            }
        }
        it = done ? running_.erase(it) : std::next(it);
    }
}

void ConstructionDelivery::finish(ClientState& cs, const std::string& client_key, Channel& run) {
    const auto node = run.scaffold.node_plot.node, plot = run.scaffold.node_plot.plot;
    const auto state = plots_.state(node, plot);
    const auto building = state.building;  // BuildingRecordId of the feed, read before the contribution can change it
    const auto wanted = plots_.missing_crates(state);
    std::optional<int64_t> crate;
    bool contributed = false;
    NodePlots::Also reward;
    bool reputation_paid = false;
    if (!wanted.empty()) {
        reward = sink_.reward_companion(client_key, emit::ConstructionCodec::kRewardCurrency,
                                        emit::ConstructionCodec::kRewardAmount);
        // The reputation travels with it: one companion that runs both statements, so the crate, the plot row, the
        // Node_Currency and the reputation commit together or not at all.
        const auto reputation = sink_.reputation_companion(client_key, node,
                                                           static_cast<float>(emit::ConstructionCodec::kReputationAmount));
        reputation_paid = static_cast<bool>(reputation);
        NodePlots::Also paid;
        if (reward || reputation)
            paid = [currency = reward, reputation](aoc::storage::pg::Session& session) {
                if (currency) currency(session);
                if (reputation) reputation(session);
            };
        // The sink finds the crate and calls this with the item; the contribution is stored together with the crate
        // leaving the player and the reward paid, or none of them happens (a refusal here leaves the crate on the
        // player's back).
        const IConstructionDeliverySink::Commit commit = [&](int64_t item, const std::function<void()>& take) {
            const auto result = plots_.contribute(node, plot, item, 1, take, paid);
            if (!result.accepted)
                spdlog::warn("[Construction] {}: crate {:#x} not delivered, it stays with the player: {}", client_key,
                             item, result.text);
            return result.accepted;
        };
        crate = sink_.deliver_carried_crate(cs, client_key, wanted, commit);
        if (!crate && from_backpack_) crate = sink_.deliver_backpack_crate(cs, client_key, wanted, commit);
        contributed = crate.has_value();
    }
    if (!contributed) spdlog::info("[Construction] {}: no matching crate to deliver to {:#x}/{:#x}", client_key, node, plot);
    // The channel ends either way (f781); the feed names the crate and follows it (f792). The client's own 527 then
    // asks for the progress (answer_progress).
    if (!sink_.send_pawn_rpc(cs, client_key, emit::ConstructionCodec::kDoInteractField,
                             emit::ConstructionCodec::do_interact(run.scaffold.ic, run.scaffold.actor)))
        spdlog::warn("[Construction] ClientOnDoInteract could not be sent to {}", client_key);
    // f784, after the DoInteract: ChannelingData finished, the animation ends.
    if (!sink_.send_channeling(cs, client_key, run.scaffold.actor, false))
        spdlog::warn("[Construction] channel end could not be sent to {}", client_key);
    // f786, after the finish: the IC names the pawn and the status, empties PlayerGuidsActiveChanneling and takes the
    // crate input off for the viewer (a delta on the reopen's map: ArrayKey + 1 against it, ReplicationID 1, key 0).
    const auto viewer = emit::CharacterGuidCodec::parse(cs.char_id);
    const auto pawn = actors_.pawn_guid(client_key);
    if (viewer && pawn) {
        constexpr auto kKey = emit::GuidBoolMapCodec::kLiveArrayKey;
        const emit::StateMap hidden{kKey + 1, static_cast<int32_t>(kKey), {}, {{1, 0, {{*viewer, false}}}}};
        const auto status = emit::ConstructionCodec::ic_end_status(emit::ConstructionCodec::ic_status(run.updates - 1));
        if (!sink_.send_channel_block(cs, client_key, run.channel,
                                      emit::ConstructionCodec::ic_end(run.scaffold.ic, status, *pawn, hidden)))
            spdlog::warn("[Construction] IC end update could not be sent to {}", client_key);
        else
            spdlog::info("[Construction] IC end (status {:#x}, channeling list emptied) -> {}", status, client_key);
    } else {
        spdlog::warn("[Construction] {}: no character guid or pawn -- IC end update not sent", client_key);
    }
    if (contributed) {
        // Retail's order, one frame (deliver_mining f792: the OwnerInfo block with field 13 ahead of 27, then 266, 123, 115).
        if (reputation_paid) sink_.reputation_stored(cs, client_key, node);
        if (reward) send_currency_reward(cs, client_key);
        send_feed(cs, client_key, node, plot, building, *crate);
        if (reputation_paid) send_reputation_callout(cs, client_key, node);
        // The turn-in the Destinies' "Deliver a Construction Crate" counts (#332: it never moved).
        sink_.crate_turned_in(cs, client_key, kCrateType);
    }
    actors_.release(cs, run.scaffold);
}

void ConstructionDelivery::send_currency_reward(ClientState& cs, const std::string& client_key) {
    // The wallet takes the +11 the commit stored, and the client is told of it by the 266.
    sink_.reward_stored(cs, client_key, emit::ConstructionCodec::kRewardCurrency);
    if (!sink_.send_controller_rpc(cs, client_key, emit::VendorCodec::kClientShowCurrencyCallout,
                                   emit::VendorCodec::currency_callout_parameters(
                                       emit::ConstructionCodec::kRewardTier, emit::ConstructionCodec::kRewardAmount)))
        spdlog::warn("[Construction] the currency callout could not be sent to {}", client_key);
}

void ConstructionDelivery::send_reputation_callout(ClientState& cs, const std::string& client_key, int64_t node) {
    if (cs.callouts.full()) return;
    const auto stamp = new_callout_stamp();
    const auto callout = emit::ConstructionCodec::reputation_gained_callout(
        sink_.node_name(node), emit::ConstructionCodec::kReputationAmount, stamp.ticks, stamp.key);
    if (!send_callout(cs, client_key, callout,
                      [&](ClientState& to, const std::string& key, uint32_t field, const emit::BunchWriter& p) {
                          return sink_.send_controller_rpc(to, key, field, p);
                      }))
        spdlog::warn("[Construction] the reputation callout could not be sent to {}", client_key);
}

}  // namespace aoc::net
