// Out-of-line GameServer members split from certifications.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows

// Included inside GameServer (game_server.h), after recipe_book.inl.
//
// Promotion and demotion at a certification trainer (docs/gathering-wire.md "Promotion and demotion"). The decisions are
// features/professions/net/certification_trainer.h's, the rules certification_rules.h's, the wire certification_codec.h's;
// this is the glue to the connection, the dialogue and the stored tiers.
//
//   Promote  the choice commits the next tier (CharacterPersistence::save_certification) and answers in ONE bunch: the
//            dialogue's reset, then the XPTracker's field-5 delta (pkt232 -> pkt236); a refusal is a callout and the reset.
//   Demote   the choice sends ClientShowDemoteCertConfirmation (267) alone, the dialogue stays open (pkt294 -> pkt298), and
//            remembers the offer in the dialogue (ClientState::DialogueReplication::Active::demote_offer). The client's
//            ServerDemoteCertification on the XPTracker (pkt383) commits and answers like a promotion (pkt387).
//
// The 834 the client sends behind its ServerDemoteCertification (RespType 2 / QuestResp 3 twice, then RespType 3 / Window 4:
// pkt383) find the dialogue already closed by that answer, so retail's one reset is the only one sent (`close_dialogue` sends
// nothing for a dialogue that is closed). Native mode only: the replay opens no dialogue, so no offer exists to answer.

/// The leveling type a trainer's profession names (an FCharacterProfessionsId): a crafting profession's from the recipes' XP,
/// a gathering profession's from the gathering records. 0 when neither knows it.
uint64_t GameServer::certification_leveling_type(uint64_t profession) {
    if (const auto crafted = crafting_recipes().leveling_type_of(profession)) return crafted;
    return gathering_catalog().leveling_type_of(profession);
}


/// AOC_CERTIFICATION_CAPS (docs/dev-settings.md): retail keeps to MaximumAllowable, off promotes past it.
bool GameServer::certification_caps_enforced() const {
    return aoc::config::dev_settings::choice("AOC_CERTIFICATION_CAPS") != "off";
}


/// What the character holds above Novice, per leveling type: the stored rows (an AOC_CERT_OVERRIDE is a display switch and
/// decides nothing here).
aoc::professions::HeldCertifications GameServer::held_certifications(const std::string& character_id) {
    aoc::professions::HeldCertifications held;
    for (const auto& profession : leveling_catalog().professions())
        if (const auto certification = stored_.certification(character_id, profession.id)) held[profession.id] = certification;
    return held;
}


/// Owner decision 2026-12-14: a character whose stored certifications exceed retail's cumulative MaximumAllowable caps
/// (5 Apprentice+, 4 Journeyman+, 3 Master+, 2 Grandmaster) has all certifications reset to Novice at login while keeping
/// every profession's stored XP/level intact, so the player re-certifies their chosen professions at trainers without
/// losing levels. Runs before the world-entry certification map is built so the client receives Novice immediately.
size_t GameServer::reset_overcap_certifications(ClientState& cs, const aoc::world::CharacterSnapshot& state) {
    if (!config_.native_mode || state.identity.id.empty() || !certification_caps_enforced()) return 0;
    const auto& catalog = leveling_catalog();
    const uint64_t starting = catalog.starting_certification();
    if (!starting) return 0;
    const auto held = held_certifications(state.identity.id);
    const auto audit = aoc::professions::audit_caps(catalog, held);
    if (!audit.exceeded()) return 0;

    size_t cleared = 0;
    size_t failed = 0;
    std::string names;
    for (const auto& [type_id, cert_id] : held) {
        if (!stored_.save_certification(state.identity.id, type_id, 0, starting)) {
            ++failed;
            continue;
        }
        ++cleared;
        const auto* type = catalog.find(type_id);
        const auto* tier = catalog.certification(cert_id);
        names += fmt::format("{}{} ({})", names.empty() ? "" : ", ",
                             type ? aoc::world::LevelingCatalog::short_name(*type) : fmt::format("{:#x}", type_id),
                             tier ? tier->name : fmt::format("{:#x}", cert_id));
    }
    if (cleared == 0) {
        spdlog::warn("[CertReset] {} ({}) exceeded cap ({}), but clearing stored certifications failed ({} error(s))",
                     state.identity.name, state.identity.id, audit.summary(), failed);
        return 0;
    }
    spdlog::warn("[CertReset] {} ({}) certifications exceeded cap ({}); {} profession(s) reset to Novice ({}), XP kept{}",
                 state.identity.name, state.identity.id, audit.summary(), cleared, names,
                 failed ? fmt::format(" ({} failed to clear)", failed) : std::string{});
    cs.certifications.set_reset_notice(
        "Your artisan certifications exceeded the server cap and were reset to Novice. All profession levels were kept "
        "-- please visit trainers to re-certify within the cap (5 Apprentice, 4 Journeyman, 3 Master, 2 Grandmaster).");
    return cleared;
}


