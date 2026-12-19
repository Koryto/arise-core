#pragma once
// Delivering a construction crate to a scaffold (protocol notes, "Construction
// contributions"; deliver_mining_crates_to_building.pcap): the player interacts (78) with the
// scaffold's InteractableComponent and a channel runs for about 4.5 s -- the scaffold's IC ticks its
// InputEffectStatus every 100 ms (81-bit updates, the first 217 bits) -- then the crate is taken,
// ClientOnDoInteract ends the channel, Client_SendConstructionContributionItemFeed (123) names the
// crate and the client's 527 is answered with the new progress (216). The scaffold's view is woken
// for the channel (PlotActors::wake) and goes dormant again after it.
//
// The crate leaves the player, the plot's contribution is stored and the reward is paid in ONE transaction
// (NodePlots::contribute with the sink's `take` and the reward's companion, docs/persistence.md "Node writes"): a crash
// can neither lose the crate without the contribution nor credit one without taking the crate, and a contribution the
// plot refuses never takes the crate or pays. The reward is retail's, the same for every captured delivery: +11
// Node_Currency (a 266 and the wallet) and +666 reputation with the plot's node (the stored NodeToPlayerReputation, sent
// to the client as OwnerInfo field 13, and the ReputationGained callout that names it; ConstructionCodec::kRewardAmount,
// kReputationAmount). Both are companions of the one transaction.
//
// Where the crate comes from is the sink's: retail carries it in EEquipSlot::CargoHold (53), which
// this server does not model yet (deliver_carried_crate answers nothing on develop). For a test
// without that slot PlotsTuning::contribution_from_backpack (off by default) takes a matching
// crate item from the backpack instead; whether the client even sends a 78 without the crate in its
// CargoHold is probe P1 (its own fail message, "You do not have a construction crate", is on the
// scaffold's IC).
#include "features/plots/net/node_plots.h"
#include "features/plots/net/plot_actors.h"
#include "net/connection/client_state.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

