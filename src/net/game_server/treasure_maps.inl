// Treasure maps (#356, docs/treasure-maps.md): the server side of a Restored Treasure Map.
//
// * Use (ServerItemUsed of an *OfferQuest map, note_item_use): the map's hunt is offered in a QuestAccept sub-dialogue
//   whose ItemSource is the map itself -- the retail offer, bit for bit (features/quests/treasure_offer.h,
//   captured_dialogue_item_source_treasuremap_pkt63). Nothing is taken.
// * Accept: the hunt starts bound to that exact map instance and its rarity, a TreasureHunt.Common socket of the map's
//   biome is chosen with the marker's skewed centre (world/treasure_maps.h), and the bound quest is written in one
//   transaction (features/quests/treasure_map_persistence.h). The QuestConsumerComponent then carries the search
//   marker (send_story_items -> story_marker_wire, retail pkt245 field 3).
// * Dig (the Excavation Kit's cast, use_item_cast): a kit of the map's rarity within the rarity's MinItemUseDistance of
//   the socket rolls the hunt's reward table into one loot pile at the socket, takes one kit and the map and completes
//   the quest -- all in one transaction, published only once it is committed. A kit of another rarity or a dig too far
//   away is refused and takes nothing. No capture shows the dig, the pile or the reward: that wire is the server's
//   existing loot pile (INFERRED, docs/treasure-maps.md).
// * Abandon: the map goes with the quest (pkt129 -> pkt152 236 Remove, docs/starter-quests.md:1347), atomically. A map that has
//   already left the bags (deleted from the Quest Items tab) is nothing to take: the hunt still ends, but only when the store proves,
//   in the abandon's own transaction, that the map's item instance is registered nowhere (item.instances). One stored in a warehouse, in
//   mail or on a listing is refused ("bring the map back"): taken back and read again it would draw a new socket, for free.
// The Dunir map (TabletopMountains has no socket) is offered nothing: its use says so and takes nothing.

struct TreasureOffer {
    uint64_t quest = 0, record = 0;
    std::string map_id;   // the map's ItemInstance id, the offer's source
};
std::map<std::string, TreasureOffer> treasure_offers_;   // by client key; one open offer per client

struct TreasureSink final : aoc::world::ITreasureMapSink {
    GameServer& server;
    std::string owner, client_key;
    aoc::items::InventorySnapshot before;
    std::optional<aoc::features::quests::TreasurePersistenceResult> last;
    TreasureSink(GameServer& s, std::string character) : server(s), owner(std::move(character)) {}
    // The pile lies on the ground under the socket, not at the socket's own z (docs/open-defects.md, "A dug-up treasure pile
    // floats in the air"): the floor a spawn point settles onto (features/quests/treasure_map_persistence.h, pile_ground_z).
    // The same ground gives a reconcile the z its commit wrote. No hunt on the plan: the store refuses it before it reads the z.
    double pile_z_of(const aoc::world::TreasureDigPlan& plan) {
        if (!plan.quest.treasure) return 0.0;
        return aoc::features::quests::treasure_persistence::pile_ground_z(server.world_ground(),
                                                                          plan.quest.treasure->socket_position_cm);
    }
    aoc::world::TreasureCommitResult commit(const aoc::world::TreasureDigPlan& plan) override {
        last = server.treasure_store().commit_dig(owner, plan, pile_z_of(plan));
        if (!last->diagnostic.empty()) spdlog::info("[Treasure] {}'s dig commit: {}", owner, last->diagnostic);
        return last->outcome;
    }
    aoc::world::TreasureCommitResult reconcile(const aoc::world::TreasureDigPlan& plan) override {
        last = server.treasure_store().reconcile_dig(owner, plan, pile_z_of(plan));
        if (!last->diagnostic.empty()) spdlog::info("[Treasure] {}'s dig reconcile: {}", owner, last->diagnostic);
        return last->outcome;
    }
    void publish(const aoc::world::TreasureDigPlan& plan, double now) override {
        (void)now;
        if (last) server.treasure_publish(client_key, *last, before, plan.quest, "digs up", plan.kit.instance);
    }
};
struct TreasureOwner {
    TreasureSink sink;
    std::unique_ptr<aoc::world::TreasureMaps> maps;
    // An accept or abandon whose store answer stayed unknown: it may have committed, so it is settled before this
    // owner's next treasure step rather than read as a refusal (#356 review).
    std::optional<std::pair<aoc::world::StoryQuestInstance, aoc::world::TreasureOwnedItem>> unsettled_accept;
    std::optional<aoc::world::TreasureAbandonPlan> unsettled_abandon;
    std::optional<aoc::items::InventorySnapshot> abandon_before;
    TreasureOwner(GameServer& s, const std::string& character) : sink(s, character) {}
};
std::map<std::string, std::unique_ptr<TreasureOwner>> treasure_owners_;   // by character id
std::unique_ptr<aoc::features::quests::TreasureMapPersistence> treasure_store_;
std::mt19937_64 treasure_dice_{aoc::util::random_seed64()};

