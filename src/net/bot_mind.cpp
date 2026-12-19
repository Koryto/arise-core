#include "net/bot_mind.h"

#include "stats/stat_sheet.h"

#include "world/standing_height.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace aoc::net {

namespace {

constexpr double kPi = 3.14159265358979323846;

bool has(const std::vector<std::string>& list, const std::string& one) {
    return std::any_of(list.begin(), list.end(), [&](const std::string& entry) { return stats::ci_equals(entry, one); });
}

double flat(double ax, double ay, double bx, double by) { return std::hypot(bx - ax, by - ay); }
double flat(const BotPlace& a, const BotPlace& b) { return flat(a.x, a.y, b.x, b.y); }

double yaw_apart(double a, double b) {
    const double d = std::fmod(std::abs(a - b), 360.0);
    return d > 180.0 ? 360.0 - d : d;
}

std::string pct(double value) {
    char text[16];
    std::snprintf(text, sizeof(text), "%.0f%%", value);
    return text;
}

BotMindAction walk_toward(const BotPlace& me, double x, double y, double z, double stop_cm, double speed_cm_s) {
    BotMindAction out;
    if (flat(me.x, me.y, x, y) <= stop_cm + 1.0) return out;
    out.kind = BotMindAction::Kind::Walk;
    out.x = x, out.y = y, out.z = z;
    out.stop_cm = stop_cm;
    out.speed_cm_s = speed_cm_s;
    out.yaw = world::heading_deg(x - me.x, y - me.y);
    return out;
}

BotMindAction face(double yaw) {
    BotMindAction out;
    out.kind = BotMindAction::Kind::Face;
    out.yaw = yaw;
    return out;
}

BotMindAction teleport(double x, double y, double z, double yaw) {
    BotMindAction out;
    out.kind = BotMindAction::Kind::Teleport;
    out.x = x, out.y = y, out.z = z;
    out.yaw = yaw;
    return out;
}

BotMind::State behaviour_state(BotBehaviour behaviour) {
    switch (behaviour) {
        case BotBehaviour::Follow: return BotMind::State::Follow;
        case BotBehaviour::Guard: return BotMind::State::Guard;
        case BotBehaviour::Patrol: return BotMind::State::Patrol;
        case BotBehaviour::Idle: break;
    }
    return BotMind::State::Idle;
}

BotMindAction follow_step(BotMind& mind, const BotMindSense& sense, double dt_s) {
    if (!sense.leader) return {};
    const auto& leader = *sense.leader;
    if (mind.formation.empty()) {
        mind.follow.verb = BotVerb::Follow;
        mind.follow.stop_cm = mind.stop_cm;
        mind.follow.speed_cm_s = mind.speed_cm_s;
        const auto step = bot_move_step(mind.follow, sense.me, leader, dt_s);
        switch (step.kind) {
            case BotMoveAction::Kind::Walk: {
                // The mover's step is what one pass may walk: it is walked over the next pass, never faster than that.
                const double gap = flat(sense.me.x, sense.me.y, step.x, step.y);
                return walk_toward(sense.me, step.x, step.y, step.z, 0, std::max(mind.speed_cm_s, gap / std::max(dt_s, 0.05)));
            }
            case BotMoveAction::Kind::Face: return face(step.yaw);
            case BotMoveAction::Kind::Teleport: return teleport(step.x, step.y, step.z, step.yaw);
            default: return {};
        }
    }
    // A formation slot: the leader's heading is the way he last walked, kept while he stands, so the squad does not
    // spin when he only turns.
    if (!mind.leader_seen) {
        mind.leader_seen = leader;
        mind.leader_heading_deg = leader.yaw;
    } else if (flat(leader, *mind.leader_seen) > 50.0) {
        mind.leader_heading_deg = world::heading_deg(leader.x - mind.leader_seen->x, leader.y - mind.leader_seen->y);
        mind.leader_seen = leader;
    }
    const auto offset = bot_formation_offset(mind.formation, mind.slot, mind.of, mind.spacing_cm, mind.leader_heading_deg);
    const double gx = leader.x + offset[0], gy = leader.y + offset[1];
    const double gap = flat(sense.me.x, sense.me.y, gx, gy);
    if (gap > BotMover::kCatchUpCm) return teleport(gx, gy, leader.z, mind.leader_heading_deg);
    if (gap > BotMind::kSlotCm) {
        const double speed = mind.speed_cm_s * (gap > BotMover::kHurryCm ? BotMover::kHurryFactor : 1.0);
        return walk_toward(sense.me, gx, gy, leader.z, BotMind::kSlotCm * 0.5, speed);
    }
    if (yaw_apart(sense.me.yaw, mind.leader_heading_deg) > BotMover::kTurnDeg) return face(mind.leader_heading_deg);
    return {};
}

}  // namespace

