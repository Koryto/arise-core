#pragma once
// ============================================================================
//  features/freeholds/net/freehold_planting.h
//
//  Using a Rooting Ball, putting its plant in the ground, and the plant's life up to its harvest (docs/freeholds.md, "Planting", Decisions 1 to 9).
//  The 37 balls are the FreeholdPlantCatalog's, and what a use does depends on the ball:
//    * every record (Decision 1; for 20 the own ghost goes green, for the other 16 it goes red): the pawn's 167 ServerItemUsed (the hook is note_item_use's) is answered with the controller's 286
//      ClientSpawnDeployableActor in its item form, KIND 1 -- the deployable record the 735 will name (FreeholdPlantable::preview_record_id), the player's own pose, the ball's instance --,
//      which shows the client's own placement ghost (docs/freeholds.md:800-804 and :844-849: a kind 0 showed nothing, a kind 1 drew the preview). The
//      player aims it; the controller's 735 ServerPlaceDeployable names the spot (it is read by the caravans' reader,
//      CaravanConversionCodec::read_place_deployable: the tree has two 735 readers and planting adds no third), and the server judges it.
//      The 16 whose own ghost is red: the 286 names the STAND-IN of its kind instead, FreeholdPlantable::preview_record_id (the Eastern hemlock for a tree, the Apple
//      for a crop: the own ghost of those goes red wherever it is aimed, and these two went green; the user's choice, 2026-10-29, not yet seen in a client). The 735 then names the
//      stand-in, and the plant planted at the spot it names is the ball's own (Preview::plant_record).
//    * Braidwood plants like every record: the archive gives it no growth path (docs/freeholds.md, Decision 2), and the user chose it plantable on 2026-10-30 (a declared deviation, DEVIATIONS in
//      design generator). Its choppable node is the world's Tree_Braidwood_Large (FreeholdPlantable::adult_actor_def_id), not its Freehold def.
//
//  THE RULES (Decisions 7 and 8) are FreeholdPlantRules::judge, asked of the plants this component holds in memory and of the sink's owner of the estate:
//  one estate holds the spot, the planter owns it, the placement cylinder around the pawn, the footprint clear of the house and of the well ("we should not
//  be able to plant trees inside of the house or on it", the user), fewer than 32 plants, the spacing. A placement ends the server's preview
//  whatever comes of it, a refusal's too ("Forget it on refusal", the user, 2026-10-20): it answers the 136 with the EDeployableStatus `status_of` names, and the
//  client destroys its ghost on every 136, whatever the status (ClientCleanUpClientDeployPreview protocol-ref, through its helper protocol-ref), so the player uses
//  the ball again to re-aim. The client shows the text it carries for that status (HandleDeployableErrorCallout protocol-ref; only 0 shows none) beside our
//  callout, the one line of text the server can show the player here, which every refusal is too; (docs/freeholds.md, "Planting",
//  "The status of the 136 on a refusal").
//
//  THE PLANTING (IFreeholdPlantingSink::plant) is ONE transaction in the relay: the inventory save that takes one Rooting Ball out of the stack and, as its
//  companion (PostgresInventoryRepository::with_companion), FreeholdPlantStore::insert_checked, which locks the estate's owner row and judges the spot once
//  more of the rows (another process may have planted since). The plant's id is made HERE, before the transaction (the sink's random_instance_id), so that a
//  transaction whose outcome nobody can tell is healed by reading the row by that id (IFreeholdPlantRepository::exists). The relay CLASSIFIES the end: it catches
//  FreeholdPlantRefused FIRST -- CharacterPersistence::nothing_committed (character_persistence.cpp:31) knows no SQLSTATE of it and would call it a
//  connection that died -- and answers Refused with its refusal(); then nothing_committed, Failed; any other end is Unknown (the connection died around the
//  COMMIT), which it answers once it has read the inventory's cache again (the warehouse's Commit::Unknown is the precedent, features/warehouse/net/warehouse_service.h).
//  The component DECIDES what Unknown was: it asks exists(id) -- a row that stands is a planting that happened (the ball left the stack in the same transaction) and
//  goes on as Done, one that is not there is Failed, and a database that cannot be asked is a refusal with the Failed status and an error line but not a "nothing changed":
//  the ball may be gone, and the plant, if it stands, comes back at the next start. Only after a planting that happened does the client hear of it
//  (the 136's Success, the 236 of the removal) and the plant's node stand.
//  THE RARITY is the ball's: ItemDefinitionCatalog::rarity of its quality (the instance's creation quality, else the definition's default), read at the
//  use, stored in the row and the only rarity the plant has. Nothing is ever derived from a session.
//
//  THE LIFE (`tick`, once a second of the synchronized clock). A plant's stage is a function of its row's planted_at alone (PlantGrowth), and its node shows it:
//  a growing node (GatherableActors::spawn_growing) below Adult, stepped by `grow` at each boundary; at Adult the choppable node (spawn_planted) takes its
//  place, with the stored rarity and the estate's owner as the one who may harvest it ("Full-grown only", the user, 2026-10-15; the new node stands before the
//  old one goes, so a spawn that fails leaves the plant as it was). A plant is HARVESTED when its harvest marked it in memory (`harvest_grant` once the loot's first save took the row with it, `harvest_done`
//  before its own delete is tried); both come before the gather ends (GatherableActors::finish grants the loot first and gathers the node after, src/net/gathering/gatherable_actors.cpp:237 and :266). A harvested plant
//  is gone: its row went in the transaction of the loot's first save (`harvest_grant`, whose save is the sink's `grant_removing`, so a crash cannot bring back a plant that has paid; a harvest that saved nothing to
//  the bags takes the row on its own in `harvest_done`, before a ground pile is written), the tick deletes it again if it is still there (a
//  delete that throws is tried again) and frees the slot ("Gone, slot freed"). Its node is not despawned with it: it falls first, for its lifespan (PlantGrowth::lifespan_after_harvest -- retail gives a gathered node that does
//  not respawn SetLifeSpan(max(MeshLifetimeDuration, 3 s)), docs/freeholds.md, "Planting", "A harvested node falls"), counted from the mark, and the first tick after that despawns it (`falling_`: the node is not the plant's any
//  more, so the slot, `id_of` and the rules never see it). The mark ends the plant even when its node is gone by then -- a game master's despawn of a node that is being gathered
//  is deferred and the gather's end erases the node instead of leaving it gathered (GatherableActors::despawn, src/net/gathering/gatherable_actors.cpp:503-512; after_gathered, :308-312),
//  and an unmarked plant would be stood again from its row. A choppable node that is gathered with NO mark is a harvest that paid nothing, which the node cannot tell from one that paid (`finish` gathers it whatever became
//  of the loot): the loot's save was refused (AR002, a 23505 at the COMMIT, a connection that died: the gathering loop's catch logs "no loot or XP" and never reaches `harvest_done`, game_server_gathering.inl:987-990) or
//  no reward was rolled and grant_gathering_reward returned before it granted anything (:632-641). "The loot is in the bags if and only if the plant is gone", so that plant is not harvested: `settle_unmarked_harvest` asks the
//  store ONCE whether its row stands (IFreeholdPlantRepository::exists) and, when it does, despawns the gathered node and stands the plant again from its row, choppable; when the row is gone the loot's save took it and its
//  COMMIT's answer was lost, so the plant is over as a harvested one (its node's lifespan counts from that tick); a store that cannot answer changes nothing and is asked again kRetrySeconds later. A node that is gone without a harvest, which a game master's despawn
//  does, is spawned again from the plant at its current stage. When an estate's owner is not the plant's any more its plants are despawned: their rows went
//  with the owner's (the foreign key's cascade, freehold_plant_store.h). A plant whose row is gone is despawned at the same owner check whoever the owner is: an estate that is
//  taken away and given back to the SAME character within kOwnerSeconds shows the tick no other owner, and the cascade has taken its plants' rows all the same, so the tick asks the
//  store (IFreeholdPlantRepository::existing, ONE query for every plant held that is not harvested) and a plant with no row goes the way one whose owner changed does -- held on, it
//  would grow and be harvested with nothing for a restart to bring back. A store that cannot be asked ends nothing: a doubt about a row is not the end of its plant.
//  THE RESTART (`restore`) is the fix of retail's bug, "this issue was in retail" (the user: a plant lost its rarity when its owner logged out while it grew).
//  Every stored plant returns at its CURRENT stage with its STORED rarity, whoever is connected: the rows carry both, and nothing about a plant is read from a
//  character's session. A plant whose estate's owner cannot be read yet waits without a node and `tick` stands it as soon as the owner is known.
//
//  NOT HERE: the relay -- `plant` and `grant_removing` are the transactions' raw halves (the character, the inventory save, the companion write); their decisions are HERE
//  (what an outcome nobody can tell was, and which harvest takes the row) --, the nodes, the hooks, the restore at start and the rows' half of the `!freehold grow` verb
//  (IFreeholdPlantRepository::age; `age` below is the memory's half) -- they are GameServer's (src/net/game_server/freehold_planting.inl and the hooks it names).
//
//  Like every component of this kind, the rule is here and every send, read and write of the server is IFreeholdPlantingSink's, which GameServer implements
//  with a thin relay. Every call holds the server's client lock; the component has none of its own.
// ============================================================================
#include "features/freeholds/data/freehold_estate_catalog.h"
#include "features/freeholds/data/freehold_plant_catalog.h"
#include "features/freeholds/data/freehold_plant_rules.h"
#include "features/freeholds/data/plant_growth.h"
#include "items/inventory.h"
#include "net/connection/client_state.h"
#include "protocol/emit/bunch_writer.h"
#include "storage/freehold_plant_repository.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::items {
class ItemDefinitionCatalog;
}

