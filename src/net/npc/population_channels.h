#pragma once
#include "net/npc/mount_channels.h"
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace aoc::net {
// The world population uses the same reserved channel per actor on every
// connection. Legacy NPC/GM and lingering allocators stop below this range.
inline constexpr uint32_t kPopulationFirstChannel = 8192;
inline constexpr uint32_t kPopulationChannelCapacity = 32768 - kPopulationFirstChannel;

// Below the population the two one-way counts split the range, so neither
// can reach the other. The GM spawns climb from 150, stepping over the mount
// ring (net/npc/mount_channels.h), and stop here; the lingering zones start
// here and stop at the population. Both used to count up from 208 to the
// population, so from the fifty-first GM spawn of a session a spawned mob
// and a Wall or a field could be given the same channel, both opened at the
// fixed first sequence: the second open was dropped and the first close took
// the channel from under the other (docs/open-defects.md). That left 3,914
// GM spawns here (150..4095, less the mount/pet/boat rings) and 4,096 zones
// a connection -- not "which no session spends": a soak that never relogged
// spent every one of the 3,914 in under an hour and then refused every GM
// spawn until the connection's spawner was forgotten (relog or restart;
// docs/mr-gm-spawn-channels.md). A live GM spawn no longer counts through
// here at all: `spawn_for_gm`'s drain now draws its channel from the
// connection's own PopulationChannelPool instead (NpcSpawnService::spawn's
// `assigned_channel`), which gives it back once the client acks the close,
// the same as the world population always has. This range, and the
// counter below that climbs it, are still what the bootstrap roster's
// spawns use, and what NpcSpawnService falls back to when no channel is
// passed in (its own tests among them).
inline constexpr uint32_t kLingeringFirstChannel = 4096;
// Where the GM spawns' count starts. Here with the rest of the map because a
// connection's reset has to know the range: a new session's spawner starts
// again from here (GameServer's forget_connection_locked drops the old one),
// so the reliable counts the last session left on these channels must go too
// (ClientState::init_sequences).
inline constexpr uint32_t kGmSpawnFirstChannel = 150;
static_assert(kGmSpawnFirstChannel < kLingeringFirstChannel);
static_assert(kLingeringFirstChannel < kPopulationFirstChannel);
// Where the world-bootstrap roster's spawns start. NpcSpawnService's
// `first_channel` defaults to this (net/npc/npc_spawn_service.h), which is
// what world_bootstrap_emitter.cpp relies on by not passing one. Named here,
// next to kGmSpawnFirstChannel, so the two stay ordered: the roster
// validator (world/npc.h) accepts up to 100 entries, which reaches channel
// 199 from here, and nothing else checks that range against a GM spawn's.
// The static_assert below catches the two drifting apart at compile time --
// e.g. raising the roster's default past 150 -- since NpcSpawnService reads
// this same constant rather than its own literal.
inline constexpr uint32_t kRosterFirstChannel = 100;
static_assert(kRosterFirstChannel < kGmSpawnFirstChannel);
// The mount ring lies inside the GM spawns' range, and the reset counts on it:
// ClientState::init_sequences forgets the ring's reliable counts only because
// it clears that whole range, and it never asks is_mount_channel.
static_assert(kGmSpawnFirstChannel <= kMountFirstChannel && kMountChannelsEnd <= kLingeringFirstChannel);
// And the Summoner's pet ring right after it (net/npc/mount_channels.h), for
// the same reason: init_sequences forgets a pet channel's count only because
// it lies inside the GM spawns' range too.
static_assert(kGmSpawnFirstChannel <= kPetFirstChannel && kPetChannelsEnd <= kLingeringFirstChannel);
// And the boats' (docs/boats.md 4.3).
static_assert(kGmSpawnFirstChannel <= kBoatFirstChannel && kBoatChannelsEnd <= kLingeringFirstChannel);

/// The population channels of one connection: taken when a monster is
/// opened there, and given back only once the client has everything that
/// was sent on the index -- the close included.
///
/// Given back at once, as it was until 2026-09-22, an index was open again in
/// the same tick it was closed (`tick_monster_population` closes first and
/// opens after), and the reopen went out a few milliseconds behind the
/// close, one channel sequence after it. What the client does with that pair
/// when the close's packet is lost is read out of the client binary
/// (CL439850; docs/open-defects.md, "A lost packet stalled a channel"):
///
///  * a reliable bunch that is not `InReliable[ch] + 1` is queued on the
///    channel (`UChannel::ReceivedRawBunch`, client_routine, "Queuing bunch
///    with unreceived dependency"), and the queue is an error at 512;
///  * the client acknowledges the queued packet, so it is never reported
///    lost and never comes back (the only skip-ack is gated on
///    bPartialCustomExportsFinal, which this server writes 0);
///  * a close processed in order deletes the channel, and `UChannel::CleanUp`
///    (protocol-ref) frees the queue with it -- and leaves `InReliable` alone.
///
/// So with the close lost, the reopen waits behind it for good; with the
/// close resent, the close lands, the queued reopen is freed unread, and the
/// next monster on the index never appears -- or, if the next bunch there is
/// that monster's own close, it finds no channel, and a close carries no
/// channel name to make one from: "ReceivedPacket: Connection unknown channel
/// type", ConnectionLost. Neither is safe. What is, is what stock UE does
/// before it lets a channel index go (`OpenAcked && Closing && !OutRec`,
/// read from engine source, not from this client): the index waits, closing,
/// until the resend record holds nothing of it unacknowledged, the close
/// included. Then nothing on the client can be queued behind the close, and
/// a resent close either fills its own gap or is dropped as a duplicate.
///
/// An index whose bunches the record ever forgot unacknowledged (its bound,
/// a report too far ahead, a resend that could not go out) may hold a gap on
/// the client that nothing fills any more; it is retired, never handed out
/// again. There are 24576 of them per connection, so that costs nothing a
/// session will see.
///
/// An actor whose old index is still closing is not opened again until it is
/// free: the client still has the actor's id bound to the old channel. The
/// client has a message for a related case ("Queuing bunch because another
/// channel (that closed) is processing bunches for this guid still"), but it
/// covers only a close it has already processed.
///
/// An actor whose old index was retired -- its close never went out
/// (`abandon`), or the record forgot something of the index (`reclaim`) --
/// is not opened again at all on this connection: stranded. Whether the
/// client ever processed that close is not known, so the actor may still be
/// bound to the old channel there, and what the client does with a second
/// actor channel opened for a NetGUID it still has on a live one is in
/// nothing this repo holds -- no dump, no capture. It could keep the stale
/// actor (a rerolled class would never show), show two, or fail. Kept
/// hidden, the monster is not seen again by that player until they
/// reconnect, which is known behaviour rather than a guess. It takes a send
/// that failed, the record's 2048-packet bound, or a report more than 4096
/// packets ahead -- a client silent for a minute -- so it is rare, and it
/// is counted (`stranded()`, the `!population` command).
///
/// The record is anything with `pending_on(channel)` and
/// `ever_forgotten(channel)` (net/connection/reliable_resend.h), so the pool
/// can be tested on its own.
class PopulationChannelPool {
public:
    /// The channel `actor` has here, taking one if it has none. Zero when
    /// every index is open, closing or retired -- or when the actor itself
    /// may not open yet or at all (`may_open`), which the caller asks first.
    uint32_t acquire(uint64_t actor);

    /// The close for `actor` has gone out: its index waits, closing, until
    /// `reclaim` finds nothing of it unacknowledged. The tracker of the
    /// index's reliable sequence is not this class's and stays where it is --
    /// `InReliable` survives the channel on the client, so the next open on
    /// the index continues the count.
    void release(uint64_t actor);

    /// `actor` lets its index go without a close having gone out -- the send
    /// failed. The client still has the channel open, with the old actor on
    /// it, so the index can never be opened again: retired. And the actor is
    /// stranded (above): the client still has it bound there.
    void abandon(uint64_t actor);

    /// `actor`'s open index is let go because the record forgot a bunch of it
    /// (`record.ever_forgotten`): it is never handed out again, as in `reclaim`
    /// (below), but `actor` is NOT stranded -- a caller that holds an actor's
    /// channel for the connection's whole life (the foliage cells,
    /// net/game_server/foliage_cells.inl) opens it again on the next index.
    /// Not counted in `retired()`, which `!population` reads as monsters.
    /// Returns the index let go, 0 when `actor` has none open or nothing of it
    /// was forgotten.
    template <typename Record>
    uint32_t retire_if_forgotten(uint64_t actor, const Record& record) {
        const auto seen = open_.find(actor);
        if (seen == open_.end() || !record.ever_forgotten(seen->second)) return 0;
        const uint32_t channel = seen->second;
        open_.erase(seen);
        return channel;
    }

    /// Hands back every closing index the client has acknowledged all of,
    /// and retires every one the record forgot something of. Called before
    /// the population tick opens anything. Returns how many went back.
    ///
    /// A retired index is let go at once, whatever is still pending on it:
    /// it never returns to the free list, and its actor is stranded rather
    /// than released, so nothing can be opened behind a close that may still
    /// be queued on the client, or never reach it.
    template <typename Record>
    size_t reclaim(const Record& record) {
        size_t freed = 0;
        for (auto it = closing_.begin(); it != closing_.end();) {
            if (record.ever_forgotten(it->first)) {
                ++retired_;
                stranded_.insert(it->second);
            } else if (record.pending_on(it->first) == 0) {
                free_.push_back(it->first);
                ++freed;
            } else {
                ++it;
                continue;
            }
            closing_actors_.erase(it->second);
            it = closing_.erase(it);
        }
        return freed;
    }

    /// The channel `actor` is open on, zero when it has none.
    uint32_t channel_of(uint64_t actor) const {
        const auto seen = open_.find(actor);
        return seen == open_.end() ? 0 : seen->second;
    }

    /// Whether `actor`'s last index here is still waiting for its close.
    bool is_closing(uint64_t actor) const { return closing_actors_.count(actor) != 0; }
    /// Whether `actor` lost its last index here to retirement (above).
    bool is_stranded(uint64_t actor) const { return stranded_.count(actor) != 0; }
    /// Whether `actor` may be opened here now: not while its last index is
    /// closing, and never once it is stranded.
    bool may_open(uint64_t actor) const { return !is_closing(actor) && !is_stranded(actor); }

    size_t open() const { return open_.size(); }
    size_t closing() const { return closing_.size(); }
    size_t retired() const { return retired_; }
    size_t stranded() const { return stranded_.size(); }

    /// A new connection: the client's channel array is fresh.
    void clear();

private:
    std::unordered_map<uint64_t, uint32_t> open_;             // actor -> channel
    std::unordered_map<uint32_t, uint64_t> closing_;          // channel -> the actor it last carried
    std::unordered_map<uint64_t, uint32_t> closing_actors_;   // the same, the other way round
    std::vector<uint32_t> free_;
    std::unordered_set<uint64_t> stranded_;   // actors never opened again here
    uint32_t next_ = kPopulationFirstChannel;
    size_t retired_ = 0;
};
}  // namespace aoc::net
