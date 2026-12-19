// Included inside GameServer (game_server.h), after crafting_stations.inl.
//
// C3 of docs/crafting.md: processing at the starting areas' processing
// stations, as retail does it (section 3.3; world/processing_jobs.h holds the
// queue's rules, protocol/emit/craft_state_codec.h the wire):
//
// * F (78) at a processing station sends the 192 with every job of the
//   player's there not yet claimed, each as it is now -- a Complete one with
//   its rolls (crafting_stations.inl, `processing_states_at`).
// * Process (943, bUseExactItems 1, Quantity N): the recipe planned for N
//   units against the stored bags and the purse (world/recipe_craft.h), then
//   the station's queue (one runs, the definition's queue_size wait). In one
//   stored step the reagents and the stacks the 943 names are taken, and N x
//   the unit fee charged; the job's ItemRolls and XpRolls are rolled then,
//   and its Duration fixed with the crafter's Processing Speed
//   (artisan_xp.inl `processing_rating_effects`' Time factor under
//   `processing_speed_on`, docs/crafting.md "Processing Speed").
//   Retail's order follows: the 236 Removes (reagents first), 266 the fee,
//   299 with the new job (InProgress, or Pending behind the running one), the
//   wallet. A refusal is the callout alone: no 174, which only resets a
//   FastCrafting window.
// * The heartbeat (`settle_processing_jobs`) completes each job at its end
//   and starts the next waiting one at that end: 299 Complete (with its
//   rolls), then 299 InProgress, to a station open on this connection.
// * Claim (842, RequestType 4): the job's ItemRolls into the bags as new
//   stacks in one stored step -- a processed resource into a worn resource
//   bag's free cells, split at the stack limit, an item into the backpack --,
//   then 299 Claimed, then one 240 a roll, the last roll first. No room: the
//   callout, and the job stays Complete. Then the XpRolls are granted
//   (artisan_xp.inl, C4).
// * Claim to Warehouse (842, RequestType 4, bWarehouse 1): the ItemRolls
//   into the place's own warehouse, which the station's F listed
//   (processing_warehouse.inl; design/warehouses.json gives every starting
//   place a 64-slot tab and a 40-slot chunk), the job's row deleted in the
//   same transaction; then 299 Claimed, a 240 a roll a container, the XP.
//   INFERRED: no capture claims at a starting place; the place's own
//   warehouse is the data's and a client with no starting-place case, and
//   its Storage Clerk opening the same node record is inferred as well.
//   No room: "Not enough inventory space." (retail's 842 handler's own
//   UnableToProcessRequest, protocol-ref; the RPC that carries it on
//   retail's wire is UNKNOWN), and the job stays. Never into the bags.
// * Cancel (842, RequestType 5; never captured, R10): 299 Cancelled with the
//   job's transaction; under config/crafting.json's `processing_cancel_refund`
//   (shipped "materials", #1537) general/flexible/tag materials come back as
//   240 Adds while fixed reagents and the fee are kept ("none" returns nothing).
// * The jobs are the character's, kept in migration 43's table
//   (storage/postgres/processing_job_store.h): read once a connection's
//   character is in the world, written at every change, deleted at a claim or
//   a cancel -- so a relog or a restart finds them, done if their end has
//   passed meanwhile.
// * `!jobs`, `!finishjobs`, `!clearjobs`, and the dev tool `!process` (docs/chat-commands.md).

/// Every character's processing jobs, by character id, read from migration
/// 43's table by the first connection of that character to need them.
std::map<std::string, aoc::world::ProcessingQueue> processing_queues_;

aoc::storage::pg::StationProcessingJobStore& processing_job_store();
std::optional<aoc::storage::pg::StationProcessingJobStore> processing_job_store_;

/// A job's output as the player reads it: "Coarse Thread x5".
std::string processing_job_text(const aoc::world::ProcessingJob& job);

/// The station standing for a job's key; nothing when it does not stand.
std::optional<size_t> processing_site_of(const std::string& key) const;
std::string processing_station_text(const std::string& key);
bool station_open_to(const ClientState& cs, size_t index) const;

