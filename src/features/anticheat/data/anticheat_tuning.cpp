#include "features/anticheat/data/anticheat_tuning.h"

#include <fstream>

#include "features/anticheat/data/tuning_json.h"

namespace aoc::anticheat {

AnticheatTuning AnticheatTuning::load(const std::filesystem::path& path) {
    using namespace tuning_json;
    AnticheatTuning tuning;
    std::error_code exists_error;
    if (!std::filesystem::exists(path, exists_error)) return tuning;
    try {
        std::ifstream stream(path);
        if (!stream) return tuning;
        nlohmann::json document;
        stream >> document;
        if (!document.is_object()) throw std::runtime_error("the document is not an object");

        auto section = object(document, "transport");
        tuning.transport.rpc_per_s = positive(section, "transport", "rpc_per_s", tuning.transport.rpc_per_s);
        tuning.transport.rpc_burst = positive(section, "transport", "rpc_burst", tuning.transport.rpc_burst);
        tuning.transport.max_datagram_bytes = static_cast<uint32_t>(
            positive(section, "transport", "max_datagram_bytes", tuning.transport.max_datagram_bytes));
        tuning.transport.drop_oversize = flag(section, "transport", "drop_oversize", tuning.transport.drop_oversize);

        section = object(document, "chat");
        tuning.chat.per_s = positive(section, "chat", "per_s", tuning.chat.per_s);
        tuning.chat.burst = positive(section, "chat", "burst", tuning.chat.burst);
        tuning.chat.global_every_s = positive(section, "chat", "global_every_s", tuning.chat.global_every_s);

        section = object(document, "reach");
        tuning.reach.enabled = flag(section, "reach", "enabled", tuning.reach.enabled);
        tuning.reach.interact_cm = positive(section, "reach", "interact_cm", tuning.reach.interact_cm);

        tuning.foliage_state.enabled = flag(object(document, "foliage_state"), "foliage_state", "enabled", true);

        section = object(document, "abilities");
        tuning.abilities.enabled = flag(section, "abilities", "enabled", tuning.abilities.enabled);
        tuning.abilities.aim_tolerance_cm = positive(section, "abilities", "aim_tolerance_cm", tuning.abilities.aim_tolerance_cm);
        tuning.abilities.vertical_slack_cm = positive(section, "abilities", "vertical_slack_cm", tuning.abilities.vertical_slack_cm);

        tuning.revive.enabled = flag(object(document, "revive"), "revive", "enabled", true);

        section = object(document, "movement");
        auto& gate = tuning.movement.gate;
        gate.walk_cm_s = positive(section, "movement", "walk_cm_s", gate.walk_cm_s);
        gate.slack = positive(section, "movement", "slack", gate.slack);
        gate.burst_cm = positive(section, "movement", "burst_cm", gate.burst_cm);
        gate.step_cm = positive(section, "movement", "step_cm", gate.step_cm);
        gate.clock_ratio = positive(section, "movement", "clock_ratio", gate.clock_ratio);
        gate.clock_margin_s = positive(section, "movement", "clock_margin_s", gate.clock_margin_s);
        auto& enforce = tuning.movement.enforce;
        const auto modes = object(section, "enforce");
        enforce.speed = mode(modes, "movement.enforce", "speed", enforce.speed);
        enforce.teleport = mode(modes, "movement.enforce", "teleport", enforce.teleport);
        enforce.clock = mode(modes, "movement.enforce", "clock", enforce.clock);
        enforce.flying = mode(modes, "movement.enforce", "flying", enforce.flying);

        section = object(document, "kill_credit");
        tuning.kill_credit.enabled = flag(section, "kill_credit", "enabled", tuning.kill_credit.enabled);
        tuning.kill_credit.min_share = positive(section, "kill_credit", "min_share", tuning.kill_credit.min_share);
        tuning.kill_credit.party_radius_cm = positive(section, "kill_credit", "party_radius_cm", tuning.kill_credit.party_radius_cm);
        tuning.kill_credit.party_level_gap = positive(section, "kill_credit", "party_level_gap", tuning.kill_credit.party_level_gap);
        tuning.kill_credit.exclusive_tag = flag(section, "kill_credit", "exclusive_tag", tuning.kill_credit.exclusive_tag);

        section = object(document, "stealth");
        tuning.stealth.hide = flag(section, "stealth", "hide", tuning.stealth.hide);
        tuning.stealth.margin_cm = positive(section, "stealth", "margin_cm", tuning.stealth.margin_cm);
    } catch (const std::exception& ex) {
        spdlog::warn("[Tuning] anticheat: cannot read {}: {} -- defaults", path.string(), ex.what());
        return AnticheatTuning{};
    }
    spdlog::info("[Tuning] anticheat: rpc {}/s burst {}, datagram {} B{}, chat {}/s burst {}, global every {} s, reach {}{} cm, "
                 "foliage state {}, abilities {}, revive {}, kill credit {} (share {}, party {} cm, level gap {}, exclusive {}), movement enforce speed/teleport/clock/flying {}/{}/{}/{}, stealth hide {} (margin {} cm) ({})",
                 tuning.transport.rpc_per_s, tuning.transport.rpc_burst, tuning.transport.max_datagram_bytes,
                 tuning.transport.drop_oversize ? " (oversize dropped)" : " (oversize logged)", tuning.chat.per_s,
                 tuning.chat.burst, tuning.chat.global_every_s, tuning.reach.enabled ? "on " : "off ",
                 tuning.reach.interact_cm, tuning.foliage_state.enabled ? "on" : "off",
                 tuning.abilities.enabled ? "on" : "off", tuning.revive.enabled ? "on" : "off", tuning.kill_credit.enabled ? "on" : "off", tuning.kill_credit.min_share,
                 tuning.kill_credit.party_radius_cm, tuning.kill_credit.party_level_gap, tuning.kill_credit.exclusive_tag ? "on" : "off",
                 mode_name(tuning.movement.enforce.speed), mode_name(tuning.movement.enforce.teleport),
                 mode_name(tuning.movement.enforce.clock), mode_name(tuning.movement.enforce.flying), tuning.stealth.hide ? "on" : "off", tuning.stealth.margin_cm, path.string());
    return tuning;
}

}  // namespace aoc::anticheat
