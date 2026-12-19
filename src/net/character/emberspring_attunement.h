#pragma once
// A player finding an Emberspring and being attuned to it, as far as one
// connection is concerned (docs/embersprings.md, "Discovery and attunement").
//
// Retail announces a discovery without being asked. Capture 237 ("aoc
// character Emberspring Discover", pcap_zip_all.zip, 2026-02-03) has the
// whole of it: the player rides towards Flame and Formula from 49.9 m, its
// moves reach 45.3 m at 16:52:31.872 (frame 102) and 44.6 m at 31.942
// (106), and at 32.259 (frame 141) one packet brings
//
//   * the controller's CalloutQueueReplication, field 115: "You have
//     discovered the Flame and Formula Emberspring." on screen
//     (protocol/emit/callout_codec.h), and
//   * the rider's PlayerInfo, WorldAttunements grown from 26 numbers to 27,
//     the new one 19 (protocol/emit/world_attunements_codec.h);
//
// and 35 ms later (frame 143) the same words as a chat line, SYSBROADCAST.
// The client sent nothing on the controller in between.
//
// The radius is the record's: FAttunementData.AutoAttuneRadius, 4500 cm for
// Flame and Formula (config/world/embersprings.json `radius_cm`), around the
// record's WorldLocation (`attune_point`). The discovery went out 0.3 s after
// the first move inside 45 m -- a server that checks now and then, not on
// every move -- and this server checks on the world-object tick, every
// 500 ms, and only the shrines the connection has open: a shrine within its
// discovery radius is always inside the 250 m it opens at, and a connection
// holds one to three of them, not sixty-four.
//
// This half decides and sends nothing: which shrine a living player has
// just discovered (`discovered_shrine`), the words for it (`discovery_text`),
// the numbers the client is told (`attune_numbers`), what the client already
// holds of them (`AttunementReplication`), and the keys of the callout queue
// (`CalloutQueue`). `EmberspringService` (net/emberspring_service.h)
// carries it out.
#include "net/character/character_position.h"
#include "net/emitters/emberspring_emitter.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/world_attunements_codec.h"
#include "world/embersprings.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// The numbers a character's attunements go to the client as, in the order
/// it attuned. A record no shrine of `shrines` answers to is left out and
/// counted in `unknown`: a file that lost a shrine does not lose the others.
std::vector<int32_t> attune_numbers(const world::EmberspringSet& shrines,
                                    const std::vector<uint64_t>& attuned, size_t* unknown = nullptr);

/// How far `where` is from the shrine's attune point, in three dimensions:
/// the radius is a record's around a point, and nothing says it is flat.
double attune_distance_cm(const world::Emberspring& shrine, const CharacterPosition& where);

/// The shrine a player standing at `where` discovers now: the first of
/// `candidates` (indices into `shrines`, the ones the connection has open)
/// within its discovery radius that the player is not attuned to. None for
/// a dead player -- a corpse carried past a shrine discovers nothing -- and
/// none for one already attuned to everything near it, so a second approach
/// does nothing.
std::optional<size_t> discovered_shrine(const world::EmberspringSet& shrines,
                                        const std::vector<size_t>& candidates,
                                        const CharacterPosition& where, bool dead,
                                        const std::vector<uint64_t>& attuned);

/// What retail's server put on the screen and in the chat for it, word for
/// word: capture 237 frames 141 and 143 read "You have discovered the Flame
/// and Formula Emberspring." -- the client's own `AttunementMessageFormat`,
/// "You have discovered the {ShrineName} Emberspring", with a full stop.
inline std::string discovery_text(const world::Emberspring& shrine) {
    return "You have discovered the " + shrine.display_name + " Emberspring.";
}

/// What the client holds of its PlayerInfo's WorldAttunements, so that each
/// send carries what changed and nothing else. A fresh pawn holds nothing:
/// its PlayerInfo starts at the class default, an empty list, which is not
/// sent. The first send after it opens carries every number, as the whole
/// PlayerInfo in capture 238 frame 418 does; a discovery carries the one it
/// adds, as capture 237 frame 141 does.
class AttunementReplication {
public:
    using Clock = std::chrono::steady_clock;
    using Blocks = protocol::emit::WorldAttunementsCodec::Blocks;

    /// How long after the client was first told its attunements a discovery
    /// may be announced: its HUD has to be there to show the callout, and
    /// this is the same second the GM tag waits for the same reason
    /// (`GameServer::kGmTagDelay`).
    static constexpr auto kSettle = std::chrono::seconds(1);

    /// Whether the client has been told since its pawn opened.
    bool started() const { return held_.has_value(); }

    /// The WorldAttunements to send for the client to hold `now`, as
    /// handles of a PlayerInfo stream (`WorldAttunementsCodec::properties`);
    /// none when it holds `now` already and there is no home to carry.
    /// `home_index` is HomeAttunement's number (0 for none): on the first
    /// send after the pawn opened it goes out ahead of WorldAttunements, the
    /// way the whole PlayerInfo in capture 238 frame 418 carries handle 57
    /// before 58 -- and forces a send even when `now` is empty, since a home
    /// with no attunements is still something to tell.
    /// `last_used` is HomeAttunementLastUsed (handle 59, game clock; 0 for
    /// never): it goes after WorldAttunements, as in that capture, on the first
    /// send when there is one and afterwards whenever it differs from what the
    /// client holds -- a respawn at the home is a send of that one property.
    std::optional<protocol::emit::BunchWriter> due(const Blocks& now, int32_t home_index = 0,
                                                   double last_used = 0) const;

