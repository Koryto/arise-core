// Stand-in players (net/test_bots.h): a friend is one the caster may Help,
// an enemy one it may Harm, a party member is Party to the caster's hits and
// a friend outside the party is not; bots go with their connection and with
// `!bot removeall`. Against a recording sink, no server.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/test_bots.h"
#include "world/relationships.h"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <iostream>
#include <string>
#include <vector>

namespace {

struct Recorder final : aoc::net::ITestBotSink {
    std::vector<std::string> replies, lines, bodies, removed;
    std::optional<aoc::net::BotBody> body_state(const std::string& body) override {
        if (std::find(removed.begin(), removed.end(), body) != removed.end()) return std::nullopt;
        aoc::net::BotBody state;
        state.x = 100; state.y = 200; state.z = 300;
        state.hp = 800; state.hp_max = 1000;
        state.effects = {"Bard_Music_Epic_Buff"};
        return state;
    }
    std::vector<std::pair<std::string, double>> moved;
    double last_ahead = 0;
    bool refuse_spawn = false;
    std::vector<bool> as_player;   // how each body was asked to be drawn
    std::optional<std::string> spawn_body(const std::string&, const aoc::net::Bot& bot, double ahead_cm) override {
        if (refuse_spawn) return std::nullopt;
        as_player.push_back(bot.as_player);
        last_ahead = ahead_cm;
        bodies.push_back("gm-" + std::to_string(bodies.size() + 1));
        return bodies.back();
    }
    bool remove_body(const std::string&, const std::string& body) override {
        removed.push_back(body);
        return true;
    }
    bool move_body(const std::string&, const std::string& body, double ahead_cm) override {
        moved.emplace_back(body, ahead_cm);
        return true;
    }
    // Case-blind, as GameServer's own is (`ci_equals` on the character's name).
    bool player_named(const std::string& name) override {
        std::string lower = name;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return lower == "muffzz";
    }
    void reply(const std::string&, const std::string& text) override { replies.push_back(text); }
    void log(const std::string& line) override { lines.push_back(line); }
};

// Whether this exact line was logged (each change is followed by a [Bots] line).
bool logged(const Recorder& sink, const std::string& line) {
    return std::find(sink.lines.begin(), sink.lines.end(), line) != sink.lines.end();
}

// A bot's body as a caster's hit asks about it: the same fields
// `GameServer::recursion_allows` fills from `permissions_of` and `in_party`.
aoc::world::HitCandidate as_candidate(const aoc::net::TestBots& bots, const std::string& body) {
    aoc::world::HitCandidate candidate;
    candidate.permissions = bots.permissions_of(body).value_or(0);
    candidate.party = bots.in_party(body);
    return candidate;
}

}  // namespace