/// Delivers the one-shot login notice queued by `reset_overcap_certifications`, once chat is open after world entry.
void GameServer::deliver_certification_reset_notice(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    const auto notice = cs.certifications.take_reset_notice();
    if (notice.empty()) return;
    if (!send_chat_line(cs, addr, client_key, notice, aoc::protocol::emit::ChatCategory::Motd))
        spdlog::warn("[CertReset] Reset notice could not be sent to {}", client_key);
}


/// The XP `type` holds past the cap of the tier just committed (`target`; LevelingCatalog::experience_cap, Novice 48,399 =
/// level 10) comes down to that cap and is stored with the tier (#1214): an Apprentice demoted at level 16 is a Novice at
/// level 10, not a Novice at 16 whom no grant can move. The client's experience map shows it at the next
/// replicate_character_state, like any other change of the total. A promotion only raises the cap and lowers nothing.
/// Not while config/crafting.json's certification_cap is off: then no grant is capped either.
void GameServer::hold_experience_to_certification(const aoc::world::CharacterSnapshot& state, uint64_t type,
                                      const aoc::world::CertificationRecord& target) {
    if (!crafting_settings().certification_cap) return;
    const auto& catalog = leveling_catalog();
    const auto* leveling = catalog.find(type);
    const auto cap = leveling ? catalog.experience_cap(*leveling, target.id) : std::nullopt;
    if (!cap) return;
    const auto before = character_states_.lower_leveling_experience_to(state.identity.id, type, *cap);
    if (!before) return;
    stored_.save_leveling(state.identity.id, type, *cap);
    spdlog::info("[Certification] {}'s {} comes down to {}'s cap: {} -> {} experience, level {} -> {}", state.identity.name,
                 leveling->name, target.name, *before, *cap, leveling->level_for(*before), leveling->level_for(*cap));
}


/// Commits `target` as the character's tier in `type` and tells the client: the dialogue's reset and the field-5 delta in one
/// bunch (pkt387). The commit comes first; a database that refuses changes nothing and says so. The delta's replication id is
/// the one the bootstrap gave the type (`CharacterReplicationCodec::certification_rid`). On demotion (`clamp_experience` true),
/// XP past the new tier's cap comes down to it with the commit (`hold_experience_to_certification`); a promotion never lowers
/// stored XP so a character re-certifying a high-level profession from Novice keeps its levels through each tier step.
void GameServer::apply_certification(ClientState& cs, const std::string& key, const aoc::world::CharacterSnapshot& state, uint64_t type,
                         const aoc::world::CertificationRecord& target, std::string_view why, bool clamp_experience) {
    namespace emit = aoc::protocol::emit;
    if (!stored_.save_certification(state.identity.id, type, target.id, leveling_catalog().starting_certification())) {
        spdlog::warn("[Certification] {}'s {} could not be stored; nothing changes", state.identity.name, target.name);
        send_trade_callout(cs, key, "Your certification could not be changed. Please try again later.");
        close_dialogue(cs, key, "the certification could not be stored");
        return;
    }
    if (telemetry_.on(aoc::telemetry::Family::Progression)) telemetry_.progress(state.identity.id, aoc::telemetry::Milestone::Certification, target.name, static_cast<int64_t>(type), static_cast<int64_t>(target.id));
    if (clamp_experience) hold_experience_to_certification(state, type, target);
    const auto rid = emit::CharacterReplicationCodec::certification_rid(leveling_catalog().professions(), type);
    if (!rid || !cs.certifications.ready()) {
        spdlog::warn("[Certification] {} now holds {} in {:#x}, but the client holds no map to change ({}); it learns at the "
                     "next login", state.identity.name, target.name, type, rid ? "none sent yet" : "the type is not in it");
        close_dialogue(cs, key, why);
        return;
    }
    const auto delta = emit::CertificationCodec::tier_delta({*rid, type, static_cast<int64_t>(target.id)},
                                                            experience_component_guid(key), cs.certifications.base());
    const int32_t base = cs.certifications.base();
    if (!close_dialogue(cs, key, why, &delta)) {
        spdlog::warn("[Certification] {}'s {} is stored, but the delta could not be sent; the client learns at the next login",
                     state.identity.name, target.name);
        return;
    }
    cs.certifications.delta_sent();
    spdlog::info("[Certification] {} holds {} in {:#x} (stored; field-5 delta rid {}, base {} -> key {}, {} bits)",
                 state.identity.name, target.name, type, *rid, base, cs.certifications.base(), delta.bit_pos());
}


