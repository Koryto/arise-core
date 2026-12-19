// ============================================================================
//  protocol/net_guid_allocator.h
//
//  Server-side dynamic NetGUID allocator for multiplayer.
//
//  UE5 NetGUIDs are the client's stable reference to an actor/subobject.
//  For our live-server transition:
//
//    * STATIC NetGUIDs (class BPs, level, plugins) are SHARED across all
//      players.  They match what the client already has loaded from disk.
//      Hardcoded in the actor builders (e.g. Archetype=120, Level=10).
//
//    * DYNAMIC NetGUIDs (a player's PlayerController, Pawn, PlayerState,
//      AbilityComponent, etc.) are ALLOCATED PER-PLAYER by this class.
//      Each connecting player gets a unique block so their actors don't
//      collide with other players' actors.
//
//  Allocation scheme:
//    * kDynamicBase = 0x01000000 (16.7M) — well clear of captured NetGUIDs
//      which are in the low thousands range.
//    * Per-player block of kBlockSize = 256 GUIDs.  A player gets their
//      PC=base, Pawn=base+2, PlayerState=base+4, plus room for components.
//    * The ObjectId half of a NetGUID is a full 64 bits on the wire
//      (protocol notes reads it as four DWORDs;
//      protocol notes prints it back as one %llu),
//      so this allocator's real ceiling is not an ObjectId width — it is
//      the next server-minted band above it, the ability-montage ids
//      starting at 0x2000000001 (game_server_abilities.inl:169-173). That
//      leaves (0x2000000000 - kDynamicBase) / kBlockSize = 536,805,376
//      blocks — about 17 years at one new connection a second.
//
//  Why no reuse — the one place this is said; nothing else below restates
//  it, only points back here. A slot given back by release_player_block()
//  is never handed out again: next_slot_ only climbs. What the client does
//  when a second actor is opened under a NetGUID it still holds on a live
//  actor is in no dump or capture (docs/open-defects.md, the "Stranded, a
//  choice rather than a finding" note under population channels), and a
//  player's own block is only ever sent to its own connection
//  (game_server_combat.inl, "nobody else sees another player at all"). With
//  536M blocks of headroom above, bounding the map's growth is enough —
//  reuse is not needed and was not made to work.
//
//  Thread-safety: the allocator is lock-free via std::atomic.  Multiple
//  GameServer threads can allocate concurrently without blocking.
//
//  Lifecycle:
//    * allocate_player_block() — called on player connect → returns the
//      base NetGUID for that player's block.  next_slot_ only ever climbs.
//    * release_player_block(key) — called when a connection is torn down
//      for good (a reap or the client's own close; not a same-port
//      restart, which keeps the record and its block —
//      net/connection/connection_teardown.h). It forgets the key's
//      mapping so a later lookup fails; it does NOT return the slot to
//      next_slot_ — see "Why no reuse" above.
// ============================================================================
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <spdlog/spdlog.h>

namespace aoc { namespace protocol {

/// Per-player NetGUID block.  Returned to the caller after allocation
/// so they can pass specific GUIDs into the actor builders.
///
/// PM52 (2026-04-30) — STRIDE BY 2 (even ObjectIds only).
///   AOC's UE5 client treats bit 0 of the NetGUID's ObjectId as a flag:
///     bit 0 = 0  → bare dynamic reference (just 128 bits, no path data)
///     bit 0 = 1  → inline-export reference (followed by outer GUID + path)
///   When the parser sees an "inline-export" GUID with no inline data
///   following, it raises an archive error → SerializeNewActor fails.
///   PC at base+0 worked because base 0x01000000 is even.  Pawn at
///   base+1 (= 0x01000001, odd) failed with "archive error parsing
///   NetGUID" + IsDynamic:0.  Striding by 2 keeps every slot even.
///   Block size 256 / stride 2 = 128 dynamic actors per player — still
///   plenty.
struct PlayerNetGuidBlock {
    uint64_t base                 = 0;   // First GUID in the block (even)
    uint64_t player_controller    = 0;   // base + 0
    uint64_t pawn                 = 0;   // base + 2
    uint64_t player_state         = 0;   // base + 4
    uint64_t ability_component    = 0;   // base + 6
    uint64_t stats_component      = 0;   // base + 8
    uint64_t alignment_component  = 0;   // base + 10
    uint64_t combat_component     = 0;   // base + 12
    uint64_t base_character_info  = 0;   // base + 14
    uint64_t interact_info        = 0;   // base + 16
    // + room for future growth: 128 - 9 used = 119 free slots × stride 2

