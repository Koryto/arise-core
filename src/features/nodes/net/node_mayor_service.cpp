#include "features/nodes/net/node_mayor_service.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <exception>
#include <utility>

namespace aoc::net::world_state {

using aoc::net::CommandAnswer;
using aoc::storage::pg::NodeRoles;

void NodeMayorService::rearm(const std::string& character_id, const NodeRoles& roles) {
    const auto connection = sink_.connection_of(character_id);
    if (!connection || !connection->client) return;
    auto& cs = *connection->client;
    cs.node_roles.sent = false;
    cs.offer_node_roles(roles.mayor, roles.citizen, [&](int64_t mayor, int64_t citizen) {
        return sink_.send_node_roles(cs, connection->client_key, mayor, citizen);
    });
}

CommandAnswer NodeMayorService::appoint(const MayorCandidate& who, const aoc::world::CityNodeRecord* node, bool self) {
    // The base of the new row is the STORED one: for a character that is offline the cache is empty, and storing over
    // that would wipe its cooldown, dues and join rank.
    const auto old_roles = sink_.stored_roles(who.id);
    if (!old_roles) return CommandAnswer::refused("failed", "Could not read the node roles of " + who.name);
    const int64_t target = node ? node->guid : 0;
    // The row's other columns (citizenship.md section 5) stay: the cooldown always, the dues and the join rank while
    // the citizen node does not change.
    NodeRoles roles = *old_roles;
    roles.citizen = roles.mayor = target;
    if (roles.citizen != old_roles->citizen) {  // the dues start over (join order and snapshot with them)
        roles.dues_due_at = roles.join_order = roles.dues_paid = roles.dues_required = 0;
        roles.level_impact = roles.rank_impact = 1.0;
    }

    // One mayor per node: NodeRoleStore::save clears the mayor column of whoever held `target`, inside its transaction.
    // That character is learned from the database, before the save, not from the node table's cache, which an edit
    // made in SQL leaves stale.
    // ponytail: read-then-save is not one transaction, so an external SQL edit between the two can name a stale
    // displaced mayor; every in-server mayor write is serialised under client_mu_. Upgrade path: RETURNING character_id
    // from the demote CTE of NodeRoleStore::save.
    std::optional<aoc::world::NodeMayor> displaced;
    if (target) {
        try {
            const auto mayors = sink_.mayors();
            if (const auto it = mayors.find(target); it != mayors.end() && it->second.character_id != who.id)
                displaced = it->second;
        } catch (const std::exception& failure) {
            spdlog::warn("[Mayor] Cannot read the mayors before appointing {}: {}", who.id, failure.what());
            return CommandAnswer::refused("failed", "Could not read the current mayors");
        }
    }

    // The database first: an unreachable one leaves nothing changed, the same order !nodelevel's own write follows.
    if (!sink_.save_roles(who.id, roles)) return CommandAnswer::refused("failed", "Could not save the node roles");
    rearm(who.id, roles);

    if (displaced) {
        // Its cache is stale on purpose of NodeRoleStore::save (the demote runs in SQL): read it again -- mayor 0,
        // citizen kept, so no citizen count moves -- and tell its connection.
        auto after = sink_.stored_roles(displaced->character_id);
        if (!after) {
            // The save has committed, so the database holds the demotion even though it cannot be read back: the cache
            // takes it too, or an online character's receive-path mayor gates would pass until it logs in again.
            spdlog::warn("[Mayor] Cannot read the node roles of {} after it lost {:#x}; its cache takes mayor 0", displaced->character_id, target);
            after = sink_.cached_roles(displaced->character_id);
            after->mayor = 0;
            sink_.adopt_roles(displaced->character_id, *after);
        }
        rearm(displaced->character_id, *after);  // nothing for a character without a connection
    }

    // NodeLevels' per-node Mayor (idx 26, protocol notes "The node table's Mayor field"): the node this
    // character was mayor of before loses it, the node it is mayor of now gains it, whoever it read as holding it.
    if (old_roles->mayor && old_roles->mayor != target) sink_.set_node_mayor(old_roles->mayor, std::nullopt);
    if (target) sink_.set_node_mayor(target, aoc::world::NodeMayor{who.id, who.name});
    // The node this character left as mayor has none now (`off`, or the mayor moved): the vacancy is told last, once
    // every write above is done.
    if (old_roles->mayor && old_roles->mayor != target && vacancy_) vacancy_(old_roles->mayor);

    CommandAnswer answer;
    if (!node) {
        answer.say(self ? "No longer a citizen or mayor of any node"
                        : fmt::format("{} is no longer a citizen or mayor of any node", who.name));
    } else {
        answer.say(self ? "Citizen and mayor of " + node->label()
                        : fmt::format("{} is now citizen and mayor of {}", who.name, node->label()));
        if (displaced) answer.say(fmt::format("{} is no longer its mayor", displaced->name));
    }
    return answer;
}

CommandAnswer NodeMayorService::vacate(int64_t node, const std::string& why) {
    std::optional<aoc::world::NodeMayor> holder;
    try {
        const auto mayors = sink_.mayors();
        if (const auto it = mayors.find(node); it != mayors.end()) holder = it->second;
    } catch (const std::exception& failure) {
        spdlog::warn("[Mayor] Cannot read the mayors to vacate {:#x}: {}", node, failure.what());
        return CommandAnswer::refused("failed", "Could not read the current mayors");
    }
    if (!holder) return CommandAnswer::refused("not_found", "The node has no mayor");
    auto roles = sink_.stored_roles(holder->character_id);
    if (!roles) return CommandAnswer::refused("failed", "Could not read the node roles of " + holder->name);
    if (roles->mayor != node) return CommandAnswer::refused("failed", "The node roles of " + holder->name + " moved");
    roles->mayor = 0;  // the citizenship, its dues and its rank stay
    if (!sink_.save_roles(holder->character_id, *roles)) return CommandAnswer::refused("failed", "Could not save the node roles");
    rearm(holder->character_id, *roles);
    sink_.set_node_mayor(node, std::nullopt);
    spdlog::info("[Mayor] {} is no longer mayor of {:#x} ({})", holder->name, node, why);
    if (vacancy_) vacancy_(node);
    CommandAnswer answer;
    answer.say(fmt::format("{} is no longer its mayor", holder->name));
    return answer;
}

void NodeMayorService::mayor_gone(int64_t node, const std::string& character_id) {
    if (!node) return;
    if (!character_id.empty()) rearm(character_id, sink_.cached_roles(character_id));
    sink_.set_node_mayor(node, std::nullopt);
    if (vacancy_) vacancy_(node);
}

CommandAnswer NodeMayorService::appoint_named(const std::string& player, const aoc::world::CityNodeRecord* node) {
    const auto lookup = sink_.character_named(player);
    if (lookup.matches > 1)
        return CommandAnswer::refused("ambiguous", "More than one character is named \"" + player + "\"; nothing was changed");
    if (!lookup.found) return CommandAnswer::refused("not_found", "No character named \"" + player + "\"");
    return appoint(*lookup.found, node);
}

}  // namespace aoc::net::world_state