namespace aoc::protocol::emit {
struct DeployStateChange;   // features/caravans/wire/caravan_conversion_codec.h: what the 735 reads to
}

namespace aoc::freeholds {

class IFreeholdPlantingSink {
public:
    virtual ~IFreeholdPlantingSink() = default;

    // ---- the data: loaded on first use and kept for the process' life, as IFreeholdSink::estates is; an empty catalog knows nothing ----

    virtual const FreeholdEstateCatalog& estates() = 0;
    virtual const FreeholdPlantCatalog& plantables() = 0;
    /// The item definitions: a Rooting Ball's rarity is ItemDefinitionCatalog::rarity of its quality.
    virtual const aoc::items::ItemDefinitionCatalog& items() = 0;
    /// The gathering records, which PlantGrowth::timeline_of reads the states and their durations from.
    virtual const aoc::world::GatheringCatalog& gathering() = 0;

    // ---- the character and the world ----

    /// The character a connection plays, as a planting needs it: its id (player.characters.id, which FreeholdOwnership::character and the plant's harvest owner
    /// are) and its name (for the log). Nothing when the connection plays none.
    struct Planter {
        std::string id;
        std::string name;
    };
    virtual std::optional<Planter> planter(const std::string& client_key) = 0;
    /// The character id that owns the estate `estate` (a FFreeholdEstateRecord id); the empty string when nobody does; nothing when the owners cannot be read. The owners
    /// are loaded on first use: unlike FreeholdService::owned, which answers from the cache alone and is false until it is filled, this must not report an owner as missing
    /// because nobody has asked the store yet -- the component despawns the plants of an estate whose owner is not theirs.
    virtual std::optional<std::string> estate_owner(int64_t estate) = 0;
    /// The synchronized clock (GameServer::synchronized_seconds): the one a plant's planted_at is stored on and PlantGrowth is asked in.
    virtual double synchronized_seconds() = 0;
    /// A fresh id of 32 lowercase hex digits (GameServer::random_item_instance_id): the new plant's id.
    virtual std::string random_instance_id() = 0;