const char* bot_behaviour_name(BotBehaviour behaviour) {
    switch (behaviour) {
        case BotBehaviour::Idle: return "idle";
        case BotBehaviour::Follow: return "follow";
        case BotBehaviour::Guard: return "guard";
        case BotBehaviour::Patrol: return "patrol";
    }
    return "?";
}

std::optional<BotBehaviour> bot_behaviour_from(const std::string& word) {
    for (auto one : {BotBehaviour::Idle, BotBehaviour::Follow, BotBehaviour::Guard, BotBehaviour::Patrol})
        if (stats::ci_equals(word, bot_behaviour_name(one))) return one;
    return std::nullopt;
}

const char* bot_mind_state_name(BotMind::State state) {
    switch (state) {
        case BotMind::State::Idle: return "idle";
        case BotMind::State::Follow: return "follow";
        case BotMind::State::Guard: return "guard";
        case BotMind::State::Patrol: return "patrol";
        case BotMind::State::Fight: return "fight";
        case BotMind::State::Flee: return "flee";
        case BotMind::State::Rest: return "rest";
        case BotMind::State::Dead: return "dead";
    }
    return "?";
}

const BotRoleTable* BotRoleBook::find(const std::string& class_name, const std::string& role) const {
    for (const auto& [cls, roles] : tables) {
        if (!stats::ci_equals(cls, class_name)) continue;
        for (const auto& [name, table] : roles)
            if (stats::ci_equals(name, role)) return &table;
    }
    return nullptr;
}