    /// `now` has gone out, or was nothing to send: what the client holds.
    void sent(const Blocks& now, Clock::time_point at, double last_used = 0) {
        if (!held_) started_at_ = at;
        held_ = now;
        held_last_used_ = last_used;
    }

    /// Whether a discovery may go out: the client has been told what it
    /// holds, and has had a moment to put up its HUD.
    bool settled(Clock::time_point now) const { return held_ && now - started_at_ >= kSettle; }

    /// A new handshake, or the pawn opened again: its PlayerInfo is new.
    void reset() {
        held_.reset();
        started_at_ = {};
    }

private:
    std::optional<Blocks> held_;
    double held_last_used_ = 0;
    Clock::time_point started_at_{};
};

/// The controller's callout queue as this server fills it. Retail's first
/// entry at capture 237 frame 141 went out as ArrayReplicationKey 2 against
/// base 0, item 1; each later one here is two keys on from the last, against
/// it, under the next item. Nothing is taken out of the queue: retail's
/// capture ends before anything is, and a callout the client has shown is
/// its own business.
class CalloutQueue {
public:
    struct Next {
        uint32_t array_key;
        int32_t base_key;
        uint32_t item_id;
    };
    Next next() const { return {key_ + 2, static_cast<int32_t>(key_), items_ + 1}; }
    void added() {
        key_ += 2;
        ++items_;
    }
    /// A new handshake: a new controller, with an empty queue.
    void reset() {
        key_ = 0;
        items_ = 0;
    }
    /// Past this the int32 key would not hold; a connection that announced
    /// a billion discoveries announces no more.
    bool full() const { return key_ >= 0x7ffffffd; }

private:
    uint32_t key_ = 0;
    uint32_t items_ = 0;
};

// ---- Interacting with a shrine, and a home (docs/embersprings.md,
// "Interacting with a shrine, and a home") ----
//
// Capture 239 ("Emberspring SetHome TheThrumchurn") has the whole exchange:
// a 78 (`ServerInteractWithInteractableComponent`) names the shrine's
// InteractableComponent, a 146 prompts to make it home, and a 142 answers.
// This is the pure half of it; net/emberspring_service.h carries
// it out.

/// Whether a 78 names one of the shrines a connection has open:
/// `EmberspringEmitter::interactable(actor)`, the shrine's own actor GUID
/// two apart, matched against the whole GUID a client sent (capture 239
/// frame 43 names 4472/13/941523549, the component of the shrine minted at
/// 4470/13/941523549). None for any other GUID -- a crate, a vendor, a
/// component this server does not track -- which is only logged.
std::optional<size_t> shrine_for_interactable(
        const std::vector<EmberspringPlacement>& placements, const std::vector<size_t>& open,
        const protocol::emit::FIntrepidNetworkGUID& component);

/// What a shrine's 146 last prompted a connection for, until its 142 answers
/// it or the pawn opens again: retail's `CachedHomeAttuneChoice` (SDK
/// `classes.hpp:27404`).
struct HomeAttunePrompt {
    size_t shrine_index = 0;
    uint64_t attune_record = 0;
};

/// Whether a connection's cached prompt is for `closed_shrine`: its shrine
/// just closed for this connection (`tick_world_objects`), so a 142 answering
/// it later would set a home from a shrine actor the client can no longer
/// resolve a 92 (`ClientNotifyHomeAttune`) against -- capture 239's own
/// exchange has the shrine open throughout. None of retail's own captures
/// show a 142 this late, so this is this server's own rule, not retail's.
inline bool home_attune_prompt_closed(const std::optional<HomeAttunePrompt>& prompt, size_t closed_shrine) {
    return prompt && prompt->shrine_index == closed_shrine;
}

/// What a 142 decides, read out of the client's own copy of the server rule,
/// `RequestServerSetHomeAttunement_Implementation`
/// (protocol notes, protocol-ref): no, or no prompt cached,
/// does nothing -- every path through that function, including both of
/// these, converges on clearing its cached prompt (`mov [this+0x2730], 0`)
/// before it returns, so the cache is dropped whatever the answer.
/// Attuned to the prompted shrine sets the home; the result is whether the
/// home actually changed. That comparison is the *caller's*, not
/// `SendClientHomeAttuneResult`'s own: client_routine.txt's `cmp [PlayerInfo+
/// 0x558], esi` / `setne r8b` (protocol-ref-protocol-ref) compares the
/// currently-replicated home index against the one just resolved for the
/// prompted shrine, and passes that bool into the call at protocol-ref
/// (protocol notes, protocol-ref), which only marshals
/// `{record, bool}` into a `ProcessEvent` call -- the RPC send, not the
/// decision. So a re-set of the *same* home resolves the same index both
/// times, `setne` is false, and `bResult` is 0: it means "the home changed",
/// not "the set succeeded", confirming this function's own reading. Not
/// attuned is retail's `AttunePlayerToIndex` branch: client_routine.txt's
/// last call in that branch, protocol-ref -> protocol-ref(this, edx=AttuneIndex,
/// r8=&FText), matches `APlayerCharacter::AttunePlayerToIndex(int32
/// AttuneIndex, const FText& InDescriptor)`'s own signature register for
/// register (client type layout); no
/// capture shows it, and this server does not attempt it.
enum class HomeAttuneOutcome { Nothing, SetHome, NotAttuned };
struct HomeAttuneDecision {
    HomeAttuneOutcome outcome = HomeAttuneOutcome::Nothing;
    bool changed = false;  // SetHome only
};
HomeAttuneDecision decide_home_attune(bool yes, bool attuned, uint64_t old_home_record,
                                      uint64_t new_home_record);

}  // namespace aoc::net