    // ---- the sends ----

    /// One reliable RPC on the controller's channel (GameServer::send_controller_rpc): the 286 and the 136.
    virtual bool controller_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// A line of text over the middle of the player's screen (IFreeholdSink::callout, GameServer::send_trade_callout). False when it could not be sent.
    virtual bool callout(const std::string& client_key, const std::string& text) = 0;
    /// The 236 that tells the client the backpack changed from `before` to `after`, with no toast (GameServer::send_storage_change): the Remove of the ball. False
    /// when it could not be described or sent -- the containers then go out again with the next heartbeat.
    virtual bool item_removed(const std::string& client_key, const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after) = 0;

    // ---- the planting ----

    /// What the planting's transaction did.
    struct Planted {
        enum class Result {
            Done,      // one ball left the stack and the row stands: `before` and `after` are the backpack as it was and as it is
            Refused,   // insert_checked's locked re-check refused (FreeholdPlantRefused): `refusal` says why; nothing changed
            Failed,    // nothing was committed (a stale inventory, the database's refusal, an id taken, a failure that left no doubt); nothing changed
            Unknown,   // the commit's outcome could not be told (the connection died around the COMMIT: CharacterPersistence::nothing_committed is false). The relay has read the inventory's
                       // cache again (resync): `after` is the inventory as read back (or the removal's own snapshot when it returned) and `before` is the backpack as it was. The component
                       // tells by the plant's row (IFreeholdPlantRepository::exists): one that stands is a Done, one that is not there a Failed
        };
        Result result = Result::Failed;
        PlantRefusal refusal = PlantRefusal::None;
        aoc::items::InventorySnapshot before, after;
    };
    /// One Rooting Ball of the stack `item_instance_id` leaves the connection's backpack and `row` is planted for `planter_id`, in ONE transaction (see above). After the
    /// commit, and only then, the character's backpack in memory follows the removal; after an Unknown end it follows the inventory as read back, whichever way the transaction went.
    virtual Planted plant(const std::string& client_key, const std::string& item_instance_id, const aoc::storage::FreeholdPlant& row, const std::string& planter_id) = 0;