aoc::features::quests::TreasureMapPersistence& treasure_store();

TreasureOwner& treasure_owner(const std::string& character, const std::string& client_key);

std::vector<aoc::world::TreasureOwnedItem> treasure_owned(const aoc::items::InventorySnapshot& snapshot);

/// The bags to diff a treasure commit against: `after` with only the map's and kit's slots as they were in `before`.
/// A commit settled late then sends just its own removals, not again what the player did meanwhile (#356 review).
static aoc::items::InventorySnapshot treasure_before(const aoc::items::InventorySnapshot& before,
                                                     const aoc::items::InventorySnapshot& after,
                                                     std::initializer_list<aoc::world::StoryGuid> consumed);

/// The scoped hunt `record` (a map) offers, with its TreasureMap objective's settings; nothing for another item.
struct TreasureHunt {
    const aoc::world::StoryQuest* quest = nullptr;
    uint64_t objective = 0;
    const aoc::world::StoryTreasureSettings* settings = nullptr;
};
std::optional<TreasureHunt> treasure_hunt_of(const aoc::items::ItemActivation& activation, uint64_t record);

/// ServerItemUsed of an *OfferQuest map: its hunt's QuestAccept, the map its source. True when the item was a map
/// (whatever happened); false leaves the use to the rest of note_item_use.
bool offer_treasure_map(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                        const aoc::items::ItemInstance& used, const aoc::items::ItemActivation& activation,
                        const std::string& name);

/// Whether answer_story_sub_dialogue's `pending` is a treasure offer's; if so, answers it.
bool answer_treasure_offer(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                           uint64_t quest_id, bool accept, const std::string& via);

/// Settles this owner's accept or abandon whose store answer was unknown. False when it still is: that one step
/// waits, the unknown is dropped, and the next login restores what the store holds.
bool settle_treasure(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                     TreasureOwner& owner);

/// What a committed treasure transaction changed, to memory and to the client: the inventory, the quest, the pile.
void treasure_publish(const std::string& client_key, const aoc::features::quests::TreasurePersistenceResult& r,
                      const aoc::items::InventorySnapshot& before, const aoc::world::StoryQuestInstance& planned,
                      const char* what, aoc::world::StoryGuid kit = {});

/// The Excavation Kit's cast, as use_item_cast begins: a dig for one of the character's hunts. True when the item was
/// a kit (whatever happened): the kit's cast does nothing else.
bool treasure_dig(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                  const aoc::items::ItemInstance& kit_item);

/// abandon_story_quest of a treasure hunt: the map goes with it, in the same transaction. True when `q` was a hunt.
bool abandon_treasure_hunt(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                           const aoc::world::StoryQuestInstance& found, const std::string& via);
