#pragma once
#include "protocol/emit/character_replication_codec.h"
#include <array>
#include <chrono>
#include <functional>
#include <vector>

namespace aoc::net {
// Per-connection delivery cursor. No socket, repository or domain mutation.
// The owner serializes access with its connection lock. Each poll builds the
// character's blocks for the three actor channels and sends, reliably, only
// the channels whose bytes differ from what the client last received, so a
// vital regenerating every second (carried by the stat array, not by these
// blocks) does not make the client rebuild its HUD. A send that fails leaves
// the channel marked unsent, so the next poll retries the same bytes.
// A poll that ends owing nothing remembers the character's revision and
// binding: every field the blocks are built from moves `Character::revision_`
// when it changes, so the next poll at the same revision owes nothing either
// and returns before encoding (that encoding was 18 % of the combat thread's
// upkeep at 186 players, live 2026-11-22).
class CharacterReplicator {
public:
    using Clock = std::chrono::steady_clock;
    using Blocks = protocol::emit::CharacterReplicationCodec::UpdateBlocks;
    using Send = std::function<bool(uint32_t channel, const protocol::emit::BunchWriter& blocks)>;
    void reset() { *this = CharacterReplicator{}; }
    bool ready() const { return ready_; }
    void initialized(uint64_t revision, Clock::time_point now) {
        ready_ = true; revision_ = revision; array_key_ = 1; last_attempt_ = now;
        clean_ = {};
        for (auto& sent : sent_) sent.clear();
        sent_appearance_.clear();
    }
    // True when at least one channel was sent.
    bool poll(const world::CharacterSnapshot& state,
              protocol::emit::CharacterReplicationCodec::Binding binding,
              Clock::time_point now, const Send& send);
private:
    static constexpr std::array<uint32_t, 3> kChannels{Blocks::kControllerChannel, Blocks::kPlayerStateChannel, Blocks::kPawnChannel};
    static constexpr uint32_t kProbeKey = 1;
    static const protocol::emit::BunchWriter& block(const Blocks& blocks, size_t i) {
        return i == 0 ? blocks.controller : i == 1 ? blocks.player_state : blocks.pawn;
    }
    static std::vector<uint8_t> bytes(const protocol::emit::BunchWriter& writer) {
        return {writer.data(), writer.data() + (writer.bit_pos() + 7) / 8};
    }
    // What a poll that owed nothing was given; revision 0 is none (a character starts at 1).
    struct Clean {
        uint64_t revision = 0, base = 0;
        const protocol::emit::ExperienceIds* experience_ids = nullptr;
        bool cap_adventuring_experience = false;
        bool operator==(const Clean&) const = default;
    };
    bool ready_ = false;
    Clean clean_;
    uint64_t revision_ = 0;
    uint32_t array_key_ = 1;
    Clock::time_point last_attempt_{};
    std::array<std::vector<uint8_t>, 3> sent_;
    std::vector<uint8_t> sent_appearance_;
};
}