/// A SetCertificationLevel choice of the dialogue (dialogue.inl, `Do::Close`).
void GameServer::certification_choice(ClientState& cs, const std::string& key, const std::string& who,
                          const ClientState::DialogueReplication::Active& active, const aoc::world::DialogueAction& action,
                          const std::string& picked) {
    namespace prof = aoc::professions;
    namespace emit = aoc::protocol::emit;
    const bool promote = action.certification == "Promote";
    const auto type_id = certification_leveling_type(action.profession);
    const auto* type = type_id ? leveling_catalog().find(type_id) : nullptr;
    const auto state = character_states_.snapshot(key);
    if (!config_.native_mode || !state || state->identity.id.empty() || !type ||
        !leveling_catalog().starting_certification()) {
        spdlog::warn("[Certification] {} picks {}: {}; nothing done", who, picked,
                     !type ? fmt::format("profession {:#x} has no leveling type here", action.profession)
                           : std::string("the character or the certification records are not known"));
        close_dialogue(cs, key, "the certification is not done here");
        return;
    }
    const auto xp = state->leveling_experience.find(type_id);
    // The stored XP only: an AOC_CERT_OVERRIDE floor is a display switch and decides nothing here, like `held_certifications`.
    const int64_t experience = xp == state->leveling_experience.end() ? 0 : xp->second;
    const bool capped = certification_caps_enforced();
    const auto decision =
        prof::decide_choice(leveling_catalog(), promote, *type, experience, held_certifications(state->identity.id), capped);
    using Kind = prof::TrainerDecision::Kind;
    if (decision.kind == Kind::Refuse) {
        const bool shown = send_trade_callout(cs, key, decision.refusal);
        spdlog::info("[Certification] {} picks {}: {} {} refused -- \"{}\"{}", who, picked, promote ? "promoting" : "demoting",
                     type->name, decision.refusal, shown ? "" : " (the callout could not be sent)");
        close_dialogue(cs, key, "the certification is refused");
        return;
    }
    if (decision.kind == Kind::Promote) {
        spdlog::info("[Certification] {} picks {}: {} to {}", who, picked, type->name, decision.target->name);
        apply_certification(cs, key, *state, type_id, *decision.target, "the promotion is done", false);
        return;
    }
    // Demote: the client confirms first (267), the dialogue stays open.
    prof::DemoteOffer offer{type_id, action.profession, prof::trainer_guid(active.npc), active.npc, active.reach_cm};
    if (!send_controller_rpc(cs, cs.addr, key, emit::CertificationCodec::kClientShowDemoteCertConfirmation,
                             emit::CertificationCodec::demote_confirmation(action.profession, offer.trainer))) {
        spdlog::warn("[Certification] The demotion of {}'s {} could not be offered", who, type->name);
        return;
    }
    if (cs.dialogue.active) cs.dialogue.active->demote_offer = offer;
    spdlog::info("[Certification] {} picks {}: {} down to {} offered for confirmation (267, trainer {})", who, picked, type->name,
                 decision.target->name, offer.trainer);
}


