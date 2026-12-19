#pragma once
// What a story quest's ActivateSpawns and DeactivateSpawns stand and take away (#46 round 4, step 9).
//
// An objective's OnStart / OnSuccess / OnFailure action list can name population sets: EObjectiveAction
// ActivateSpawns (13) and DeactivateSpawns (14), client type layout; each
// SpawnIDs entry is an FSpawnPopulationSet whose PopulationSet is the t234 record (structs.hpp:16096-16103). Retail's
// service that runs them is not in the dumps (protocol notes includes.txt:3836-3841 holds the names and no
// body), so what a set "stands" here is what this server places for it:
//
//   * a quest object of design/quest-objects.json whose `spawned_by` names the set -- the three altar horns of The
//     Final Call (CursedHornAsset, PlaceCursedHorn, CleansedHornInteract): placed at retail's map-none group points,
//     the Place Cursed Horn on the rock top above its own (make_quest_objects.py OBJECTS_MOVED_BY_US, deviation
//     approved 2026-10-18), they stand when the set is activated and are gone when it is deactivated, not at load;
//   * a creature of the same file's `creatures` whose `spawned_by` names the set -- the Cursed Helot Spirit, that
//     retail's data places in no group (design generator CREATURES_PLACED_BY_US, deviation
//     approved 2026-10-17), and the Last Moot's three Assassin Spirits, the entries of a set that retail's data
//     places at a content socket whose Location this server reads (CREATURE_SETS_AT_SOCKETS, deviation approved
//     2026-10-17). A set may hold one instance at several entries: a creature is a (spawn, index) pair.
//
// A set that names nothing this server places (the Conclave's cultists, the Collect horn set without a placement) is
// answered in the log and stands nothing. Nothing is invented for it.
//
// Whose set (#46 round 5, step 3). A set is the character's own when the objective whose action names it has
// bInstancedSpawns set, and shared when it does not. FSpawnPopulationSet carries no flag; it lives on the objective
// (FNarrativeObjectiveV2 +0x190, client type layout) and, as a second flag no
// reader combines with it, on the quest (FNarrativeQuestV2 +0x208, :29168). The census of the client's CacheDB (the
// research's instanced_spawns.out:3 and :6044): the quest flag is True on 3015 of 3026 quests and the objective flag on
// 10710 of 10762 objectives; of the 937 objectives that run an ActivateSpawns or DeactivateSpawns, 924 are instanced and 13
// are not (not_instanced.out:66-67). Both quests here set theirs, and so do The Final Call's 08, 09 and 10; its 07
// PlaceHorn and The Last Moot's 03 DefendTheMoot do not (not_instanced.out:62-63). Of the sets the quests here name, all
// but one are named by one kind of objective only (spawn_actions.out:1-10), so the split is clean: the Place Cursed Horn
// and the three Assassin Spirits are shared, the Cursed Horn of the Great Herd, the Cleansed Horn and the Cursed Helot
// Spirit are the character's own.
//
// The one set both kinds name is the Glyphs' ambush, PS_RVR_CSQ_0071_Ambush: 05 AmbushSite's success is instanced, 06
// SurviveAmbush's start is not (not_instanced.out:61). Retail's data stands the set both ways (eight cultists a character).
// OUR rule where the two flags meet (the user, 2026-10-23, #46 round 5): a set that any per-character spawn action
// names stands per character for every action that names it, so the character has their own four cultists, nobody else can
// kill them, and the kills 06 asks always have targets. The loader stamps it (StoryQuestCatalog::stamp_own_spawn_sets on
// `StoryAction::instanced`), retail's flag on the objective is kept as it is, and no other set changes owner.
//
// OUR reading of the flag: who sees, uses and kills what the set stands. No reader of it is in the sources (retail's spawn
// service is not in the dumps; FNCSSpawnReference and FNCSPopulationContextWrapper carry a bIsInstanced, structs.hpp:18558-
// 18568 and :18020-18032, and are not replicated), so how retail scopes an instanced spawn -- by opening the actor to its
// owner's connection only, inferred -- is unproven; it would take a two-client protocol observations. The party is not modelled
// (Locality Local, MaxParticipants 0 on both quests, research instanced_spawns.out:27500, :27518). The +0x190 / +0x191
// order of the objective's two bools (bInstancedSpawns, bCleanupActionsOnComplete) is the SDK's, inferred.
//
// A set has an owner: `owner` empty is the shared set, a character id the character's own, kept apart. The same set
// activated for two characters is two active sets, a creature one actor each, and one character's DeactivateSpawns takes
// nothing from the other. The sink is told the owner of every stand and removal (empty: shared), and GameServer's relay
// honours it (quest_spawns.inl; docs/starter-quests.md 9.4 "Quest spawns"): an object stands for the viewers whose set it is
// (`stands_for`) and is used by them one at a time, a creature is one actor for each owner (world/quest_spawn_actors.h)
// that its owner's connection alone opens, that notices and hates its owner alone, that only its owner's area casts reach and
// whose kill counts for its owner alone. The ICDs' requirements (Objective(...).Active) still decide who may use a horn: they
// are the viewer's.
//
// Removal. A set leaves when a DeactivateSpawns names it, when its owner leaves the world (`drop_owner`, called at logout:
// a character's own sets are not stored and come back at the next login by the restore below), or with the server: the
// active sets are not stored. That is the smallest rule that follows the data; a retail rule for abandon, logout or restart
// is not in the four sources (docs/starter-quests.md "Quest spawns"). The shared sets are nobody's to drop.
//
// Restore (our own rule: retail's server keeps its state, and nothing in the four sources cites a restore). What a
// restart took is given back to the character whose quest needs it. When a character's story book is read (login),
// `story_spawns_restored` replays the spawn actions its running quests have run, and GameServer hands the sets they
// leave on to `activate`, each with its owner: the sets of an instanced objective are the character's own, the others
// shared. The OBJECTS of a set follow that replay: a character at The Final Call 07, 08 or 10 finds the horn that step
// uses, and one at 09 the Cleansed Horn, again. The CREATURES of a set stand again only for a character
// whose book has a running Kill objective that would count their kill (`StoryQuestBook::counts_kill`, the test
// `kill` makes for credit_story_kill, so a tag target the generator resolved counts too): The Final Call's Helot for
// a character at 09, and The Last Moot's three Assassin Spirits for one whose 03 is running. For a character past the
// kill (The Final Call 10 to 12, The Last Moot 04 to 09b) the spirit was killed live, no objective counts a new one
// and it would only be a hostile body in the field every login, so none stands; the set itself still comes back on,
// for its objects and for a later ActivateSpawns of it. The replay only turns sets on, never one off: another
// character's step may need what this one's turned off. It is also the recovery for what is still shared (the Place
// Cursed Horn and the Assassin Spirits): an `activate` of a SHARED set that is active already still stands every member
// that does not stand (a member that stands is not stood twice). A character's OWN set does not: it stands each member
// once while it is on (#46 round 7, the user's call, our rule, no retail evidence either way). The Glyphs' sigil
// (05's success) asks for the ambush set after Monroe's hand-over (06's start) did, and the cultists killed in between
// would otherwise stand again. The memory (`stood_`) is cleared by a DeactivateSpawns (logout goes through it) and by
// `forget_stood`, which an abandoned quest calls for the sets its actions name, so a retaken quest stands its set anew.
//
// Nothing here knows the server: `QuestSpawns` is driven by GameServer's apply_story_effects through the sink,
// and test_quest_spawns drives it with a recording one.
#include "world/quest_objects.h"
#include "world/story_quest_state.h"