    bool is_valid() const { return base != 0; }
};

/// The Randomizer this server gives one of its own dynamic ObjectIds, derived
/// from the id so that every lookup of the same object agrees.
///
/// The client registers an actor under the whole triple its open carried, and
/// a later reference has to repeat it: one with another randomizer names
/// nothing the client can find. So the rule lives here and nowhere else: every
/// open that registers one of these ids derives its randomizer here --
/// PcEmitter's, PlayerPawnEmitter's, PlayerStateEmitter's, NpcEmitter's, the
/// mount's -- and so does every reference that names one, among them
/// `GameServer::controller_reference`, which keeps the Owner handed to the
/// mount and the rider from drifting back to the null owner it was added to
/// end (docs/mounts.md). A copy kept anywhere else would go on naming the old
/// rule's GUIDs the day this one changed. The client's own log pins the value:
/// it registered the first block's pawn, ObjectId 16777218, as Randomizer
/// 1913438484 (pc_emitter.cpp, PM97), and test_dispatcher holds this function
/// to it.
///
/// Retail's randomizer is not a hash of the id at all but a salt per owner,
/// which the client matches and never recomputes (`GameServer::player_guid`),
/// so the rule is this server's own.
uint32_t randomizer_for(uint64_t object_id);

class NetGuidAllocator {
public:
    // Dynamic block base — chosen to be clearly above any captured NetGUID.
    // Captured RandomChar's actor NetGUID is 1; class BP is 120; level is 10.
    // All captured NetGUIDs fit in the low thousands.  16.7M gives us an
    // unmistakable gap.
    static constexpr uint64_t kDynamicBase = 0x01000000ULL;  // 16,777,216

    // Number of GUIDs reserved per player.  256 is comfortable:
    //   - 10 actor/component slots defined now
    //   - Room for 246 more future slots (pets, summons, etc.)
    //   - Aligns to 0x100 boundary for easy debugging in hex
    static constexpr uint64_t kBlockSize = 256;

    /// Allocate a fresh block for a newly-connected player.
    /// Thread-safe.  The only exhaustion check below is a uint64_t wrap,
    /// which cannot fire at any reachable slot -- it would take next_slot_
    /// past roughly 2**56, long past the headroom noted at the top of this
    /// file. What actually keeps this bounded is release_player_block()
    /// giving back the *map's* entries on a real teardown
    /// (aoc::net::forget_connection) -- next_slot_ itself only ever climbs,
    /// on every call, released or not.
    /// `quiet`, true for a caller that mints one of these per spawn rather
    /// than per connection (GatherableActors' own spawner-flagged nodes,
    /// gatherable_actors.h), logs this allocation at debug instead of info;
    /// every other caller keeps the info line, one per real connection or
    /// world actor.
    PlayerNetGuidBlock allocate_player_block(const std::string& player_key, bool quiet = false);

    /// Return the block for a player if one was allocated.
    PlayerNetGuidBlock get_block(const std::string& player_key) const;

    /// Called when a connection is torn down for good — never on a
    /// same-port restart, which keeps its record and its block
    /// (aoc::net::forget_connection, net/connection/connection_teardown.h).
    /// Forgets the key's mapping so get_block(key) fails afterward; the
    /// slot itself is never handed out again — next_slot_ does not move
    /// here, on purpose (see the header comment above for why). Idempotent:
    /// a key with no mapping is a no-op, since a reap and a restart can
    /// both come for the same key.
    void release_player_block(const std::string& player_key);

    /// Diagnostics: how many blocks have been allocated so far.
    size_t live_block_count() const {
        std::lock_guard<std::mutex> lk(mu_);
        return player_to_block_.size();
    }
    uint64_t total_slots_issued() const {
        return next_slot_.load(std::memory_order_relaxed);
    }

private:
    std::atomic<uint64_t> next_slot_{0};
    mutable std::mutex mu_;
    std::unordered_map<std::string, PlayerNetGuidBlock> player_to_block_;
};

}} // namespace aoc::protocol