    // ---- the harvest ----

    /// ONE inventory save of the character that takes the harvested plant's row out with it: the relay runs `grant` -- a save of the character's inventory, the loot of a harvest -- with, as the
    /// save's companion (PostgresInventoryRepository::with_companion), FreeholdPlantStore::remove_in on the row `plant_id`, in the save's transaction, so the loot is stored if and only if the row
    /// is gone. `removed` is called once that delete ran (inside the transaction: a commit that then fails has called it too). Throws what `grant` throws, the save's error, and -- when `grant`
    /// saved nothing, so that the companion never ran -- with_companion's DatabaseError "saved nothing", which comes after `grant` returned and before `removed` was called.
    virtual void grant_removing(const std::string& plant_id, const std::function<void()>& grant, const std::function<void()>& removed) = 0;

    // ---- the plants' nodes: GatherableActors, wrapped so that the component needs none of the server ----

    /// What a node spawn answered (GatherableActors::SpawnOutcome).
    struct Node {
        bool ok = false;
        uint64_t actor = 0;
        std::string error;   // set when !ok
    };
    /// GatherableActors::spawn_growing with Planting{harvest_owner, yaw_deg}: the native plant at `foliage_state`, below Adult.
    virtual Node spawn_growing(uint64_t def_id, uint8_t rarity, double x_cm, double y_cm, double z_cm, const std::string& harvest_owner, double yaw_deg,
                               uint32_t foliage_state) = 0;
    /// GatherableActors::spawn_planted with Planting{harvest_owner, yaw_deg}: the choppable node of a full-grown plant.
    virtual Node spawn_planted(uint64_t def_id, uint8_t rarity, double x_cm, double y_cm, double z_cm, const std::string& harvest_owner, double yaw_deg) = 0;
    /// GatherableActors::grow: a growing node to `foliage_state`, below Adult. False, with `refusal` set, when it was not done.
    virtual bool grow(uint64_t actor, uint32_t foliage_state, std::string& refusal) = 0;
    /// GatherableActors::despawn: the node is closed on every connection and removed (deferred while it is busy, which the node's own tick completes).
    virtual void despawn(uint64_t actor) = 0;
    /// What GatherableActors::node says of a node: nothing when there is none (never spawned, or despawned).
    struct NodeState {
        bool gathered = false;   // a planted node stays gathered after its gather, whatever became of the loot, until it is despawned
    };
    virtual std::optional<NodeState> node(uint64_t actor) = 0;
};

class FreeholdPlanting {
public:
    /// EFoliageState Adult, where a plant is chopped and its growing node is swapped for a choppable one: GatherableActors::kAdultFoliageState (pinned by a static_assert in
    /// the .cpp).
    static constexpr uint32_t kAdultState = 2;

