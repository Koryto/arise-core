// Included in the GameServer class body (game_server.h), after dynamic_events.inl. A world event's reward on the server
// side (M3 of the world-events study; features/dynamic_events/README.md, "The reward"): the reward chest the runtime
// stands as an object, opened and closed per connection like a quest object; its press (the 78); the reward window (237
// + 362); the take (809, answered with a Remove and an Add per stack); the reward stage's 240 and XP; and what a run's
// end does with what was not taken. NO RULE IS HERE: who may open, what a take empties, what is given and when are the
// runtime's (runtime/event_runtime.h, runtime/event_chest.h); this file writes what the client is told and puts what is
// taken in the bags through the loot path every take uses (EquipmentService::loot_items).
//
//  * The chest (net/emitters/event_chest_emitter.h, held to retail's pkt345 in test_event_reward_wire, its export
//    section with the IC's class added: a client that was never sent it would drop the connection; and the IC's two
//    maps naming the connection's character, which pkt345 lacks: without them the client never sends the 78): its own
//    NetGUID block, at its book point lowered onto the ground when its entry snaps (runtime/event_chest_ground.h),
//    opened within the world objects' radius and closed past it, as a quest object; retired with its run's stage, its
//    NetGUID block given back. Event_RewardCache_VineBundle_C (one entry of 94) stands as Event_RewardCache_KaelarRVR_C:
//    its own Blueprint's components are UNKNOWN. Harbinger H8a: P3's Blood Hoard chests stand here too, in the same
//    blocks with their own ICD and PID, as the class the runtime names (harbinger_chests: the stand-in, or their own);
//    reward_chest_claimed never hides one, and the runtime refuses every press of one (their channel is H8b). The
//    open has no yaw (EventChestPlacement holds none; Root's RelativeRotation and the spawn transform are zero, as
//    pkt345's), so the socket's EventStand::yaw_deg is not sent (Approximation harbinger_chest_yaw).
//  * The map icon (MapRegistration_Event_Rewards, "Claim Your Reward") is not sent: retail's open carries no map
//    registration (PROVEN, pkt345: MapRegistrationComponentBP is an empty block) and no other send of it is known
//    (UNKNOWN whether the client draws it from the Blueprint).
//  * The reward storage: one per pawn on the client (pawn + 7, kRewardStorage), one store per run in the runtime. The
//    connection keeps which run's store slot each client slot shows (ClientState::event_reward_slots), the lowest free
//    slot first; the reward stage's 240 fills slots, a take or the run's end frees them.
//  * The press: the runtime decides (230 cm measured as object_distance, the stage, alive, BusyTime). Opened: the 237 of
//    every slot the connection holds (bClientRetrieveOnly) and the 362, then the IC's h3 to every connection the chest is
//    open on (the use count in the status word, INFERRED from the one use captured). Refused: a log line, no callout
//    (retail's answer to a refused press is UNKNOWN).
//  * The take: a 809 (or an 808 from the reward storage) Fill names a slot by its stack's GUID. It goes through the chest
//    whose press opened the window (ClientState::event_reward_window_chest): refused, with a log line and nothing sent,
//    when no press did, that chest no longer stands, or the player is past its MaxRewardAccessDistance (20000 cm; the
//    runtime's reward_access_refusal; retail's answer to such a take is UNKNOWN). Each stack whole: out of
//    the runtime's store, into the bags by loot_items in one stored step; a Remove ("Removed") from the reward storage
//    and an Add per placement ("Acquired"), retail's order (pkt218-224). What does not fit goes back to its slot and the
//    player is told "Your inventory is full."; a slot taken already, or a part of a stack, takes nothing (logged).
//  * The reward stage (sink.reward_given): the 240 Adds into the slots it maps, no toast (pkt320); the Adventuring XP at
//    once (grant_artisan_xp, as a story quest's); the node XP of the node the player stands in, without a callout (retail
//    showed none at the kill; INFERRED), while config/story-quests.json node_xp is on.
//  * The end (sink.reward_unclaimed): a Remove of each stack still shown, no toast; with reward_unclaimed "backpack" the
//    stacks go to the bags as a take does (what does not fit is lost, logged). Only stacks this connection was given are
//    touched: a new client on the same key holds none of them.
//  * Claimed (config/world-events.json reward_chest_claimed "hide", the default; this server's rule, retail's capture
//    shows the chest standing after a claim): once a take leaves a viewer nothing of what a run gave them, the run's
//    chest closes on their connection at once (the channel's close destroys the actor, and its F with it) and the
//    tick opens it there no more; the take settles in the runtime (EventRuntime::settle_take), which notes their
//    character in each run it took from and names the runs whose chest goes, and the character decides, not the
//    connection: a relog keeps it gone, and another character who logs in on the same IP:port (and finds the last
//    one's store, emptied) still sees it. Everyone else keeps their view. The run's end closes only the views still
//    open.
//  * Not kept: the stores are the runtime's, in memory, keyed by the connection: a disconnect or relog leaves them
//    behind (the run's end drops them), and a restart loses them. No table, no migration.

