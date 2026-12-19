// Included inside GameServer (game_server.h), after mob_loot.inl.
//
// The characters of the two starting areas (docs/starter-quests.md): every
// quest giver, villager, guard and sentry retail places at the Riverlands
// spawn, Lionhold, Aven's End, Warhelm, the 2nd Sword, Samia's Hope and
// Briarmoor, and in the Anvils (world/starter_npc_catalog.h,
// design/starter-npcs.json).
//
// * Standing. The population places them: world.json's rows where it had
//   them, config/monsters/populations/starter-npcs.json's where it did not
//   (initialize_monster_population merges it after vendors.json). At load
//   each row the catalog knows by its spawn record and position is given
//   what retail sends for it (`stamp_starter_npc`): its own name, its look
//   (the NPC appearance record and its outfit), its facing, and -- when its
//   ICD opens a dialogue and design/dialogues.json has the root -- an
//   InteractableComponent with that ICD and its OpenDialogueV2 input, and
//   InteractInfo with its spawn record, asset and voice (Gatewatcher
//   Bronsen's open, fixtures/reference trace pkt207). An ICD input whose
//   PlayerInteractionDef moves the player (design/action-teleports.json:
//   the TOP Elevator Attendant's, which has no dialogue) is put on that
//   component too. A trader's or a vendor's row is left as its own code
//   stamps it.
// * Talking. F on one (a 78 on its InteractableComponent with the input
//   that opens the dialogue, ZoneID none or 0) from within its ICD's radius
//   and tolerance opens its dialogue root's greeting, walked for the player
//   (`dialogue_context_for`, world/dialogue_requirements.h): a choice whose
//   requirements pass is offered, an Automatic node takes the first that
//   does. Before the greeting, a story quest's talk objective or offer
//   opens instead, and a node's and a choice's quest actions are carried
//   out (story_quests.inl).
// * Moving. F on a teleporter input, from within the same reach, carries
//   out the teleport its PlayerInteractionDef completes with
//   (`use_starter_npc_teleporter`, action_teleports.inl): the TOP Elevator
//   Attendant takes the player up the second lift to Hammer Rest.

/// One starting-area character that talks or moves the player, by its
/// InteractableComponent's ObjectId, which a 78 names.
struct StarterNpcSite {
    std::string key;  // design/starter-npcs.json's
    aoc::protocol::emit::FIntrepidNetworkGUID actor, interactable;
    // A plot NPC's (stands "plot"): the node of the plot it stands on, which the catalog entry cannot say.
    uint64_t node = 0;
};
std::map<uint64_t, StarterNpcSite> starter_npc_sites_;
/// How many population rows the catalog stamped at load, and how many of its
/// entries stood nowhere (said once at load).
size_t starter_npcs_stamped_ = 0;
const aoc::world::StarterNpcCatalog& starter_npc_catalog();
const aoc::world::NpcAppearanceCatalog& npc_outfits();
std::string starter_npc_words(const aoc::world::StarterNpc& npc);
const aoc::world::StarterNpc* stamp_starter_npc(aoc::world::NpcPlacement& placement);
void stamp_starter_idle(aoc::world::NpcPlacement& placement);

/// Level a plot NPC stands at: the population's own for the starting areas' characters
/// (design generator ALIAS_LEVEL: world.json's Quest_NPC_Master rows). Retail's open of a
/// plot NPC carries no level (BaseCharacterInfo h13 is absent in captured_plot_npc_f26718, docs/plot-actors.md),
/// so any level is ours.
static constexpr int32_t kPlotNpcLevel = 20;

/// Where a dressed NPC stands (`dressed_npc_placement`).
struct NpcPose {
    double x = 0, y = 0, z = 0, yaw_deg = 0;
};
std::optional<aoc::world::NpcPlacement> dressed_npc_placement(const aoc::world::StarterNpc& npc, const std::string& class_path,
                                                              const NpcPose& pose, const std::string& id, bool opens);
std::optional<aoc::world::NpcPlacement> plot_npc_placement(const aoc::world::PlotActorSpawn& spawn);
aoc::world::StandingSpots population_npc_spots() const;
bool dialogue_greets_someone(uint64_t root);
aoc::world::DialogueContext dialogue_context_for(ClientState& cs, const std::string& client_key,
                                                 uint64_t target_node = 0);
const uint64_t* item_by_record_name(std::string_view record);
void log_starter_npcs_standing();
bool use_starter_npc_teleporter(ClientState& cs, const std::string& client_key, const StarterNpcSite& site,
                                const aoc::world::StarterNpc& npc, const aoc::world::StarterNpcIcd::Input& input,
                                bool zone_sent);
bool handle_starter_npc_interact(ClientState& cs, const std::string& client_key,
                                 const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);
static std::string starter_npc_silent_words(const std::string& name);
void add_starter_npc_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key,
                              const std::string&);
