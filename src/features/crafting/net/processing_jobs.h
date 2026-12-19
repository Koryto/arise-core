#pragma once
// Processing stations (docs/crafting-wire.md, "Processing stations"): a 943 at one queues a job
// whose costs are taken at once, the job runs on the clock and is claimed later with an 842.
// `ProcessingJobs` holds one player's jobs (loaded from the store on first use, written through)
// and speaks retail's messages: 236/266/299 at the queue, 299/240 and the XP at the claim, 299 when
// a Pending job starts, and the jobs of a station in its 192. At a cancel it sends 299 Cancelled: INFERRED from the
// client's handler (HandleCraftStatesUpdated protocol-ref), as no capture holds retail's reply to one.
//
// A job's status is derived from the clock, never stored: Pending before its effective start,
// InProgress until start + Duration, Complete after (docs/crafting-wire.md, "Processing stations").
// Every refusal of a 943 is told (IStationCraftSink::refuse_craft): the callout alone and no 174, a processing station's window
// holds no craft under way to interrupt (crafting_stations.inl:733-735), in the words StationCraft's refusals use. A stored wallet that was
// not read refuses a queue, whatever its fee (`IStationCraftSink::wallet_ready`, processing_jobs.inl:286-287), and a dead player's claim is
// refused without words (`IStationCraftSink::dead`, :516-518); a dead player's 943 never reaches the queue, StationCraft::begin turns it away.
//
// Clock: jobs are stored, ordered and sent on the synchronized clock (aoc::world::GameClock), the one the client's
// instance clock is set to; the window measures StartTime against it (probe P1, docs/crafting-wire.md "Probe P1").
//
// Stored together: a claim gives every roll and empties the job's row in one transaction (store_job_with_copper, no fee), so a
// failed write gives nothing and the job keeps every roll, across a relog or a restart (#1792); the emptied row is deleted after. A
// queue stores the job row, the materials taken and the fee in one transaction. A refund (settle_orphans) still writes the job without a stack before it gives it.
//
// Byproducts: a recipe with a t99 table (CraftingRecipe::distribution, the 24 Crush and StoneFragments recipes of T1
// to T3) rolls it once a unit when the job is queued, as the starting places' stations do (roll_recipe_distribution,
// world/processing_jobs.h), at every station tier alike: retail's station definitions (t76) carry nothing that touches
// the table, and every tier lists the same recipe records with the same table.
//
// Duration: duration_ms / 1000 x Quantity times the crafter's Processing Speed factor, the recipe's DurationFormula
// (Artisan_Processing_<Prof>_Time) on its sheet at the queue (world/artisan_rating.h processing_speed,
// docs/crafting.md "Processing Speed"), stored with the job and never read again: a waiting job keeps it when it
// starts, and gear changed later does not move it.
//
// Ratings: the crafter's Processing Quantity and Rarity (the recipe's Artisan_Processing_<Prof>_Quantity and _Rarity, read
// at the job's base quality by the starting places' own reader, world/processing_ratings.h) roll every item of every
// output and byproduct once for an upgrade of one band and once for an extra item (world/processing_jobs.h
// roll_rated_count), fixed with the rolls at the queue (docs/crafting.md "Processing ratings at every station"). Every
// station of Apprentice or higher stands at a bench, and nothing here asks the station's tier.
#include "features/crafting/net/craft_experience.h"
#include "features/crafting/net/station_craft.h"
#include "features/crafting/storage/processing_job_store.h"
#include "world/warehouse_claim.h"

#include <functional>
#include <map>
#include <utility>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace aoc::net {

