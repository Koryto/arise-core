// Orders for player bots (net/bot_orders.h): what an order may say, how a move and a follow step (on the ground, along
// the leader's footsteps, never into him), and the order book's events against a recording sink.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/bot_mind.h"
#include "net/bot_orders.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <iostream>
#include <set>

namespace {
using namespace aoc::net;
using Kind = BotMoveAction::Kind;
using Clock = std::chrono::steady_clock;

std::string refusal(const nlohmann::json& json) {
    const auto parsed = parse_bot_order(json);
    const auto* why = std::get_if<std::string>(&parsed);
    return why ? *why : std::string();
}

struct FakeSink final : IBotOrdersSink {
    std::vector<Bot> logged_in{{"Ann", "Cleric", 30}};
    std::map<std::string, BotPlace> where{{"Ann", {0, 0, 98, 0}}, {"Robin", {1000, 0, 98, 90}}};
    std::set<std::string> fights;
    bool fight_starts = true;
    int puts = 0;
    std::vector<std::string> lines;
    std::set<std::string> stunned;
    std::set<std::string> party_members;   // the server's one party: whose it is, and who is in it
    std::string party_leader;
    std::vector<std::pair<std::string, std::string>> said;   // bot, text

    std::string join_party(const std::string& bot, const std::string& leader) override {
        if (party_members.count(bot)) return bot + " is already in the party";
        if (!party_members.empty() && leader != party_leader && !party_members.count(leader))
            return leader + " is not in the server's party";
        if (party_members.empty()) party_leader = leader;
        party_members.insert(bot);
        return {};
    }
    std::string leave_party(const std::string& bot) override {
        return party_members.erase(bot) ? std::string() : bot + " is not in the party";
    }
    std::optional<size_t> say(const std::string& bot, const std::string& text) override {
        said.emplace_back(bot, text);
        return 1;
    }
    std::vector<Bot> bots() override { return logged_in; }
    std::optional<BotPlace> place(const std::string& name) override {
        const auto it = where.find(name);
        return it == where.end() ? std::nullopt : std::optional<BotPlace>(it->second);
    }
    std::optional<Look> look(const std::string& bot) override {
        const auto at = place(bot);
        if (!at) return std::nullopt;
        Look out;
        out.at = *at;
        out.hp = out.hp_max = 2400;
        out.cannot_act = out.cannot_move = stunned.count(bot) > 0;
        return out;
    }
    std::optional<std::string> only_player() override { return std::string("Robin"); }
    void put(const std::string& bot, double x, double y, double z, double yaw, bool) override {
        where[bot] = {x, y, z, yaw};
        ++puts;
    }
    bool start_fight(const std::string& bot, const std::string&, double) override {
        if (fight_starts) fights.insert(bot);
        return fight_starts;
    }
    bool fighting(const std::string& bot) override { return fights.count(bot) > 0; }
    void stop_fight(const std::string& bot) override { fights.erase(bot); }
    void log(const std::string& line) override { lines.push_back(line); }
    std::optional<BotMindSense> mind_sense(const std::string&, double) override { return std::nullopt; }
    bool press(const std::string&, const std::string&, const std::string&) override { return false; }
    void run_line(const std::string& bot, const std::string& line) override { lines.push_back(bot + " runs " + line); }
    std::optional<std::string> selected_creature(const std::string&) override { return std::nullopt; }
};

std::vector<std::string> kinds(const BotOrders& orders, const std::string& order) {
    std::vector<std::string> out;
    for (const auto& e : orders.events())
        if (e.at("order") == order) out.push_back(e.at("event").get<std::string>());
    return out;
}
}  // namespace

