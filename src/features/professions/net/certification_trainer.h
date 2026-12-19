#pragma once
// What a certification trainer does with a request, decided from the state alone (no socket, no database): the two dialogue
// choices (SetCertificationLevel Promote / Demote, docs/gathering-wire.md "Promotion and demotion") and the client's
// confirmation of a Demote (ServerDemoteCertification). GameServer::certification_choice / handle_certification_rpc
// (net/game_server/certifications.inl) carry the decision out. The rules are certification_rules.h's, UNVERIFIED there.
#include "features/professions/data/certification_rules.h"
#include "features/professions/net/certification_replication.h"
#include "features/professions/wire/certification_codec.h"
#include "protocol/emit/character_guid_codec.h"

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>

namespace aoc::professions {

struct TrainerDecision {
    enum class Kind {
        Promote,       // commit `target`, answer with the field-5 delta
        ConfirmDemote, // ask the client to confirm giving up the tier `target` stands for (267); nothing changes yet
        Refuse,        // `refusal` as a callout, the dialogue resets
    };
    Kind kind = Kind::Refuse;
    const aoc::world::CertificationRecord* target = nullptr;
    std::string refusal;
};

/// The Promote or Demote choice of `type`, for a character with `experience` in it holding `held` above Novice. `capped`:
/// whether a promotion keeps to the tiers' MaximumAllowable (AOC_CERTIFICATION_CAPS).
inline TrainerDecision decide_choice(const aoc::world::LevelingCatalog& catalog, bool promote,
                                     const aoc::world::LevelingType& type, int64_t experience,
                                     const HeldCertifications& held, bool capped = true) {
    const auto it = held.find(type.id);
    const auto change = promote ? promotion(catalog, type, experience, held, capped)
                                : demotion(catalog, it == held.end() ? catalog.starting_certification() : it->second);
    if (!change.target) return {TrainerDecision::Kind::Refuse, nullptr, change.refusal};
    return {promote ? TrainerDecision::Kind::Promote : TrainerDecision::Kind::ConfirmDemote, change.target, {}};
}

/// The FGuid a trainer is named by in the 267. UNVERIFIED: retail names the trainer by a stable FGuid of its own (pkt298,
/// pkt383: a4904cda b04a44c9 be929eec 12c7d919), and this server has no such guid for a town NPC (citizenship.inl documents
/// the same gap), so the actor's ObjectId, a tag and a zero stand in. The client echoes it back unchanged (pkt383).
inline std::string trainer_guid(uint64_t npc_actor) {
    constexpr uint32_t kTag = 0x43455254;  // "CERT": ours, not retail's
    char text[33];
    std::snprintf(text, sizeof text, "%08x%08x%08x%08x", static_cast<uint32_t>(npc_actor >> 32),
                  static_cast<uint32_t>(npc_actor), kTag, 0u);
    return text;
}

enum class DemoteReply {
    Accept,
    NoOffer,          // no Demote was offered on this connection (or the dialogue closed since)
    OtherProfession,  // the confirmation names another profession than the one offered
    OtherTrainer,     // ... or another trainer
    OutOfReach,       // the trainer is further than its reach, or where it stands is not known
};

/// Whether the client's ServerDemoteCertification answers the offer: the same profession, the trainer the 267 named, and the
/// player still beside it (`distance_cm`: AoC's distance_to_trader, nullopt when unknown).
inline DemoteReply check_demote(const std::optional<DemoteOffer>& offer,
                                const aoc::protocol::emit::DemoteCertification& call, std::optional<double> distance_cm) {
    using aoc::protocol::emit::CertificationCodec;
    if (!offer) return DemoteReply::NoOffer;
    if (call.id.guid != offer->profession || call.id.type_id != CertificationCodec::kProfessionIdType)
        return DemoteReply::OtherProfession;
    const auto trainer = aoc::protocol::emit::CharacterGuidCodec::parse(offer->trainer);
    if (!trainer || *trainer != call.interact_actor) return DemoteReply::OtherTrainer;
    if (!distance_cm || *distance_cm > offer->reach_cm) return DemoteReply::OutOfReach;
    return DemoteReply::Accept;
}

}  // namespace aoc::professions
