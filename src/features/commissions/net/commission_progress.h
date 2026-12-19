#pragma once
// What a harvest and what the bags hold do to a character's commissions (#170; docs/crafting.md 2.4, "The Artisan
// boards"): the credit of the Gather and Collect commissions, and of the Collect that opens a fishing commission, in one place.
//
// * A harvest counts one toward each Active Gather commission that Commission::credits_harvest names for it: the gathering
//   interaction of the node (design/gathering-records.json) alone. One harvest is one count, whatever the roll or the quantity (bIncrementCountPerInteraction on all 52 Gather objectives of CacheDB; the flag and
//   the field order are the evidence, no capture shows a Gather's count).
// * What the character carries sets the count of each Active commission whose current objective is a Collect: the number of
//   its filter items held, up to the target, up while the objective counts and down as well (CommissionBook::hold). The
//   server asks every few seconds and when a commission is accepted (the story quests' Collect objectives are asked the same
//   way); a character with no Collect counting costs no inventory read. When the Collect reaches its target the TurnIn of a
//   fishing commission wakes; the TurnIn is the drop box's, as any TurnIn.
// * A holder standing in the area of a point of a multi-step go-to (GoToSteps, docs/crafting.md 2.4) reaches that point: the
//   row's mask and its count move together (CommissionBook::reach_steps), and the commission is done at the number of its
//   points. The sink sends the row whole with its quest, because the points a reach wakes have a StartTime now and their
//   map items go with field 3; the circle of the point reached is not deleted, the client hides a marker whose objective is
//   no longer Active, and its item goes with the quest at the 719, the 374 or `!commission reset`.
//
// A count that moved is stored and sent by GameServer (the sink): field 4's item again, and field 2's when an objective
// finished, so the client's journal shows the step.
//
// GameServer's only part is the sink.
#include "net/connection/client_state.h"
#include "world/character.h"
#include "world/commission_catalog.h"
#include "world/commission_state.h"
#include "world/gathering/gathering.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

class ICommissionProgressSink {
public:
    virtual ~ICommissionProgressSink() = default;
    /// design/commissions.json (GameServer::commission_catalog()); empty when it is absent.
    virtual const aoc::world::CommissionCatalog& catalog() = 0;
    /// This connection's character's commissions, read from the store the first time (GameServer::commission_book); null
    /// while they cannot be read.
    virtual aoc::world::CommissionBook* book(ClientState& cs, const aoc::world::CharacterSnapshot& state) = 0;
    /// The synchronized clock in seconds (GameServer::synchronized_seconds): the time an objective woke.
    virtual double synchronized_seconds() = 0;
    /// A commission whose count has just moved: stored, field 4's item sent again, and field 2's too when `with_quest` (an
    /// objective finished); logged with `why` (GameServer::report_commission).
    virtual void changed(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                         const aoc::world::CommissionInstance& commission, uint32_t added, const std::string& why,
                         bool with_quest) = 0;
    /// What the character carries, by item record: the backpack, the quest storage and the worn bags. Nothing while the bags
    /// cannot be read.
    virtual std::optional<std::map<uint64_t, int64_t>> held_items(const aoc::world::CharacterSnapshot& state) = 0;
};

class CommissionProgress {
public:
    explicit CommissionProgress(ICommissionProgressSink& sink) : sink_(sink) {}

    /// One harvest of the gathering interaction `interaction` (the node's): one count for each Active Gather commission
    /// that lists it, whatever the roll yielded.
    void harvested(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                   uint64_t interaction);

    /// The Collect objectives that count, set from what the character carries now. Whether the bags were read: true when they
    /// were, and when no Collect row needed them (no catalog, no book, no row counting); false only when a Collect needed them and
    /// they could not be read (the sink says why), in which case nothing is counted and the stored counts stand. A game master's
    /// `!commission progress` and `give` tell that instead of a stored count.
    bool holding(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state);

    /// The points `steps` of one of the character's multi-step go-to commissions `commission` reached (indices into
    /// Commission::steps, as CommissionArrival::steps names them): marked by CommissionBook::reach_steps, then the row is stored
    /// with its mask and sent whole with its quest through the sink. `why` is logged with the points' names. How many points
    /// were reached; none leaves the row and the client alone. `commission` is a row of the character's book, as
    /// CommissionBook::arriving returns it.
    uint32_t reach(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                   aoc::world::CommissionInstance& commission, const std::vector<uint32_t>& steps, const std::string& why);

    /// The use of a quest object whose actor def is `actor_def`: each of the character's InteractSteps commissions with an
    /// active point naming it (CommissionBook::interacting) reaches those points through `reach`. How many points were reached.
    uint32_t interacted(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                        uint64_t actor_def);

    /// The game master's way to the points: up to `n` of the multi-step go-to `commission`'s points, the lowest active one
    /// (CommissionBook::lowest_active_step) at a time and each through `reach`, so a point a reach wakes is the next lowest and the
    /// row is stored and sent whole for every one, as an arrival does it. How many points were reached; none for a row of another
    /// kind, a row with no point left, or a book that cannot be read.
    uint32_t reach_lowest(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                          aoc::world::CommissionInstance& commission, uint32_t n, const std::string& why);

private:
    ICommissionProgressSink& sink_;
};

}  // namespace aoc::net