/// The station craft sink plus what jobs need: the store, the synchronized clock and the two
/// sends only they make. GameServer implements it with StationCraftRelay's private relay.
class IProcessingJobsSink : public IStationCraftSink {
public:
    virtual std::vector<aoc::storage::pg::ProcessingJobRecord> load_jobs(const std::string& character_id) = 0;
    virtual void save_job(const aoc::storage::pg::ProcessingJobRecord& job) = 0;
    /// A queued job: its row, `goods` (the materials taken), the fee (`delta` < 0, 0 for none) and the treasury's
    /// share of it in ONE transaction, as IStationCraftSink::store_with_copper has it for the goods, the fee and the
    /// credit. Throws, nothing stored, when any of them fails. Returns what the treasury took.
    virtual int64_t store_job_with_copper(const aoc::storage::pg::ProcessingJobRecord& job, int64_t delta,
                                          const std::function<void()>& goods, const TreasuryCredit& credit) = 0;
    virtual void delete_job(const std::string& craft_id) = 0;
    /// The jobs that may wait at `station` behind the running one (its definition's queue_size, 1 at every T1 station,
    /// docs/crafting-wire.md "Processing stations"); nothing when the station's definition is not known: no cap.
    virtual std::optional<uint32_t> queue_size(const Station& /*station*/) { return std::nullopt; }
    /// The most units one order at `station` makes: its definition's max_batch, the client CraftingStationDef's
    /// MaximumBatchQuantityFormula (250 at nearly every processing station, 25 at AnimalHusbandry; retail's own
    /// claim of 250 red ink, claim_842_claimed_qty250_redink_pkt514). Nothing when the definition gives none:
    /// StationCraft::kMaxQuantity alone bounds it then.
    virtual std::optional<uint32_t> max_batch(const Station& /*station*/) { return std::nullopt; }
    /// The job keys of the stations standing on `plot` of `node` now (PlotActors::station_keys); nothing when they
    /// are not known, which keeps every job there. A job keyed to a station not among them is an orphan.
    virtual std::optional<std::set<std::string>> station_keys(int64_t /*node*/, int64_t /*plot*/) { return std::nullopt; }
    /// Whether a cancel gives back general/tag materials (keeping fixed reagents and fee): config/crafting.json
    /// `processing_cancel_refund` "materials" (#1537). The default, false, leaves unit-test sinks on "none" unless
    /// opted in; GameServer's relay reads `crafting_settings().processing_cancel_refund == "materials"`. Read at every cancel.
    virtual bool cancel_gives_back() { return false; }
    /// Whether Alpine Baghorn Crate Mule training requires a Master/Grand Master Animal Husbandry station
    /// (config/trade.json `baghorn_requires_master_husbandry`, hot-reloaded every 2 s).
    virtual bool baghorn_requires_master_husbandry() { return true; }
    /// Claim to Warehouse (842 bWarehouse 1): `lines` (the job's ItemRolls, in roll order) into the warehouse the station's F listed, and the
    /// job row `craft_id` of `character_id` deleted, in ONE transaction (GameServer's processing_warehouse.inl). Nothing is sent. The default:
    /// Unavailable, nothing stored.
    virtual aoc::world::WarehouseClaimResult claim_to_warehouse(const std::string& /*client_key*/, const std::string& /*character_id*/,
                                                                const std::string& /*craft_id*/, int64_t /*station_node*/,
                                                                const std::vector<aoc::world::WarehouseClaimLine>& /*lines*/) {
        return {};
    }
    /// One 240 ClientRecieveBatchedStorageEvents of events already built (a claim into the warehouse). False: not sent.
    virtual bool send_event_batch(ClientState& /*cs*/, const sockaddr_in& /*addr*/, const std::string& /*client_key*/,
                                  const std::vector<aoc::protocol::emit::ItemStorageEventWire>& /*batch*/) {
        return false;
    }
    /// The synchronized clock in seconds: the timeline jobs are stored and ordered on.
    virtual double synchronized_seconds() = 0;
    /// 299 ClientUpdateCraftingStationUI: `states` of the job(s) that changed at `station`.
    virtual bool send_station_update(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                     const aoc::protocol::emit::FIntrepidNetworkGUID& station,
                                     const std::vector<aoc::protocol::emit::CraftItemState>& states) = 0;
    /// 240 ClientRecieveBatchedStorageEvents for the change from `before` to `after`, with the
    /// acquired toast and no transaction guid (what retail sent per claimed roll). False: not sent.
    virtual bool send_storage_batch(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                    const aoc::items::InventorySnapshot& before,
                                    const aoc::items::InventorySnapshot& after) = 0;
};