struct DynamicEventChest {
    std::string actor_id, block_key, class_name;
    uint64_t run = 0;
    aoc::net::EventChestPlacement placement;
    uint32_t uses = 0;  // presses that opened it: the IC's status word counts them
    /// Harbinger H8a: a Blood Hoard chest (EventStand::blood_hoard): not a reward chest, so reward_chest_claimed never
    /// keeps it from a viewer, and no press opens it yet (the runtime refuses: H8b).
    bool blood_hoard = false;
};
std::map<std::string, DynamicEventChest> dynamic_event_chests_;
std::map<uint64_t, std::string> dynamic_event_chest_by_ic_;  // the IC's ObjectId -> the book's actor id
uint64_t dynamic_event_chest_blocks_ = 0;

static std::string dynamic_event_chest_at(const DynamicEventChest& chest);
bool dynamic_event_stand_chest(const aoc::dynamic_events::EventStand& stand);
void close_dynamic_event_chest_view(ClientState& cs, const std::string& client_key, const DynamicEventChest& chest,
                                    const char* why, bool gone = false);
bool dynamic_event_chest_hidden(const std::string& client_key, const std::optional<std::string>& character_id,
                                const DynamicEventChest& chest) const;
void let_go_of_claimed_dynamic_event_chest(ClientState& cs, const std::string& client_key,
                                           const std::optional<std::string>& character_id, const DynamicEventChest& chest);
bool dynamic_event_retire_chest(const std::string& actor_id);
void tick_dynamic_event_chests(ClientState& cs, const std::string& client_key);
aoc::protocol::emit::FIntrepidNetworkGUID dynamic_event_reward_storage(const std::string& client_key);
std::optional<aoc::items::ItemInstance> dynamic_event_reward_item(const aoc::dynamic_events::EventRewardStack& stack);
std::optional<aoc::dynamic_events::EventRewardStack> dynamic_event_reward_held(const std::string& client_key,
                                                                               const ClientState::EventRewardSlot& slot);
bool export_dynamic_event_reward_storage(ClientState& cs, const std::string& client_key);
bool send_dynamic_event_reward_window(ClientState& cs, const std::string& client_key, size_t& shown);
static std::optional<aoc::dynamic_events::Vec3> dynamic_event_player_point(const ClientState& cs, double chest_z_cm);
bool handle_dynamic_event_chest_interact(ClientState& cs, const std::string& client_key,
                                         const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);
bool dynamic_event_reward_request(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                                  size_t pos, uint64_t payload_bits, bool single);
void dynamic_event_reward_given(const std::string& client_key, const aoc::dynamic_events::EventRun& run,
                                const aoc::dynamic_events::EventPlayerReward& reward, size_t first_slot);
void dynamic_event_reward_unclaimed(const std::string& client_key, const aoc::dynamic_events::EventRun& run,
                                    const std::vector<aoc::dynamic_events::EventRewardStack>& stacks, bool to_backpack);