int main() {
    namespace target = aoc::world::affected_target;
    namespace action = aoc::world::combat_action;
    Recorder sink;
    aoc::net::TestBots bots(sink);

    // Spawn: class, level and side read; the body stands 3 m ahead, or where asked.
    bots.bot("keith", {"spawn", "bard", "25", "friend"});
    assert(sink.bodies.size() == 1 && sink.last_ahead == 300.0);
    assert(sink.replies.back().find("Bot BardBot1 (gm-1): Bard level 25, friend") == 0);
    bots.bot("keith", {"spawn", "Cleric", "10", "friend", "front", "5", "Outsider"});
    assert(sink.last_ahead == 500.0 && bots.by_body("gm-2")->name == "Outsider");
    bots.bot("keith", {"spawn", "Rogue", "30", "enemy"});
    assert(bots.all().size() == 3 && logged(sink, "[Bot] RogueBot3 (gm-3) spawned: Rogue 30 enemy"));

    // Words that do not read are said and spawn nothing.
    bots.bot("keith", {"spawn", "Paladin", "5", "friend"});
    assert(sink.replies.back().find("No class") == 0);
    bots.bot("keith", {"spawn", "Bard", "99", "friend"});
    assert(sink.replies.back() == "Level 1 to 50");
    bots.bot("keith", {"spawn", "Bard", "51", "friend"});
    assert(bots.all().size() == 3 && sink.replies.back() == "Level 1 to 50");
    bots.bot("keith", {"spawn", "Bard", "5", "neutral"});
    assert(sink.replies.back().find("friend or enemy") == 0);
    bots.bot("keith", {"spawn", "Bard", "5", "friend", "front", "90"});
    assert(sink.replies.back().find("front: 0 to 30") == 0);
    bots.bot("keith", {"spawn", "Bard", "5", "friend", "Outsider"});
    assert(sink.replies.back() == "A bot is already called Outsider");
    assert(bots.all().size() == 3);
    for (const char* bad : {"nan", "inf", "-inf", "1e30", "1e18"}) {
        const auto before = sink.bodies.size();
        bots.bot("keith", {"spawn", "Bard", "10", "friend", "front", bad});
        assert(sink.bodies.size() == before && bots.all().size() == 3);
        assert(sink.replies.back().find(bad) != std::string::npos);
        const auto moves = sink.moved.size();
        bots.bot("keith", {"move", "gm-1", "front", bad});
        assert(sink.moved.size() == moves && sink.replies.back().find(bad) != std::string::npos);
    }

    // MayHelp / MayHarm: a friend's body is Help, an enemy's Harm, a creature nothing.
    assert(bots.permissions_of("gm-1") == action::kHelp);
    assert(bots.permissions_of("gm-3") == action::kHarm);
    assert(!bots.permissions_of("gm-99"));

    // The party: a bot by name or body, a connected player by name.
    bots.party("keith", {"add", "BardBot1"});
    assert(bots.in_party("gm-1") && !bots.in_party("gm-2"));
    assert(bots.party_viewer("keith", "Keith"));
    assert(!bots.party_viewer("stranger", "Stranger"));
    assert(logged(sink, "[Party] BardBot1 joins"));
    bots.party("keith", {"add", "Muffzz"});
    assert(bots.in_party("Muffzz"));
    assert(bots.party_viewer("muffzz-key", "Muffzz"));
    assert(!bots.party_viewer("stranger", "Stranger"));
    bots.party("keith", {"add", "Nobody"});
    assert(sink.replies.back().find("No bot or player") == 0);
    bots.party("keith", {"list"});
    assert(sink.replies.back().find("Party: you, ") == 0);

    // t_a6c4babf: a player's hostile hit asks each body it catches what
    // `GameServer::player_may_harm` asks -- `hit_is_for(Enemy)` on
    // `selected_creature(player_permissions_toward(npc))`, which reads
    // `permissions_of` for a bot's body -- and the same answer is what
    // `selects_enemy` now gives a selection. A party member caught by
    // Blizzard beside the goblin, or selected while Raining Death gathers,
    // is no enemy; an enemy bot is; a creature with no relationship is
    // harmed as before.
    {
        const auto may_harm = [&](const std::string& body) {
            return aoc::world::hit_is_for(target::kEnemy, 0, 0,
                                          aoc::world::selected_creature(bots.permissions_of(body)));
        };
        assert(bots.in_party("gm-1") && !may_harm("gm-1"));    // party member
        assert(!bots.in_party("gm-2") && !may_harm("gm-2"));   // friend outside the party
        assert(may_harm("gm-3"));                               // enemy bot
        assert(may_harm("gm-99"));                              // no bot: a creature
        // A heal is still for the party member: Party and Ally hits land.
        assert(aoc::world::hit_is_for(target::kParty, 0, 0, as_candidate(bots, "gm-1")));
        assert(aoc::world::hit_is_for(target::kAlly, 0, 0, as_candidate(bots, "gm-1")));
        assert(!aoc::world::hit_is_for(target::kEnemy, 0, 0, as_candidate(bots, "gm-1")));
    }

    // A name in another case is the same member: the sink finds the character either way, so the party has to as well -- `muffzz`
    // typed for Muffzz once stored the typed spelling, and the frame, asked under the login spelling, never reached them.
    bots.party("keith", {"remove", "MUFFZZ"});
    assert(sink.replies.back() == "MUFFZZ left the party" && !bots.in_party("Muffzz"));
    bots.party("keith", {"add", "muffzz"});
    assert(bots.in_party("Muffzz") && bots.party_viewer("muffzz-key", "Muffzz"));

    // What a party-scoped hit does with them. Bard_Music_Epic's AoE is Self +
    // Party (9): the party friend gets it, the friend outside the party does
    // not, and neither does the enemy. Shielding's key 2 is Self + Ally (5):
    // both friends, not the enemy. An enemy is Enemy (2).
    const auto member = as_candidate(bots, "gm-1"), outsider = as_candidate(bots, "gm-2"),
               foe = as_candidate(bots, "gm-3");
    assert(aoc::world::hit_is_for(target::kSelf | target::kParty, 0, 0, member));
    assert(!aoc::world::hit_is_for(target::kSelf | target::kParty, 0, 0, outsider));
    assert(!aoc::world::hit_is_for(target::kSelf | target::kParty, 0, 0, foe));
    assert(aoc::world::hit_is_for(target::kSelf | target::kAlly, 0, 0, member));
    assert(aoc::world::hit_is_for(target::kSelf | target::kAlly, 0, 0, outsider));
    assert(!aoc::world::hit_is_for(target::kSelf | target::kAlly, 0, 0, foe));
    assert(aoc::world::hit_is_for(target::kEnemy, 0, 0, foe));
    assert(!aoc::world::hit_is_for(target::kEnemy, 0, 0, member));

    // Move, cast (refused, said why), remove.
    bots.bot("keith", {"move", "gm-1", "front", "4"});
    assert(sink.moved.back() == std::make_pair(std::string("gm-1"), 400.0));
    bots.bot("keith", {"cast", "BardBot1", "Bard_Music_Epic", "self"});
    assert(sink.replies.back().find("cannot cast yet") != std::string::npos);
    bots.bot("keith", {"remove", "Outsider"});
    assert(sink.removed.back() == "gm-2" && !bots.by_body("gm-2"));

    // A body killed elsewhere takes its bot and its party place with it.
    bots.body_gone("gm-1");
    assert(!bots.by_body("gm-1") && !bots.in_party("gm-1") && !bots.in_party("BardBot1"));

    // Logout: that connection's bots go, their channels already gone with it.
    sink.removed.clear();
    bots.bot("other", {"spawn", "Tank", "5", "friend"});
    bots.forget("keith");
    assert(bots.all().size() == 1 && bots.all()[0].owner == "other" && sink.removed.empty());
    // The party was keith's: with him gone it has no leader, and Muffzz is not sent a frame of it any more.
    assert(!bots.in_party("Muffzz") && !bots.party_viewer("muffzz-key", "Muffzz"));

    // removeall takes every body out.
    bots.bot("other", {"removeall"});
    assert(bots.all().empty() && sink.removed.size() == 1);

    // A body that could not be stood is no bot.
    sink.refuse_spawn = true;
    bots.bot("keith", {"spawn", "Mage", "5", "friend"});
    assert(bots.all().empty());

    // The [Bots] line the console's Players tab reads: every bot, fixed keys
    // in a fixed order, and the party; written on every change.
    {
        Recorder seen;
        aoc::net::TestBots listed(seen);
        listed.bot("keith", {"spawn", "Bard", "25", "friend", "Buddy"});
        assert(seen.lines.back().rfind("[Bots] ", 0) == 0);
        listed.party("keith", {"add", "Buddy"});
        const auto line = listed.bots_line(1790000000.5);
        assert(line == "[Bots] {\"t\":1790000000.5,\"bots\":[{\"name\":\"Buddy\",\"id\":\"gm-1\",\"class\":\"Bard\","
                       "\"level\":25,\"side\":\"friend\",\"party\":true,\"look\":\"creature\",\"x\":100.0,\"y\":200.0,\"z\":300.0,"
                       "\"hp\":800,\"hp_max\":1000,\"alive\":true,\"effects\":[\"Bard_Music_Epic_Buff\"]}],"
                       "\"party\":[\"Buddy\"]}");
        assert(seen.lines.back() .rfind("[Bots] ", 0) == 0);   // the party change reported too
        const auto before = seen.lines.size();
        listed.party("keith", {"list"});
        assert(seen.lines.size() == before + 1);                   // and !party list
        listed.bot("keith", {"removeall"});
        assert(seen.lines.back().find("\"bots\":[]") != std::string::npos);
        assert(!listed.party_viewer("keith", "Keith"));
        listed.party("other", {"add", "Muffzz"});
        assert(listed.party_viewer("other", "Other"));
        assert(!listed.party_viewer("keith", "Keith"));
    }

    // `!bot look player|creature`: off until asked; every bot is re-stood in
    // the new look under its name, and new bots take it too.
    {
        Recorder sink;
        aoc::net::TestBots bots(sink);
        bots.bot("keith", {"spawn", "Cleric", "25", "friend", "Buddy"});
        bots.party("keith", {"add", "Buddy"});
        assert(sink.as_player.back() == false);
        bots.bot("keith", {"look", "player"});
        assert(sink.removed.size() == 1 && sink.removed[0] == "gm-1");        // the creature body went
        assert(sink.as_player.size() == 2 && sink.as_player.back() == true);  // and came back as a player
        assert(bots.all().size() == 1 && bots.all()[0].body == "gm-2" && bots.all()[0].as_player);
        assert(bots.in_party("gm-2"));                                        // party kept, by name
        assert(logged(sink, "[Bots] look player: 1 bot(s) re-stood"));
        bots.bot("keith", {"spawn", "Bard", "25", "friend", "Second"});
        assert(sink.as_player.back() == true);                                // a new bot takes the look
        bots.bot("keith", {"look", "creature"});
        assert(sink.as_player.size() == 5 && !sink.as_player[3] && !sink.as_player[4]);
        assert(logged(sink, "[Bots] look creature: 2 bot(s) re-stood"));
        bots.bot("keith", {"look", "sideways"});
        assert(sink.replies.back() == "Usage: !bot look player|creature");
        // The same CharacterGuid for a name, on the body and the party frame.
        assert(aoc::net::bot_character_guid("Buddy") == aoc::net::bot_character_guid("Buddy"));
        assert(aoc::net::bot_character_guid("Buddy")[0] == 0x00544f42u);
    }

    std::cout << "test bots: friend Help, enemy Harm, party is Party and a friend outside it is not, cleanup\n";
    return 0;
}