class ProcessingJobs {
public:
    using Status = aoc::protocol::emit::ProcessingJobState;

    // Whether the server pushes a 299 (Status Complete, with the rolls) when a job finishes. On: a queue entry the
    // client shows as running turns into Claim on any second 299 regardless of Status, and only a Status 3 puts the
    // Claim button and the quantity on it without a reopen (probe P1, ~/.local/share/aoc-re-exports/2026-09-30-processing/P1.md,
    // entry setup protocol-ref: +0x1701 set -> Complete branch; Status 3 -> ClaimButtonStyle).
    static constexpr bool kPushCompletion = true;

    ProcessingJobs(const aoc::world::CraftingRecipeCatalog& recipes, const aoc::items::ItemDefinitionCatalog& definitions,
                   const aoc::items::EquipmentService& inventory, IProcessingJobsSink& sink, uint32_t backpack_capacity)
        : recipes_(recipes), definitions_(definitions), inventory_(inventory), sink_(sink),
          backpack_capacity_(backpack_capacity), experience_(definitions, sink) {}

    /// The level a job records when the crafter has no stat sheet yet (no character bound): the starting level.
    static constexpr int32_t kLevelWithoutSheet = 1;

    /// A 943 at a processing station, already decoded: validates, takes the copper and the costs, stores the job, replies.
    void queue(ClientState& cs, const std::string& client_key, const IStationCraftSink::Player& player,
               const IStationCraftSink::Station& station, const aoc::protocol::emit::StartCraftRequest& request);
    /// How near (3D, cm) the pawn must be to the station to claim a job; 0 (the default) checks nothing. GameServer sets it from
    /// AOC_ANTICHEAT_TUNING reach.interact_cm.
    void set_reach_cm(double cm) { reach_cm_ = cm; }
    /// The draws of the byproduct rolls a queue makes (roll_recipe_distribution), each in [0, 1), one a unit: a test's
    /// own. Unset (the default), they are random.
    void set_uniform(std::function<double()> uniform) { uniform_ = std::move(uniform); }
    /// Whether a job's Duration reads the crafter's Processing Speed at the queue (world/artisan_rating.h processing_speed):
    /// true, the default, as retail; false (AOC_PROCESSING_SPEED=off) keeps BaseDuration x Quantity. GameServer sets it.
    void set_processing_speed(bool on) { processing_speed_on_ = on; }
    /// Whether a job's rolls read the crafter's Processing Quantity and Rarity at the queue (world/processing_ratings.h
    /// processing_ratings): true, the default, the starting places' rule at every bench tier; false
    /// (AOC_BENCH_PROCESSING_RATINGS=off) rolls no extra item and no upgrade, as before. GameServer sets it.
    void set_processing_ratings(bool on) { processing_ratings_on_ = on; }
    /// An 842 (parameters at `pos`, ending at absolute bit `end`): the claim of a Complete job.
    /// A claim is RequestType 4: into the bags, or under bWarehouse 1 into the warehouse the station's F listed (claim_to_warehouse);
    /// RequestType 5 is the cancel of a Pending or InProgress one (cancel_job). The name stays `claim`: every 842 at a town or plot
    /// station comes here.
    void claim(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t end, size_t pos);
    /// A world entry (the GameState's open): reads the character's jobs, once per entry, so the heartbeat's orphan
    /// check has them without reading the store itself. A read that fails leaves them for a station's open to load.
    void enter_world(const std::string& client_key);
    /// Keepalive pass: tells the client about a Pending job that has started, and (every kOrphanCheckSeconds)
    /// refunds the jobs whose station is gone (settle_orphans).
    void tick(ClientState& cs, const std::string& client_key);
    /// A job whose station no longer stands (a demolition, a stage change that took its class off the plot, an
    /// ordinal gone) is never moved to another station: what it took is granted back (no fee) and the job is
    /// deleted once nothing is left. Once a refund has given anything back (a stack whose grant failed part way
    /// counts as given back) the job has no rolls: nothing to claim, neither shown nor queued behind at its
    /// station, and each pass gives back what found no room, wherever the station stands. A job stored before
    /// migration 87, or one a claim has paid from, records nothing it took: it is kept, as retail keeps every job,
    /// and logged. Stations whose node is unknown keep theirs. Only jobs already loaded (enter_world, a station's
    /// open) are checked: a heartbeat never reads the store, which could wait out a connect timeout under client_mu_.
    void settle_orphans(ClientState& cs, const std::string& client_key);
    /// How often `tick` runs settle_orphans: this server's own interval, not a retail figure.
    static constexpr double kOrphanCheckSeconds = 5.0;
    /// The node and plot a job key (`station:{node:x}:{plot:x}:{class}[#ordinal]`) names; nothing for another key.
    static std::optional<std::pair<int64_t, int64_t>> station_place(const std::string& station_key);
    /// The player's jobs at `station`, as the 192 carries them; not one a refund has begun on.
    std::vector<aoc::protocol::emit::CraftItemState> states(const std::string& client_key,
                                                            const IStationCraftSink::Station& station);
    /// The connection is gone: drops its cached jobs and push state (the store keeps the jobs).
    void forget(const std::string& client_key);

