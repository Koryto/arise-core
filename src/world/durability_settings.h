#pragma once
// config/durability.json: item durability's switches (docs/durability.md
// "Switches"). A server-owned file, not a design export: what retail does is
// the default (but for broken_tool_refused, below), and every piece no capture
// shows -- the INFERRED ones below -- can be switched here. Read
// again whenever it changes (net/durability_service.cpp
// `DurabilityService::settings`, the fishing_settings() pattern, asked on every
// keepalive), so a switch takes effect within two seconds without a restart;
// a change of broken_gear_gives_stats counts every online character's worn
// stats again at once (`apply_broken_gear_switch`).
//
// A missing file is every default. A key that is missing keeps its default;
// a key whose value is not true/false keeps its default too and says so
// (`warnings`). Keys starting with "_" are notes and are skipped.
//
//   key                      default  source
//   tool_wear                true     retail: one 302 per completed harvest, the interaction's own
//                                     DurabilityLossFormula (six tree captures of one axe, sickle, bow)
//   broken_tool_refused      false    INFERRED: no capture harvests with a broken tool. The retail basis is
//                                     the client's EAbilityFailureType::BrokenFishingRod (48,
//                                     client type layout): retail refuses fishing with a
//                                     broken rod, so a broken axe, pickaxe, sickle or bow presumably refuses
//                                     too. Off until a vendor Repair has passed the live check: the starter
//                                     Crude tools hold 37.5 and break after about 19 Juvenile trees
//   death_wear               true     retail: a death's 302 wears the worn pieces by UniversalDurabilityLoss
//                                     (four death captures: slots 5, 6, 15, 19, 20 seen; the rest of 1..21
//                                     INFERRED from "all equipped items")
//   broken_gear_gives_stats  false    INFERRED: no capture shows a broken item's stats. Off since R14-4
//                                     ("Broken gear still applies stats when durability is red"): a broken
//                                     item (durability 0, the design's own `<= 0.0` fishing-rod gate) stays
//                                     worn (retail: the repair captures) and grants nothing -- its stats, its
//                                     enchantment, its set membership, a shield's block bases -- until it is
//                                     repaired; the crate on the back keeps its slow. On, it keeps its stats,
//                                     the behaviour before R14-4
//   vendor_repair            true     retail: 685 EVendorOperations 4 at a vendor, 302 back to the max
//                                     (the REPAIR pants/shoes captures). The price is not modelled: free.
//
// The bodies are in durability_settings.cpp (library aoc_gathering).
#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json_fwd.hpp>

namespace aoc::world {

struct DurabilitySettings {
    bool tool_wear = true;
    bool broken_tool_refused = false;
    bool death_wear = true;
    bool broken_gear_gives_stats = false;
    bool vendor_repair = true;
    double repair_cost_scale = 1.0;

    /// A one-line summary, for the `[Durability] config/durability.json read: ...` line.
    std::string describe() const;

    static DurabilitySettings parse(const nlohmann::json& document, std::vector<std::string>* warnings = nullptr);

    /// Missing file: every default, and `*missing` set. Throws on a file that
    /// is not JSON (the caller keeps what it read before, or the defaults).
    static DurabilitySettings load(const std::filesystem::path& path, std::vector<std::string>* warnings = nullptr,
                                   bool* missing = nullptr);
};

}  // namespace aoc::world
