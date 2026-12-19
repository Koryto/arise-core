#pragma once
// config/fishing.json: AFK fishing's switches (docs/fishing.md "Switches"). A server-owned file, not a design
// export: what retail does is the default, and every piece no capture shows -- the INFERRED ones below -- can be
// turned off or tuned here. The server reads it again whenever it changes (fishing.inl `fishing_settings`, the
// story_settings() pattern), so a switch takes effect within two seconds without a restart.
//
// A missing file is every default. A key that is missing keeps its default; a key whose value is the wrong type or
// out of range keeps its default too and says so (`warnings`), the way config/gathering-tuning.json's loader treats
// an operator's edit that did not do what they thought. Keys starting with "_" are notes and are skipped.
//
//   key                          default   source
//   enabled                      true      retail: IsGatheringDisabled() false (the Durability_Cancel branch)
//   grant_fishing_tree           true      INFERRED: the cast's id is in 60 non-fishing protocol observations
//   certification_gate           true      retail: the tier tables' predicate (cert >= N && rod == N)
//   durability_loss              true      retail: -1 per cycle, catch or not (26 of 26 tank cycles)
//   water                        "Lakes"   INFERRED: no water volume is extracted; Lakes and Rivers roll the same
//   refuse_regions               ["OCEAN"] INFERRED: no fishing interaction uses an ocean table
//   loop_chance_percent          1.0       retail record: RandIntRange(1,100) == 1
//   loop_evaluations_per_second  15.0      INFERRED: the rate that gives retail's mean wait (6.28 s over 36)
//   cycle_restarts_at            "jump"    INFERRED: "jump" makes D the minimum jump-to-jump time (13.36 s)
//   reel_seconds                 null      null = design/fishing.json ability.reel_seconds (4.3516; retail 4.31-4.48)
//   end_item_delay_seconds       1.97      retail: 1.968 s from AbilityEnd to the montage-null item
//   cancel_on_move               true      retail record: Economy_Fishing_Cancel IsMoving
//   cancel_move_grace_seconds    0.5       INFERRED: a move that arrives within this of the press does not count
//   cancel_in_combat             true      retail record: Economy_Fishing_Cancel IsInCombat
//   second_press_ends            true      INFERRED: the ability record's second montage variant (AbilityEnd)
//   empty_catch_callout          false     retail: nothing is sent on an empty cast (24 of 24; #1712)
//   empty_catch_text             "Not even a nibble..."   UIEconomyStringTable NoHookedFish
//   node_xp.enabled / .amount    true / 28 INFERRED amount: Wildport 28 on 15 of 15 catches, Kal Torhum none
//   water_reach_cm               1500      asked for (the team's round-11 report: "10-15 meters of water"): how near
//                                          the nearest water must be (fishing_water.h); retail's projectile flies up
//                                          to 150 m, where it lands is in no capture
//   water_below_feet_cm          1000      INFERRED: retail's fishers stood 2.6 m (Wildport) and 0.4 m (Kal Torhum)
//                                          over their water (SEEN); 10 m is room for a quay and a river town's bank
//                                          (Vinebreach's, 8.1-9.6 m over its river), deeper a cliff or a bridge
//   water_above_feet_cm          150       INFERRED: standing in water up to the waist
//   no_water_refuses_press       true      asked for ("should only be usable within 10-15 meters of water"): a press
//                                          with no water near is refused; false starts it and jumps to CastFail
//   no_water_fail_seconds        1.5       INFERRED: with no_water_refuses_press false, the press to the CastFail jump
//   no_water_callout             true      INFERRED: retail's client holds the text; who shows it is unknown
//   no_water_text                "Cast hit invalid fishing location."   the client's own string (exe, UTF-16)
// The water check itself is AOC_FISHING_WATER (config/dev_settings.h): retail, or off as before the check.
#include "world/fishing/fishing_water.h"   // the probe water_reach_cm reaches for

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::world::fishing {

struct FishingSettings {
    bool enabled = true;
    bool grant_fishing_tree = true;
    bool certification_gate = true;
    bool durability_loss = true;
    std::string water = "Lakes";                         // "Lakes" or "Rivers"
    std::vector<std::string> refuse_regions{"OCEAN"};    // region codes: RVR SAN TUR JUN ANV OCEAN
    double loop_chance_percent = 1.0;                    // (0, 100]
    double loop_evaluations_per_second = 15.0;           // > 0
    bool cycle_restarts_at_result = false;               // "cycle_restarts_at": "jump" (false) | "result" (true)
    std::optional<double> reel_seconds;                  // > 0, or null for the design's
    double end_item_delay_seconds = 1.97;                // >= 0
    bool cancel_on_move = true;
    double cancel_move_grace_seconds = 0.5;              // >= 0
    bool cancel_in_combat = true;
    bool second_press_ends = true;
    bool empty_catch_callout = false;
    std::string empty_catch_text = "Not even a nibble...";
    bool node_xp_enabled = true;
    int node_xp_amount = 28;                             // >= 0
    double water_reach_cm = 1500.0;                      // > 0, at most 15000
    double water_below_feet_cm = 1000.0;                 // >= 0
    double water_above_feet_cm = 150.0;                  // >= 0
    bool no_water_refuses_press = true;
    double no_water_fail_seconds = 1.5;                  // >= 0
    bool no_water_callout = true;
    std::string no_water_text = "Cast hit invalid fishing location.";

    /// The window round the feet a water surface must lie in (world/water_volumes.h).
    WaterWindow water_window() const { return {water_below_feet_cm, water_above_feet_cm}; }

    bool refuses_region(const std::string& code) const {
        for (const auto& r : refuse_regions) if (r == code) return true;
        return false;
    }

    /// A one-line summary of every key, for the `[Fishing] config/fishing.json read: ...` line.
    std::string describe() const {
        const auto on = [](bool b) { return b ? "on" : "off"; };
        std::string regions;
        for (const auto& r : refuse_regions) regions += (regions.empty() ? "" : ",") + r;
        const auto number = [](double v) {
            auto text = std::to_string(v);
            while (text.size() > 1 && text.back() == '0') text.pop_back();
            if (!text.empty() && text.back() == '.') text.pop_back();
            return text;
        };
        return std::string("fishing ") + on(enabled) + ", Fishing tree " + on(grant_fishing_tree) +
               ", certification gate " + on(certification_gate) + ", rod wear " + on(durability_loss) +
               ", water " + water + ", refused regions [" + regions + "], loop " + number(loop_chance_percent) +
               "% x " + number(loop_evaluations_per_second) + "/s, cycle restarts at " +
               (cycle_restarts_at_result ? "the result" : "the jump") + ", reel " +
               (reel_seconds ? number(*reel_seconds) + "s" : std::string("design")) + ", end item after " +
               number(end_item_delay_seconds) + "s, cancel on move " + on(cancel_on_move) + " (grace " +
               number(cancel_move_grace_seconds) + "s), cancel in combat " + on(cancel_in_combat) +
               ", second press ends " + on(second_press_ends) + ", empty-catch line " + on(empty_catch_callout) +
               " (\"" + empty_catch_text + "\"), node XP " + on(node_xp_enabled) + " (" +
               std::to_string(node_xp_amount) + "), water reach " + number(water_reach_cm) + " cm (surface " +
               number(water_below_feet_cm) + " cm under the feet to " + number(water_above_feet_cm) +
               " over), no water " +
               (no_water_refuses_press ? std::string("refuses the press")
                                       : "fails after " + number(no_water_fail_seconds) + "s") +
               ", no-water line " + on(no_water_callout) + " (\"" + no_water_text + "\")";
    }

    static FishingSettings parse(const nlohmann::json& document, std::vector<std::string>* warnings = nullptr) {
        FishingSettings s;
        if (!document.is_object()) {
            warn(warnings, "the file is not a JSON object: every default applies");
            return s;
        }
        const auto boolean = [&](const char* key, bool& out) {
            if (!document.contains(key)) return;
            if (document.at(key).is_boolean()) out = document.at(key).get<bool>();
            else warn(warnings, std::string(key) + " is not true/false: kept " + (out ? "true" : "false"));
        };
        const auto number = [&](const char* key, double& out, double low, bool low_open) {
            if (!document.contains(key)) return;
            const auto& v = document.at(key);
            if (!v.is_number()) { warn(warnings, std::string(key) + " is not a number: kept the default"); return; }
            const double d = v.get<double>();
            if (!std::isfinite(d) || (low_open ? d <= low : d < low)) {
                warn(warnings, std::string(key) + " = " + std::to_string(d) + " is out of range: kept the default");
                return;
            }
            out = d;
        };
        boolean("enabled", s.enabled);
        boolean("grant_fishing_tree", s.grant_fishing_tree);
        boolean("certification_gate", s.certification_gate);
        boolean("durability_loss", s.durability_loss);
        if (document.contains("water")) {
            const auto& v = document.at("water");
            if (v.is_string() && (v.get<std::string>() == "Lakes" || v.get<std::string>() == "Rivers"))
                s.water = v.get<std::string>();
            else warn(warnings, "water is neither \"Lakes\" nor \"Rivers\": kept \"" + s.water + "\"");
        }
        if (document.contains("refuse_regions")) {
            const auto& v = document.at("refuse_regions");
            bool ok = v.is_array();
            std::vector<std::string> regions;
            if (ok) for (const auto& r : v) {
                if (!r.is_string()) { ok = false; break; }
                regions.push_back(r.get<std::string>());
            }
            if (ok) s.refuse_regions = std::move(regions);
            else warn(warnings, "refuse_regions is not a list of region codes: kept the default");
        }
        number("loop_chance_percent", s.loop_chance_percent, 0.0, true);
        if (s.loop_chance_percent > 100.0) {
            warn(warnings, "loop_chance_percent is above 100: kept 100");
            s.loop_chance_percent = 100.0;
        }
        number("loop_evaluations_per_second", s.loop_evaluations_per_second, 0.0, true);
        if (document.contains("cycle_restarts_at")) {
            const auto& v = document.at("cycle_restarts_at");
            if (v.is_string() && v.get<std::string>() == "jump") s.cycle_restarts_at_result = false;
            else if (v.is_string() && v.get<std::string>() == "result") s.cycle_restarts_at_result = true;
            else warn(warnings, "cycle_restarts_at is neither \"jump\" nor \"result\": kept \"jump\"");
        }
        if (document.contains("reel_seconds") && !document.at("reel_seconds").is_null()) {
            double reel = 0;
            number("reel_seconds", reel, 0.0, true);
            if (reel > 0) s.reel_seconds = reel;
        }
        number("end_item_delay_seconds", s.end_item_delay_seconds, 0.0, false);
        boolean("cancel_on_move", s.cancel_on_move);
        number("cancel_move_grace_seconds", s.cancel_move_grace_seconds, 0.0, false);
        boolean("cancel_in_combat", s.cancel_in_combat);
        boolean("second_press_ends", s.second_press_ends);
        boolean("empty_catch_callout", s.empty_catch_callout);
        if (document.contains("empty_catch_text")) {
            const auto& v = document.at("empty_catch_text");
            if (v.is_string() && !v.get<std::string>().empty()) s.empty_catch_text = v.get<std::string>();
            else warn(warnings, "empty_catch_text is not a non-empty string: kept the default");
        }
        if (document.contains("node_xp")) {
            const auto& v = document.at("node_xp");
            if (!v.is_object()) {
                warn(warnings, "node_xp is not an object: kept the default");
            } else {
                if (v.contains("enabled")) {
                    if (v.at("enabled").is_boolean()) s.node_xp_enabled = v.at("enabled").get<bool>();
                    else warn(warnings, "node_xp.enabled is not true/false: kept the default");
                }
                if (v.contains("amount")) {
                    if (v.at("amount").is_number_integer() && v.at("amount").get<int64_t>() >= 0 &&
                        v.at("amount").get<int64_t>() <= 1000000)
                        s.node_xp_amount = static_cast<int>(v.at("amount").get<int64_t>());
                    else warn(warnings, "node_xp.amount is not a whole number >= 0: kept the default");
                }
            }
        }
        number("water_reach_cm", s.water_reach_cm, 0.0, true);
        if (s.water_reach_cm > 15000.0) {   // Fishing_Projectile's range (design/projectile-records.json)
            warn(warnings, "water_reach_cm is past the lure's range (15000): kept 15000");
            s.water_reach_cm = 15000.0;
        }
        number("water_below_feet_cm", s.water_below_feet_cm, 0.0, false);
        number("water_above_feet_cm", s.water_above_feet_cm, 0.0, false);
        boolean("no_water_refuses_press", s.no_water_refuses_press);
        number("no_water_fail_seconds", s.no_water_fail_seconds, 0.0, false);
        boolean("no_water_callout", s.no_water_callout);
        if (document.contains("no_water_text")) {
            const auto& v = document.at("no_water_text");
            if (v.is_string() && !v.get<std::string>().empty()) s.no_water_text = v.get<std::string>();
            else warn(warnings, "no_water_text is not a non-empty string: kept the default");
        }
        static const char* const kKnown[] = {
            "enabled", "grant_fishing_tree", "certification_gate", "durability_loss", "water", "refuse_regions",
            "loop_chance_percent", "loop_evaluations_per_second", "cycle_restarts_at", "reel_seconds",
            "end_item_delay_seconds", "cancel_on_move", "cancel_move_grace_seconds", "cancel_in_combat",
            "second_press_ends", "empty_catch_callout", "empty_catch_text", "node_xp", "water_reach_cm",
            "water_below_feet_cm", "water_above_feet_cm", "no_water_refuses_press", "no_water_fail_seconds",
            "no_water_callout", "no_water_text"};
        for (const auto& [key, value] : document.items()) {
            (void)value;
            if (!key.empty() && key[0] == '_') continue;
            bool known = false;
            for (const auto* k : kKnown) if (key == k) known = true;
            if (!known) warn(warnings, "unknown key \"" + key + "\" is ignored");
        }
        return s;
    }

    /// Missing file: every default, and `*missing` set. Throws on a file that is not JSON (the caller keeps what
    /// it read before, or the defaults).
    static FishingSettings load(const std::filesystem::path& path, std::vector<std::string>* warnings = nullptr,
                                bool* missing = nullptr) {
        std::ifstream input(path);
        if (missing) *missing = !input;
        if (!input) return {};
        return parse(nlohmann::json::parse(input), warnings);
    }

private:
    static void warn(std::vector<std::string>* warnings, std::string text) {
        if (warnings) warnings->push_back(std::move(text));
    }
};

}  // namespace aoc::world::fishing