class IConstructionDeliverySink {
public:
    virtual ~IConstructionDeliverySink() = default;
    /// One controller RPC (216, 123) to the connection; false: not sent.
    virtual bool send_controller_rpc(ClientState& cs, const std::string& client_key, uint32_t field,
                                     const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// One RPC on the connection's own pawn (ClientOnDoInteract); false: not sent.
    virtual bool send_pawn_rpc(ClientState& cs, const std::string& client_key, uint32_t field,
                               const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// One unreliable content block on `channel` (the scaffold's IC updates).
    virtual bool send_channel_block(ClientState& cs, const std::string& client_key, uint32_t channel,
                                    const aoc::protocol::emit::BunchWriter& block) = 0;
    /// The player's ChannelingData on its InteractInfo (the animation / channel bar): `started` false is the finish.
    /// deliver_mining f580 (status 0, target the scaffold's actor) and f784 (status 1), 305 bits each.
    virtual bool send_channeling(ClientState& cs, const std::string& client_key,
                                 const aoc::protocol::emit::FIntrepidNetworkGUID& target, bool started) = 0;
    /// The reward's wallet change as work for the delivery's own transaction: `currency` +`amount` for the character of
    /// `client_key` (economy.adjust through WalletStore::adjust), run after the plot's row and the crate's removal and
    /// committing or rolling back with them. Empty: the connection has no character to pay (no reward, no callouts).
    virtual NodePlots::Also reward_companion(const std::string& client_key, uint64_t currency, int64_t amount) = 0;
    /// The delivery committed with that companion: the character's wallet adopts the balance it stored and the client
    /// is told (WalletReplication).
    virtual void reward_stored(ClientState& cs, const std::string& client_key, uint64_t currency) = 0;
    /// The reputation +`amount` with `node` for the character of `client_key` as work for the same transaction
    /// (NodeReputations::grant). Empty: the connection has no character to pay.
    virtual NodePlots::Also reputation_companion(const std::string& client_key, int64_t node, float amount) = 0;
    /// The delivery committed with that companion: memory takes the stored reputation and the client is told
    /// (OwnerInfo NodeToPlayerReputation).
    virtual void reputation_stored(ClientState& cs, const std::string& client_key, int64_t node) = 0;
    /// The display name of `node` ("Kal Torhum"), for the ReputationGained callout; empty for a node the catalog lacks.
    virtual std::string node_name(int64_t node) = 0;
    /// What a delivery does with the crate once the sink has found it: `item` is the crate, `take` removes it from the
    /// player (an inventory change that saves once). Returns whether the contribution was stored; the crate is taken in
    /// that same transaction and in no other case (ConstructionDelivery::finish passes NodePlots::contribute).
    using Commit = std::function<bool(int64_t item, const std::function<void()>& take)>;  // `take`'s transaction also carries the reward
    /// Finds a crate of any item in `wanted` among what the player carries (CargoHold) and hands it to `commit`; when
    /// that returns true the crate is gone and the client is told (236 Remove). The item delivered, or nothing -- no
    /// such crate, the slot is not modelled, or the commit refused: the crate is then still in the player's bags.
    virtual std::optional<int64_t> deliver_carried_crate(ClientState& cs, const std::string& client_key,
                                                         const std::vector<int64_t>& wanted, const Commit& commit) = 0;
    /// The same from the backpack, the isolated test path (PlotsTuning::contribution_from_backpack).
    virtual std::optional<int64_t> deliver_backpack_crate(ClientState& cs, const std::string& client_key,
                                                          const std::vector<int64_t>& wanted, const Commit& commit) = 0;
    /// A crate of type `crate_type` (a crate type record, FCrateId) was turned in by the character of `client_key`: after the
    /// contribution committed, once per crate. What a turn-in counts for (the Destinies' "Deliver a Construction Crate") is the sink's.
    virtual void crate_turned_in(ClientState& cs, const std::string& client_key, uint64_t crate_type) = 0;
};

class ConstructionDelivery {
public:
    using Clock = std::chrono::steady_clock;

    // deliver_mining f575 (78, t 8.98 s) -> f781 (ClientOnDoInteract, t 13.52 s): 4.54 s. No ChannelDuration
    // was found in the design data (the IC's FInteractionPoint leaves carry none that differs), so the
    // capture's own interval is the constant.
    static constexpr std::chrono::milliseconds kChannelDuration{4540};
    // The scaffold IC's input that delivers (UseConstructionCrate, PID_CrateConstruction 0x5429e85d451c0002).
    static constexpr uint16_t kCrateInput = 0;
    // The crate type (FCrateId) a delivered crate is turned in as: the CrateTypeFilter of Destiny_Novice_InitiateAdventuring_
    // DeliverCrate_03, "Deliver a Construction Crate" (design/destinies.json), the one crate type any record names for a
    // construction crate. Every crate a scaffold takes is a Crate_Construction_* item (NodePlots::missing_crates). It is those items'
    // CrateId (the t161 record's t79 reference, Crate_Small_Construction): make_commodity_crates.py stops unless the 15 crates of
    // design/commodity-crates.json vendors[].chain.items all name it, and the Construction Crate Vendor's sales turn in as it too
    // (CommodityCrateCatalog::turn_in_crate_id). design/item-definitions.json does not export CrateId (#332).
    static constexpr uint64_t kCrateType = 0x5429e87623090000ULL;
    // The wake reopen waits this long after the pawn's ChannelingData start: retail sends them in separate
    // packets (deliver_mining f580, then f581), and a reopen landing first empties the montage slot.
    static constexpr std::chrono::milliseconds kReopenAfterStart{50};
    // The IC's updates are 0.1 s apart (f592, f598, f604 ...: 8.98 s + 0.17 s, then every ~100 ms).
    static constexpr std::chrono::milliseconds kTickInterval{100};

    // A scaffold that has not come awake (its reopen blocked on an unacknowledged bunch) by then is given up on.
    static constexpr std::chrono::seconds kWakeTimeout{10};

    /// `from_backpack`: PlotsTuning::contribution_from_backpack.
    ConstructionDelivery(PlotActors& actors, NodePlots& plots, IConstructionDeliverySink& sink, bool from_backpack)
        : actors_(actors), plots_(plots), sink_(sink), from_backpack_(from_backpack) {}

    /// How near (3D, cm) the pawn must be to a scaffold to deliver to it or ask for its window; 0 (the default) checks nothing.
    /// GameServer sets it from AOC_ANTICHEAT_TUNING reach.interact_cm.
    void set_reach_cm(double cm) { reach_cm_ = cm; }

    /// A 78: false -- it names no scaffold, the next owner's turn. True: the scaffold's (a channel starts, or the
    /// 78 is refused with a log line: no construction project on its plot, or a channel already running).
    bool interact(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos,
                  uint64_t payload_bits, Clock::time_point now);

    /// 123: names the contributed crate; the client answers it with a 527 (retail: 20-30 ms later).
    void send_feed(ClientState& cs, const std::string& client_key, int64_t node, int64_t plot, int64_t building,
                   int64_t item);

    /// 527 -> 216 (ServerGetBuildingConstructionProgress): the plot's progress; a plot this server does not know is
    /// logged and left unanswered.
    void answer_progress(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t bit_count,
                         size_t pos);

    /// Advances every running channel: wakes the scaffold, sends the IC updates, ends the channel.
    void tick(::ClientTable& clients, Clock::time_point now);

private:
    struct Channel {
        PlotActors::Scaffold scaffold;
        uint32_t channel = 0;
        bool awake = false;
        bool channel_sent = false;  // the pawn's ChannelingData start, sent ahead of the wake reopen (f580 < f581)
        Clock::time_point channel_sent_at{};
        Clock::time_point started{}, next_tick{};
        uint32_t updates = 0;
    };
    void finish(ClientState& cs, const std::string& client_key, Channel& run);
    /// The delivery's reward after its commit: the wallet and the 266, then the ReputationGained callout.
    void send_currency_reward(ClientState& cs, const std::string& client_key);
    void send_reputation_callout(ClientState& cs, const std::string& client_key, int64_t node);

    PlotActors& actors_;
    NodePlots& plots_;
    IConstructionDeliverySink& sink_;
    bool from_backpack_;
    double reach_cm_ = 0;
    std::map<std::string, Channel> running_;  // by connection: one delivery at a time
};

}  // namespace aoc::net