std::variant<BotRoleBook, std::string> parse_bot_roles(const nlohmann::json& json) {
    if (!json.is_object() || !json.contains("classes") || !json.at("classes").is_object())
        return std::string("no \"classes\" object");
    BotRoleBook book;
    for (const auto& [cls, entry] : json.at("classes").items()) {
        if (cls.empty() || cls[0] == '_') continue;
        const std::string where = cls;
        if (!entry.is_object() || !entry.contains("role") || !entry.at("role").is_string() || !entry.contains("roles") ||
            !entry.at("roles").is_object())
            return where + ": needs \"role\" (its default) and a \"roles\" object";
        for (const auto& [role, body] : entry.at("roles").items()) {
            const std::string at = where + "." + role;
            if (!body.is_object()) return at + ": not an object";
            BotRoleTable table;
            table.role = role;
            const auto number = [&](const nlohmann::json& in, const char* field, double& into, double scale) -> bool {
                if (!in.contains(field)) return true;
                if (!in.at(field).is_number()) return false;
                into = in.at(field).get<double>() * scale;
                return true;
            };
            if (body.contains("basic")) {
                if (!body.at("basic").is_string()) return at + ": basic is not a string";
                table.basic = body.at("basic").get<std::string>();
            }
            if (!number(body, "basic_range_m", table.basic_range_cm, 100) || !number(body, "keep_m", table.keep_cm, 100) ||
                !number(body, "flee_below", table.flee_below, 1))
                return at + ": basic_range_m, keep_m and flee_below are numbers";
            if (body.contains("rules")) {
                if (!body.at("rules").is_array()) return at + ": rules is not a list";
                int index = 0;
                for (const auto& one : body.at("rules")) {
                    const std::string here = at + " rule " + std::to_string(++index);
                    if (!one.is_object() || !one.contains("ability") || !one.at("ability").is_string())
                        return here + ": needs an \"ability\"";
                    BotRule rule;
                    rule.ability = one.at("ability").get<std::string>();
                    if (one.contains("kind") && one.at("kind").is_string()) rule.kind = one.at("kind").get<std::string>();
                    const std::string on = one.contains("on") && one.at("on").is_string() ? one.at("on").get<std::string>() : "enemy";
                    if (stats::ci_equals(on, "enemy")) rule.on = BotRule::On::Enemy;
                    else if (stats::ci_equals(on, "ally")) rule.on = BotRule::On::Ally;
                    else if (stats::ci_equals(on, "self")) rule.on = BotRule::On::Self;
                    else if (stats::ci_equals(on, "taunt")) rule.on = BotRule::On::Taunt;
                    else return here + ": on is enemy, ally, self or taunt";
                    const auto optional = [&](const char* field, std::optional<double>& into) -> bool {
                        if (!one.contains(field)) return true;
                        if (!one.at(field).is_number()) return false;
                        into = one.at(field).get<double>();
                        return true;
                    };
                    double allies_below = 1, enemies_near = 0;
                    if (!number(one, "range_m", rule.range_cm, 100) || !number(one, "near_m", rule.near_cm, 100) ||
                        !number(one, "allies_below", allies_below, 1) || !number(one, "enemies_near", enemies_near, 1) ||
                        !optional("ally_hp_below", rule.ally_hp_below) || !optional("self_hp_below", rule.self_hp_below) ||
                        !optional("target_hp_below", rule.target_hp_below) || !optional("mana_above", rule.mana_above))
                        return here + ": a number field is not a number";
                    rule.allies_below = std::max(1, static_cast<int>(allies_below));
                    rule.enemies_near = std::max(0, static_cast<int>(enemies_near));
                    if (one.contains("missing_effect")) {
                        if (!one.at("missing_effect").is_string()) return here + ": missing_effect is not a string";
                        rule.missing_effect = one.at("missing_effect").get<std::string>();
                    }
                    for (const auto& [field, into] : {std::pair<const char*, bool*>{"no_pet", &rule.no_pet},
                                                      {"needs_pet", &rule.needs_pet}, {"in_fight", &rule.in_fight}}) {
                        if (!one.contains(field)) continue;
                        if (!one.at(field).is_boolean()) return here + ": " + field + " is true or false";
                        *into = one.at(field).get<bool>();
                    }
                    table.rules.push_back(std::move(rule));
                }
            }
            book.tables[cls][role] = std::move(table);
        }
        if (entry.contains("setup")) {
            if (!entry.at("setup").is_array()) return where + ": setup is a list of GM lines";
            for (const auto& line : entry.at("setup")) {
                if (!line.is_string()) return where + ": setup is a list of GM lines";
                book.setup[cls].push_back(line.get<std::string>());
            }
        }
        const auto role = entry.at("role").get<std::string>();
        if (!book.find(cls, role)) return where + ": its role " + role + " has no table";
        book.default_role[cls] = role;
    }
    return book;
}

