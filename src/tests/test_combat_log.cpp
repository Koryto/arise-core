// The combat jsonl (net/combat_log.h): keys in a fixed order, a cast followed
// through its hits and effects, an effect's apply/refresh/expire told apart.
#include "net/combat_log.h"

#include <nlohmann/json.hpp>

#include <cassert>
#include <iostream>
#include <sstream>
#include <vector>

using aoc::net::CombatEvent;
using aoc::net::CombatLog;
using json = nlohmann::json;

namespace {

std::vector<json> lines_of(const std::string& text) {
    std::vector<json> out;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) out.push_back(json::parse(line));
    return out;
}

CombatEvent cast(long long use, const std::string& who, const std::string& ability) {
    CombatEvent e;
    e.ev = "cast";
    e.use = use;
    e.actor_id = "key-" + who;
    e.actor = who;
    e.ability = ability;
    return e;
}

CombatEvent hit_of(long long use, const std::string& who) {
    CombatEvent e;
    e.ev = "hit";
    e.use = use;
    e.actor_id = "key-" + who;
    e.hit = "H";
    e.target = "gm-1";
    return e;
}

CombatEvent line_of(const char* ev, long long use, const std::string& who) {
    CombatEvent e = hit_of(use, who);
    e.ev = ev;
    e.hit.clear();
    return e;
}

}  // namespace