    /// EDeployableStatus (client type layout): what the 136 says for a refusal. FailedToDeploy 5 and NotInBoundRadius 15
    /// are DeployableCodec's (src/protocol/emit/boats/deployable_codec.h:52-53). The client's own refusals of the same checks are 10, 9 and 12
    /// (docs/freeholds.md, "What the client checks").
    static constexpr uint8_t kNotFreeholdEstateOwner = 9;       // NotFreeholdEstateOwnerError
    static constexpr uint8_t kNotInFreeholdEstateBounds = 10;   // NotInFreeholdEstateBoundsError
    static constexpr uint8_t kAtFreeholdPlaceableLimit = 12;    // AtFreeholdPlaceableLimitError
    static constexpr uint8_t kBlockedByFootprint = 16;          // BlockedByFootprint
    static constexpr uint8_t kBlockedByNoOverlapBound = 18;     // BlockedByNoOverlapBound

    /// How often `tick` looks at the plants, in seconds of the synchronized clock.
    static constexpr double kTickSeconds = 1.0;
    /// How often it asks again who owns the estates its plants stand on, and which of its plants still have a row.
    static constexpr double kOwnerSeconds = 5.0;
    /// How long a step that failed (a node that would not stand, a delete that threw, a grow that was refused, an owner that could not be read) waits to be tried again.
    static constexpr double kRetrySeconds = 5.0;

    /// `store` is what a harvest deletes the plant's row through (`harvest_done`, the tick), what a planting whose outcome nobody could tell is read back by and what the tick asks which
    /// rows still stand (`existing`); both outlive the component.
    FreeholdPlanting(aoc::storage::IFreeholdPlantRepository& store, IFreeholdPlantingSink& sink) : store_(store), sink_(sink) {}

    /// The pawn's 167 ServerItemUsed of `used`, an item of the connection's backpack (note_item_use's hook). False when the item is no Rooting Ball: the caller goes on with
    /// its chain. True when it is one -- whatever came of it: the ghost shown, the plant put in the ground, or a refusal that is a callout and a line in the log.
    bool use(ClientState& cs, const std::string& client_key, const aoc::items::ItemInstance& used);

    /// The controller's 735 of the connection `client_key`, `placement` as the caravans' reader read it to its last bit: a 735 that does not read names no record and is never asked here (the
    /// caller, caravans.inl `handle_deployable_placement`, asks only for a placement that read and whose record the plant catalog names). True when the connection has a preview pending -- the 735
    /// is then this component's whatever came of it: planted, or refused with a line in the log, the 136 and a callout -- and false leaves it to whoever else owns a 735. The preview is
    /// forgotten before any of that: every end of the 735 answers a 136, and the client's clean-up of a 136 destroys its ghost whatever the status (protocol-ref, through protocol-ref; "Forget it
    /// on refusal", the user, 2026-10-20), so a refused spot is re-aimed with the ball used again, and a second 735 of the same ghost finds none pending.
    bool placed(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::DeployStateChange& placement);

    /// The pawn's 151 ServerCancelDeployFromItem as a cancel: the 136's Success and the preview forgotten. True when the connection had a preview pending.
    bool cancel(ClientState& cs, const std::string& client_key);

