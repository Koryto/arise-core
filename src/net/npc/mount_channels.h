#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace aoc::net {
// The actor channels a summoned mount is opened on: eight per connection,
// 200..207, far below the population's. A summon takes the next one round
// the ring, so the ninth reuses the first (docs/mounts.md).
//
// They are not past anything. The GM spawns climb from 150 and the lingering
// zones used to start at 200 itself, both one-way counts that run up to
// kPopulationFirstChannel -- so a Wall or a field shown to this connection
// and a mount could share a channel. A zone's close, when it ran out, took the
// mount down under a rider still driving it; and a zone opened on a channel a
// dismount had closed was dropped, so its close found no channel there at all:
// "unknown channel type (None)" and ConnectionLost
// (net/connection/client_state.h). Both allocators step over this range now:
// NpcSpawnService skips it, and the lingering count starts well past it, at
// kLingeringFirstChannel (net/npc/population_channels.h).
//
// Here rather than in GameServer because NpcSpawnService has to step over the
// range as well. A new handshake on the same endpoint forgets the reliable
// counts these channels carried without naming them: the ring lies inside the
// GM spawns' range, which ClientState::init_sequences clears whole
// (net/connection/client_state.h), and population_channels.h asserts that it
// stays there.
inline constexpr uint32_t kMountFirstChannel = 200;
inline constexpr uint32_t kMountChannelCount = 8;
inline constexpr uint32_t kMountChannelsEnd = kMountFirstChannel + kMountChannelCount;
inline constexpr bool is_mount_channel(uint32_t channel) {
    return channel >= kMountFirstChannel && channel < kMountChannelsEnd;
}
// How many reliable bunches one summon sends on the mount's channel, in
// sequence order, for the common case: the open in two fragments (+0, +1),
// RiderPtr (+2) and the owner (+3). The name and the stats used to follow
// the open on bunches of their own; they travel inside it now, as retail's
// do, and the `bInteractObject` bunch is gone because retail never sends one
// to a mount (docs/mounts.md). The dismount's close follows at the channel's
// count plus one. test_mount_link_codec's short-name case walks this fixed
// layout. With `!mountseat off` only the open goes.
//
// summon_mount does not assume this count. The summon this branch sends
// (game_server_inventory.inl, retail's order: summoned standing, got on by
// a 78, `ride_mount`) opens in as many pieces as its payload needs --
// retail's own is three, and a mount name long enough pushes it further
// (test_mount_open, the long-name case) -- and every later bunch on the
// channel continues the channel's own reliable count
// (NpcEmitter::first_open_sequence of the last one sent) rather than an
// offset from the open's.
inline constexpr uint32_t kMountSummonBunches = 4;

// And the NetGUIDs. A summon takes the slot of a "mount:" NetGUID block that
// matches its channel's place in the ring, 32 GUIDs apiece, so eight slots
// fill the 256-GUID block exactly and a slot is reused only when its channel
// is -- after that channel's close. A mount's components reach +30 from its
// actor, a crate mule's saddle bags among them (MountLayout,
// net/npc/npc_emitter.h), so the slot is used to its end. The actor used to
// step on by two per summon, into the previous summon's components, and off
// the end of the block after 128 summons.
//
// The block is of the CLASS opened, not only of the character
// (`mount_guid_block_key`). The open exports its parts by name under the
// actor (the mount component at actor + 18 is "GroundMountComponent",
// "FlyingMountComponent" or "AquaticMountComponent" by the class family), and
// the client keeps a NetGUID's path after the actor is gone: a later open of
// the same GUID under another name is "Path mismatch" / "Outer mismatch"
// (client_routine, protocol notes and :243), which fails
// the connection (:333, client_routine(driver, 9, msg)). With one block per
// character the same eight actor GUIDs came back after eight summons and after
// every reconnect, so a Gryphon after a Wolf closed the client (issue #225).
// A block per class gives a GUID one set of names for as long as the server
// runs (docs/mounts.md "Why the GUIDs are per class").
inline constexpr uint64_t kMountGuidStride = 32;

// The key of the NetGUID block a mount of `class_path` takes for the character
// `character_id`: the same pair always gives the same block (the allocator
// keeps it for the run), another class never shares one.
inline std::string mount_guid_block_key(std::string_view character_id, std::string_view class_path) {
    std::string key = "mount:";
    key.append(class_path).append(":").append(character_id);
    return key;
}