std::array<double, 2> bot_formation_offset(const std::string& formation, int slot, int of, double spacing_cm,
                                           double heading_deg) {
    // (forward, side) first, turned to the heading after; slot 0 is the leader.
    const int i = std::max(1, slot);
    const double pair = static_cast<double>((i + 1) / 2);   // 1, 1, 2, 2 ...
    const double hand = i % 2 == 1 ? 1.0 : -1.0;
    double forward = -static_cast<double>(i) * spacing_cm, side = 0;   // column, and anything not known
    if (stats::ci_equals(formation, "line")) {
        forward = 0;
        side = hand * pair * spacing_cm;
    } else if (stats::ci_equals(formation, "wedge")) {
        forward = -pair * spacing_cm;
        side = hand * pair * spacing_cm;
    } else if (stats::ci_equals(formation, "circle")) {
        const double ring = static_cast<double>(std::max(1, of));
        const double radius = std::max(spacing_cm, spacing_cm * ring / (2 * kPi));
        const double angle = 2 * kPi * static_cast<double>(i - 1) / ring;
        forward = radius * std::cos(angle);
        side = radius * std::sin(angle);
    }
    const double h = heading_deg * kPi / 180.0, c = std::cos(h), s = std::sin(h);
    return {forward * c - side * s, forward * s + side * c};
}