    /// One of the player's jobs as a game master's `!jobs` and `!finishjobs` name it (docs/chat-commands.md).
    struct Listed {
        std::string craft_id;
        std::string station_key;   // `station:{node:x}:{plot:x}:{class}[#ordinal]`
        uint64_t recipe = 0;
        int32_t quantity = 0;
        Status status = Status::Pending;
        double seconds_left = 0;   // InProgress: to its end; Pending: its whole duration; Complete: 0
        std::vector<std::tuple<uint64_t, uint32_t, uint32_t>> rolls;  // (item, quantity, quality): what its claim gives, fixed at queue time
    };
    /// `!jobs`: every job of the player, in queue order, at the synchronized time now; not one a refund has begun on
    /// (it has nothing to claim). Reads the store when the jobs are not cached; throws what it throws.
    std::vector<Listed> listed(const std::string& client_key);
    /// `!finishjobs`: every job of the player not yet Complete made Complete now -- its effective start moved back so
    /// it ends now, as the starting places' `!finishjobs` moves a job's StartTime (world/processing_jobs.h
    /// finish_all) -- and stored. The next `tick` pushes the 299 (Status 3, with the rolls) to a client told of the
    /// job, as for a job that ended on the clock; a window opened later shows it Complete. Not one a refund has
    /// begun on. Returns the jobs it finished, as they were before; a job whose write fails stays as it was (logged).
    /// A test's tool and a game master's, never a player's.
    std::vector<Listed> finish_all(const std::string& client_key);

    /// The status `job` has at synchronized time `now`.
    static Status status_at(const aoc::storage::pg::ProcessingJobRecord& job, double now);
    /// `job` as the wire shows it at `now`: Pending carries its queue time, later states the effective
    /// start; the rolls only when Complete.
    static aoc::protocol::emit::CraftItemState wire_state(const aoc::storage::pg::ProcessingJobRecord& job, double now);
    /// After a job left `station_key` at `now` (a cancel): each job there that is still Pending at `now`, in seq order,
    /// is moved to start at max(floor(now), the end of the job before it), as a job queued now would. A job never moves
    /// later. A job that has started (InProgress or Complete), or one being refunded, is not moved; a started job's end
    /// still counts. Jobs at other stations are ignored. Returns (index into `jobs`, new effective_start) for each job
    /// that moves, in seq order.
    static std::vector<std::pair<size_t, double>> moved_up(const std::vector<aoc::storage::pg::ProcessingJobRecord>& jobs,
                                                           const std::string& station_key, double now);

private:
    using Records = std::vector<aoc::storage::pg::ProcessingJobRecord>;
    struct Told {
        Status status;
        aoc::protocol::emit::FIntrepidNetworkGUID station;
    };

