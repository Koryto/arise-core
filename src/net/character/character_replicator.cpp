// Holds the bodies moved out of character_replicator.h.
// The header's own file comment explains the thing.
#include "net/character/character_replicator.h"

namespace aoc::net {

bool CharacterReplicator::poll(const world::CharacterSnapshot& state,
                               protocol::emit::CharacterReplicationCodec::Binding binding,
                               Clock::time_point now, const Send& send) {
    if (!ready_ || array_key_ == 0x7fffffff) return false;
    const Clean asked{state.revision, binding.base, binding.experience_ids, binding.cap_adventuring_experience};
    if (asked == clean_) return false;
    // Character Appearance (AppearanceIDs + CharacterCustomization) is tracked separately from the rest of the
    // Pawn channel so it goes out in its own reliable bunch BEFORE HeldItems/CombatInfo on login (retail pkt 78
    // before pkt 107) and is never re-sent on weapon swaps, nudges, or stat updates (#68, #1283).
    const auto appearance = protocol::emit::CharacterReplicationCodec::appearance_component_block(state, binding);
    const auto appearance_bytes = appearance.bit_pos() > 0 ? bytes(appearance) : std::vector<uint8_t>{};
    const bool appearance_changed = !appearance_bytes.empty() && appearance_bytes != sent_appearance_;
    // Blocks built with a fixed key tell which channels changed (the key
    // only sits in FastArray headers); the send itself carries the next
    // key so the client's FastArrays advance.
    const auto probe = protocol::emit::CharacterReplicationCodec::update_blocks(
        state, binding, kProbeKey, /*include_appearance=*/false);
    std::array<bool, 3> changed{};
    for (size_t i = 0; i < 3; ++i) changed[i] = bytes(block(probe, i)) != sent_[i];
    if (!appearance_changed && !changed[0] && !changed[1] && !changed[2]) {
        clean_ = asked;
        return false;
    }
    last_attempt_ = now;
    const auto key = array_key_ + 1;
    const auto blocks = protocol::emit::CharacterReplicationCodec::update_blocks(
        state, binding, key, /*include_appearance=*/false);
    bool any = false, owed = false;
    for (size_t i = 0; i < 3; ++i) {
        if (i == 2 && appearance_changed) {
            if (!send(Blocks::kPawnChannel, appearance)) { owed = true; break; }
            sent_appearance_ = appearance_bytes;
            any = true;
        }
        if (!changed[i]) continue;
        if (!send(kChannels[i], block(blocks, i))) { owed = true; break; } // retry this and the rest next poll
        sent_[i] = bytes(block(probe, i));
        any = true;
    }
    if (any) { array_key_ = key; revision_ = state.revision; }
    if (!owed) clean_ = asked;
    return any;
}

}  // namespace aoc::net
