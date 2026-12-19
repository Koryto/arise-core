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
uint64_t certification_leveling_type(uint64_t profession);
bool certification_caps_enforced() const;
aoc::professions::HeldCertifications held_certifications(const std::string& character_id);
size_t reset_overcap_certifications(ClientState& cs, const aoc::world::CharacterSnapshot& state);
void deliver_certification_reset_notice(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);
void hold_experience_to_certification(const aoc::world::CharacterSnapshot& state, uint64_t type,
                                      const aoc::world::CertificationRecord& target);
void apply_certification(ClientState& cs, const std::string& key, const aoc::world::CharacterSnapshot& state, uint64_t type,
                         const aoc::world::CertificationRecord& target, std::string_view why, bool clamp_experience);
void certification_choice(ClientState& cs, const std::string& key, const std::string& who,
                          const ClientState::DialogueReplication::Active& active, const aoc::world::DialogueAction& action,
                          const std::string& picked);
bool handle_certification_rpc(ClientState& cs, const std::string& key, uint32_t channel, const uint8_t* data, size_t data_len,
                              size_t pos, size_t end);
