#pragma once
// What one client holds of the XPTracker's Certifications (field 5) and of a Demote it was asked to confirm.
// The bootstrap (game_server_world_entry.inl, send_client_restart_native) sends the whole map under ArrayKey 1; every later change
// is retail's delta, Base = the key the client holds and ArrayKey = Base + 1 (docs/gathering-wire.md "Promotion and demotion",
// pkt236/pkt387/pkt227). A new handshake `reset`s it: a new XPTracker holds no map.
#include <cstdint>
#include <string>
#include <utility>

namespace aoc::professions {

/// The Demote a trainer asked the client to confirm (ClientShowDemoteCertConfirmation, 267), until the client's
/// ServerDemoteCertification answers it or the dialogue closes (it lives in ClientState::DialogueReplication::Active).
struct DemoteOffer {
    uint64_t leveling_type = 0;
    uint64_t profession = 0;  // the FCharacterProfessionsId guid the 267 named
    std::string trainer;      // the 32 hex digits of the FGuid the 267 named (certification_trainer.h `trainer_guid`)
    uint64_t npc = 0;         // the trainer's actor, for the reach
    double reach_cm = 0;
};

class CertificationReplication {
public:
    /// The whole map went out under ArrayKey 1 (the bootstrap).
    void bootstrapped() { key_ = 1; }
    /// A delta can only stand on a map the client holds.
    bool ready() const { return key_ > 0; }
    /// The Base of the next delta: the key the client holds. Its ArrayKey is base() + 1.
    int32_t base() const { return key_; }
    /// The delta reached the client: the key it holds is now base() + 1.
    void delta_sent() { ++key_; }
    /// One-shot login notice queued when over-cap certifications were reset at world entry, delivered once chat is open.
    void set_reset_notice(std::string notice) { reset_notice_ = std::move(notice); }
    std::string take_reset_notice() { return std::exchange(reset_notice_, {}); }
    void reset() {
        key_ = 0;
        reset_notice_.clear();
    }

private:
    int32_t key_ = 0;
    std::string reset_notice_;
};

}  // namespace aoc::professions