/// This connection's character's jobs: read from the store the first time
/// (a failed read is tried again 30 s later), then the server's own copy.
/// Null while they cannot be read.
aoc::world::ProcessingQueue* processing_queue(ClientState& cs, const aoc::world::CharacterSnapshot& state);

/// Saves the job's row. A save that fails is logged and the job lives on in memory alone, still `never_stored`, so its claim or cancel
/// needs no row (ECON-03); a save that goes through marks it stored in the character's queue, and its row is required from then on.
void store_processing_job(const aoc::world::CharacterSnapshot& state, const aoc::world::ProcessingJob& job);

/// 299 ClientUpdateCraftingStationUI to station `index`: one state.
bool send_processing_update(ClientState& cs, const std::string& client_key, size_t index,
                            const aoc::protocol::emit::StationCraftItemState& state);

/// Stores what `changes` did to the jobs and says so; `push`, sends each
/// changed job's 299 to its station when that is open on this connection
/// (retail pushes a Complete job and the next one started in one flush; the
/// client applies a 299 only to the window it has open).
void report_processing_changes(ClientState& cs, const std::string& client_key,
                               const aoc::world::CharacterSnapshot& state, const aoc::world::ProcessingQueue& queue,
                               const std::vector<aoc::world::ProcessingQueue::Transition>& changes, bool push,
                               const char* why = "");

/// The character's jobs advanced to now: done at their end, the next one
/// started (world/processing_jobs.h), each change stored and -- `push` -- sent.
void advance_processing_jobs(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                             aoc::world::ProcessingQueue& queue, bool push);

/// The heartbeat step: twice a second, once the character is in the world,
/// its jobs are read (the first time) and advanced, and what finished is
/// pushed to an open station.
void settle_processing_jobs(ClientState& cs, const std::string& client_key);

/// F at processing station `index`: the player's jobs there, as the 192
/// carries them, into `states`; what the log says of them.
std::string processing_states_at(ClientState& cs, const std::string& client_key,
                                 const aoc::world::CharacterSnapshot& state, size_t index,
                                 std::vector<aoc::protocol::emit::StationCraftItemState>& states);

/// The two curves a job's adventuring roll reads at the player's level:
/// Base_Kill_XP and the certification's tier (world/artisan_xp.h); zeros,
/// and no Adventuring roll, without the stat design data.
std::pair<double, double> adventuring_curves_at(uint32_t level, int certification);

/// What a job's XpRolls say, for the log: "Weaving 50, Adventuring 115".
std::string processing_xp_text(const aoc::world::ProcessingJob& job);

/// 943 at a processing station (docs/crafting.md C3), in this order: the player
/// beside it, a transaction, 1 to max_batch units, the jobs readable (a read, no
/// row written) and that transaction not queued already (a resent 943, whose first
/// send took the materials, is told "That job is queued already."), the bags and
/// the purse readable; the recipe planned for all the units against them (no
/// bag-space preflight at queue time, matching AProcessingStationActor::CanPlayerCraft
/// protocol-ref; claim-time bag/warehouse room checks remain authoritative); then
/// the jobs advanced (which can write rows) and the station's queue not full.
/// Then the fee, and in one stored step the materials taken; the job rolled and
/// queued; and retail's order -- 236 Removes, 266, 299 the new job, the wallet.
/// A refusal is the callout alone (no 174).
void start_processing_job(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                          size_t index, const aoc::protocol::emit::StartCraft& request);

/// Says no to a claim or a cancel: the callout and the log line; the job
/// stays as it was.
void refuse_processing_request(ClientState& cs, const std::string& client_key, const std::string& who,
                               const char* what, const std::string& callout, const std::string& why);

/// The 240s of what a claim or a refund made (world/processing_jobs.h
/// processing_claim_batches): one batch a line of `line_quantities` -- an
/// ItemRoll, a stack given back --, the last first, one for each container
/// its stacks went to. Shares joining the same stack are reported together once.
/// How many were sent; `described` false when they
/// could not be.
size_t send_made_batches(ClientState& cs, const std::string& client_key, const aoc::items::EquipmentService::CraftResult& made,
                         const std::vector<uint32_t>& line_quantities, bool& described);

/// Where each made stack went, for the log: "Coarse Thread x5 in resource
/// bag 12 cell 3".
std::string made_places_text(const aoc::items::EquipmentService::CraftResult& made);