int main() {
    // The greatsword's Hit3 is tagged EndSecondary only; retail treats it as a finisher like End.
    assert(aoc::net::ends_combo({"Element.Physical.Slash", "ComboStep.EndSecondary"}));
    assert(aoc::net::ends_combo({"ComboStep.End", "ability.Melee"}));
    assert(!aoc::net::ends_combo({"ability.weaponcombo", "ComboStep.Interval.1", "ComboStep.ProcHit"}));
    assert(aoc::net::ends_extended_combo({"ComboStep.End", "ComboStep.End2"}));
    assert(aoc::net::ends_extended_combo({"ComboStep.End2Secondary"}));
    assert(!aoc::net::ends_extended_combo({"ComboStep.End", "ComboStep.EndSecondary"}));

    // A cast, its hit (actor and ability filled from the cast), and the effects it put on.
    {
        std::ostringstream out;
        auto& log = CombatLog::instance();
        log.reset();
        log.open_into(out);

        auto swing = cast(231, "Muffz", "WeaponCombo_Daggers_DW");
        swing.chain_press = 6;
        swing.expect_finisher_press = 6;
        swing.expect_extended_press = 7;
        log.emit(swing);

        CombatEvent hit;
        hit.ev = "hit";
        hit.use = 231;
        hit.actor_id = "key-Muffz";
        hit.hit = "WeaponCombo_Daggers_DW_Hit6";
        hit.target = "gm-8";
        hit.is_finisher = true;
        hit.is_extended_finisher = false;
        hit.combo_step = 6;
        hit.dmg = 21;
        hit.inputs = aoc::net::DamageInputs{0.5, 42.0, 1.0, 1.0, 21, 1.15};
        hit.expected = {"Status_Wounded", "Status_Bleed"};
        hit.added = {"Status_Wounded"};
        hit.missing = {"Status_Bleed"};
        log.emit(hit);

        CombatEvent applied;
        applied.ev = "effect_apply";
        applied.actor = "Muffz";
        applied.target = "gm-8";
        applied.effect = "Status_Wounded";
        applied.stacks = 2;
        applied.duration = 19.5;
        log.emit(applied);
        log.emit(applied);  // again while it stands: a refresh

        CombatEvent gone;
        gone.ev = "effect_expire";
        gone.target = "gm-8";
        gone.effect = "Status_Wounded";
        log.emit(gone);
        log.emit(gone);  // not standing any more: no cast to point at

        const auto lines = lines_of(out.str());
        assert(lines.size() == 6);
        assert(lines[0]["ev"] == "cast" && lines[0]["cast_id"] == 1 && lines[0]["use"] == 231);
        assert(lines[0]["chain_press"] == 6 && lines[0]["expect_finisher_press"] == 6 && lines[0]["expect_extended_press"] == 7);
        assert(lines[1]["ev"] == "hit" && lines[1]["actor"] == "Muffz" && lines[1]["cast_id"] == 1);
        assert(lines[1]["ability"] == "WeaponCombo_Daggers_DW");
        assert(lines[1]["is_finisher"] == true && lines[1]["is_extended_finisher"] == false && lines[1]["combo_step"] == 6);
        assert(lines[1]["missing"].size() == 1 && lines[1]["missing"][0] == "Status_Bleed");
        assert(lines[1]["inputs"]["power"] == 42.0);
        assert(lines[1]["inputs"]["mult"] == 1.15);
        assert(lines[2]["ev"] == "effect_apply" && lines[2]["cast_id"] == 1);
        assert(lines[3]["ev"] == "effect_refresh" && lines[3]["cast_id"] == 1);
        assert(lines[4]["ev"] == "effect_expire" && lines[4]["cast_id"] == 1);
        assert(!lines[5].contains("cast_id"));

        // The key order is the file's contract: t and ev first, then the ids.
        const auto first = out.str().substr(0, out.str().find('\n'));
        assert(first.rfind("{\"t\":", 0) == 0);
        assert(first.find("\"ev\":\"cast\"") < first.find("\"cast_id\":1"));
        assert(first.find("\"cast_id\":1") < first.find("\"use\":231"));
        log.close();
    }

    // Two casters: an effect follows the cast of whoever put it on, not the newest cast.
    {
        std::ostringstream out;
        auto& log = CombatLog::instance();
        log.reset();
        log.open_into(out);
        log.emit(cast(1, "Muffz", "A"));
        log.emit(cast(2, "Buddy", "B"));
        CombatEvent applied;
        applied.ev = "effect_apply";
        applied.actor = "Muffz";
        applied.target = "gm-1";
        applied.effect = "Status_Burning";
        log.emit(applied);
        const auto lines = lines_of(out.str());
        assert(lines.back()["cast_id"] == 1);
        assert(log.last_cast_of("Buddy") == 2);
        assert(log.owner_of(2) == "Buddy" && log.ability_of(1) == "A");
        log.close();
    }

    // Two players count their uses from 1: the same `use` is two casts, each hit joins its own caster's.
    {
        std::ostringstream out;
        auto& log = CombatLog::instance();
        log.reset();
        log.open_into(out);
        log.emit(cast(1, "Muffz", "A"));
        log.emit(cast(1, "Buddy", "B"));
        log.emit(hit_of(1, "Buddy"));
        log.emit(hit_of(1, "Muffz"));
        const auto lines = lines_of(out.str());
        assert(lines[0]["cast_id"] == 1 && lines[1]["cast_id"] == 2);
        assert(lines[2]["cast_id"] == 2 && lines[2]["actor"] == "Buddy" && lines[2]["ability"] == "B");
        assert(lines[3]["cast_id"] == 1 && lines[3]["actor"] == "Muffz" && lines[3]["ability"] == "A");
        assert(log.owner_of(1) == "Muffz" && log.owner_of(2) == "Buddy");
        log.close();
    }

    // A client restarting its counter repeats a `use`: the new cast is a new id, later hits follow the newest,
    // and the old cast keeps its own.
    {
        std::ostringstream out;
        auto& log = CombatLog::instance();
        log.reset();
        log.open_into(out);
        log.emit(cast(5, "Muffz", "Before"));
        log.emit(cast(5, "Muffz", "After"));
        log.emit(hit_of(5, "Muffz"));
        const auto lines = lines_of(out.str());
        assert(lines[0]["cast_id"] == 1 && lines[1]["cast_id"] == 2);
        assert(lines[2]["cast_id"] == 2 && lines[2]["ability"] == "After");
        assert(log.ability_of(1) == "Before" && log.ability_of(2) == "After");
        log.close();
    }

    // A refusal and a miss of one press share the id the press's first line took; a hit for a use the log never
    // saw a cast for still gets an id of its own, with no actor to fill in.
    {
        std::ostringstream out;
        auto& log = CombatLog::instance();
        log.reset();
        log.open_into(out);
        CombatEvent refuse = hit_of(7, "Muffz");
        refuse.ev = "refuse";
        log.emit(refuse);
        CombatEvent miss = hit_of(7, "Muffz");
        miss.ev = "miss";
        log.emit(miss);
        log.emit(hit_of(8, "Muffz"));
        const auto lines = lines_of(out.str());
        assert(lines[0]["cast_id"] == 1 && lines[1]["cast_id"] == 1 && lines[2]["cast_id"] == 2);
        assert(!lines[2].contains("actor"));
        log.close();
    }

    // The log keeps the newest kRememberedCasts casts and forgets the oldest first, whatever the client's numbers
    // do: a counter that restarts at 0 late in a session keeps its new casts, and the forgotten one is told apart.
    {
        std::ostringstream out;
        auto& log = CombatLog::instance();
        log.reset();
        log.open_into(out);
        const long long total = static_cast<long long>(CombatLog::kRememberedCasts) + 10;
        for (long long i = 0; i < total; ++i) log.emit(cast(1000000 - i, "Muffz", "A" + std::to_string(i)));
        log.emit(cast(0, "Muffz", "Restarted"));  // the client's counter restarted; the lowest number in the file
        log.emit(hit_of(0, "Muffz"));
        log.emit(hit_of(1000000, "Muffz"));       // the first cast: forgotten
        log.emit(hit_of(1000000 - total + 1, "Muffz"));  // among the newest
        const auto lines = lines_of(out.str());
        const auto& restarted_hit = lines[static_cast<size_t>(total) + 1];
        assert(restarted_hit["cast_id"] == total + 1 && restarted_hit["ability"] == "Restarted");
        const auto& forgotten = lines[static_cast<size_t>(total) + 2];
        assert(forgotten["cast_id"] == total + 2 && !forgotten.contains("actor"));
        const auto& kept = lines[static_cast<size_t>(total) + 3];
        assert(kept["cast_id"] == total && kept["ability"] == "A" + std::to_string(total - 1));
        assert(log.owner_of(1).empty() && log.owner_of(10).empty() && !log.owner_of(total).empty());
        log.close();
    }

    // A hit for a use the log has forgotten is written under an id of its own, and that id does not become the next
    // cast of the same use: a client restarting its counter is a new cast, and its own hit joins it. The lines of one
    // forgotten use (a miss and the refusal of the same press) share one id, and it is no cast: no actor, no ability.
    {
        std::ostringstream out;
        auto& log = CombatLog::instance();
        log.reset();
        log.open_into(out);
        const long long total = static_cast<long long>(CombatLog::kRememberedCasts) + 10;
        for (long long i = 0; i < total; ++i) log.emit(cast(2000000 - i, "Muffz", "A" + std::to_string(i)));
        log.emit(hit_of(2000000, "Muffz"));  // the first cast: forgotten, so this line has no cast to join
        log.emit(cast(2000000, "Muffz", "Restarted"));
        log.emit(hit_of(2000000, "Muffz"));  // the restarted cast's own hit
        log.emit(line_of("miss", 1999995, "Muffz"));    // another use past the window
        log.emit(line_of("refuse", 1999995, "Muffz"));  // the same press: one id for both lines
        const auto lines = lines_of(out.str());
        const auto& forgotten = lines[static_cast<size_t>(total)];
        const auto& restarted = lines[static_cast<size_t>(total) + 1];
        const auto& joined = lines[static_cast<size_t>(total) + 2];
        assert(forgotten["ev"] == "hit" && forgotten["cast_id"] == total + 1 && !forgotten.contains("actor"));
        assert(restarted["ev"] == "cast" && restarted["cast_id"] == total + 2 && restarted["ability"] == "Restarted");
        assert(joined["cast_id"] == restarted["cast_id"] && joined["ability"] == "Restarted");
        assert(forgotten["cast_id"] != restarted["cast_id"]);
        assert(lines[static_cast<size_t>(total) + 3]["cast_id"] == total + 3);
        assert(lines[static_cast<size_t>(total) + 4]["cast_id"] == total + 3);
        assert(log.owner_of(total + 1).empty() && log.owner_of(total + 2) == "Muffz");
        log.close();
    }

    // An id invented for a line whose cast is forgotten never takes a slot a real cast is holding: past
    // kRememberedCasts of them the newest cast is still there for its hit, and the invented ids are forgotten on
    // their own count, so a use whose id is long gone gets a new one rather than an id that means nothing.
    {
        std::ostringstream out;
        auto& log = CombatLog::instance();
        log.reset();
        log.open_into(out);
        const long long total = static_cast<long long>(CombatLog::kRememberedCasts) + 10;
        for (long long i = 0; i < total; ++i) log.emit(cast(3000000 - i, "Muffz", "A" + std::to_string(i)));
        const long long newest = total;  // the newest cast, its hit has not landed yet
        for (long long i = 0; i < total; ++i) log.emit(hit_of(4000000 + i, "Ghost"));  // every one a forgotten use
        const long long first_stray = total + 1;
        log.emit(hit_of(4000000, "Ghost"));  // the first forgotten use again, its own id long forgotten
        log.emit(hit_of(3000000 - total + 1, "Muffz"));  // the newest cast's hit, which waited through all of them
        const auto lines = lines_of(out.str());
        assert(lines[static_cast<size_t>(total)]["cast_id"] == first_stray);
        assert(lines[static_cast<size_t>(total) + 1]["cast_id"] != first_stray);
        assert(log.ability_of(newest) == "A" + std::to_string(total - 1));
        const auto& late = lines.back();
        assert(late["cast_id"] == newest && late["ability"] == "A" + std::to_string(total - 1));
        log.close();
    }

    // No file, no output, no crash.
    {
        auto& log = CombatLog::instance();
        log.close();
        assert(!log.is_open());
        log.emit(cast(9, "Nobody", "X"));
    }
    std::cout << "test_combat_log OK\n";
    return 0;
}
