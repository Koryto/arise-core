#include "net/bot_orders.h"

#include "net/bot_mind.h"
#include "net/bot_poi.h"
#include "stats/stat_sheet.h"
#include "util/json_file.h"
#include "util/tick_schedule.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <string_view>
#include <set>

namespace aoc::net {

namespace {

double flat(double ax, double ay, double bx, double by) { return std::hypot(bx - ax, by - ay); }

bool lower_starts(const std::string& text, const std::string& prefix) {
    return text.size() >= prefix.size() && stats::ci_equals(text.substr(0, prefix.size()), prefix);
}

/// How far apart two yaws are, 0..180 degrees.
double yaw_apart(double a, double b) {
    const double d = std::fmod(std::abs(a - b), 360.0);
    return d > 180.0 ? 360.0 - d : d;
}

std::string utc_now() {
    const auto now = std::chrono::system_clock::now();
    const auto t = std::chrono::system_clock::to_time_t(now);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char text[32];
    std::snprintf(text, sizeof(text), "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", tm.tm_year + 1900, tm.tm_mon + 1,
                  tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, static_cast<int>(ms));
    return text;
}

nlohmann::json point(double x, double y, double z) {
    return nlohmann::json::array({std::lround(x), std::lround(y), std::lround(z)});
}

}  // namespace

const char* bot_verb_name(BotVerb verb) {
    switch (verb) {
        case BotVerb::Move: return "move";
        case BotVerb::Follow: return "follow";
        case BotVerb::Stop: return "stop";
        case BotVerb::Face: return "face";
        case BotVerb::Teleport: return "teleport";
        case BotVerb::Fight: return "fight";
        case BotVerb::SetBehaviour: return "set_behaviour";
        case BotVerb::SetRole: return "set_role";
        case BotVerb::Cast: return "cast";
        case BotVerb::JoinParty: return "join_party";
        case BotVerb::LeaveParty: return "leave_party";
        case BotVerb::Say: return "say";
    }
    return "?";
}

std::variant<BotOrder, std::string> parse_bot_order(const nlohmann::json& json) {
    if (!json.is_object()) return std::string("an order is a JSON object");
    BotOrder out;
    const std::pair<const char*, std::string*> fields[] = {
        {"id", &out.id}, {"who", &out.who}, {"target", &out.target}, {"by", &out.by}, {"gm", &out.gm},
        {"place", &out.place}};
    for (const auto& [field, into] : fields) {
        if (!json.contains(field)) continue;
        if (!json.at(field).is_string()) return std::string(field) + " is not a string";
        *into = json.at(field).get<std::string>();
    }
    if (out.who.empty()) return std::string("no who (a logged-in player bot's name)");
    if (json.contains("after")) return std::string("after is not done for bot orders yet");
    const std::string verb = json.contains("verb") && json.at("verb").is_string() ? json.at("verb").get<std::string>() : "";
    bool known = false;
    for (auto one : {BotVerb::Move, BotVerb::Follow, BotVerb::Stop, BotVerb::Face, BotVerb::Teleport, BotVerb::Fight,
                     BotVerb::SetBehaviour, BotVerb::SetRole, BotVerb::Cast, BotVerb::JoinParty, BotVerb::LeaveParty,
                     BotVerb::Say})
        if (stats::ci_equals(verb, bot_verb_name(one))) {
            out.verb = one;
            known = true;
        }
    if (!known)
        return "unknown verb \"" + verb +
               "\": move, follow, stop, face, teleport, fight, set_behaviour, set_role, cast, join_party, leave_party, say";
    const std::pair<const char*, std::string*> words[] = {
        {"behaviour", &out.behaviour}, {"formation", &out.formation}, {"role", &out.role}, {"ability", &out.ability},
        {"text", &out.text}};
    for (const auto& [field, into] : words) {
        if (!json.contains(field)) continue;
        if (!json.at(field).is_string()) return std::string(field) + " is not a string";
        *into = json.at(field).get<std::string>();
    }
    for (const auto& [field, into] : {std::pair<const char*, bool*>{"loop", &out.loop}}) {
        if (!json.contains(field)) continue;
        if (!json.at(field).is_boolean()) return std::string(field) + " is true or false";
        *into = json.at(field).get<bool>();
    }
    if (json.contains("assist")) {
        if (!json.at("assist").is_boolean()) return std::string("assist is true or false");
        out.assist = json.at("assist").get<bool>();
    }
    if (json.contains("route")) {
        const auto& route = json.at("route");
        if (!route.is_array()) return std::string("route is a list of [x, y, z] points");
        for (const auto& point : route) {
            if (!point.is_array() || point.size() != 3 ||
                !std::all_of(point.begin(), point.end(), [](const auto& v) { return v.is_number(); }))
                return std::string("route is a list of [x, y, z] points");
            out.route.push_back({point[0].get<double>(), point[1].get<double>(), point[2].get<double>()});
        }
    }
    if (json.contains("to")) {
        const auto& to = json.at("to");
        if (!to.is_array() || to.size() != 3 || !std::all_of(to.begin(), to.end(), [](const auto& v) { return v.is_number(); }))
            return std::string("to is not three numbers");
        out.to = std::array<double, 3>{to[0].get<double>(), to[1].get<double>(), to[2].get<double>()};
    }
    const auto number = [&](const char* field, double low, double high, double& into) -> std::optional<std::string> {
        if (!json.contains(field)) return std::nullopt;
        if (!json.at(field).is_number()) return std::string(field) + " is not a number";
        const double value = json.at(field).get<double>();
        if (!(value >= low && value <= high)) {
            char text[96];
            std::snprintf(text, sizeof(text), "%s outside %g..%g", field, low, high);
            return std::string(text);
        }
        into = value;
        return std::nullopt;
    };
    if (out.verb == BotVerb::Follow || (out.verb == BotVerb::SetBehaviour && stats::ci_equals(out.behaviour, "follow"))) out.stop_m = 3.0;
    if (auto bad = number("stop_m", 0.5, 50, out.stop_m)) return *bad;
    if (auto bad = number("timeout_s", 1, 600, out.timeout_s)) return *bad;
    if (auto bad = number("speed_cm_s", 100, 1500, out.speed_cm_s)) return *bad;
    if (auto bad = number("reach_m", 0.5, 40, out.reach_m)) return *bad;
    if (auto bad = number("radius_m", 1, 100, out.radius_m)) return *bad;
    if (auto bad = number("spacing_m", 0.5, 20, out.spacing_m)) return *bad;
    if (auto bad = number("pause_s", 0, 120, out.pause_s)) return *bad;
    double slot = out.slot, of = out.of;
    if (auto bad = number("slot", 1, 8, slot)) return *bad;
    if (auto bad = number("of", 1, 8, of)) return *bad;
    out.slot = static_cast<int>(slot);
    out.of = std::max(out.slot, static_cast<int>(of));
    if (json.contains("yaw")) {
        if (!json.at("yaw").is_number()) return std::string("yaw is not a number");
        out.yaw = json.at("yaw").get<double>();
    }
    switch (out.verb) {
        case BotVerb::Move:
        case BotVerb::Teleport:
            if (!out.to && out.target.empty() && out.place.empty())
                return std::string(bot_verb_name(out.verb)) + " needs to [x, y, z], a target or a place";
            break;
        case BotVerb::Follow:
            if (out.target.empty()) return std::string("follow needs a target (a character's name, or me)");
            break;
        case BotVerb::Face:
            if (!out.yaw && out.target.empty()) return std::string("face needs a yaw or a target");
            break;
        case BotVerb::Fight:
            if (out.target.empty()) out.target = "nearest";
            break;
        case BotVerb::Stop:
            break;
        case BotVerb::SetBehaviour: {
            const auto behaviour = bot_behaviour_from(out.behaviour);
            if (!behaviour) return "set_behaviour needs a behaviour: idle, follow, guard, patrol";
            if (*behaviour == BotBehaviour::Patrol && out.route.empty() && out.place.empty())
                return std::string("patrol needs a route of points or a place");
            if (*behaviour == BotBehaviour::Follow && out.target.empty()) out.target = "me";
            if (!out.formation.empty() && !stats::ci_equals(out.formation, "line") && !stats::ci_equals(out.formation, "column") &&
                !stats::ci_equals(out.formation, "wedge") && !stats::ci_equals(out.formation, "circle"))
                return std::string("formation is line, column, wedge or circle");
            break;
        }
        case BotVerb::SetRole:
            if (out.role.empty()) return std::string("set_role needs a role: tank, healer, support, damage or auto");
            break;
        case BotVerb::Cast:
            if (out.ability.empty()) return std::string("cast needs an ability");
            if (out.target.empty()) out.target = "self";
            break;
        case BotVerb::JoinParty:
            if (out.target.empty()) out.target = "me";
            break;
        case BotVerb::LeaveParty:
            break;
        case BotVerb::Say: {
            const auto first = out.text.find_first_not_of(" \t");
            if (first == std::string::npos) return std::string("say needs a text");
            if (out.text.size() > kBotSayMost) return "say's text is longer than " + std::to_string(kBotSayMost);
            if (out.text[first] == '!') return std::string("say's text may not be a ! command");
            break;
        }
    }
    return out;
}

double bot_step_z(double z_now, std::optional<double> ground_now, std::optional<double> ground_next,
                  std::optional<double> goal_z, double fraction) {
    if (ground_next && (world::on_landscape(z_now, ground_now, world::kPlayerStandingHeightCm) ||
                        (goal_z && world::on_landscape(*goal_z, ground_next, world::kPlayerStandingHeightCm))))
        return *ground_next + world::kPlayerStandingHeightCm;
    if (goal_z) return z_now + (*goal_z - z_now) * std::clamp(fraction, 0.0, 1.0);
    return z_now;
}

BotMoveAction bot_move_step(BotMover& mover, const BotPlace& me, const std::optional<BotPlace>& leader, double dt_s) {
    using Kind = BotMoveAction::Kind;
    mover.elapsed_s += dt_s;
    BotMoveAction out;
    if (mover.verb == BotVerb::Move) {
        const double distance = flat(me.x, me.y, mover.goal[0], mover.goal[1]);
        if (distance <= mover.stop_cm) {
            out.kind = Kind::Arrived;
            out.x = me.x, out.y = me.y, out.z = me.z;
            return out;
        }
        if (mover.elapsed_s > mover.timeout_s) {
            out.kind = Kind::Failed;
            out.reason = "timeout";
            return out;
        }
        const double fraction = std::min(mover.speed_cm_s * dt_s, distance) / distance;
        out.kind = Kind::Walk;
        out.x = me.x + (mover.goal[0] - me.x) * fraction;
        out.y = me.y + (mover.goal[1] - me.y) * fraction;
        out.z = me.z + (mover.goal[2] - me.z) * fraction;
        out.yaw = world::heading_deg(mover.goal[0] - me.x, mover.goal[1] - me.y);
        return out;
    }

    // Follow.
    if (!leader) {
        out.kind = Kind::Failed;
        out.reason = "target_lost";
        return out;
    }
    if (mover.leader_seen && flat(leader->x, leader->y, mover.leader_seen->x, mover.leader_seen->y) > BotMover::kLeaderJumpCm)
        mover.trail.clear();
    mover.leader_seen = *leader;
    if (mover.trail.empty() || flat(leader->x, leader->y, mover.trail.back()[0], mover.trail.back()[1]) >= BotMover::kTrailStepCm) {
        mover.trail.push_back({leader->x, leader->y, leader->z});
        if (mover.trail.size() > BotMover::kTrailMost) mover.trail.pop_front();
    }
    const double gap = flat(me.x, me.y, leader->x, leader->y);
    if (gap > BotMover::kCatchUpCm) {
        // Beside the leader, two metres behind him, rather than a long run in the open.
        constexpr double kPi = 3.14159265358979323846;
        mover.trail.clear();
        mover.standing = true;
        out.kind = Kind::Teleport;
        out.x = leader->x - std::cos(leader->yaw * kPi / 180.0) * 200.0;
        out.y = leader->y - std::sin(leader->yaw * kPi / 180.0) * 200.0;
        out.z = leader->z;
        out.yaw = leader->yaw;
        return out;
    }
    // The newest footstep it already stands on ends every older one: it never walks back over a loop.
    for (size_t i = mover.trail.size(); i-- > 0;)
        if (flat(me.x, me.y, mover.trail[i][0], mover.trail[i][1]) < BotMover::kTrailStepCm) {
            mover.trail.erase(mover.trail.begin(), mover.trail.begin() + static_cast<std::ptrdiff_t>(i) + 1);
            break;
        }
    // How far it is to him along his footsteps: round a corner that is more than the straight gap, so a follower
    // there does not stop (and then cut the corner) while he is still near in a straight line.
    double path = 0;
    std::array<double, 2> from{me.x, me.y};
    for (const auto& step : mover.trail) {
        path += flat(from[0], from[1], step[0], step[1]);
        from = {step[0], step[1]};
    }
    path += flat(from[0], from[1], leader->x, leader->y);
    if (path <= mover.stop_cm + (mover.standing ? BotMover::kRestartCm : 0.0)) {
        mover.standing = true;
        mover.trail.clear();   // with the leader: what he walked before is behind it
        if (yaw_apart(me.yaw, leader->yaw) > BotMover::kTurnDeg) {
            out.kind = Kind::Face;
            out.yaw = leader->yaw;
        }
        return out;
    }
    mover.standing = false;
    const double speed = mover.speed_cm_s * (path > mover.stop_cm + BotMover::kHurryCm ? BotMover::kHurryFactor : 1.0);
    // Never further along his footsteps than leaves its stop distance (less a tenth, so it does settle) to him.
    double budget = std::min(speed * dt_s, path - mover.stop_cm * 0.9);
    std::array<double, 3> at{me.x, me.y, me.z};
    while (budget > 0) {
        const std::array<double, 3> next = mover.trail.empty() ? std::array<double, 3>{leader->x, leader->y, leader->z}
                                                               : mover.trail.front();
        const double distance = flat(at[0], at[1], next[0], next[1]);
        if (distance <= budget) {
            at = next;
            budget -= distance;
            if (mover.trail.empty()) break;
            mover.trail.pop_front();
        } else {
            const double fraction = budget / distance;
            for (int k = 0; k < 3; ++k) at[k] += (next[k] - at[k]) * fraction;
            budget = 0;
        }
    }
    if (flat(at[0], at[1], me.x, me.y) < 0.5) return out;
    out.kind = Kind::Walk;
    out.x = at[0], out.y = at[1], out.z = at[2];
    out.yaw = world::heading_deg(at[0] - me.x, at[1] - me.y);
    return out;
}

BotOrders::BotOrders(IBotOrdersSink& sink, std::optional<std::filesystem::path> data_directory,
                     std::vector<std::filesystem::path> roles_files, std::vector<std::filesystem::path> poi_files)
    : sink_(sink), dir_(std::move(data_directory)), run_utc_(utc_now()), roles_files_(std::move(roles_files)) {
    for (const auto& file : poi_files) {
        std::error_code error;
        if (!std::filesystem::exists(file, error) || error) continue;
        try {
            if (auto book = BotPoiBook::load(file)) {
                sink_.log("[BotOrders] poi book " + file.string() + ": " + std::to_string(book->towns.size()) + " towns");
                pois_ = std::make_unique<BotPoiBook>(std::move(*book));
                break;
            }
        } catch (const std::exception& ex) {
            sink_.log("[BotOrders] " + file.string() + " is not used: " + std::string(ex.what()));
        }
    }
    if (!dir_) return;
    std::error_code error;
    std::filesystem::create_directories(*dir_ / kInbox, error);
    if (error) sink_.log(std::string("[BotOrders] ") + (*dir_ / kInbox).string() + " could not be made: " + error.message());
}

BotOrders::~BotOrders() = default;

const BotMind* BotOrders::mind(const std::string& bot) const {
    const auto it = minds_.find(bot);
    return it == minds_.end() ? nullptr : it->second.get();
}

std::optional<BotRoleTable> BotOrders::table_for(const std::string& class_name, const std::string& role,
                                                 std::string& role_out) const {
    if (!roles_) return std::nullopt;
    role_out = role;
    if (stats::ci_equals(role, "auto")) {
        role_out.clear();
        for (const auto& [cls, fallback] : roles_->default_role)
            if (stats::ci_equals(cls, class_name)) role_out = fallback;
    }
    const auto* table = roles_->find(class_name, role_out);
    if (!table) return std::nullopt;
    role_out = table->role;
    return *table;
}

void BotOrders::use_roles(const BotRoleBook& book) {
    roles_ = std::make_unique<BotRoleBook>(book);
    for (const auto& bot : sink_.bots()) {
        const auto it = minds_.find(bot.name);
        if (it == minds_.end()) continue;
        auto& mind = *it->second;
        std::string role;
        mind.table = table_for(bot.class_name, mind.role.empty() ? "auto" : mind.role, role);
        if (!mind.table) mind.table = table_for(bot.class_name, "auto", role);
        mind.role = mind.table ? role : std::string();
    }
}

void BotOrders::read_roles(Clock::time_point now) {
    if (roles_files_.empty()) return;
    if (roles_at_ != Clock::time_point{} && now - roles_at_ < kRolesPeriod) return;
    roles_at_ = now;
    std::error_code error;
    const auto file = std::find_if(roles_files_.begin(), roles_files_.end(), [&](const auto& path) {
        return std::filesystem::is_regular_file(path, error);
    });
    if (file == roles_files_.end()) return;
    const auto written = std::filesystem::last_write_time(*file, error);
    if (error || (roles_ && *file == roles_read_ && written == roles_written_)) return;
    roles_written_ = written;
    roles_read_ = *file;
    try {
        std::ifstream input(*file);
        auto parsed = parse_bot_roles(nlohmann::json::parse(input));
        if (const auto* why = std::get_if<std::string>(&parsed)) {
            sink_.log("[BotMind] " + file->string() + " is not used: " + *why);
            return;
        }
        const auto& book = std::get<BotRoleBook>(parsed);
        use_roles(book);
        sink_.log("[BotMind] role book " + file->string() + ": " + std::to_string(book.tables.size()) + " classes");
    } catch (const std::exception& ex) {
        sink_.log("[BotMind] " + file->string() + " could not be read: " + ex.what());
    }
}

void BotOrders::tick(Clock::time_point now) {
    read_roles(now);
    if (stepped_at_ == Clock::time_point{}) stepped_at_ = now;
    if (now - stepped_at_ >= kStepPeriod) {
        const double dt_s = std::min(0.25, std::chrono::duration<double>(now - stepped_at_).count());
        stepped_at_ = now;
        step(now, dt_s);
    }
    // The minds every pass, not only on a step: each thinks on its own phase (`think`), so a pass holds a share of them
    // rather than a third of a swarm every 50 ms (up to 18 ms in one pass at 600 bots, docs/load-test.md).
    think(now, std::chrono::duration<double>(kThinkPeriod).count());
    if (!dir_) return;
    try {
        if (now - polled_at_ >= kInboxPeriod) {
            polled_at_ = now;
            poll_inbox(now);
        }
        if (now - status_at_ >= kStatusPeriod) {
            status_at_ = now;
            util::write_json_file(*dir_ / kStatus, status_json(utc_now()));
        }
    } catch (const std::exception& ex) {
        if (!warned_) sink_.log(std::string("[BotOrders] inbox or status file failed (said once): ") + ex.what());
        warned_ = true;
    }
}

void BotOrders::poll_inbox(Clock::time_point now) {
    std::error_code error;
    const auto inbox = *dir_ / kInbox;
    if (!std::filesystem::is_directory(inbox, error)) return;
    std::vector<std::filesystem::path> requests;
    for (const auto& entry : std::filesystem::directory_iterator(inbox, error))
        if (entry.is_regular_file() && entry.path().extension() == ".json") requests.push_back(entry.path());
    std::sort(requests.begin(), requests.end());
    for (const auto& request : requests) {
        // Out of the inbox before it runs: an order is never taken twice.
        const auto done = request.string() + ".done";
        std::filesystem::rename(request, done, error);
        if (error) continue;
        nlohmann::json result;
        try {
            std::ifstream input(done);
            result = answer(nlohmann::json::parse(input), now);
        } catch (const std::exception& ex) {
            result = {{"ok", false}, {"error", ex.what()}};
        }
        try {
            util::write_json_file(request.string() + ".result", result);
        } catch (const std::exception& ex) {
            sink_.log("[BotOrders] " + request.string() + " could not be answered: " + ex.what());
        }
    }
}

nlohmann::json BotOrders::answer(const nlohmann::json& asked, Clock::time_point now) {
    nlohmann::json answers = nlohmann::json::array();
    if (asked.is_object() && asked.contains("orders")) {
        if (!asked.at("orders").is_array()) return {{"ok", false}, {"error", "orders is not a list"}};
        for (const auto& one : asked.at("orders")) answers.push_back(accept(one, now));
    } else {
        answers.push_back(accept(asked, now));
    }
    return {{"ok", true}, {"orders", answers}};
}

std::optional<std::string> BotOrders::bot_named(const std::string& name) {
    for (const auto& bot : sink_.bots())
        if (stats::ci_equals(bot.name, name)) return bot.name;
    return std::nullopt;
}

std::string BotOrders::resolve(const std::string& target, const std::string& gm) {
    if (!stats::ci_equals(target, "me")) return target;
    // "me" is a person. A tool with ClericBot chosen as its character, and a squad told to follow
    // "me" followed ClericBot, who stood still.
    if (!gm.empty() && !bot_named(gm)) return gm;
    return sink_.only_player().value_or(target);
}

nlohmann::json BotOrders::accept(const nlohmann::json& one, Clock::time_point now) {
    const std::string asked_id = one.is_object() && one.contains("id") && one.at("id").is_string() ? one.at("id").get<std::string>() : "";
    const std::string asked_who = one.is_object() && one.contains("who") && one.at("who").is_string() ? one.at("who").get<std::string>() : "";
    const auto refuse = [&](const std::string& id, const std::string& who, const std::string& why) {
        emit(now, id, who, "refused", {{"reason", why}});
        return nlohmann::json{{"id", id}, {"accepted", false}, {"reason", why}};
    };
    auto parsed = parse_bot_order(one);
    if (const auto* why = std::get_if<std::string>(&parsed)) return refuse(asked_id, asked_who, *why);
    auto order = std::get<BotOrder>(std::move(parsed));
    if (order.id.empty()) order.id = "b-" + std::to_string(++minted_);
    const auto bot = bot_named(order.who);
    if (!bot) return refuse(order.id, order.who, "not a bot: " + order.who + " is not a logged-in player bot");
    order.who = *bot;
    const auto look = sink_.look(*bot);
    if (!look) return refuse(order.id, *bot, *bot + " is not standing in the world");
    if (!order.place.empty()) {
        // A real place from net/bot_poi.h instead of a raw `to`/`route`; only Move, Teleport and a Patrol's route
        // take one (parse_bot_order already refused any other verb with neither a route nor a target).
        if (!pois_) return refuse(order.id, *bot, "no bot_poi.json is loaded: " + order.place + " cannot be resolved");
        if (order.verb == BotVerb::Move || order.verb == BotVerb::Teleport) {
            auto resolved = resolve_bot_place(*pois_, order.place, look->at);
            if (const auto* why = std::get_if<std::string>(&resolved)) return refuse(order.id, *bot, *why);
            order.to = std::get<std::array<double, 3>>(resolved);
        } else if (order.verb == BotVerb::SetBehaviour && bot_behaviour_from(order.behaviour) == BotBehaviour::Patrol) {
            auto resolved = resolve_bot_patrol(*pois_, order.place);
            if (const auto* why = std::get_if<std::string>(&resolved)) return refuse(order.id, *bot, *why);
            order.route = std::get<std::vector<std::array<double, 3>>>(resolved);
        } else {
            return refuse(order.id, *bot, "place is only for move, teleport and a patrol's route");
        }
    }
    const std::string target = resolve(order.target, order.gm);
    std::optional<BotPlace> target_at;
    if (!target.empty() && order.verb != BotVerb::Fight && order.verb != BotVerb::Cast) {
        if (stats::ci_equals(target, "me")) return refuse(order.id, *bot, "me needs a gm (whose me), and more than one player is in the world");
        if (stats::ci_equals(target, *bot)) return refuse(order.id, *bot, *bot + " cannot " + bot_verb_name(order.verb) + " itself");
        target_at = sink_.place(target);
        if (!target_at) return refuse(order.id, *bot, "no character called " + target + " is in the world");
    }
    const nlohmann::json extra = order.by.empty() ? nlohmann::json::object() : nlohmann::json{{"by", order.by}};
    sync_minds();
    BotMind* mind = minds_.count(*bot) ? minds_.at(*bot).get() : nullptr;
    const auto take_over = [&] {
        if (running_.count(*bot)) end(*bot, "replaced", now, {{"by_order", order.id}});
        if (order.verb != BotVerb::Face && sink_.fighting(*bot)) sink_.stop_fight(*bot);
        if (mind) mind->ordered = false;
        glides_.erase(*bot);
    };
    std::string summary;
    switch (order.verb) {
        case BotVerb::Stop: {
            if (running_.count(*bot)) end(*bot, "cancelled", now, {{"by_order", order.id}});
            if (sink_.fighting(*bot)) sink_.stop_fight(*bot);
            glides_.erase(*bot);
            if (mind) {
                mind->behaviour = BotBehaviour::Idle;
                mind->state = BotMind::State::Idle;
                mind->ordered = false;
                mind->engaged.clear();
            }
            emit(now, order.id, *bot, "accepted", extra);
            emit(now, order.id, *bot, "finished");
            summary = *bot + " stops";
            break;
        }
        case BotVerb::Face: {
            const double yaw = order.yaw ? *order.yaw : world::heading_deg(target_at->x - look->at.x, target_at->y - look->at.y);
            sink_.put(*bot, look->at.x, look->at.y, look->at.z, yaw, true);
            emit(now, order.id, *bot, "accepted", extra);
            emit(now, order.id, *bot, "finished", {{"yaw", std::lround(yaw)}});
            summary = *bot + " faces " + (target.empty() ? std::to_string(std::lround(yaw)) + " degrees" : target);
            break;
        }
        case BotVerb::Teleport: {
            take_over();
            BotPlace to = look->at;
            if (order.to) {
                to.x = (*order.to)[0], to.y = (*order.to)[1], to.z = (*order.to)[2] + world::kPlayerStandingHeightCm;
            } else {
                // A metre and a half behind the one it is put beside, facing the same way.
                constexpr double kPi = 3.14159265358979323846;
                to = *target_at;
                to.x -= std::cos(to.yaw * kPi / 180.0) * 150.0;
                to.y -= std::sin(to.yaw * kPi / 180.0) * 150.0;
            }
            sink_.put(*bot, to.x, to.y, to.z, order.yaw.value_or(to.yaw), true);
            emit(now, order.id, *bot, "accepted", extra);
            emit(now, order.id, *bot, "arrived", {{"at", point(to.x, to.y, to.z)}});
            emit(now, order.id, *bot, "finished");
            summary = *bot + " is put at (" + std::to_string(std::lround(to.x)) + ", " + std::to_string(std::lround(to.y)) + ", " +
                      std::to_string(std::lround(to.z)) + ")";
            break;
        }
        case BotVerb::Move:
        case BotVerb::Follow: {
            take_over();
            Running run;
            run.order = order;
            run.order.target = target;
            run.mover.verb = order.verb;
            run.mover.stop_cm = order.stop_m * 100.0;
            run.mover.speed_cm_s = order.speed_cm_s;
            run.mover.timeout_s = order.timeout_s;
            if (order.verb == BotVerb::Move)
                run.mover.goal = order.to ? std::array<double, 3>{(*order.to)[0], (*order.to)[1], (*order.to)[2] + world::kPlayerStandingHeightCm}
                                          : std::array<double, 3>{target_at->x, target_at->y, target_at->z};
            running_[*bot] = std::move(run);
            emit(now, order.id, *bot, "accepted", extra);
            if (order.verb == BotVerb::Move) {
                const auto& goal = running_[*bot].mover.goal;
                emit(now, order.id, *bot, "started", {{"to", point(goal[0], goal[1], goal[2])}});
                summary = *bot + " walks to (" + std::to_string(std::lround(goal[0])) + ", " + std::to_string(std::lround(goal[1])) + ")";
            } else {
                emit(now, order.id, *bot, "started", {{"target", target}});
                summary = *bot + " follows " + target;
            }
            break;
        }
        case BotVerb::Fight: {
            if (mind && mind->table) {
                // Its role rules, in its own mind: the target first (a creature near it, alive).
                std::string creature = order.target;
                if (lower_starts(creature, "target_of:")) {
                    const std::string whose = resolve(creature.substr(10), order.gm);
                    const auto selected = sink_.selected_creature(whose);
                    if (!selected) return refuse(order.id, *bot, whose + " has no creature selected");
                    creature = *selected;
                }
                const auto sense = sink_.mind_sense(*bot, kSenseCm);
                const bool any = stats::ci_equals(creature, "nearest");
                const BotMindSense::Enemy* found = nullptr;
                if (sense)
                    for (const auto& enemy : sense->enemies) {
                        if (!enemy.alive) continue;
                        const double distance = flat(sense->me.x, sense->me.y, enemy.at.x, enemy.at.y);
                        if (any ? (!found || distance < flat(sense->me.x, sense->me.y, found->at.x, found->at.y))
                                : stats::ci_equals(enemy.name, creature))
                            found = &enemy;
                    }
                if (!found) {
                    const std::string what = any ? std::string("no living creature") : "no living creature " + creature;
                    return refuse(order.id, *bot, what + " within " + std::to_string(static_cast<int>(kSenseCm / 100)) + " m of " + *bot);
                }
                creature = found->name;
                take_over();
                mind->ordered = true;
                mind->ordered_end.clear();
                mind->engaged = creature;
                mind->state = BotMind::State::Fight;
                Running run;
                run.order = order;
                run.order.target = creature;
                run.by_mind = true;
                running_[*bot] = std::move(run);
                emit(now, order.id, *bot, "accepted", extra);
                emit(now, order.id, *bot, "started", {{"target", creature}, {"role", mind->table->role}});
                summary = *bot + " fights " + creature + " as " + mind->table->role;
                break;
            }
            take_over();
            if (!sink_.start_fight(*bot, order.target, order.reach_m))
                return refuse(order.id, *bot, "the fight did not start (the server's [Bot] line says why)");
            Running run;
            run.order = order;
            running_[*bot] = std::move(run);
            emit(now, order.id, *bot, "accepted", extra);
            emit(now, order.id, *bot, "started", {{"target", order.target}});
            summary = *bot + " fights " + order.target;
            break;
        }
        case BotVerb::SetBehaviour: {
            if (!mind) return refuse(order.id, *bot, *bot + " has no mind yet");
            const auto behaviour = *bot_behaviour_from(order.behaviour);
            take_over();
            mind->behaviour = behaviour;
            mind->leader.clear();
            mind->formation.clear();
            mind->route.clear();
            mind->route_at = 0;
            mind->paused_s = 0;
            mind->follow = BotMover{};
            mind->leader_seen.reset();
            mind->assist = order.assist.value_or(true);
            mind->speed_cm_s = order.speed_cm_s;
            nlohmann::json said = {{"behaviour", bot_behaviour_name(behaviour)}};
            switch (behaviour) {
                case BotBehaviour::Follow:
                    mind->leader = target;
                    mind->stop_cm = order.stop_m * 100.0;
                    mind->formation = order.formation;
                    mind->slot = order.slot;
                    mind->of = order.of;
                    mind->spacing_cm = order.spacing_m * 100.0;
                    summary = *bot + " follows " + target;
                    if (!order.formation.empty())
                        summary += " in a " + order.formation + ", slot " + std::to_string(order.slot) + " of " + std::to_string(order.of);
                    said["target"] = target;
                    if (!order.formation.empty()) {
                        said["formation"] = order.formation;
                        said["slot"] = order.slot;
                    }
                    break;
                case BotBehaviour::Guard:
                    mind->radius_cm = (order.radius_m > 0 ? order.radius_m : 10.0) * 100.0;
                    if (target_at) {
                        mind->leader = target;
                        summary = *bot + " guards " + target;
                    } else {
                        mind->post = order.to ? std::array<double, 3>{(*order.to)[0], (*order.to)[1], (*order.to)[2] + world::kPlayerStandingHeightCm}
                                              : std::array<double, 3>{look->at.x, look->at.y, look->at.z};
                        summary = *bot + " guards (" + std::to_string(std::lround(mind->post[0])) + ", " +
                                  std::to_string(std::lround(mind->post[1])) + ")";
                    }
                    break;
                case BotBehaviour::Patrol:
                    mind->radius_cm = (order.radius_m > 0 ? order.radius_m : 8.0) * 100.0;
                    for (const auto& point : order.route)
                        mind->route.push_back({point[0], point[1], point[2] + world::kPlayerStandingHeightCm});
                    mind->loop = order.loop;
                    mind->pause_s = order.pause_s;
                    summary = *bot + " patrols " + std::to_string(order.route.size()) + " points" + (order.loop ? " in a loop" : "");
                    break;
                case BotBehaviour::Idle:
                    summary = *bot + " stands";
                    break;
            }
            emit(now, order.id, *bot, "accepted", extra);
            emit(now, order.id, *bot, "finished", said);
            break;
        }
        case BotVerb::SetRole: {
            if (!mind) return refuse(order.id, *bot, *bot + " has no mind yet");
            std::string class_name, role;
            for (const auto& one : sink_.bots())
                if (one.name == *bot) class_name = one.class_name;
            auto table = table_for(class_name, order.role, role);
            if (!table)
                return refuse(order.id, *bot, roles_ ? "no " + order.role + " rules for " + class_name + " in the role book"
                                                     : std::string("no role book (bot_roles.json) on this server"));
            mind->table = std::move(table);
            mind->role = role;
            emit(now, order.id, *bot, "accepted", extra);
            emit(now, order.id, *bot, "finished", {{"role", role}});
            summary = *bot + " is a " + role;
            break;
        }
        case BotVerb::Cast: {
            if (!sink_.press(*bot, order.ability, target))
                return refuse(order.id, *bot, order.ability + " could not be aimed at " + target);
            emit(now, order.id, *bot, "accepted", extra);
            emit(now, order.id, *bot, "pressed", {{"ability", order.ability}, {"target", target}});
            emit(now, order.id, *bot, "finished");
            summary = *bot + " casts " + order.ability + " at " + target;
            break;
        }
        case BotVerb::JoinParty: {
            if (const auto why = sink_.join_party(*bot, target); !why.empty()) return refuse(order.id, *bot, why);
            emit(now, order.id, *bot, "accepted", extra);
            emit(now, order.id, *bot, "joined", {{"leader", target}});
            emit(now, order.id, *bot, "finished");
            sink_.log("[BotOrders] " + *bot + " joins " + target + "'s party");
            speak(now, *bot, "party-join", "Joining your party, " + target + ".");
            summary = *bot + " joins " + target + "'s party";
            break;
        }
        case BotVerb::LeaveParty: {
            if (const auto why = sink_.leave_party(*bot); !why.empty()) return refuse(order.id, *bot, why);
            emit(now, order.id, *bot, "accepted", extra);
            emit(now, order.id, *bot, "left");
            emit(now, order.id, *bot, "finished");
            sink_.log("[BotOrders] " + *bot + " leaves the party");
            speak(now, *bot, "party-leave", "Leaving the party.");
            summary = *bot + " leaves the party";
            break;
        }
        case BotVerb::Say: {
            const auto heard = sink_.say(*bot, order.text);
            if (!heard) return refuse(order.id, *bot, *bot + " could not speak (no character session)");
            emit(now, order.id, *bot, "accepted", extra);
            emit(now, order.id, *bot, "said", {{"text", order.text}, {"heard_by", *heard}});
            emit(now, order.id, *bot, "finished");
            sink_.log("[BotMind] " + *bot + " says: " + order.text);
            summary = *bot + " says \"" + order.text + "\" (" + std::to_string(*heard) + " heard it)";
            break;
        }
    }
    return {{"id", order.id}, {"accepted", true}, {"summary", summary}};
}

void BotOrders::step(Clock::time_point now, double dt_s) {
    using Kind = BotMoveAction::Kind;
    for (auto it = running_.begin(); it != running_.end();) {
        const std::string bot = it->first;
        auto& run = it->second;
        const auto next = std::next(it);
        if (!bot_named(bot)) {
            end(bot, "failed", now, {{"reason", "bot_gone"}});
            it = next;
            continue;
        }
        if (run.order.verb == BotVerb::Fight) {
            if (run.by_mind) {
                const auto mind = minds_.find(bot);
                if (mind == minds_.end() || !mind->second->ordered) {
                    const std::string why = mind == minds_.end() ? std::string("bot_gone") : mind->second->ordered_end;
                    if (why == "target_dead") emit(now, run.order.id, bot, "target_dead", {{"target", run.order.target}});
                    end(bot, "finished", now,
                        why.empty() || why == "target_dead" ? nlohmann::json::object() : nlohmann::json{{"reason", why}});
                }
            } else if (!sink_.fighting(bot)) {
                end(bot, "finished", now);
            }
            it = next;
            continue;
        }
        if (sink_.fighting(bot)) {   // a `!bot fight` typed or sent while it walked
            end(bot, "replaced", now, {{"by", "fight"}});
            it = next;
            continue;
        }
        const auto look = sink_.look(bot);
        if (!look) {
            it = next;
            continue;
        }
        if (look->dead) {
            end(bot, "failed", now, {{"reason", "bot_dead"}});
            it = next;
            continue;
        }
        // Stunned, asleep or rooted: its order waits, as a held player's keys do nothing.
        if (look->cannot_act || look->cannot_move) {
            it = next;
            continue;
        }
        std::optional<BotPlace> leader;
        if (run.order.verb == BotVerb::Follow) leader = sink_.place(run.order.target);
        const auto action = bot_move_step(run.mover, look->at, leader, dt_s);
        run.moving = action.kind == Kind::Walk;
        switch (action.kind) {
            case Kind::Walk: sink_.put(bot, action.x, action.y, action.z, action.yaw, false); break;
            case Kind::Face: sink_.put(bot, look->at.x, look->at.y, look->at.z, action.yaw, true); break;
            case Kind::Teleport:
                sink_.put(bot, action.x, action.y, action.z, action.yaw, true);
                emit(now, run.order.id, bot, "teleported", {{"at", point(action.x, action.y, action.z)}, {"reason", "too far behind"}});
                break;
            case Kind::Arrived:
                emit(now, run.order.id, bot, "arrived", {{"at", point(action.x, action.y, action.z)}});
                end(bot, "finished", now);
                break;
            case Kind::Failed:
                if (action.reason == "target_lost") end(bot, "target_lost", now, {{"target", run.order.target}});
                else end(bot, "failed", now, {{"reason", action.reason}});
                break;
            case Kind::Wait: break;
        }
        it = next;
    }
    sync_minds();
    think(now, std::chrono::duration<double>(kThinkPeriod).count());
    glide(dt_s);
}

void BotOrders::sync_minds() {
    const auto bots = sink_.bots();
    // By name, not a walk over every bot for every mind: at a swarm's 600 bots that was 360 000 compares every 50 ms.
    std::set<std::string_view> present;
    for (const auto& bot : bots) present.insert(bot.name);
    for (auto it = minds_.begin(); it != minds_.end();) {
        if (!present.count(it->first)) {
            glides_.erase(it->first);
            walks_.erase(it->first);
            it = minds_.erase(it);
        } else {
            ++it;
        }
    }
    for (const auto& bot : bots) {
        if (minds_.count(bot.name)) continue;
        auto mind = std::make_unique<BotMind>();
        std::string role;
        mind->table = table_for(bot.class_name, "auto", role);
        if (mind->table) mind->role = role;
        minds_[bot.name] = std::move(mind);
    }
}

void BotOrders::think(Clock::time_point now, double dt_s) {
    using Kind = BotMindAction::Kind;
    for (auto& [bot, owned] : minds_) {
        auto& mind = *owned;
        // Each mind once a period, on its own phase of it: every mind's sense in one pass was a load test's spike of its own.
        if (!util::phased_due(mind.think_due, bot, now, kThinkPeriod)) continue;
        const auto run = running_.find(bot);
        // An order of its own (a walk, a follow) or a typed `!bot fight` drives it now; its mind waits.
        if ((run != running_.end() && !run->second.by_mind) || sink_.fighting(bot)) {
            glides_.erase(bot);
            continue;
        }
        if (!mind.set_up && roles_) {
            // What its rules need beyond its kit (the Summoner's pet bar), once.
            mind.set_up = true;
            std::string class_name;
            for (const auto& one : sink_.bots())
                if (one.name == bot) class_name = one.class_name;
            for (const auto& [cls, lines] : roles_->setup)
                if (stats::ci_equals(cls, class_name))
                    for (const auto& line : lines) {
                        sink_.run_line(bot, line);
                        sink_.log("[BotMind] " + bot + " setup: " + line);
                    }
        }
        // Stunned or asleep, it neither walks nor presses until it wears off.
        if (held(now, bot, sink_.look(bot))) {
            glides_.erase(bot);
            continue;
        }
        auto sense = sink_.mind_sense(bot, kSenseCm);
        if (!sense) continue;
        if (!sense->dead && sense->mana_pct < kManaLowPct && low_mana_.insert(bot).second)
            speak(now, bot, "mana", "Out of mana!");
        else if (sense->mana_pct > kManaBackPct)
            low_mana_.erase(bot);
        for (auto& ally : sense->allies) {
            const auto other = minds_.find(ally.name);
            if (other == minds_.end()) continue;
            ally.role = other->second->table ? other->second->table->role : std::string();
            if (other->second->state == BotMind::State::Fight) ally.target = other->second->engaged;
        }
        if (!mind.leader.empty()) sense->leader = sink_.place(mind.leader);
        const auto before = mind.state;
        const std::string engaged_before = mind.engaged;
        const auto action = mind_step(mind, *sense, dt_s);
        if (mind.state != before || (mind.state == BotMind::State::Fight && mind.engaged != engaged_before)) {
            nlohmann::json extra = {{"state", bot_mind_state_name(mind.state)}};
            if (mind.state == BotMind::State::Fight) extra["target"] = mind.engaged;
            emit(now, "", bot, "mind", extra, false);
            sink_.log("[BotMind] " + bot + " " + bot_mind_state_name(before) + " -> " + bot_mind_state_name(mind.state) +
                      (mind.state == BotMind::State::Fight ? " " + mind.engaged : std::string()));
            // What a player would call out: the tank pulls, the others join in; down; the fight over, back to it.
            const bool tank = mind.table && stats::ci_equals(mind.table->role, "tank");
            if (mind.state == BotMind::State::Fight && before != BotMind::State::Fight)
                speak(now, bot, "fight", tank ? "Pulling!" : "Attacking!");
            else if (mind.state == BotMind::State::Dead)
                speak(now, bot, "down", "I'm down!");
            else if (before == BotMind::State::Fight && mind.state != BotMind::State::Fight)
                speak(now, bot, "clear", "All clear, back to work.");
        }
        switch (action.kind) {
            case Kind::Walk:
                glides_[bot] = Glide{{action.x, action.y, action.z}, action.stop_cm,
                                     action.speed_cm_s > 0 ? action.speed_cm_s : mind.speed_cm_s};
                break;
            case Kind::Face:
                glides_.erase(bot);
                sink_.put(bot, sense->me.x, sense->me.y, sense->me.z, action.yaw, true);
                break;
            case Kind::Teleport:
                glides_.erase(bot);
                sink_.put(bot, action.x, action.y, action.z, action.yaw, true);
                emit(now, "", bot, "teleported", {{"at", point(action.x, action.y, action.z)}, {"reason", "too far from its place"}}, false);
                break;
            case Kind::Press: {
                glides_.erase(bot);
                const bool aimed = sink_.press(bot, action.ability, action.target);
                emit(now, "", bot, "pressed",
                     {{"ability", action.ability}, {"target", action.target}, {"why", action.why}, {"aimed", aimed}}, false);
                sink_.log("[BotMind] " + bot + " presses " + action.ability + " on " + action.target + " (" + action.why + ")" +
                          (aimed ? "" : ": could not be aimed"));
                break;
            }
            case Kind::Wait:
                glides_.erase(bot);
                break;
        }
        note_walk(now, bot, mind, sense->me);
    }
}

void BotOrders::note_walk(Clock::time_point now, const std::string& bot, const BotMind& mind, const BotPlace& at) {
    auto& walk = walks_[bot];
    const auto xy = [](double x, double y) { return "(" + std::to_string(std::lround(x)) + ", " + std::to_string(std::lround(y)) + ")"; };
    const auto metres = [](double cm) {
        char text[32];
        std::snprintf(text, sizeof text, "%.1f", cm / 100.0);
        return std::string(text);
    };
    if (const auto glide = glides_.find(bot); glide != glides_.end()) {
        walk.still_since = {};
        if (walk.walking) return;
        walk.walking = true;
        walk.from = at;
        const auto& goal = glide->second.goal;
        std::string why = bot_mind_state_name(mind.state);
        if (!mind.leader.empty()) why += " " + mind.leader;
        if (!mind.formation.empty()) why += ", " + mind.formation + " slot " + std::to_string(mind.slot);
        if (mind.state == BotMind::State::Patrol && !mind.route.empty())
            why += ", point " + std::to_string(mind.route_at + 1) + " of " + std::to_string(mind.route.size());
        const double cm = flat(at.x, at.y, goal[0], goal[1]);
        sink_.log("[BotMind] " + bot + " walks (" + why + "): " + metres(cm) + " m to " + xy(goal[0], goal[1]));
        emit(now, "", bot, "walking", {{"to", point(goal[0], goal[1], goal[2])}, {"why", why}}, false);
        return;
    }
    if (!walk.walking) return;
    if (walk.still_since == Clock::time_point{}) {
        walk.still_since = now;
        return;
    }
    if (now - walk.still_since < kStillToStop) return;
    walk.walking = false;
    walk.still_since = {};
    sink_.log("[BotMind] " + bot + " stops at " + xy(at.x, at.y) + ", " + metres(flat(walk.from.x, walk.from.y, at.x, at.y)) +
              " m from where it set off");
    emit(now, "", bot, "stopped", {{"at", point(at.x, at.y, at.z)}}, false);
}

void BotOrders::glide(double dt_s) {
    for (auto it = glides_.begin(); it != glides_.end();) {
        const auto look = sink_.look(it->first);
        const auto& goal = it->second;
        const double distance = look ? flat(look->at.x, look->at.y, goal.goal[0], goal.goal[1]) : 0.0;
        if (!look || look->dead || look->cannot_move || look->cannot_act || distance <= goal.stop_cm + 1.0) {
            it = glides_.erase(it);
            continue;
        }
        const double fraction = std::min(goal.speed_cm_s * dt_s, distance - goal.stop_cm) / distance;
        sink_.put(it->first, look->at.x + (goal.goal[0] - look->at.x) * fraction, look->at.y + (goal.goal[1] - look->at.y) * fraction,
                  look->at.z + (goal.goal[2] - look->at.z) * fraction,
                  world::heading_deg(goal.goal[0] - look->at.x, goal.goal[1] - look->at.y), false);
        ++it;
    }
}

void BotOrders::speak(Clock::time_point now, const std::string& bot, const std::string& event, const std::string& text) {
    auto& last = spoke_[bot + "|" + event];
    if (last != Clock::time_point{} && now - last < kSpeechGap) return;
    last = now;
    const auto heard = sink_.say(bot, text);
    if (!heard) return;
    sink_.log("[BotMind] " + bot + " says: " + text);
    emit(now, "", bot, "said", {{"text", text}, {"why", event}, {"heard_by", *heard}}, false);
}

bool BotOrders::held(Clock::time_point now, const std::string& bot, const std::optional<IBotOrdersSink::Look>& look) {
    const bool on = look && !look->dead && look->cannot_act;
    if (on == (held_.count(bot) != 0)) return on;
    if (on) {
        held_.insert(bot);
        sink_.log("[BotMind] " + bot + " is held (crowd control): it neither moves nor presses");
        emit(now, "", bot, "held", nlohmann::json::object(), false);
    } else {
        held_.erase(bot);
        sink_.log("[BotMind] " + bot + " is free to act again");
        emit(now, "", bot, "freed", nlohmann::json::object(), false);
    }
    return on;
}

void BotOrders::end(const std::string& bot, const std::string& event, Clock::time_point now, nlohmann::json extra) {
    const auto it = running_.find(bot);
    if (it == running_.end()) return;
    const std::string id = it->second.order.id;
    running_.erase(it);
    emit(now, id, bot, event, std::move(extra));
}

void BotOrders::emit(Clock::time_point now, const std::string& order, const std::string& who, const std::string& event,
                     nlohmann::json extra, bool to_log) {
    nlohmann::json line = {{"seq", ++seq_},
                           {"utc", utc_now()},
                           {"ms", std::chrono::duration_cast<std::chrono::milliseconds>(now - started_).count()},
                           {"order", order},
                           {"who", who},
                           {"event", event}};
    if (extra.is_object())
        for (auto& [key, value] : extra.items()) line[key] = value;
    events_.push_back(line);
    if (events_.size() > kEventsKept) events_.pop_front();
    if (to_log) sink_.log("[BotOrders] " + who + " " + event + " " + order + (extra.empty() ? "" : " " + extra.dump()));
    if (!dir_) return;
    const auto file = *dir_ / kEvents;
    std::error_code error;
    if (std::filesystem::file_size(file, error) > 10u * 1024 * 1024 && !error)
        std::filesystem::rename(file, file.string() + ".1", error);
    std::ofstream out(file, std::ios::app);
    if (out) out << line.dump() << '\n';
}

nlohmann::json BotOrders::status_json(const std::string& updated_utc) {
    nlohmann::json bots = nlohmann::json::array();
    const auto party = sink_.party();
    for (const auto& bot : sink_.bots()) {
        nlohmann::json row = {{"name", bot.name}, {"class", bot.class_name}, {"level", bot.level},
                              {"fighting", sink_.fighting(bot.name)}, {"order", nullptr}, {"moving", false}};
        if (const auto look = sink_.look(bot.name)) {
            row["at"] = point(look->at.x, look->at.y, look->at.z);
            row["yaw"] = std::lround(look->at.yaw);
            row["hp"] = {std::lround(look->hp), std::lround(look->hp_max)};
            row["mana"] = {std::lround(look->mana), std::lround(look->mana_max)};
            row["dead"] = look->dead;
            if (!look->casting.empty()) row["casting"] = look->casting;
        }
        if (const auto it = running_.find(bot.name); it != running_.end()) {
            row["order"] = it->second.order.id;
            row["verb"] = bot_verb_name(it->second.order.verb);
            if (!it->second.order.target.empty()) row["target"] = it->second.order.target;
            row["moving"] = it->second.moving;
        }
        if (const auto it = minds_.find(bot.name); it != minds_.end()) {
            const auto& mind = *it->second;
            row["role"] = mind.table ? nlohmann::json(mind.table->role) : nlohmann::json(nullptr);
            row["behaviour"] = bot_behaviour_name(mind.behaviour);
            row["mind"] = bot_mind_state_name(mind.state);
            if (!mind.engaged.empty()) row["engaged"] = mind.engaged;
            if (!mind.leader.empty()) row["leader"] = mind.leader;
            if (!mind.formation.empty()) {
                row["formation"] = mind.formation;
                row["slot"] = mind.slot;
            }
            if (glides_.count(bot.name)) row["moving"] = true;
            if (mind.behaviour == BotBehaviour::Patrol && !mind.route.empty()) {
                // The ground points it walks (a map draws them while it patrols).
                nlohmann::json route = nlohmann::json::array();
                for (const auto& at : mind.route) route.push_back(point(at[0], at[1], at[2] - world::kPlayerStandingHeightCm));
                row["route"] = std::move(route);
                row["route_at"] = mind.route_at;
            }
        }
        row["party"] = std::find(party.members.begin(), party.members.end(), bot.name) != party.members.end();
        bots.push_back(std::move(row));
    }
    return {{"updated_utc", updated_utc}, {"run", run_utc_}, {"last_seq", seq_}, {"bots", bots},
            {"party", {{"leader", party.leader}, {"members", party.members}}}};
}

}  // namespace aoc::net