/// 842 ServerSendProcessingStationRequest: Claimed (4) or Cancelled (5), at
/// a processing station open on this connection and within 10 m.
void handle_processing_request(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                               size_t pos, uint64_t payload_bits);

/// A Claim to Warehouse (842 bWarehouse 1; docs/warehouse.md "Claim to Warehouse"): the job's ItemRolls into the warehouse the
/// station's F listed -- this place's own, design/warehouses.json's _StartingArea tab and chunk -- and the job's row deleted, in
/// ONE transaction (processing_warehouse.inl). Then retail's order: 299 Claimed, a 240 a roll a container, the last roll first,
/// then the XpRolls (red ink pkt694-699). No room, or nothing listed: retail's callout (its 842 handler's UnableToProcessRequest,
/// protocol-ref), no 299, and the job stays Complete -- never into the bags.
/// The queue in memory is what says the job is there to claim (`claimable` before, `claim` after), as at the bag claim: a job whose
/// row could not be stored lives on in memory alone (store_processing_job), so the row's delete need not find a row, and a claim that
/// stored nothing leaves the queue as it is -- only an outcome in doubt reads it again from the store.
void claim_processing_job_to_warehouse(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                                       size_t index, aoc::world::ProcessingQueue& queue, const aoc::world::ProcessingJob& job,
                                       const std::string& craft_id, const std::string& transaction);

/// A claim: the job's ItemRolls into the bags, filling compatible stacks before new
/// cells, in one stored step. New stacks use the rolls' CreatedTime; held stacks keep
/// theirs. Then 299 Claimed and the 240s (send_made_batches). No room: the callout,
/// and the job stays Complete.
void claim_processing_job(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                          size_t index, aoc::world::ProcessingQueue& queue, const std::string& craft_id,
                          const std::string& transaction, bool warehouse);

/// A cancel (never captured, R10): a job waiting or running, taken out;
/// under `processing_cancel_refund` "materials" its general/flexible/tag
/// materials come back into the bags first (no room: the cancel is refused),
/// while fixed reagents and the fee are kept; 299 Cancelled with its
/// transaction, the refund's 240, the next job's 299 InProgress.
void cancel_processing_job(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                           size_t index, aoc::world::ProcessingQueue& queue, const std::string& craft_id,
                           const std::string& transaction);

// ---- GM commands (docs/chat-commands.md) ----

/// A town or plot station's job key (`station:{node:x}:{plot:x}:{class path}[#ordinal]`, PlotActors::station_key) as a
/// game master reads it: "Winstead, ProcessingStation_Metalworking_T2_C (plot 0x5429e4344e09007a)" -- the class path's
/// last part, the class, with its ordinal when it has one; any other key as it is.
std::string plot_processing_station_text(const std::string& key);

/// `!jobs`, `!finishjobs`, `!clearjobs`: a player's processing jobs. The starting places' stations keep theirs in
/// processing_queue (migration 43); a town's or plot's, every tier, in ProcessingJobs (`processing_jobs()`, migrations
/// 17/18). `!jobs` and `!finishjobs` reach both; `!clearjobs` the starting places' alone. `!process` (below) queues one.
void add_processing_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key);

/// `!process <recipe> [units]` (dev, AOC_DEV_TOOLS; docs/chat-commands.md): a processing job queued with no client
/// behind it, so a bot pass can read the Duration a crafter's Processing Speed gives (docs/crafting.md "C3 as built").
/// It writes the 943 a client's Process sends -- bUseExactItems, the units, a fresh transaction, and for each general
/// cost what the bags carry of it (world/recipe_craft.h process_request_selections) -- with the codec's own writer,
/// reads it back with the reader a client's 943 goes through, and hands it to the call a client's 943 reaches at the
/// nearest processing station: a starting place's start_processing_job (handle_start_craft's window check,
/// crafting_station_of, is all it skips: a bot opens no window), a town's or plot's StationCraft::start, the whole
/// path. The reach, the plan, the takes, the fee, the rolls and the Duration are that call's own; its [Craft] or
/// [Processing] line of the log says what came of it, and the reply the stored Duration.
void add_process_command(ChatCommandTable& table, ClientState& cs, const std::string& client_key);