#include <cstdint>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace aoc::world {

/// What the server does to stand and take away what a set holds. Stands are idempotent: a set activated twice (The
/// Final Call activates the Helot's at two steps) asks twice, and a creature that lives is not stood again. A
/// character's own set does not ask again for a creature it stood already (`QuestSpawns`), so the sink is not asked to
/// tell whether the stand worked: `stand_creature` stays void and the stand is recorded when asked.
///
/// Every call carries the `owner` of the set that asks: a character id when the set is that character's own (an
/// instanced objective's), empty when it is shared. An implementation that cannot tell characters apart stands the thing
/// for everyone.
class IQuestSpawnSink {
public:
    virtual ~IQuestSpawnSink() = default;
    /// The object now stands: it opens to every connection within the world objects' radius (for `owner` only, when set).
    virtual void stand_object(const QuestObjectPlacement& object, const std::string& owner) = 0;
    /// The object is gone: closed on every connection that has it open (`owner`'s only, when set).
    virtual void remove_object(const QuestObjectPlacement& object, const std::string& owner) = 0;
    /// The creature stands, unless one of its spawn lives already (for this `owner`).
    virtual void stand_creature(const QuestSpawnedCreature& creature, const std::string& owner) = 0;
    /// The creature is taken away, alive or a corpse (`owner`'s own, when set).
    virtual void remove_creature(const QuestSpawnedCreature& creature, const std::string& owner) = 0;
};

class QuestSpawns {
public:
    /// `catalog` must outlive this.
    QuestSpawns(const QuestObjectCatalog& catalog, IQuestSpawnSink& sink) : catalog_(catalog), sink_(sink) {}

