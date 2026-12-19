#pragma once
// Making a character the mayor of a node, or taking the office away (protocol notes, "The mayor gate"):
// `!mayor` for the sender's own character, `!setmayor` for any character by name -- online or not. One write path for
// both, so the row that is stored, the connection that is told and the node table that is kept can never disagree.
//
// A mayor is a character whose MayorNode and CitizenNodeGuid agree and are nonzero (the client's IsMayor()), so a write
// always carries both together. The row is `player.node_roles` (NodeRoleStore); its other columns -- the cooldown, the
// dues, the join rank -- belong to the citizenship rules and survive an appointment (docs/citizenship.md section 5),
// which is why the base of a write is the STORED row, never the cache of a character nobody has restored.
//
// What the service decides: the order (database first, then the connections, then the node table), who an appointment
// displaces (the node's current mayor, one per node) and what that character is told. What it never does: touch a
// socket, a database or the game's state. All of it goes through INodeMayorSink, which GameServer implements with a
// private nested relay, the way NodeLevelService reaches INodeLevelSink (node_level_service.h).
//
// Threads: every call is made with the server's client_mu_ held -- from a typed `!mayor`/`!setmayor` or the console
// inbox's tick -- and the connections the sink hands out are only valid under it.
#include "net/console/command_answer.h"
#include "net/connection/client_state.h"
#include "net/connection/connection_ref.h"
#include "features/nodes/data/node_mayor.h"
#include "storage/postgres/character_state_store.h"
#include "world/city_node_catalog.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>

namespace aoc::net::world_state {

/// The character an appointment is about.
struct MayorCandidate {
    std::string id, name;
};

/// What a lookup of a character by name found: the one it matched (none when it matched none or more than one) and how
/// many matched, counted up to two (the world's unique index allows the same name in several worlds).
struct CharacterLookup {
    std::optional<MayorCandidate> found;
    int64_t matches = 0;
};

class INodeMayorSink {
public:
    virtual ~INodeMayorSink() = default;

    /// The character's node roles as the database holds them now, read into the cache (CharacterPersistence::
    /// reload_node_roles); nullopt when the database cannot answer. Never the cache alone: an offline character's
    /// cache is empty and would be stored over its cooldown and dues.
    virtual std::optional<aoc::storage::pg::NodeRoles> stored_roles(const std::string& character_id) = 0;
    /// The database first, the cache once it succeeded (CharacterPersistence::save_node_roles); false when it failed.
    virtual bool save_roles(const std::string& character_id, const aoc::storage::pg::NodeRoles& roles) = 0;
    /// Every node's mayor as the database holds it (CharacterPersistence::mayors()); throws when the store cannot answer.
    virtual std::map<int64_t, aoc::world::NodeMayor> mayors() = 0;
    /// The node table's mayor of a node (NodeLevelService::set_mayor): nullopt clears it.
    virtual void set_node_mayor(int64_t node, std::optional<aoc::world::NodeMayor> mayor) = 0;
    /// The real connection a character plays on, or nullopt when it is offline, a bot, or not in the world yet.
    virtual std::optional<aoc::net::ConnectionRef> connection_of(const std::string& character_id) = 0;
    /// MayorNode and CitizenNodeGuid on the connection's OwnerInfo (GameServer::send_node_roles); false when it could
    /// not go out.
    virtual bool send_node_roles(ClientState& cs, const std::string& client_key, int64_t mayor, int64_t citizen) = 0;
    /// The roles the cache holds for a character (CharacterPersistence::node_roles): `{0, 0}` for one nobody restored.
    virtual aoc::storage::pg::NodeRoles cached_roles(const std::string& character_id) = 0;
    /// Puts a row in the cache without touching the database (CharacterPersistence::adopt_node_roles) -- for a row the
    /// database already holds but could not be read back.
    virtual void adopt_roles(const std::string& character_id, const aoc::storage::pg::NodeRoles& roles) = 0;
    /// A character by name, in the characters table (CharacterStore::named): offline ones too.
    virtual CharacterLookup character_named(const std::string& name) = 0;
};

class NodeMayorService {
public:
    /// `sink` outlives the service.
    explicit NodeMayorService(INodeMayorSink& sink) : sink_(sink) {}

    /// Makes `who` citizen and mayor of `node`, or neither when `node` is null (`off`). The node's previous mayor, if
    /// another character, stays a citizen and is told it is no longer a mayor. `self` words the answer for the
    /// character's own command ("Citizen and mayor of X") instead of the GM's ("Ann is now citizen and mayor of X").
    /// Refused, with nothing changed, when the database cannot be read or written.
    aoc::net::CommandAnswer appoint(const MayorCandidate& who, const aoc::world::CityNodeRecord* node, bool self = false);

    /// `appoint` for the character named `player`; refused when no character, or more than one, carries the name (as
    /// `!setgm` does: the write names an id, and the name cannot say which).
    aoc::net::CommandAnswer appoint_named(const std::string& player, const aoc::world::CityNodeRecord* node);

    /// Takes the office from `node`'s mayor and keeps its citizenship (the displaced mayor's path of `appoint`): the
    /// stored row's mayor column cleared, the connection told, the node table's Mayor cleared, the vacancy listener told.
    /// `why` is for the log ("banned"). Refused, with nothing changed, when the node has no mayor or the database cannot
    /// be read or written.
    aoc::net::CommandAnswer vacate(int64_t node, const std::string& why);

    /// `node`'s mayor left office outside this service, its row already stored -- the character was deleted (the cascade
    /// took the row) or renounced its citizenship (CitizenshipService stored the row): the character's connection, if it
    /// has one, is re-armed with the pair it now holds, the node table's Mayor (idx 26) is cleared, which nothing else
    /// would do, and the vacancy listener is told.
    void mayor_gone(int64_t node, const std::string& character_id = {});

    /// Told whenever a node loses its mayor without gaining one: `appoint` that clears a mayor (`off`) or moves it to
    /// another node, `vacate`, `mayor_gone`. Mayoral elections call an unscheduled election from it
    /// (features/elections). Not told when an appointment replaces a mayor (the node has one). Empty: nobody is told.
    using VacancyListener = std::function<void(int64_t node)>;
    void set_vacancy_listener(VacancyListener listener) { vacancy_ = std::move(listener); }

private:
    /// Tells the character's connection, if it has one, the pair `roles` holds, and re-arms the heartbeat's resend
    /// (ClientState::offer_node_roles) in case this attempt fails or the pawn channel is not ready yet -- zeros
    /// included, since login usually precedes the command, so `node_roles.offered` is already true (node_roles_view.h).
    void rearm(const std::string& character_id, const aoc::storage::pg::NodeRoles& roles);

    INodeMayorSink& sink_;
    VacancyListener vacancy_;
};

}  // namespace aoc::net::world_state