// Which place round the ring a summon takes. Every bunch on a mount's channel
// is kept for resending (GameServer::remember_reliable, docs/mounts.md
// "Resent"), the close too, so a channel is taken again only once the client
// has acknowledged all of it: a close resent after the next summon reopened
// the index would take that mount down, and a reopen queued on the client
// behind a close it is still waiting for is destroyed with it -- the
// population's quarantine, for the same reason (docs/wire-format.md, "Lost
// packets and reliable bunches"). So the ring starts where the count says, `summoned %
// kMountChannelCount`, and steps over a channel that still has a bunch
// waiting (`pending_on`) or one the record ever let go of unacknowledged
// (`ever_forgotten`, a gap nothing will fill) -- the two questions
// PopulationChannels::reclaim asks of the same record
// (net/npc/population_channels.h). `record` is anything that answers them;
// the server's is ClientState::reliable_resend.
//
// `skipped` is how many places were stepped over, so the caller's count moves
// past them too. When none of the eight is settled, `settled` is false and the
// caller says so: a client that has acknowledged nothing for eight summons is
// better shown its mount on a channel it may still be holding than not shown
// one. Of those, the first round the ring that only waits is taken -- what it
// waits for is resent until the client acknowledges it, so it settles -- over
// one the record let go of, which may hold a gap on the client that nothing
// fills, and a mount opened behind that gap would never show. Only when all
// eight were let go of is the pick the plain ring's place.
struct MountRingPick {
    uint32_t slot = 0;      // the channel is kMountFirstChannel + slot
    uint32_t skipped = 0;
    bool settled = true;
};

template <typename Record>
MountRingPick next_mount_slot(uint32_t summoned, const Record& record) {
    for (uint32_t step = 0; step < kMountChannelCount; ++step) {
        const uint32_t slot = (summoned + step) % kMountChannelCount;
        const uint32_t channel = kMountFirstChannel + slot;
        if (record.pending_on(channel) == 0 && !record.ever_forgotten(channel)) return {slot, step, true};
    }
    for (uint32_t step = 0; step < kMountChannelCount; ++step) {
        const uint32_t slot = (summoned + step) % kMountChannelCount;
        if (!record.ever_forgotten(kMountFirstChannel + slot)) return {slot, step, false};
    }
    return {summoned % kMountChannelCount, 0, false};
}

// The Summoner's pets: eight more channels, right after the mounts', 208..215.
// A pet is opened and closed the way a mount is -- a creature of a named class
// with its owner on its InteractInfo -- and rotated round its own ring for the
// same reason: the client drops a reopen on an index it has just closed
// ("Connection unknown channel type (None)", then ConnectionLost), so a
// summon, dismiss and summon in quick succession must not land on the same
// one. Contiguous with the mount ring, so the GM spawns step over both at
// once (NpcSpawnService), and inside the GM spawns' range like the mounts', so
// ClientState::init_sequences forgets its counts on a new handshake;
// population_channels.h asserts both.
inline constexpr uint32_t kPetFirstChannel = kMountChannelsEnd;                      // 208
inline constexpr uint32_t kPetChannelCount = 8;
inline constexpr uint32_t kPetChannelsEnd = kPetFirstChannel + kPetChannelCount;     // 216
// The boats (docs/boats.md 4.3): sixteen channels after the pets, 216..231 --
// a Corsair takes five (its deployable, the ship, two fish tanks, the radar)
// -- round a ring of their own, like the mounts', so a channel comes round
// again only three launches later and never as a reopen the client drops.
// Inside the GM spawns' range like the other two rings; population_channels.h
// asserts it.
inline constexpr uint32_t kBoatFirstChannel = kPetChannelsEnd;                        // 216
inline constexpr uint32_t kBoatChannelCount = 16;
inline constexpr uint32_t kBoatChannelsEnd = kBoatFirstChannel + kBoatChannelCount;   // 232
inline constexpr bool is_boat_channel(uint32_t channel) {
    return channel >= kBoatFirstChannel && channel < kBoatChannelsEnd;
}
// Where the summon rings end: the first channel past the mounts, the pets and
// the boats. NpcSpawnService steps over all three at once.
inline constexpr uint32_t kSummonChannelsEnd = kBoatChannelsEnd;
inline constexpr bool is_pet_channel(uint32_t channel) {
    return channel >= kPetFirstChannel && channel < kPetChannelsEnd;
}
}