    /// ActivateSpawns of `set`: everything the catalog places for it stands, its creatures only with `creatures` (a
    /// restored book's set whose creatures no running objective counts stands its objects alone: story_spawns_restored).
    /// `owner` is the character the set is the own of (StorySpawnRequest::owner), empty for a shared set. The text is for
    /// the log.
    std::string activate(uint64_t set, bool creatures = true, const std::string& owner = std::string());
    /// DeactivateSpawns of `set` for `owner`: everything the catalog places for it is taken away from that owner's set.
    std::string deactivate(uint64_t set, const std::string& owner = std::string());
    /// Whether an ActivateSpawns of `set` ran for `owner` (empty: the shared set) and no DeactivateSpawns since.
    bool active(uint64_t set, const std::string& owner = std::string()) const { return active_.count({owner, set}) > 0; }
    /// Whether `set` stands for `viewer`: the shared set is on, or the viewer's own is (`viewer` empty: a connection with no
    /// character sees the shared sets alone). Set 0 is no set (`apply`) and stands for nobody.
    bool stands_for(uint64_t set, const std::string& viewer) const {
        return active(set) || (!viewer.empty() && active(set, viewer));
    }
    /// Whether `object` stands for `viewer`: an object no set holds (`spawned_by` 0) stands from the start, for everyone; one a set
    /// holds stands for the viewers the set stands for.
    bool stands_for(const QuestObjectPlacement& object, const std::string& viewer) const {
        return object.spawned_by == 0 || stands_for(object.spawned_by, viewer);
    }
    /// The character `owner` has left the world: every set that is its own is taken away, one DeactivateSpawns each, through the
    /// sink with its name on it. The text, for the log; empty when it had none. The empty owner is the shared sets', which are
    /// nobody's to drop: nothing happens.
    std::string drop_owner(const std::string& owner);
    /// Forgets which creatures `owner`'s own `set` has stood, without deactivating it: its next ActivateSpawns stands them all
    /// anew. An abandoned quest calls it for the sets its actions name. Nothing happens for the shared set (empty owner).
    void forget_stood(const std::string& owner, uint64_t set);
    /// `forget_stood` for every set the actions of `quest` name, its own lists and its objectives' (`story_quest_spawn_sets`).
    void forget_stood(const std::string& owner, const StoryQuest& quest);

private:
    std::string apply(uint64_t set, const std::string& owner, bool activate, bool creatures);

    const QuestObjectCatalog& catalog_;
    IQuestSpawnSink& sink_;
    /// (owner, set): the owner is empty for a shared set, the character's id for an instanced one.
    std::set<std::pair<std::string, uint64_t>> active_;
    /// (owner, set, spawn, entry) of every creature a character's own set stood since it was turned on, for the stand-once rule.
    /// Only for a non-empty owner. A stand is recorded when it is asked: the sink cannot say whether it worked.
    std::set<std::tuple<std::string, uint64_t, uint64_t, uint32_t>> stood_;
};

/// The sets the actions of `quest` activate or deactivate: its own on_start, on_success and on_failure, and its objectives'.
std::vector<uint64_t> story_quest_spawn_sets(const StoryQuest& quest);

/// A set the replay of a restored book leaves on.
struct RestoredSpawn {
    StorySpawnRequest request;   // an ActivateSpawns, the `why` the quest's, for the log; `owner()` says whose
    /// Whether the set's creatures stand too: the book has a running Kill objective that would count the kill of one of
    /// them (`StoryQuestBook::counts_kill`). Its objects stand either way.
    bool creatures = false;
};

/// The sets a restored book's running quests have turned on, each as an ActivateSpawns for `QuestSpawns::activate` with
/// `creatures` for its second argument. Per running quest, the spawn actions its objectives ran, replayed in two
/// passes over the quest's objectives in catalog order, which is the order the live run leaves them in for The Final
/// Call (an objective's start runs inside the success of the one before it, ahead of that success's own spawn actions):
///   1. the on_start of every objective that has started;
///   2. then the on_success of every objective that succeeded, or the on_failure of one that failed.
/// The last action that names a set decides it; the sets left on are returned in the order they were first named, and
/// the sets a later step turned off are not (no DeactivateSpawns is returned: see "Restore" above). A set two running
/// quests leave on is returned once; a shared set and the same set as this character's own are two (the loader stamps every
/// action that names a set alike, so a catalog names no set both ways). `character` is the book's character: each request
/// carries it, and `owner()` is it for the sets of a per-character action (`StoryAction::instanced`). Only the actions of
/// objectives: no quest's own action list names a spawn set in
/// design/story-quests.json (test_quest_spawns), and the player's rule on an action (`condition`) is not asked, none of
/// the spawn actions carries one (same test). A quest that is not running yields nothing. `objects` says which
/// creatures a set holds (`QuestObjectCatalog::creatures`, by `spawned_by`); a creature's kill is asked of the book by its
/// `spawn`, the record a Kill objective's `kill.spawns` names.
std::vector<RestoredSpawn> story_spawns_restored(const StoryQuestBook& book, const StoryQuestCatalog& catalog,
                                                 const QuestObjectCatalog& objects,
                                                 const std::string& character = std::string());

}  // namespace aoc::world