    /// The pawn's 151 as the dispatch hands it, its parameter bits from the bit `pos` up to the absolute bit `end`. It is a CANCEL only when the parameter read and needed every
    /// bit of the payload (DeployableCodec::read_cancel_exact); anything else leaves the preview standing.
    void cancel_from_wire(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t end, size_t pos);

    /// The connection is gone (or starts again): its pending preview is forgotten. The plants stand: they are the estates'.
    void forget(const std::string& client_key);

    /// Whether the connection has a preview pending. The dispatch asks it for the pawn's 151 and the controller's 735.
    bool has_preview(const std::string& client_key) const { return previews_.count(client_key) != 0; }

    /// A restart: every plant of `rows` that this component does not hold yet is put back at its CURRENT stage at `now` (the synchronized clock) with its STORED rarity -- a
    /// growing node below Adult, a choppable one from Adult on --, whoever is connected. A row of a record the plant catalog does not know, or whose
    /// growth cannot be timed is left out and logged; a plant whose estate's owner cannot be read waits without a node and `tick` stands it. A plant already held is left alone.
    /// Says how many plants are held afterwards of the rows given.
    size_t restore(const std::vector<aoc::storage::FreeholdPlant>& rows, double now);

    /// Every call of the combat loop; the work runs once a second of the synchronized clock: the owners of the plants' estates are asked every kOwnerSeconds and a plant of an
    /// estate that is not its owner's any more is despawned, and so is a plant whose row is gone from the store (asked at the same time, once for every plant held that is not
    /// harvested; a store that cannot be asked ends none); a plant whose node is gone, or never stood, is stood again; a growing plant is stepped at its next boundary and swapped
    /// at Adult; a harvested plant's row is deleted, and its node is despawned once its lifespan is over (`falling_`, looked at first, whether or not a plant is held).
    void tick();

    /// Makes the plants of `estate` `seconds` older, in memory (their planted_at moves back): the next tick shows the stage they have come to. Says how many. The row's half is the
    /// caller's -- the verb `!freehold grow <seconds>` (docs/freeholds.md, Decision 9) writes the stored planted_at too, or a restart undoes it.
    size_t age(int64_t estate, double seconds);

    /// The grant of a harvest with the plant's row taken out in the SAME transaction (docs/freeholds.md, Decision 4): the loot is in the bags if and only if the plant is gone, so a crash between
    /// the two can never leave a plant that pays twice (the tick deletes the row up to a second after the loot was saved, and a restart in that second would bring the full-grown plant back,
    /// harvestable again: the crash window of the harvest). `grant` is one inventory save of the harvest (game_server_gathering.inl `grant_gathering_reward`: one `EquipmentService::grant_up_to`);
    /// `plant_id` is `id_of`'s for the gathered node, or empty for every other harvest, whose `grant` then runs alone, exactly as before. The row's delete is the companion of the FIRST save the
    /// harvest makes (the sink's `grant_removing`), so it rides the first call that saves anything: `plant_id` is emptied once it did and the later calls pass through. A call whose save wrote
    /// nothing (a backpack with no room for it) leaves the companion unused, which the sink reports after `grant` returned and before the delete ran: that is not a failure of the grant and the
    /// row is `harvest_done`'s and the tick's, as it was -- the harvest paid nothing, so nothing can be paid twice. Any other exception -- the grant's own, the delete's, the save's -- passes
    /// through unchanged. Once the row went with the loot the plant is marked harvested in memory, which is what makes the tick end it -- a gathered node nothing marked is a harvest that paid nothing
    /// (`settle_unmarked_harvest`) --, even if its node has been erased by then (a deferred despawn's end).
    void harvest_grant(std::string& plant_id, const std::function<void()>& grant);
    /// The rest of the harvest's crash window, called after the harvest's grants and BEFORE a ground pile is written: a harvest that saved nothing to the bags (no room for any of it, its loot
    /// going to a pile whose row is written next) took no row out with a save, so it goes now, on its own -- a crash between the two loses the pile, which is a loss and never a plant that pays
    /// twice. `plant_id` as `harvest_grant` left it: empty when there is nothing to do (the row went with the loot, or the harvest is no plant's). A delete that throws is a warning and nothing
    /// else: the tick repeats it (`finish_harvest`). The plant is marked harvested in memory BEFORE the delete is tried, so that a delete that throws still leaves it to `finish_harvest` even if
    /// its node has been erased by then (a deferred despawn's end), and so that the tick never takes its gathered node for a harvest that paid nothing (`settle_unmarked_harvest`).
    void harvest_done(const std::string& plant_id);

