#pragma once
// Node wars on the server (docs/node-wars.md): NodeWarBook's rules (features/wars/data/node_wars.h) with the players,
// the store and the wire. GameServer fills `Hooks` with one-line forwards; every rule of what is sent, stored and
// carried is here, so test_node_war_service drives it with hooks of its own.
//
//  - Declaring: the mayor's ServerDeclareNodeWar (controller 459), or a GM's `!nodewar declare`. The mayor declares for
//    the node they are mayor of; the war and the spent charge are stored, then every online citizen of either node is
//    shown the war's toast (ClientShowWarToast, WarDeclaration) and sent the active wars.
//  - The pass (`tick`, once a second): phases that ran their time move on (PhaseProgression toast to both nodes'
//    citizens, or the war's end), and every connection's war flags are worked out again -- a citizen of a side, in a
//    phase that flags the sides, standing in either node's ZOI when the phase asks for that. A connection whose flags
//    changed gets its alignments sent again (`alignments_changed`): NodeWarInstigator[war guid] for the declaring
//    side, NodeWarRecipient[war guid] for the target, whose War_Enemy relationship lets the two harm each other.
//  - A kill of one flagged side by the other (`kill`) scores the phase's KillValue for the killer's node and is no
//    Corruption (`opponents`, which GameServer's kill hook asks).
//  - Surrender: ServerSurrenderWar (controller 961) from a mayor of a side, or `!nodewar surrender`.
//  - ServerGetActiveWars (character 161) is answered with ClientReceiveActiveWars (character 101) of the asker's node.
//  - The login: a citizen of a node at war is told so (ClientSendPlayerAtWarToastOnLogin) and sent the active wars.
//  - The end: ClientNotifyWarEnd to both nodes' citizens, the flags go at the next pass.
//
// Threads: every call is made under the server's client_mu_.
#include "features/wars/data/node_wars.h"
#include "features/wars/storage/node_war_repository.h"
#include "features/wars/wire/war_codec.h"
#include "protocol/emit/alignment_codec.h"
#include "protocol/emit/bunch_writer.h"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::wars {

class NodeWarService {
public:
    /// Minimum settlement tier to declare or receive a node war: ENodeLevel::Village (3), matching UNodeSummary's
    /// DeclareWarErrorSelfNotVillage / DeclareWarErrorTargetNotVillage gates (`protocol-ref`, `protocol-ref`).
    static constexpr uint8_t kMinWarNodeLevel = 3;

    struct Connection {
        std::string client_key;
        std::string char_id;
        int64_t citizen_node = 0;   // 0: a citizen of none
        int64_t zoi_node = 0;       // the node whose ZOI the character stands in, 0 none
    };
    struct Hooks {
        std::function<int64_t()> now;                                     // unix seconds
        std::function<WarGuid()> fresh_guid;                              // never all zero
        std::function<std::string(int64_t node)> node_name;               // "" for no node of the map
        std::function<uint8_t(int64_t node)> node_level;                  // ENodeLevel; optional in tests
        std::function<int64_t(int64_t node)> sovereign_of;                // top of vassal chain; optional in tests
        std::function<std::string(int64_t node, uint64_t record)> consume_war_token;   // "" on success, else refusal
        std::function<void(int64_t node)> charges_changed;                // declaration spent a charge (pushes 232)
        std::function<std::vector<Connection>()> connections;             // every seated player
        std::function<int64_t(const std::string& client_key)> mayor_of;   // the node the connection is mayor of, 0 none
        std::function<bool(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter&)> send_controller;
        std::function<bool(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter&)> send_character;
        std::function<void(const std::string& client_key)> alignments_changed;
        std::function<void(const std::string& client_key, const std::string& text)> tell;
        /// The two alignment records by name (NodeWarInstigator, NodeWarRecipient); 0 when the design data lacks one.
        std::function<uint64_t(const std::string& name)> alignment_named;
    };

    NodeWarService(const WarCatalog& catalog, aoc::storage::INodeWarRepository* store, Hooks hooks);

    /// Reads the stored wars; false (and logged) when the store could not answer: the service then runs with none.
    bool load();

    /// What a declaration, a surrender or a GM action came to: empty `refused` when it went through.
    struct Result {
        std::string refused;
        const NodeWar* war = nullptr;
    };
    Result declare(uint64_t record, int64_t declaring, int64_t target, const std::string& by, bool require_token = false);
    Result surrender(const WarGuid& guid, int64_t node, const std::string& by);
    Result gm_end(const WarGuid& guid, const std::string& by);
    Result gm_advance(const WarGuid& guid, const std::string& by);
    Result gm_score(const WarGuid& guid, WarSide side, int points, const std::string& by);

    /// The client's RPCs; false when the parameters do not read (the caller logs the RPC as unhandled).
    bool handle_declare(const std::string& client_key, const uint8_t* data, size_t end, size_t pos);
    bool handle_surrender(const std::string& client_key, const uint8_t* data, size_t end, size_t pos);
    bool handle_get_active(const std::string& client_key, const uint8_t* data, size_t end, size_t pos);
    /// The connection has seated its character: told when its node is at war, and sent the active wars.
    void logged_in(const std::string& client_key, int64_t citizen_node);
    void disconnected(const std::string& client_key) { flags_.erase(client_key); }

    static constexpr double kPassSeconds = 1.0;
    /// Adds `dt_seconds` and runs one pass once `kPassSeconds` have gone by.
    void tick(double dt_seconds);
    void pass();

    /// The war alignments the connection's pawn carries now, as the last pass worked them out.
    std::vector<aoc::protocol::emit::Alignment> alignments(const std::string& client_key) const;
    /// The records those alignments are made of (NodeWarInstigator, NodeWarRecipient), the ones the design data has.
    std::vector<uint64_t> alignment_records() const;
    /// The war the two connections are flagged against each other in, and the killer's side of it.
    struct Opposed {
        WarGuid guid{};
        WarSide killer_side = WarSide::Declaring;
    };
    std::optional<Opposed> opponents(const std::string& killer_key, const std::string& victim_key) const;
    /// A kill of `victim_key` by `killer_key`: scored when they are opponents. True when it scored.
    bool kill(const std::string& killer_key, const std::string& victim_key);

    const NodeWarBook& book() const { return book_; }
    std::vector<int64_t> charges_on_cooldown(int64_t node) const {
        return book_.charges_on_cooldown(node, hooks_.now());
    }
    std::string describe(const NodeWar& war) const;

private:
    WarView view_of(const NodeWar& war) const;
    std::vector<WarView> views_of_node(int64_t node) const;
    void store(const NodeWar& war);
    /// Tells both nodes' citizens of a change and stores the war.
    void announce(const std::vector<WarChange>& changes);
    void send_active_wars(const std::string& client_key, int64_t node);

    const WarCatalog& catalog_;
    aoc::storage::INodeWarRepository* store_;
    Hooks hooks_;
    NodeWarBook book_;
    std::map<std::string, std::vector<WarFlag>> flags_;   // by client_key, as the last pass found them
    double waited_ = kPassSeconds;
};

}  // namespace aoc::wars