/// The XPTracker's ServerDemoteCertification (LevelingComponent field 9, pkt383), `pos` the bit after the block's two flag
/// bits. True when the block was addressed to the XPTracker and is handled here -- answered, or logged and dropped; the caller
/// then skips it by its own length, so no bit of an unmatched call stays unconsumed.
bool GameServer::handle_certification_rpc(ClientState& cs, const std::string& key, uint32_t channel, const uint8_t* data, size_t data_len,
                              size_t pos, size_t end) {
    namespace prof = aoc::professions;
    using aoc::protocol::emit::CertificationCodec;
    if (!config_.native_mode || channel != kControllerChannel) return false;
    const auto call = aoc::net::rpc::read_component_call(data, data_len, pos, end, CertificationCodec::kLevelingComponentFieldMax);
    if (!call || call->object_id != experience_component_guid(key) ||
        call->field != CertificationCodec::kServerDemoteCertification)
        return false;
    const auto state = character_states_.snapshot(key);
    const std::string who = state ? state->identity.name : key;
    const size_t parameters_end = call->parameters + static_cast<size_t>(call->parameter_bits);
    const auto demote = CertificationCodec::read_demote(data, parameters_end, call->parameters);
    if (!demote) {
        spdlog::warn("[Certification] {}'s ServerDemoteCertification ({} bits) could not be read; dropped", who,
                     call->parameter_bits);
        return true;
    }
    std::optional<prof::DemoteOffer> offer;
    if (cs.dialogue.active) offer = cs.dialogue.active->demote_offer;
    std::optional<double> distance;
    if (offer) distance = distance_to_trader(cs, offer->npc);
    const auto reply = prof::check_demote(offer, *demote, distance);
    if (reply != prof::DemoteReply::Accept || !state) {
        const char* why = "the character is not known";
        switch (reply) {
        case prof::DemoteReply::Accept: break;
        case prof::DemoteReply::NoOffer: why = "no demotion was offered here"; break;
        case prof::DemoteReply::OtherProfession: why = "it names another profession than the offer"; break;
        case prof::DemoteReply::OtherTrainer: why = "it names another trainer than the offer"; break;
        case prof::DemoteReply::OutOfReach: why = "the trainer is out of reach"; break;
        }
        // A confirmation with no offer behind it can follow the dialogue's close (the 834s processed first): worth a warning.
        if (reply == prof::DemoteReply::NoOffer)
            spdlog::warn("[Certification] {}'s ServerDemoteCertification (profession {:#x}) dropped: {}", who, demote->id.guid, why);
        else
            spdlog::info("[Certification] {}'s ServerDemoteCertification (profession {:#x}) dropped: {}", who, demote->id.guid, why);
        return true;
    }
    const auto* type = leveling_catalog().find(offer->leveling_type);
    // The rules again, on what the character holds now (it may have changed since the offer); XP plays no part in a demotion.
    const auto decision = type ? prof::decide_choice(leveling_catalog(), false, *type, 0, held_certifications(state->identity.id))
                               : prof::TrainerDecision{};
    if (decision.kind != prof::TrainerDecision::Kind::ConfirmDemote) {
        const std::string refusal = decision.refusal.empty() ? std::string("You cannot give up this certification.") : decision.refusal;
        spdlog::info("[Certification] {}'s demotion of {:#x} is refused: {}", who, offer->leveling_type,
                     type ? refusal : std::string("the type is not known"));
        send_trade_callout(cs, key, refusal);
        close_dialogue(cs, key, "the demotion is refused");
        return true;
    }
    spdlog::info("[Certification] {} confirms: {} down to {}", who, type->name, decision.target->name);
    apply_certification(cs, key, *state, offer->leveling_type, *decision.target, "the demotion is done", true);
    return true;
}