int main() {
    {   // what an order may say
        assert(refusal(nlohmann::json::array()) == "an order is a JSON object");
        assert(refusal({{"verb", "move"}, {"to", {1, 2, 3}}}).rfind("no who", 0) == 0);
        assert(refusal({{"who", "Ann"}, {"verb", "dance"}}).rfind("unknown verb", 0) == 0);
        assert(refusal({{"who", "Ann"}, {"verb", "move"}}) == "move needs to [x, y, z], a target or a place");
        assert(refusal({{"who", "Ann"}, {"verb", "move"}, {"to", {1, 2}}}) == "to is not three numbers");
        assert(refusal({{"who", "Ann"}, {"verb", "follow"}}).rfind("follow needs a target", 0) == 0);
        assert(refusal({{"who", "Ann"}, {"verb", "face"}}) == "face needs a yaw or a target");
        assert(refusal({{"who", "Ann"}, {"verb", "follow"}, {"target", "me"}, {"stop_m", 80}}) == "stop_m outside 0.5..50");
        assert(refusal({{"who", "Ann"}, {"verb", "stop"}, {"after", "o-1"}}).rfind("after is not done", 0) == 0);
        assert(refusal({{"who", 3}, {"verb", "stop"}}) == "who is not a string");
        const auto follow = std::get<BotOrder>(parse_bot_order({{"who", "Ann"}, {"verb", "Follow"}, {"target", "me"}}));
        assert(follow.verb == BotVerb::Follow && follow.stop_m == 3.0);   // a follow keeps 3 m by default
        const auto fight = std::get<BotOrder>(parse_bot_order({{"who", "Ann"}, {"verb", "fight"}}));
        assert(fight.target == "nearest" && fight.reach_m == 3.0);
    }
    {   // the height of a step: on the ground where the landscape is known, else toward the footstep's own height
        assert(bot_step_z(1098, 1000.0, 1050.0, std::nullopt, 1) == 1050 + aoc::world::kPlayerStandingHeightCm);
        // feet 2,000 cm above the known ground (a bridge, a roof): not on the landscape, so the footstep decides
        assert(bot_step_z(3098, 1000.0, 1000.0, 3198.0, 0.5) == 3148);
        assert(bot_step_z(3098, std::nullopt, std::nullopt, std::nullopt, 1) == 3098);
        // 5 m under the ground (a walk up a hill), heading for a height near the ground there: put back on it
        assert(bot_step_z(598, 1000.0, 1000.0, 1150.0, 1) == 1000 + aoc::world::kPlayerStandingHeightCm);
    }
    {   // a move: 600 cm/s is 30 cm a 50 ms step, toward the goal, and it ends inside its stop distance
        BotMover mover;
        mover.goal = {1000, 0, 98};
        BotPlace me{0, 0, 98, 0};
        auto first = bot_move_step(mover, me, std::nullopt, 0.05);
        assert(first.kind == Kind::Walk && std::abs(first.x - 30) < 1e-9 && first.y == 0 && first.yaw == 0);
        me.x = 950;
        assert(bot_move_step(mover, me, std::nullopt, 0.05).kind == Kind::Arrived);
        BotMover slow;
        slow.goal = {100000, 0, 98};
        slow.timeout_s = 1.05;
        me.x = 0;
        for (int i = 0; i < 10; ++i) assert(bot_move_step(slow, me, std::nullopt, 0.1).kind == Kind::Walk);
        assert(bot_move_step(slow, me, std::nullopt, 0.1).reason == "timeout");
    }
    {   // a follow walks the leader's footsteps round a corner rather than cutting it, and stops short of him
        BotMover mover;
        mover.verb = BotVerb::Follow;
        mover.stop_cm = 300;
        BotPlace me{0, 0, 98, 0};
        BotPlace leader{0, 0, 98, 0};
        double nearest_to_corner = 1e9;
        const auto walk = [&](double dt) {
            const auto action = bot_move_step(mover, me, leader, dt);
            if (action.kind == Kind::Walk) me = {action.x, action.y, action.z, action.yaw};
            if (action.kind == Kind::Face) me.yaw = action.yaw;
            nearest_to_corner = std::min(nearest_to_corner, std::hypot(me.x - 2000, me.y));
            return action;
        };
        // He walks 20 m east, then 20 m north, 30 cm a step; the bot steps after each of his.
        for (int i = 1; i <= 67; ++i) { leader.x = std::min(2000.0, i * 30.0); walk(0.05); }
        for (int i = 1; i <= 67; ++i) { leader.y = std::min(2000.0, i * 30.0); leader.yaw = 90; walk(0.05); }
        for (int i = 0; i < 200; ++i) walk(0.05);
        assert(nearest_to_corner < 120);                                     // it went round the corner he went round
        const double gap = std::hypot(leader.x - me.x, leader.y - me.y);
        assert(gap <= 300 && gap > 250);                                     // it stands about its stop distance away
        leader.yaw = 180;                                                    // he turns: it turns with him
        assert(walk(0.05).kind == Kind::Face && me.yaw == 180);
        assert(walk(0.05).kind == Kind::Wait);
        leader.x += 50;                                                      // a half step of his does not start it again
        assert(walk(0.05).kind == Kind::Wait);
    }
    {   // a follow far behind is put beside the leader; a leader gone ends it
        BotMover mover;
        mover.verb = BotVerb::Follow;
        mover.stop_cm = 300;
        const auto far = bot_move_step(mover, {0, 0, 98, 0}, BotPlace{9000, 0, 98, 0}, 0.05);
        assert(far.kind == Kind::Teleport && std::abs(far.x - 8800) < 1e-6 && far.yaw == 0);
        assert(bot_move_step(mover, {0, 0, 98, 0}, std::nullopt, 0.05).reason == "target_lost");
    }
    {   // the order book: only bots, events in order, a new order replaces the old, stop cancels
        FakeSink sink;
        BotOrders orders(sink, std::nullopt);
        const auto now = Clock::now();
        auto answer = orders.answer({{"id", "x"}, {"who", "Robin"}, {"verb", "move"}, {"to", {0, 0, 0}}}, now);
        assert(answer.at("ok") == true && answer.at("orders")[0].at("accepted") == false);
        assert(answer.at("orders")[0].at("reason").get<std::string>().rfind("not a bot", 0) == 0);
        assert(kinds(orders, "x") == std::vector<std::string>{"refused"});
        answer = orders.answer({{"id", "m"}, {"who", "ann"}, {"verb", "move"}, {"to", {500, 0, 0}}, {"by", "console"}}, now);
        assert(answer.at("orders")[0].at("accepted") == true);
        for (int i = 0; i < 40; ++i) orders.step(now, 0.05);
        assert(sink.where.at("Ann").x >= 400);
        assert((kinds(orders, "m") == std::vector<std::string>{"accepted", "started", "arrived", "finished"}));
        orders.answer({{"id", "f"}, {"who", "Ann"}, {"verb", "follow"}, {"target", "me"}}, now);   // me: the only player
        assert(orders.status_json("t").at("bots")[0].at("target") == "Robin");
        orders.answer({{"id", "f2"}, {"who", "Ann"}, {"verb", "follow"}, {"target", "Robin"}}, now);
        assert(kinds(orders, "f").back() == "replaced");
        orders.answer({{"orders", {{{"id", "s"}, {"who", "Ann"}, {"verb", "stop"}}}}}, now);
        assert(kinds(orders, "f2").back() == "cancelled");
        assert(orders.status_json("t").at("bots")[0].at("order").is_null());
        // a bot cannot follow itself, nor anyone not in the world
        assert(orders.answer({{"who", "Ann"}, {"verb", "follow"}, {"target", "Ann"}}, now).at("orders")[0].at("accepted") == false);
        assert(orders.answer({{"who", "Ann"}, {"verb", "follow"}, {"target", "Bob"}}, now).at("orders")[0].at("accepted") == false);
    }
    {   // fight: started through the fight loop; a walk is replaced by a fight begun elsewhere; a bot that logged out
        FakeSink sink;
        BotOrders orders(sink, std::nullopt);
        const auto now = Clock::now();
        orders.answer({{"id", "g"}, {"who", "Ann"}, {"verb", "fight"}}, now);
        assert(sink.fighting("Ann") && kinds(orders, "g").back() == "started");
        orders.answer({{"id", "m"}, {"who", "Ann"}, {"verb", "move"}, {"to", {5000, 0, 0}}}, now);   // a walk ends the fight
        assert(!sink.fighting("Ann") && kinds(orders, "g").back() == "replaced");
        sink.fights.insert("Ann");                                           // `!bot fight` typed meanwhile
        orders.step(now, 0.05);
        assert(kinds(orders, "m").back() == "replaced");
        sink.fight_starts = false;
        sink.fights.clear();
        assert(orders.answer({{"id", "g2"}, {"who", "Ann"}, {"verb", "fight"}}, now).at("orders")[0].at("accepted") == false);
        orders.answer({{"id", "t"}, {"who", "Ann"}, {"verb", "teleport"}, {"target", "Robin"}}, now);
        assert(std::abs(sink.where.at("Ann").y - (0 - 150)) < 1e-6);         // 1.5 m behind him (he faces +y)
        assert((kinds(orders, "t") == std::vector<std::string>{"accepted", "arrived", "finished"}));
        orders.answer({{"id", "f"}, {"who", "Ann"}, {"verb", "follow"}, {"target", "Robin"}}, now);
        sink.logged_in.clear();
        orders.step(now, 0.05);
        assert(kinds(orders, "f").back() == "failed" && orders.events().back().at("reason") == "bot_gone");
    }
    {   // the party: join "me" or a named player, leave; one party per server
        assert(refusal({{"who", "Ann"}, {"verb", "say"}}) == "say needs a text");
        assert(refusal({{"who", "Ann"}, {"verb", "say"}, {"text", " !god on"}}) == "say's text may not be a ! command");
        assert(refusal({{"who", "Ann"}, {"verb", "say"}, {"text", std::string(kBotSayMost + 1, 'a')}}).rfind("say's text is longer", 0) == 0);
        assert(std::get<BotOrder>(parse_bot_order({{"who", "Ann"}, {"verb", "join_party"}})).target == "me");
        FakeSink sink;
        sink.logged_in.push_back({"Tess", "Tank", 30});
        sink.where["Tess"] = {200, 0, 98, 0};
        sink.where["Keira"] = {-500, 0, 98, 0};
        BotOrders orders(sink, std::nullopt);
        const auto now = Clock::now();
        auto answer = orders.answer({{"id", "j"}, {"who", "Ann"}, {"verb", "join_party"}}, now);   // me: the only player
        assert(answer.at("orders")[0].at("accepted") == true && sink.party_leader == "Robin" && sink.party_members.count("Ann"));
        assert((kinds(orders, "j") == std::vector<std::string>{"accepted", "joined", "finished"}));
        assert(!sink.said.empty() && sink.said.back() == std::make_pair(std::string("Ann"), std::string("Joining your party, Robin.")));
        // A named player's party: Ann is in Robin's, so "join Ann's" is that party too; Keira leads none of it.
        assert(orders.answer({{"id", "j2"}, {"who", "Tess"}, {"verb", "join_party"}, {"target", "Keira"}}, now)
                   .at("orders")[0].at("accepted") == false);
        assert(!sink.party_members.count("Tess"));
        assert(orders.answer({{"id", "j3"}, {"who", "Tess"}, {"verb", "join_party"}, {"target", "Ann"}}, now)
                   .at("orders")[0].at("accepted") == true);
        assert(sink.party_members.count("Tess"));
        // Nobody in the world of that name, and a bot cannot join its own party.
        assert(orders.answer({{"who", "Tess"}, {"verb", "join_party"}, {"target", "Bob"}}, now).at("orders")[0].at("accepted") == false);
        assert(orders.answer({{"who", "Tess"}, {"verb", "join_party"}, {"target", "Tess"}}, now).at("orders")[0].at("accepted") == false);
        // One order as chat asks it: the row itself, not the file's {"ok", "orders"} wrapper.
        const auto row = orders.answer_one({{"id", "one"}, {"who", "Ann"}, {"verb", "say"}, {"text", "Hi"}}, now);
        assert(row.at("id") == "one" && row.at("accepted") == true && row.at("summary") == "Ann says \"Hi\" (1 heard it)");
        const auto no = orders.answer_one({{"who", "Robin"}, {"verb", "stop"}}, now);
        assert(no.at("accepted") == false && no.at("reason") == "not a bot: Robin is not a logged-in player bot");
        answer = orders.answer({{"id", "l"}, {"who", "Ann"}, {"verb", "leave_party"}}, now);
        assert(answer.at("orders")[0].at("accepted") == true && !sink.party_members.count("Ann"));
        assert((kinds(orders, "l") == std::vector<std::string>{"accepted", "left", "finished"}));
        assert(orders.answer({{"id", "l2"}, {"who", "Ann"}, {"verb", "leave_party"}}, now).at("orders")[0].at("accepted") == false);
    }
    {   // say: one line, heard; event lines no more often than kSpeechGap; held by crowd control it stands still
        FakeSink sink;
        BotOrders orders(sink, std::nullopt);
        const auto now = Clock::now();
        const auto answer = orders.answer({{"id", "s"}, {"who", "Ann"}, {"verb", "say"}, {"text", "Hello there"}}, now);
        assert(answer.at("orders")[0].at("accepted") == true);
        assert((kinds(orders, "s") == std::vector<std::string>{"accepted", "said", "finished"}));
        assert(sink.said.back() == std::make_pair(std::string("Ann"), std::string("Hello there")));
        assert(std::find(sink.lines.begin(), sink.lines.end(), "[BotMind] Ann says: Hello there") != sink.lines.end());
        // Joining twice inside the gap says it once; past the gap, again.
        orders.answer({{"who", "Ann"}, {"verb", "join_party"}}, now);
        orders.answer({{"who", "Ann"}, {"verb", "leave_party"}}, now);
        orders.answer({{"who", "Ann"}, {"verb", "join_party"}}, now + std::chrono::seconds(1));
        const auto joins = [&] {
            return std::count_if(sink.said.begin(), sink.said.end(), [](const auto& one) { return one.second.rfind("Joining", 0) == 0; });
        };
        assert(joins() == 1);
        orders.answer({{"who", "Ann"}, {"verb", "leave_party"}}, now + std::chrono::seconds(2));
        orders.answer({{"who", "Ann"}, {"verb", "join_party"}}, now + BotOrders::kSpeechGap + std::chrono::seconds(1));
        assert(joins() == 2);
        // A stunned bot's walk waits until it wears off.
        orders.answer({{"id", "m"}, {"who", "Ann"}, {"verb", "move"}, {"to", {500, 0, 0}}}, now);
        sink.stunned.insert("Ann");
        for (int i = 0; i < 10; ++i) orders.step(now, 0.05);
        assert(sink.where.at("Ann").x == 0);
        sink.stunned.clear();
        for (int i = 0; i < 10; ++i) orders.step(now, 0.05);
        assert(sink.where.at("Ann").x > 0);
    }
    std::cout << "test_bot_orders: all passed\n";
    return 0;
}