BotMindAction mind_step(BotMind& mind, const BotMindSense& sense, double dt_s) {
    using State = BotMind::State;
    using Enemy = BotMindSense::Enemy;
    mind.elapsed_s += dt_s;
    if (sense.dead) {
        mind.state = State::Dead;
        mind.engaged.clear();
        if (mind.ordered) {
            mind.ordered = false;
            mind.ordered_end = "bot_dead";
        }
        return {};
    }
    // Standing in a behaviour's own state (not fighting, fleeing or resting): the behaviour it has now, so a new
    // set_behaviour takes at once.
    if (mind.state == State::Dead || mind.state == State::Idle || mind.state == State::Follow || mind.state == State::Guard ||
        mind.state == State::Patrol)
        mind.state = behaviour_state(mind.behaviour);
    const BotRoleTable* table = mind.table ? &*mind.table : nullptr;
    const std::string role = table ? table->role : std::string();

    const auto ours = [&](const std::string& who) {
        if (who.empty()) return false;
        if (stats::ci_equals(who, sense.name)) return true;
        return std::any_of(sense.allies.begin(), sense.allies.end(), [&](const auto& ally) { return stats::ci_equals(ally.name, who); });
    };
    const auto find_enemy = [&](const std::string& name) -> const Enemy* {
        if (name.empty()) return nullptr;
        for (const auto& enemy : sense.enemies)
            if (stats::ci_equals(enemy.name, name)) return &enemy;
        return nullptr;
    };
    const auto nearest = [&](const std::vector<const Enemy*>& among) -> const Enemy* {
        const Enemy* best = nullptr;
        for (const auto* enemy : among)
            if (!best || flat(sense.me, enemy->at) < flat(sense.me, best->at)) best = enemy;
        return best;
    };

    // A fight order keeps its target until that one dies or is gone.
    if (mind.ordered) {
        const auto* enemy = find_enemy(mind.engaged);
        if (!enemy || !enemy->alive) {
            mind.ordered = false;
            mind.ordered_end = enemy ? "target_dead" : "target_gone";
            mind.engaged.clear();
        }
    }

    // What it may fight: anything attacking itself, or (assisting) anyone of the party; on guard only what comes near
    // the post or attacks the one it guards (it does not leave its post for a fight elsewhere); on patrol, anything
    // near itself. A bot with no rules never takes a fight up by itself.
    BotPlace post{mind.post[0], mind.post[1], mind.post[2], 0};
    // Guarding a character: its place. That character gone from the world, the bot stands where it is.
    if (mind.behaviour == BotBehaviour::Guard && !mind.leader.empty()) post = sense.leader ? *sense.leader : sense.me;
    std::vector<const Enemy*> threats;
    if (table)
        for (const auto& enemy : sense.enemies) {
            if (!enemy.alive) continue;
            const bool guard = mind.behaviour == BotBehaviour::Guard;
            bool threat = stats::ci_equals(enemy.on, sense.name) || (!guard && mind.assist && ours(enemy.on));
            if (guard && (flat(post, enemy.at) <= mind.radius_cm || (!mind.leader.empty() && stats::ci_equals(enemy.on, mind.leader))))
                threat = true;
            if (mind.behaviour == BotBehaviour::Patrol && flat(sense.me, enemy.at) <= mind.radius_cm) threat = true;
            if (threat) threats.push_back(&enemy);
        }
    const Enemy* target = mind.ordered ? find_enemy(mind.engaged) : nullptr;
    if (!target && role == "tank") {
        // A tank goes for what attacks someone else first.
        std::vector<const Enemy*> on_others;
        for (const auto* enemy : threats)
            if (ours(enemy->on) && !stats::ci_equals(enemy->on, sense.name)) on_others.push_back(enemy);
        target = nearest(on_others);
    }
    if (!target && role != "tank" && table)
        for (const auto& ally : sense.allies)
            if (ally.bot && !ally.dead && ally.role == "tank")
                if (const auto* enemy = find_enemy(ally.target); enemy && enemy->alive) {
                    target = enemy;   // the others hit what the tank holds
                    break;
                }
    if (!target)
        if (const auto* enemy = find_enemy(mind.engaged);
            enemy && enemy->alive && (ours(enemy->on) || std::find(threats.begin(), threats.end(), enemy) != threats.end()))
            target = enemy;
    if (!target) target = nearest(threats);

    if (target) {
        if (mind.state != State::Fight && mind.state != State::Flee) mind.state = State::Fight;
        mind.engaged = target->name;
        mind.quiet_s = 0;
    } else if (mind.state == State::Fight) {
        mind.quiet_s += dt_s;
        if (mind.quiet_s >= BotMind::kQuietS) {
            mind.engaged.clear();
            const bool worn = sense.hp_pct < BotMind::kRestBelowPct || sense.mana_pct < BotMind::kRestBelowPct;
            mind.state = worn && mind.behaviour != BotBehaviour::Follow ? State::Rest : behaviour_state(mind.behaviour);
            mind.rest_s = 0;
        }
    }

    // Flee when low, away from what it fights.
    if (mind.state == State::Fight && target && table && table->flee_below > 0 && sense.hp_pct < table->flee_below) {
        double dx = sense.me.x - target->at.x, dy = sense.me.y - target->at.y;
        double d = std::hypot(dx, dy);
        if (d < 1.0) dx = 1.0, dy = 0.0, d = 1.0;
        mind.flee_to = {sense.me.x + dx / d * BotMind::kFleeCm, sense.me.y + dy / d * BotMind::kFleeCm};
        mind.state = State::Flee;
        if (mind.ordered) {
            mind.ordered = false;
            mind.ordered_end = "fled";
        }
    }
    if (mind.state == State::Flee) {
        if (flat(sense.me.x, sense.me.y, mind.flee_to[0], mind.flee_to[1]) > BotMind::kRouteCm)
            return walk_toward(sense.me, mind.flee_to[0], mind.flee_to[1], sense.me.z, BotMind::kRouteCm * 0.5, mind.speed_cm_s);
        mind.state = State::Rest;
        mind.rest_s = 0;
        mind.engaged.clear();
    }
    if (mind.state == State::Rest) {
        mind.rest_s += dt_s;
        if ((sense.hp_pct >= BotMind::kRestedPct && sense.mana_pct >= BotMind::kRestedPct) || mind.rest_s >= BotMind::kRestMostS)
            mind.state = behaviour_state(mind.behaviour);
    }

    if (sense.casting) return {};
    const bool fighting = mind.state == State::Fight && target;

    // The role rules, in priority order; then the weapon's own attack. A help rule whose one in need stands out of
    // its reach is remembered: with nothing pressed, the bot walks to that one.
    std::optional<std::pair<BotPlace, double>> reach_for;
    if (table && mind.elapsed_s - mind.last_press_s >= BotFight::kPressGapS) {
        const auto ready = [&](const std::string& ability) {
            if (has(sense.not_ready, ability)) return false;
            const auto it = mind.pressed_at.find(ability);
            return it == mind.pressed_at.end() || mind.elapsed_s - it->second >= BotFight::kSameAbilityGapS;
        };
        const auto press = [&](const std::string& ability, const std::string& on, const std::string& why) {
            mind.pressed_at[ability] = mind.elapsed_s;
            mind.last_press_s = mind.elapsed_s;
            BotMindAction out;
            out.kind = BotMindAction::Kind::Press;
            out.ability = ability;
            out.target = on;
            out.why = why;
            return out;
        };
        for (const auto& rule : table->rules) {
            if (rule.in_fight && !fighting) continue;
            if (!ready(rule.ability)) continue;
            if (rule.mana_above && sense.mana_pct < *rule.mana_above) continue;
            if (rule.self_hp_below && sense.hp_pct >= *rule.self_hp_below) continue;
            if ((rule.no_pet && sense.pet) || (rule.needs_pet && !sense.pet)) continue;
            const std::string kind = rule.kind.empty() ? std::string("rule") : rule.kind;
            switch (rule.on) {
                case BotRule::On::Self: {
                    if (rule.ally_hp_below && sense.hp_pct >= *rule.ally_hp_below) continue;
                    if (!rule.missing_effect.empty() && has(sense.effects, rule.missing_effect)) continue;
                    std::string why = kind + ": self";
                    if (rule.ally_hp_below) why += " at " + pct(sense.hp_pct) + " (< " + pct(*rule.ally_hp_below) + ")";
                    if (!rule.missing_effect.empty()) why += " lacks " + rule.missing_effect;
                    if (rule.no_pet) why += ", no pet out";
                    return press(rule.ability, "self", why);
                }
                case BotRule::On::Ally: {
                    struct Candidate {
                        std::string name;
                        double hp_pct;
                        const std::vector<std::string>* effects;
                        bool self;
                    };
                    std::vector<Candidate> all{{sense.name, sense.hp_pct, &sense.effects, true}};
                    for (const auto& ally : sense.allies) {
                        if (ally.dead) continue;
                        if (flat(sense.me, ally.at) <= rule.range_cm) {
                            all.push_back({ally.name, ally.hp_pct, &ally.effects, false});
                        } else if (!reach_for && rule.ally_hp_below && ally.hp_pct < *rule.ally_hp_below &&
                                   rule.allies_below == 1 && flat(sense.me, ally.at) <= BotOrders::kSenseCm) {
                            reach_for = std::make_pair(ally.at, rule.range_cm);
                        }
                    }
                    std::vector<const Candidate*> below;
                    for (const auto& one : all)
                        if (!rule.ally_hp_below || one.hp_pct < *rule.ally_hp_below) below.push_back(&one);
                    if (static_cast<int>(below.size()) < rule.allies_below) continue;
                    const Candidate* pick = nullptr;
                    for (const auto* one : below) {
                        if (!rule.missing_effect.empty() && has(*one->effects, rule.missing_effect)) continue;
                        if (!pick || one->hp_pct < pick->hp_pct) pick = one;
                    }
                    if (!pick) continue;
                    std::string why = kind + ": " + pick->name + " at " + pct(pick->hp_pct);
                    if (rule.ally_hp_below) why += " (< " + pct(*rule.ally_hp_below) + ")";
                    if (rule.allies_below > 1) why += ", " + std::to_string(below.size()) + " below";
                    if (!rule.missing_effect.empty()) why += ", lacks " + rule.missing_effect;
                    return press(rule.ability, pick->self ? std::string("self") : pick->name, why);
                }
                case BotRule::On::Enemy: {
                    if (!target || flat(sense.me, target->at) > rule.range_cm) continue;
                    if (rule.target_hp_below && target->hp_pct >= *rule.target_hp_below) continue;
                    if (rule.enemies_near > 0) {
                        const auto near = std::count_if(sense.enemies.begin(), sense.enemies.end(), [&](const Enemy& enemy) {
                            return enemy.alive && flat(enemy.at, target->at) <= rule.near_cm;
                        });
                        if (near < rule.enemies_near) continue;
                    }
                    return press(rule.ability, target->name, kind + ": " + target->name + " at " + pct(target->hp_pct));
                }
                case BotRule::On::Taunt: {
                    std::vector<const Enemy*> on_others;
                    for (const auto& enemy : sense.enemies)
                        if (enemy.alive && ours(enemy.on) && !stats::ci_equals(enemy.on, sense.name) && flat(sense.me, enemy.at) <= rule.range_cm)
                            on_others.push_back(&enemy);
                    const auto* pick = nearest(on_others);
                    if (!pick) continue;
                    mind.engaged = pick->name;
                    return press(rule.ability, pick->name, kind + ": " + pick->name + " attacks " + pick->on);
                }
            }
        }
        if (fighting && !table->basic.empty() && ready(table->basic) && flat(sense.me, target->at) <= table->basic_range_cm)
            return press(table->basic, target->name, "basic: nothing else due");
    }

    // Where it stands.
    if (reach_for && !sense.casting) {
        const auto& [at, range_cm] = *reach_for;
        return walk_toward(sense.me, at.x, at.y, at.z, range_cm * 0.8, mind.speed_cm_s);
    }
    if (fighting) {
        if (role == "healer") {
            // Near the one it keeps up -- the tank, else the leader -- not in the enemy's face.
            std::optional<BotPlace> anchor;
            for (const auto& ally : sense.allies)
                if (ally.bot && !ally.dead && ally.role == "tank") anchor = ally.at;
            if (!anchor) anchor = sense.leader;
            if (!anchor) anchor = target->at;
            if (flat(sense.me, *anchor) > table->keep_cm)
                return walk_toward(sense.me, anchor->x, anchor->y, anchor->z, table->keep_cm * 0.8, mind.speed_cm_s);
            return {};
        }
        const double keep = table ? table->keep_cm : 250.0;
        if (flat(sense.me, target->at) > keep)
            return walk_toward(sense.me, target->at.x, target->at.y, sense.me.z, keep * 0.8, mind.speed_cm_s);
        return {};
    }
    switch (mind.state) {
        case State::Follow: return follow_step(mind, sense, dt_s);
        case State::Guard:
            if (flat(sense.me, post) > BotMind::kPostCm)
                return walk_toward(sense.me, post.x, post.y, post.z, BotMind::kPostCm * 0.5, mind.speed_cm_s);
            return {};
        case State::Patrol: {
            if (mind.route.empty()) return {};
            if (mind.route_at >= mind.route.size()) mind.route_at = 0;
            const auto& point = mind.route[mind.route_at];
            if (flat(sense.me.x, sense.me.y, point[0], point[1]) > BotMind::kRouteCm) {
                mind.paused_s = 0;
                return walk_toward(sense.me, point[0], point[1], point[2], BotMind::kRouteCm * 0.5, mind.speed_cm_s);
            }
            mind.paused_s += dt_s;
            if (mind.paused_s >= mind.pause_s) {
                mind.paused_s = 0;
                if (mind.route_at + 1 < mind.route.size()) ++mind.route_at;
                else if (mind.loop) mind.route_at = 0;
            }
            return {};
        }
        case State::Idle: {
            // Turned to the nearest player standing by.
            const BotMindSense::Ally* look = nullptr;
            for (const auto& ally : sense.allies)
                if (!ally.bot && !ally.dead && flat(sense.me, ally.at) <= BotMind::kIdleLookCm &&
                    (!look || flat(sense.me, ally.at) < flat(sense.me, look->at)))
                    look = &ally;
            if (!look) return {};
            const double yaw = world::heading_deg(look->at.x - sense.me.x, look->at.y - sense.me.y);
            if (yaw_apart(sense.me.yaw, yaw) > 20.0) return face(yaw);
            return {};
        }
        default: return {};
    }
}

}  // namespace aoc::net