    /// The EDeployableStatus a refusal answers the 136 with, and the line the player is shown for it.
    static uint8_t status_of(PlantRefusal why);
    static std::string text_of(PlantRefusal why);

    /// How many plants are held (in the ground, whether or not their nodes stand). (The tests' view: no production code calls it.)
    size_t standing() const { return plants_.size(); }
    /// The node of the plant `id`; 0 when it has none (waiting, or not held). (The tests' view.)
    uint64_t actor_of(const std::string& id) const;
    /// The id of the plant whose node is `actor`; empty when no plant holds that node (and for 0). A PRODUCTION lookup, unlike `actor_of`'s: the harvest's grant asks it which row to
    /// take out in the loot's own transaction (`harvest_grant`, which game_server_gathering.inl reaches through GameServer::freehold_harvest_grant).
    std::string id_of(uint64_t actor) const;

private:
    /// A connection's pending ghost.
    struct Preview {
        uint64_t record = 0;         // the deployable the 286 named: what the 735 must name (the plant's own, or its kind's stand-in)
        uint64_t plant_record = 0;   // the plant's own deployable (FreeholdPlantable::record_id): the kind the 735 plants, whatever record was shown
        std::string item_instance;   // the stack it was shown for: what the transaction takes a ball from
        uint8_t rarity = 0;          // the ball's, read at the use
    };
    /// A plant in the ground.
    struct Plant {
        aoc::storage::FreeholdPlant row;            // what is stored; planted_at moves back only by `age`
        PlantKind kind = PlantKind::Tree;
        uint64_t actor_def = 0;                     // the GatherableActorDef its growing nodes are spawned from
        uint64_t adult_actor_def = 0;               // the GatherableActorDef its choppable node is spawned from (FreeholdPlantable::choppable_actor_def_id): actor_def unless the record names another
        GrowthTimeline timeline;
        std::string owner;                          // the estate's owner: who may harvest; empty while not known
        uint64_t actor = 0;                         // the node that stands for it; 0 while there is none
        int shown = -1;                             // the state its node shows; -1 with no node. From kAdultState on it is the choppable node
        double next_change = 0;                     // synchronized seconds: when its growth is looked at next
        double retry_at = 0;                        // synchronized seconds: a failed step waits for it
        bool harvested = false;                     // its harvest marked it (mark_harvested), or the store said the row of a gathered node nothing marked is gone: the row is to go
        double harvested_at = 0;                    // synchronized seconds: the FIRST mark, or the tick that found the row of a gathered node gone; its node's lifespan counts from it
        double lifespan = 0;                        // seconds its node lasts once harvested: PlantGrowth::lifespan_after_harvest of the kind, set when the plant is held
        bool said_waiting = false;                  // the log has said it waits for its owner
        bool said_failed = false;                   // the log has said its node cannot stand; the retries are told at debug level
    };
    /// The node of a plant that is over (harvested, its row deleted): it falls on, gathered, until `due` and is then despawned. Nothing holds it but the list.
    struct Falling {
        uint64_t actor = 0;
        double due = 0;   // synchronized seconds: the harvest's mark plus the plant's lifespan, or the second the plant ended if that was later
    };
    using Owners = std::map<int64_t, std::optional<std::string>>;   // asked once per estate per pass

