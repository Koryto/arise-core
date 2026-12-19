// Included inside GameServer (game_server.h), after dialogue.inl.
//
// The account combat settings, Options > Combat: auto-attack, tab target,
// soft lock, held abilities, floating text, VFX, PvP
// (protocol/emit/combat_settings_codec.h, docs/abilities.md "Account combat
// settings live on the controller").
//
// The client keeps them in its UISave and sends them at every login as
// 1006 ServerUpdateAccountCombatSettings, and again on every change. Retail
// assigns them to the controller's CharacterInGameSettings.CombatSettings,
// which replicates back to the owner; the client reads its options and its
// auto-attack from that copy only. Before this answered, 1006 went to
// log_unhandled_rpc and every login left the client on the constructor's
// defaults: auto-attack off, the tab-target angles and radius back to
// stock (Runentals, Discord #bugs, 2026-10-09).
//
// Nothing is stored past the connection: retail keeps no database copy
// either (the backend's FCombatPlayerSettingsData has no auto-attack), and
// the client sends its own at every login.

/// What the log says of a set of settings: auto-attack and the tab-target
/// cone, the ones a player notices after a relog.
std::string combat_settings_text(const aoc::protocol::emit::CombatSettingsCodec::Values& values) {
    using Codec = aoc::protocol::emit::CombatSettingsCodec;
    std::string auto_attack = Codec::flag(values, Codec::kAutoAttackEnabled) ? "auto-attack on" : "auto-attack off";
    std::string how;
    const auto add = [&](size_t leaf, const char* what) {
        if (!Codec::flag(values, leaf)) return;
        if (!how.empty()) how += ", ";
        how += what;
    };
    add(Codec::kAutoAttackToggle, "toggle");
    add(Codec::kAutoAttackAfterMelee, "after melee");
    add(Codec::kAutoAttackAfterRanged, "after ranged");
    add(Codec::kAutoAttackStopsAfterAbility, "stops after an ability");
    if (!how.empty()) auto_attack += " (" + how + ")";
    return fmt::format("{}; tab target harm {:g} deg, help {:g} deg, radius {:g}", auto_attack,
                       Codec::as_float(values, Codec::kMayHarmAngle), Codec::as_float(values, Codec::kMayHelpAngle),
                       Codec::as_float(values, Codec::kProximityRadius));
}

/// Who the log names: the character, or the connection's key while it has
/// none yet.
std::string combat_settings_owner(const std::string& client_key) {
    const auto state = character_states_.snapshot(client_key);
    return state ? state->identity.name : client_key;
}

/// The settings this connection holds, back to the client as its
/// controller's CharacterInGameSettings.CombatSettings, reliably on the
/// controller channel. True when they went out; `bits` is the block's size.
bool send_combat_settings(ClientState& cs, const std::string& client_key, size_t& bits) {
    bits = 0;
    if (!cs.combat_settings.values) return false;
    const auto block = aoc::protocol::emit::CombatSettingsCodec::property_block(*cs.combat_settings.values);
    cs.combat_settings.sent = send_reliable_blocks(cs, cs.addr, client_key, kControllerChannel, block);
    if (cs.combat_settings.sent) bits = block.bit_pos();
    return cs.combat_settings.sent;
}

/// 1006 ServerUpdateAccountCombatSettings: kept, and answered at once with
/// the whole struct, as retail's assignment replicates. A copy equal to the
/// one the controller was already sent gets no answer, as retail
/// replication sends nothing for an unchanged property
/// (CombatSettingsCodec::needs_echo). So an echo that made the client
/// send again would end there, not loop. A payload that does not read as
/// the 594 bits of a sent struct is logged as unhandled and changes nothing.
void handle_account_combat_settings(ClientState& cs, const std::string& client_key, const uint8_t* data,
                                    size_t data_len, size_t pos, uint64_t payload_bits) {
    using Codec = aoc::protocol::emit::CombatSettingsCodec;
    const auto values = Codec::parse(data, data_len, pos, payload_bits);
    if (!values) {
        log_unhandled_rpc(cs, client_key, kControllerChannel, kServerUpdateAccountCombatSettings, data, data_len,
                          pos, payload_bits);
        return;
    }
    const std::string who = combat_settings_owner(client_key);
    if (!Codec::needs_echo(cs.combat_settings.values, cs.combat_settings.sent, *values)) {
        spdlog::info("[CombatSettings] {}: unchanged -- {}; the controller already holds them, nothing back", who,
                     combat_settings_text(*values));
        return;
    }
    const bool first = !cs.combat_settings.values;
    const bool dual_mode_was_on = !first && Codec::flag(*cs.combat_settings.values, Codec::kEnableDefensiveTarget);
    cs.combat_settings.values = *values;
    // Dual Mode switched off: the client may send no cleared Defensive call, so the slot is emptied
    // here and a help goes to the Offensive selection again (ClientState::help_target). Only the
    // switch: a client whose setting already read off still uses the Defensive slot (#959), and any
    // other option changed must not drop the friend it holds there.
    if (dual_mode_was_on && !Codec::flag(*values, Codec::kEnableDefensiveTarget)) cs.defensive_target = {};
    size_t bits = 0;
    if (!send_combat_settings(cs, client_key, bits)) {
        // Before the world bootstrap, on_world_bootstrap_complete sends them
        // (flush_combat_settings). After it, nothing retries: the copy stays
        // held and unsent, so the next 1006 is answered even if unchanged.
        if (cs.world_bootstrap_complete)
            spdlog::warn("[CombatSettings] {}: {}; the controller channel did not take them, so they wait for the "
                         "next 1006 (a change in Options > Combat, or the next login)", who,
                         combat_settings_text(*values));
        else
            spdlog::warn("[CombatSettings] {}: {}; the controller channel takes nothing yet, so they go back once "
                         "the world is in", who, combat_settings_text(*values));
        return;
    }
    spdlog::info("[CombatSettings] {}: {} -- {} ({} bits back)", who,
                 first ? "the saved settings at login" : "changed", combat_settings_text(*values), bits);
}

/// Settings a 1006 brought before the controller channel could take them,
/// sent once the world bootstrap is through (on_world_bootstrap_complete).
/// This is the only retry. A copy that fails here, or fails after the
/// bootstrap, waits for the client's next 1006.
void flush_combat_settings(ClientState& cs, const std::string& client_key) {
    if (!cs.combat_settings.values || cs.combat_settings.sent) return;
    size_t bits = 0;
    const std::string who = combat_settings_owner(client_key);
    if (!send_combat_settings(cs, client_key, bits)) {
        spdlog::warn("[CombatSettings] {}: {}; the controller channel still takes nothing, so they wait for the "
                     "next 1006 (a change in Options > Combat, or the next login)", who,
                     combat_settings_text(*cs.combat_settings.values));
        return;
    }
    spdlog::info("[CombatSettings] {}: {} -- sent after the world bootstrap ({} bits)", who,
                 combat_settings_text(*cs.combat_settings.values), bits);
}