    /// A job stored against the station's `spawn_key` (before jobs were keyed on node, plot and class) moves to `key`.
    void adopt_legacy(Records& jobs, const IStationCraftSink::Station& station);
    Records& jobs_of(const std::string& client_key, const std::string& character_id);
    void queue_job(ClientState& cs, const std::string& client_key, const IStationCraftSink::Player& player,
                   const IStationCraftSink::Station& station, const aoc::protocol::emit::StartCraftRequest& request);
    void claim_job(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t end, size_t pos);
    /// A Claim to Warehouse of the Complete job at `found` (claim_job checked it): the sink's one transaction, then retail's 299, the 240s and the
    /// XP. No room, or nothing listed: retail's callout, no 299, the job stays (never into the bags). A store failure: the job cache is dropped.
    void claim_to_warehouse(ClientState& cs, const std::string& client_key, const IStationCraftSink::Player& player,
                            const IStationCraftSink::Station& station, Records& jobs, Records::iterator found,
                            const aoc::protocol::emit::ProcessingRequest& request, double now);
    /// What a whole claim of `job` pays: the amounts on the crafter's sheet now, at its base output (a job stored without one: its first roll), else the XpRolls fixed at queue time.
    std::vector<CraftExperience::Award> awards_of(const std::string& client_key, const std::string& player_id, const aoc::storage::pg::ProcessingJobRecord& job);
    /// An 842 Cancelled (RequestType 5) at a town or plot station: the job taken out, 299 Cancelled, the waiting jobs
    /// moved up (`moved_up`). The fee is kept; the materials come back only under `cancel_gives_back`.
    void cancel_job(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::ProcessingRequest& request);
    /// What one refund pass did for a job being refunded (settle_orphans, or a cancel under "materials"): whether the
    /// job is gone, how many stacks it gave back and still owes, and why it stopped (empty when it did not).
    struct GiveBack {
        bool removed = false;
        bool unread = false;  // the inventory was not read: nothing was tried
        size_t given = 0;
        size_t left = 0;
        std::string stopped;
    };
    /// The per-job body of settle_orphans: gives back what the job at `it` still owes, stored first, one stack at a
    /// time. A stack that finds no room stays owed. The job is deleted once nothing is owed, and `it` then points past
    /// it. `cause` names the cause in the log lines ("its station X is gone" or "it was cancelled").
    GiveBack give_back(ClientState& cs, const std::string& client_key, const IStationCraftSink::Player& player,
                       Records& jobs, Records::iterator& it, const std::string& cause);

    const aoc::world::CraftingRecipeCatalog& recipes_;
    const aoc::items::ItemDefinitionCatalog& definitions_;
    const aoc::items::EquipmentService& inventory_;
    IProcessingJobsSink& sink_;
    uint32_t backpack_capacity_;
    double reach_cm_ = 0;
    std::function<double()> uniform_;  // set_uniform's; empty: random
    bool processing_speed_on_ = true;  // set_processing_speed's
    bool processing_ratings_on_ = true;  // set_processing_ratings'
    CraftExperience experience_;
    std::map<std::string, Records> jobs_;                        // by character id, queue order
    std::map<std::string, std::string> owner_;                    // client key -> the character whose jobs it caches
    std::map<std::string, std::map<std::string, Told>> told_;     // client key -> craft id -> what the client was last told
    std::map<std::string, double> next_orphan_check_;             // client key -> synchronized time of its next check
    std::set<std::string> kept_orphans_;                          // craft ids of logged orphans with nothing to refund
};

}  // namespace aoc::net