    /// The owner of `estate`, asked of the sink once per pass.
    const std::optional<std::string>& owner_of(int64_t estate, Owners& asked);
    /// The ids of the plants held whose rows are gone from the store (the owner row's cascade took them), asked in ONE query for every plant that is not harvested: a harvested
    /// plant's row is going or gone, and `finish_harvest` ends it. Empty when there is nothing to ask about and when the store cannot be asked (a warning says so): a doubt is never a missing row.
    std::set<std::string> plants_without_rows();
    /// Every plant held, as the rules take it.
    std::vector<PlantStanding> standing_plants() const;
    /// The ball's rarity: its quality's tier. Nothing when the definition is not known.
    std::optional<uint8_t> rarity_of(const aoc::items::ItemInstance& used);

    /// The judged spot of a plant: the rules, the transaction, and when the planting happened -- Done, or Unknown with the plant's row standing -- the plant held, its node stood and
    /// the client told. True when planted; false is a refusal told in the 136 and a callout, with nothing changed unless an Unknown's row could not be asked for:
    /// then the ball may be gone, and the plant, if it stands, comes back at the next start.
    bool plant_at(ClientState& cs, const std::string& client_key, const IFreeholdPlantingSink::Planter& planter, const FreeholdPlantable& kind, uint8_t rarity,
                  const std::string& item_instance, const std::array<double, 3>& at, double yaw_deg);

    /// The 136 with `status`, to the connection; logged when it could not be sent.
    void answer(const std::string& client_key, const std::string& who, uint8_t status);
    /// A refusal of a use that shows nothing: the log line and the callout.
    void decline(const std::string& client_key, const std::string& who, const std::string& why, const std::string& text);
    /// A refusal of a placement: the log line, the 136, and the callout. It does not touch the preview: `placed` forgot it before the first refusal.
    void refuse(const std::string& client_key, const std::string& who, uint8_t status, const std::string& why, const std::string& text);

    /// Stands the plant's node at its current stage; the owner is asked first when it is not known. True when a node stands.
    bool stand(Plant& plant, double now, Owners& asked);
    /// One plant's turn in `tick`. False when the plant is over (harvested and its row gone) and is to be forgotten. A plant is harvested only when its harvest marked it (`harvested`): a choppable node that is gathered
    /// with no mark is a harvest that paid nothing, `settle_unmarked_harvest`'s.
    bool step(Plant& plant, double now, Owners& asked);
    /// A choppable node that is gathered while no harvest marked its plant (`step` has read `harvested` first): a harvest that paid nothing -- the loot's save was refused, or grant_gathering_reward returned before it
    /// granted anything --, which the node cannot tell from one that paid, or a loot whose save landed and whose answer was lost. It asks nothing while `retry_at` has not come. Then it asks the store ONCE (`exists`): a row
    /// that stands is a harvest that paid nothing, so the gathered node is despawned and the plant is stood again from its row, choppable; a row that is gone is the loot's save, so the plant is marked harvested and
    /// `finish_harvest` ends it; a store that throws changes nothing and `retry_at` makes the next question wait kRetrySeconds. True when the plant is kept, as `step`'s; false when it is over.
    bool settle_unmarked_harvest(Plant& plant, double now, Owners& asked);
    /// A growing plant to the stage it has come to: `grow`, or the swap at Adult.
    void advance(Plant& plant, double now);
    /// A harvested plant's row deleted and its slot freed; its node is handed to `falling_`, to be despawned when its lifespan is over. True when the plant is over.
    bool finish_harvest(Plant& plant, double now);
    /// The plant `plant_id` is harvested, whatever its node says when the tick looks (`harvest_grant`, `harvest_done`). It finds the plant and never makes one: an id no plant holds is nothing.
    void mark_harvested(const std::string& plant_id);
    /// When the plant's stage changes next, or infinity.
    static double next_change_of(const Plant& plant, double now);

    aoc::storage::IFreeholdPlantRepository& store_;
    IFreeholdPlantingSink& sink_;
    std::map<std::string, Preview> previews_;   // by client key
    std::map<std::string, Plant> plants_;       // by plant id
    std::vector<Falling> falling_;              // the nodes of the plants that ended, falling until they are due; in memory only: a restart has no node left to despawn
    double next_tick_ = 0;
    double next_owner_check_ = 0;
};

}  // namespace aoc::freeholds
