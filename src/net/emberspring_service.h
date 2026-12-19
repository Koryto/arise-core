#pragma once
// Moving a player somewhere else, and the Embersprings: the shrines a dead
// player gets up at, discovering one, being attuned to it, and setting one
// home (docs/moving-a-player.md, docs/embersprings.md).
//
// The client moves its own character, so the server moves a player the one
// way retail does: by answering one of the character's own moves with a
// correction that says where it really is
// (protocol/emit/move_response_codec.h, `net/character/player_teleport.h`).
// A respawn rides the same mechanism -- a dead player is moved to the
// Emberspring it chose and stood up the moment the correction that places it
// has gone out (`net/character/player_respawn.h`) -- and an Emberspring is
// also what a living player finds and is attuned to, on foot
// (`net/character/emberspring_attunement.h`), and can set as its home
// (`decide_home_attune`, same header). All four are one conversation with
// one connection's client, so they are one service.
//
// WHERE THE LINE IS
// -----------------
// The pure halves already decide everything a wire byte does not have to be
// sent to know: `PlayerTeleport::answer`, `PlayerRespawn::judge`,
// `closest_legal_respawns`, `discovered_shrine`, `decide_home_attune`, and
// the rest of `net/character/player_teleport.h`, `player_respawn.h` and
// `emberspring_attunement.h`. This service is the half that is left once
// those have decided: which connection, which shrine, which RPC field, and
// what to tell whoever owns the connections to do about it. It never touches
// a socket. Everything it needs from the server -- sending a block on a
// connection's channel, reading or changing a live character, saving what
// changed, seating a rider, standing a corpse back up -- goes out through
// `IEmberspringSink`, which `GameServer` implements with a private nested
// relay, the way `EffectEngine` reaches `IEffectSink` (src/net/effect_engine.h).
//
// The placed shrines and their wire placements stay `GameServer`'s own
// (`net/game_server/world_objects.inl` mints them once at startup and ticks
// their open/close channels); this service is handed both by reference in
// its constructor; a load that runs later is an assignment to the same
// object, not a new one, so the reference sees it without being told again.
// `goto_shrines_`, the file read for `!goto` and a respawn's own fallback
// when the placed set is empty (`--no-embersprings`), is this service's own,
// because nothing outside it ever needs that fallback.
//
// It came out of `game_server.h` as a move (docs/code-conventions.md,
// "Splitting src/net/game_server/game_server.h"): four `.inl` files --
// `player_teleport.inl`, `player_respawn.inl`, `emberspring_attunement.inl`,
// `emberspring_home.inl` -- with the same names, the same order of
// operations and the same log lines, so that a live test that was green
// before the move is green after it.
#include "net/character/character_position.h"
#include "net/character/emberspring_attunement.h"
#include "net/character/player_respawn.h"
#include "net/character/player_teleport.h"
#include "net/connection/client_state.h"
#include "net/emitters/emberspring_emitter.h"
#include "net/rpc/net_function_table.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/callout_codec.h"
#include "protocol/emit/character_replication_codec.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/home_attunement_codec.h"
#include "protocol/emit/intrepid_netguid.h"

#include <functional>
#include "protocol/emit/move_response_codec.h"
#include "protocol/emit/pawn_rpc_codec.h"
#include "protocol/emit/respawn_choices_codec.h"
#include "protocol/emit/world_attunements_codec.h"
#include "features/live_rates/data/live_rates.h"
#include "features/players/wire/phase_out_codec.h"
#include "protocol/net_guid_allocator.h"
#include "protocol/wire/packed_character_move.h"
#include "util/random_hex.h"
#include "util/runtime_paths.h"
#include "world/game_clock.h"
#include "world/character.h"
#include "world/corruption_respawns.h"
#include "world/embersprings.h"
#include "world/respawn_protection.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::net {

/// The side of the service that faces the connections, implemented by
/// whoever owns them. Every send, every read or change of a live character,
/// every save this service cannot do itself, and the two questions a shrine
/// interact shares with the mount summon path.
class IEmberspringSink {
public:
    virtual ~IEmberspringSink() = default;

    /// The character behind a connection, as it stands now. Nothing for a
    /// connection with no character bound.
    virtual std::optional<aoc::world::CharacterSnapshot> character(const std::string& client_key) = 0;

    /// What the per-heartbeat passes (`replicate_attunements`, `discover_embersprings`) read of the character: its
    /// name, its death, its attunements and its home's last respawn, without a whole snapshot's copy. From `character` unless the owner reads
    /// it more cheaply.
    struct Attuned {
        std::string name;
        bool dead = false;
        std::vector<uint64_t> attunements;
        uint64_t home_attune_record = 0;
        double home_respawn_used_at = 0;  // HomeAttunementLastUsed, PlayerInfo handle 59 (world::Character)
    };
    virtual std::optional<Attuned> attuned(const std::string& client_key) {
        const auto state = character(client_key);
        if (!state) return std::nullopt;
        return Attuned{state->identity.name, state->dead, state->attunements, state->home_attune_record,
                       state->home_respawn_used_at};
    }

    /// The Embersprings a character is attuned to (world::Character,
    /// "Attunement"): one more, true only when it was not attuned already;
    /// or the whole set, as a discovery or a game master's `!attune` sets it.
    virtual bool attune(const std::string& character_id, uint64_t attune_record) = 0;
    virtual bool set_attunements(const std::string& character_id, const std::vector<uint64_t>& attune_records) = 0;
    /// The Emberspring set home, by attune record.
    virtual bool set_home_attunement(const std::string& character_id, uint64_t attune_record) = 0;
    /// A respawn at the home was taken at `game_seconds` (PlayerInfo's
    /// HomeAttunementLastUsed): the cooldown's start, the player's own.
    virtual bool set_home_respawn_used(const std::string& character_id, double game_seconds) = 0;
    /// The synchronized game clock (`world::GameClock::seconds()`) the stamp and
    /// its replication are read on; a test's sink moves it by hand.
    virtual double game_seconds() { return aoc::world::GameClock::seconds(); }
    /// A home was just set at Emberspring `name` (EPlayerEventNotifyType
    /// PlayerAttunementSet): what waits for it -- a story quest's "Attune
    /// to the Lionhold Emberspring" -- moves on. Nothing by default.
    virtual void home_attuned(ClientState& cs, const std::string& client_key, const std::string& name) {
        (void)cs;
        (void)client_key;
        (void)name;
    }
    /// A player was just put somewhere else: `teleport_player` returned no
    /// refusal for it, a bot's included. What stands on the place it left
    /// ends -- a player trade (features/player_trade/net/trade_service.h,
    /// `teleported`; docs/player-trade.md:3461-3468). Called with the
    /// connection's lock held, and whatever it sends leaves under that lock.
    /// Nothing by default.
    virtual void teleported(const std::string& client_key) { (void)client_key; }

    /// The attuned set and the home, read back from the world and written to
    /// the store (net/character/character_persistence.h).
    virtual void save_attunements(const std::string& character_id) = 0;
    virtual void save_home_attunement(const std::string& character_id) = 0;
    /// The position a teleport just put a character at, so a relog before it
    /// has landed comes back there rather than where it fell. May throw, as
    /// `PositionStore::save` does; the caller catches it.
    virtual void save_position(const std::string& character_id, const std::string& world,
                               const aoc::net::CharacterPosition& position) = 0;

    /// The connection's player NetGUID block, minted once and kept
    /// (protocol/net_guid_allocator.h): this service reads it for the
    /// PlayerInfo sub-object its WorldAttunements and HomeAttunement land on.
    virtual aoc::protocol::PlayerNetGuidBlock allocate_player_block(const std::string& client_key) = 0;

    /// One reliable RPC on the player's own pawn (protocol/emit/pawn_rpc_codec.h).
    virtual bool send_pawn_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               uint32_t field_index, const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// Reliable content blocks straight onto the pawn channel, for a
    /// property stream rather than an RPC.
    virtual bool send_pawn_blocks(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                  const aoc::protocol::emit::BunchWriter& blocks) = 0;
    /// The second half of a teleport's correction pair: unreliable, on the
    /// pawn's own channel (docs/moving-a-player.md).
    virtual bool send_unreliable_pawn_block(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                            const aoc::protocol::emit::BunchWriter& block) = 0;
    /// A reliable block addressed to the actor of `channel`. The one caller
    /// today is the discovery callout, on the connection's controller.
    virtual bool send_reliable_blocks(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                      uint32_t channel, const aoc::protocol::emit::BunchWriter& blocks) = 0;
    /// The content block a controller RPC carries
    /// (`GameServer::controller_rpc_block`): [bHasRepLayout=0][bIsActor=1]
    /// [block bits][field index][payload bits][payload], the index bounded
    /// by the controller's own class net cache maximum. A pure builder, but
    /// its bound lives on the connection's owner, not here.
    virtual aoc::protocol::emit::BunchWriter controller_rpc_block(
            uint32_t field_index, const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// One chat line, as the server's own system messages send it.
    virtual bool send_chat_line(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const std::string& text, aoc::protocol::emit::ChatCategory category) = 0;

    /// Getting on a mount left standing rides the same 78 a shrine interact
    /// does: ServerInteractWithInteractableComponent(Interactable, Counter,
    /// ZoneID), naming one of the player's own mount's parts, zone 2
    /// (mount_mounting_raptor 3.501). Whether `interactable` is the
    /// player's own mount, and the whole mount-up if it is, are the summon
    /// path's own (game_server_inventory.inl, `interact_own_mount` and
    /// `ride_mount`) and are asked for here rather than repeated. True when
    /// the 78 named the player's mount and has been answered; false leaves
    /// it to the Emberspring lookup. `zone` absent is the ride input's own.
    virtual bool ride_own_mount(ClientState& cs, const std::string& client_key,
                                const aoc::protocol::emit::FIntrepidNetworkGUID& interactable,
                                std::optional<uint16_t> zone) = 0;

    /// Every way back stands a dead character up wherever the server has it
    /// and tells the client; a corpse this service has just moved names
    /// `where` (`GameServer::revive_player`, `settle_player_death`).
    virtual bool revive_player(const std::string& client_key, const std::string& why, const std::string& where) = 0;
    /// Whether the owner is a Combatant, as `Emberspring_PVPOptInProtection`'s
    /// requirement asks it. A combatant is unflagged before the buff is asked
    /// for, when the spawn's record says `bUnflagCombatants`; a corrupted owner
    /// (`respawn_corrupted`, by the character's id) is not.
    virtual bool respawn_owner_is_combatant(const std::string& /*client_key*/) { return false; }
    virtual void unflag_respawn_combatant(const std::string& /*client_key*/) {}
    /// Put the spawn's Emberspring buff on the owner. The effect engine reads
    /// the record's requirement itself (`!IsCombatant && !IsCorrupted`), so a
    /// combatant a zone or a run holds, or a corrupted owner, is refused there
    /// and not by the service.
    virtual bool apply_respawn_protection(const std::string& /*client_key*/, uint64_t /*effect_id*/) { return false; }
    virtual void settle_player_death(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) = 0;

    /// Where a player chosen to arrive at `shrine` is put: on the world's
    /// ground there (`GameServer::emberspring_arrival`, world/
    /// emberspring_ground.h; docs/embersprings.md, "Arriving on the
    /// ground"). Both sinks -- the server's and the tests' -- have ground.
    virtual std::array<double, 3> emberspring_arrival(const aoc::world::Emberspring& shrine) = 0;

    /// Where a player chosen to arrive at a corruption respawn is put: the raw
    /// arrival `raw` (`EmberspringService::corruption_arrival`, the point
    /// `EmberspringSet::kArrivalAboveCm` up) on the world's ground under it,
    /// the way `emberspring_arrival` grounds a shrine's -- the same
    /// `world::grounded_arrival`, anchored at the point's own z `anchor_z`
    /// (docs/embersprings.md, "Arriving on the ground"). `raw` itself by
    /// default: a sink with no ground puts the player where the rise puts it.
    virtual std::array<double, 3> ground_arrival(const std::array<double, 3>& raw, double anchor_z) {
        (void)anchor_z;
        return raw;
    }

    /// Whether the character holds the Corrupted alignment right now: retail's
    /// `HandleSendClientRespawnChoices` (protocol-ref) asks it as the 141 is
    /// answered, with no stack threshold above holding the alignment
    /// (docs/pvp-corruption.md, "The Corruption respawn"). True sends the
    /// death to a corruption respawn of the ZOI it lies in, when that ZOI has
    /// one (`EmberspringService::offer_respawn_choices`), and a corrupted
    /// character is not unflagged at the respawn it stands up at
    /// (`grant_respawn_protection`). No by default: a sink that knows nothing
    /// of Corruption leaves every respawn as it was.
    virtual bool respawn_corrupted(const std::string& character_id) {
        (void)character_id;
        return false;
    }
    /// The ZOI record (`PlayerSpawn.ZOIRecordId`'s id space,
    /// world::CorruptionRespawnPoint::zoi_record) the world position `at` lies
    /// in; 0 for none, and for a world with no zone data. 0 by default.
    virtual uint64_t zoi_at(const std::array<double, 3>& at) {
        (void)at;
        return 0;
    }
    /// When wilderness corrupted respawn is enabled (`config/balance.json`
    /// `corruption.wilderness_respawn_enabled`), picks a random dry wilderness point
    /// outside all towns and Embersprings around `body`. `roll` is invoked only when
    /// enabled so disabled sinks never advance the service's RNG. Nullopt falls through
    /// to the retail ZOI corruption-respawns table.
    virtual std::optional<aoc::world::CorruptionRespawnPoint> pick_corrupted_wilderness_respawn(
        const std::array<double, 3>& body, const std::function<uint32_t()>& roll) {
        (void)body;
        (void)roll;
        return std::nullopt;
    }
};

class EmberspringService {
public:
    using Clock = std::chrono::steady_clock;

    /// The shrine data is read here, never written; the connections are told
    /// through the sink. All three outlive the service; none is copied.
    EmberspringService(const aoc::world::EmberspringSet& shrines,
                       const std::vector<aoc::net::EmberspringPlacement>& placements,
                       IEmberspringSink& sink)
        : shrines_(shrines), placements_(placements), sink_(sink) {}

    /// The corruption respawn points of the world (config/world/
    /// corruption-respawns.json, docs/pvp-corruption.md), read here and never
    /// written; it outlives the service. Null, as it starts, is the feature
    /// off: a corrupted player is offered the Embersprings like anyone.
    void set_corruption_respawns(const aoc::world::CorruptionRespawnSet* set) { corruption_respawns_ = set; }

    /// Seeds the roll that picks among a ZOI's corruption respawns. The service
    /// seeds it from `aoc::util::random_seed64` as it is made; a test names a seed
    /// and so the point a death gets (one roll is one `std::mt19937` output,
    /// `CorruptionRespawnSet::pick`), and only a death that has a point to pick
    /// among draws one.
    void seed_corruption_rolls(uint32_t seed) { rng_.seed(seed); }

    /// The raw arrival at a corruption respawn: the point, 300 cm up
    /// (`EmberspringSet::kArrivalAboveCm`), the rise an Emberspring's arrival
    /// has over its own z. It has no "ahead of it": a respawn point has no
    /// facing. It is not where a player is put -- that is this on the world's
    /// ground (`IEmberspringSink::ground_arrival`, `arrival_at`).
    static std::array<double, 3> corruption_arrival(const aoc::world::CorruptionRespawnPoint& point) {
        return {point.point[0], point.point[1], point.point[2] + aoc::world::EmberspringSet::kArrivalAboveCm};
    }

    /// Where a player chosen to arrive at the corruption respawn `point` is
    /// put: its raw arrival, grounded by the sink as an Emberspring's is
    /// (`ground_arrival`). What `take_respawn_choice` teleports to and what
    /// `hold_dead_respawn` and `respawn_on_departure` store.
    std::array<double, 3> arrival_at(const aoc::world::CorruptionRespawnPoint& point) {
        return sink_.ground_arrival(corruption_arrival(point), point.point[2]);
    }

    // ------------------------------------------------------------------
    // Moving a player (docs/moving-a-player.md)
    // ------------------------------------------------------------------

    // Without a move from the character's own pawn this recently, a teleport
    // has nothing to answer and is refused. The client sends several a
    // second, even standing still; a player riding a mount sends none
    // (docs/mounts.md).
    static constexpr auto kTeleportMoveSilence = std::chrono::seconds(3);

    /// Moves a player to (x, y, z), in centimetres, facing `yaw_deg` if one
    /// is given. Nothing when it is under way, and otherwise why not.
    ///
    /// Called with the connection's own lock held, from a chat command and
    /// from the client's respawn requests (`take_respawn_choice`), and it
    /// sends nothing of its own, so it cannot take the lock a second time or
    /// race a send: the corrections leave from the receive path, which holds
    /// the same lock. The one thing it tells is `IEmberspringSink::teleported`,
    /// once it has returned no refusal: what the sink sends then (a player
    /// trade's failure and its flags) leaves under that same lock. What it
    /// does change is everything the server keeps about where the player is,
    /// at once:
    ///
    ///   * `position_current`, which the population and the Embersprings
    ///     open and close by, the creatures notice and swing by, and a mount
    ///     is put down next to -- so the next population tick already works
    ///     from the new place;
    ///   * the saved position, when position persistence is on: a relog
    ///     before the client has landed comes back at the new place, not the
    ///     old one;
    ///   * the track the population panel draws.
    ///
    /// The moves the character sends before it has taken the teleport still
    /// report the old place; `answer_teleport_moves` keeps them from putting
    /// it back. `respawn` is true only for the Emberspring a chosen respawn
    /// moves the corpse to (`take_respawn_choice`): it tells the
    /// `PlayerTeleport` this starts to treat the placement as a dead player's
    /// even if the character were found alive by the time a move answers it.
    std::optional<std::string> teleport_player(ClientState& cs, const std::string& client_key,
                                                double x, double y, double z,
                                                std::optional<double> yaw_deg = std::nullopt,
                                                bool respawn = false);

    /// Retail's phase-out around a respawn (features/players/wire/phase_out_codec.h, docs/moving-a-player.md "The phase-out"):
    /// the pawn hidden and PlayerInfo.bIsPhasedOut set, sent when a respawn's teleport starts and the live switch
    /// `respawn_phase_out` is on. `phase_in` undoes it -- with the release that lets the pawn fall, on the client's 77 when no
    /// teleport holds it any more, or when the teleport ended some other way -- and does nothing when nothing was phased out.
    void phase_out(ClientState& cs, const std::string& client_key);
    void phase_in(ClientState& cs, const std::string& client_key, const char* why);
    /// ServerClientIsReadyToPhaseIn (pawn 77, no parameter; tank capture 4483): the client of a phased-out respawn is ready to
    /// be shown. The hold lets it fall at its next move (`PlayerTeleport::client_ready_to_phase_in`), and the phase-in goes
    /// out with that release; with no teleport left to release, at once.
    void client_ready_to_phase_in(ClientState& cs, const std::string& client_key);

    /// Calls off the teleport under way on `cs` -- because what it was for no longer stands: a wagon's owner got on the wagon itself while the teleport of its carry waited
    /// (docs/caravans.md M7.7d) -- when the client has NOT taken it yet. Still being placed (`Stage::Place`), the character is where it was, so everything `teleport_player` wrote
    /// goes back with it: `position_current`, the logged position and the saved one return to the place the teleport started from, and the conversation ends, so that the character's
    /// next move is believed and not answered with a correction to a destination it never went to. A teleport the client took (held, let fall, guarded) has put the pawn at its
    /// destination and is the client's now: ending it mid-hold would leave the pawn frozen in MOVE_None, so it stands. A login's hold, and no teleport at all, are not this
    /// either. Called with the connection's lock held, as `teleport_player` is; sends nothing. True when a teleport was called off.
    bool cancel_teleport(ClientState& cs, const std::string& client_key);

    /// How one packet's worth of the character's own moves is answered.
    struct TeleportMoves {
        struct Answer {
            aoc::protocol::emit::MoveResponseCodec::Correction correction;
            bool reliable = false;
        };
        /// By the answered move's timestamp: these moves get a correction
        /// instead of `ClientAckGoodMove`.
        std::map<uint32_t, Answer> corrections;
        /// The newest move whose position is where the player is, if any.
        const aoc::wire::PackedCharacterMove* trusted = nullptr;
        /// A LOGIN's hold ended with these moves (`PlayerTeleport::is_login`,
        /// finished: the pawn was let fall and walks, or the hold was given
        /// up): the client has loaded the world it was held for, so its
        /// character exists on its side. True for one packet only, and for no
        /// other teleport. The caller says what that is worth: the ability
        /// and weapon refresh runs again from here (`GameServer`, which owns
        /// the timers), because the passes timed from the spawn are lost on a
        /// client that needs a minute to load (docs/abilities.md, "A slow
        /// login").
        bool login_hold_over = false;
    };

    /// Every move of the character's own passes here before it is answered
    /// or believed. With no teleport under way the newest move is where the
    /// player is and every move gets its ack, as before; with one,
    /// `PlayerTeleport` decides, and what it decides is logged when the
    /// teleport moves on. `now` is the clock the teleport is judged by, the
    /// server's own unless a test hands it one: a login hold lasts seconds
    /// and a test cannot wait for them.
    TeleportMoves answer_teleport_moves(ClientState& cs, const std::string& client_key,
                                        const std::vector<aoc::wire::PackedCharacterMove>& moves,
                                        std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

    /// One correction out, on the pawn's own channel: reliably through the
    /// resend path (field 76), or once and unreliably (35), as retail sends
    /// them.
    bool send_move_correction(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                              const TeleportMoves::Answer& answer);

    // ------------------------------------------------------------------
    // Respawning at an Emberspring (docs/moving-a-player.md, "Respawning at
    // an Emberspring")
    //
    // The respawn window asks where it may get up (141,
    // `RequestServerRespawnChoices`); `offer_respawn_choices` answers with
    // the nearest Emberspring the player is attuned to and its home, or 0
    // for a character with none set (147, `SendClientRespawnChoices`). What
    // comes back is a pick (148, `SendServerRespawnChoice`) or, from a
    // window that had only the one location to show, `Respawn` (143);
    // `take_respawn_choice` moves the corpse there with `teleport_player`,
    // and `stand_up_after_placing` revives it the moment the correction that
    // places it has gone out. Why in that order is
    // net/character/player_respawn.h.
    //
    // None of it replaces the auto-revive timer, which stands the player up
    // where it lies if any of this fails -- held off only for the few
    // seconds a respawn that is on its way needs (`PlayerRespawn::holds_timer`).
    // ------------------------------------------------------------------

    /// 141: where a dead player may get up. The nearest Emberspring it is
    /// attuned to, from where it lies, and its home, or 0 for a character
    /// with none set, as `SendClientRespawnChoices` (147);
    /// `previous_choice_invalid` when this answers a choice that was
    /// refused, as retail's `SendServerRespawnChoice` does ("player respawn
    /// no longer valid, resending choices"). With no shrine to offer -- none
    /// attuned, none loaded, or no idea where the body lies -- 147 still
    /// goes out, empty: retail's `RequestServerRespawnChoices_Implementation`
    /// logs "RESPAWN - NO VALID RESPANW CHOICES" and sends the struct anyway
    /// (docs/moving-a-player.md, "What retail's server decides"), it does
    /// not revive here.
    ///
    /// A corrupted player is offered no Emberspring at all. When the sink says
    /// the character holds the Corrupted alignment (`respawn_corrupted`), the
    /// body lies in a ZOI (`zoi_at`) and the corruption respawns
    /// (`set_corruption_respawns`) have points in it, one is picked at random
    /// (`CorruptionRespawnSet::pick`) and 147 goes out as retail's does
    /// (HandleSendClientRespawnChoices, protocol-ref): ClosestLegalRespawns
    /// empty and HomeRespawn 0, with the point held by the offer
    /// (`PlayerRespawn::offered`), so that the only choice `take_respawn_choice`
    /// takes is that point. A corrupted player in a ZOI with none, or with no
    /// ZOI, and anyone who is not corrupted, is offered as before.
    void offer_respawn_choices(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               bool previous_choice_invalid = false);

    /// 148 naming `choice`, or 143 taking what the window announced (`via`
    /// says which). One of the choices offered for this death is taken: the
    /// corpse is moved to the shrine, and stood up once the move has gone
    /// out. Anything else is refused and logged, and a dead player whose
    /// choice was not one offered is offered again, marked, as retail does.
    /// When the offer holds a corruption point, that point is the only choice
    /// (an Emberspring's or the home's 148 is refused and the choices go out
    /// again): the corpse is moved to `arrival_at` it.
    void take_respawn_choice(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                             uint64_t choice, const char* via);

    /// After the receive path has sent a reliable correction into MOVE_None:
    /// a dead player whose respawn was chosen has just been placed at its
    /// shrine, and is stood up now -- the refilled pools' stat array, then
    /// `bIsDead` 0, on the pawn channel the correction went out on, behind
    /// it (`GameServer::settle_player_death`).
    void stand_up_after_placing(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// Standing up at `respawn_record`: unflag a combatant the record asks
    /// unflagged (never a corrupted one), then ask for the Emberspring buff the
    /// record names. The effect engine decides whether it lands, by the
    /// buff's own requirement. A record that names no such buff (the siege
    /// respawns, the one General marker) asks for nothing; a record the
    /// catalog does not hold is logged and grants nothing.
    void grant_respawn_protection(const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                                  uint64_t respawn_record);

    /// A character that leaves the world dead (its client closed or timed
    /// out, a relog that supersedes this connection, a restart on the same
    /// port, a kick, the server stopping) is put at the respawn point the
    /// server's own Respawn (143) would have taken it to. That is the shrine a
    /// respawn already on its way chose (`PlayerRespawn::chosen`), else
    /// `server_respawn_pick` from where the body lies: the nearest Emberspring
    /// it is attuned to, else its home. The arrival there is stored as its
    /// position, and the next login builds the character alive
    /// (`WorldState::login`), so the character gets up at that shrine and
    /// not where it fell. Before this, that is what it did: the stored
    /// position was the corpse's last grounded move. It is stood up through
    /// `IEmberspringSink::revive_player`, the same revive a respawn ends in,
    /// so the death's penalties are the respawn's. Nothing is sent: the
    /// client is going. With no shrine to go to, it is stood up in place, as
    /// the server's timer does then. Called with the connection's lock held,
    /// before the character is dropped (`GameServer::respawn_departing_dead`).
    /// A corrupted character is put at a corruption respawn instead
    /// (`dead_respawn_pick`): the point its respawn chose, else the one its
    /// window was offered, else one picked now, as the offer picks it, for a
    /// character that left before it was asked. Its arrival is
    /// `arrival_at`, and it is stood up "at the corruption respawn".
    /// The shrine, or null for a living character, one with nowhere to go, and
    /// one put at a corruption respawn (the caller has no use for either).
    const aoc::world::Emberspring* respawn_on_departure(ClientState& cs, const std::string& client_key);

    /// The same respawn point, stored while the character still lies dead,
    /// for a server that ends without asking anyone. `respawn_on_departure`
    /// runs for a departure the server sees and from `GameServer::stop`; a
    /// server that is killed runs neither. That is a crash, and it is also
    /// how the native start script stops the old server before it starts a new one
    /// (`Stop-Process`, which is TerminateProcess). So at a death's first
    /// settle pass the arrival of the shrine `respawn_on_departure` would
    /// pick is stored at once, durably (`ClientState::dead_respawn_hold`),
    /// and the corpse's grounded moves are kept from the writer while it
    /// lies there (`ClientState::position_held_for_death`). A respawn the
    /// player chooses stores its own arrival as its teleport starts. When the
    /// character is up again, by whatever road (a resurrection, `!revive`,
    /// the timer in place, an edit's health), where it stands is stored
    /// again, so a revive in place comes back in place. A corrupted player
    /// lies on a corruption respawn, never an Emberspring: the same pick
    /// `respawn_on_departure` makes. Called from every
    /// settle pass of a dead character and from the first one after it gets
    /// up, with the connection's lock held (`GameServer::hold_dead_respawn`).
    void hold_dead_respawn(ClientState& cs, const std::string& client_key);

    // ------------------------------------------------------------------
    // Discovery and attunement (docs/embersprings.md, "Discovery and
    // attunement")
    //
    // What a character is attuned to lives on the character
    // (world::Character, "Attunement") and in the store (`CharacterPersistence`,
    // table character_attunements), as attune records. What the client holds
    // of it is its PlayerInfo's WorldAttunements, as numbers
    // (protocol/emit/world_attunements_codec.h): `replicate_attunements`
    // tells it every number once its pawn is in the world, and what changed
    // whenever the set changes. `discover_embersprings` is the world-object
    // tick's: a living player that comes within a shrine's discovery radius
    // is attuned to it and told the way retail tells it, the callout, the
    // grown list and the chat line. Only an attuned shrine is offered to it
    // when it dies (`offer_respawn_choices`).
    // ------------------------------------------------------------------

    /// The shrines `!goto` names, and a respawn's own fallback, when the
    /// placed set is not loaded (--no-embersprings): the same file, read for
    /// this alone.
    const aoc::world::EmberspringSet& goto_shrines();

    /// Tells the client what its PlayerInfo's WorldAttunements holds: every
    /// number the first time after its pawn opened -- nothing, when there
    /// are none, since the empty list is the class default -- and after
    /// that only what changed. From the keepalive heartbeat, so the login
    /// and a failed send are both caught there, and at once from whatever
    /// changes the set. It waits for the complete stat sheet, the point at
    /// which the server counts the HUD as up (`chat_welcome_sent`). False
    /// when a send failed: what was not sent is still owed.
    bool replicate_attunements(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// From the world-object tick, for one connection: a living player
    /// within the discovery radius of a shrine it has open and is not
    /// attuned to discovers it. At most one a pass; a second shrine that
    /// close is the next pass's, half a second on. Not while a teleport is
    /// under way: the server already counts the player at the new place,
    /// and the client still shows it at the old one until it has landed.
    void discover_embersprings(ClientState& cs, const std::string& client_key);

    /// `!attune`: the attuned set as a game master wants it for a test --
    /// one more shrine, every one of them, or none. Stored and told like a
    /// discovery, without the announcement. The reply for the chat window.
    std::string set_attunement_by_command(ClientState& cs, const std::string& client_key, const std::string& what);

    // ------------------------------------------------------------------
    // Interacting with a shrine, and a home (docs/embersprings.md,
    // "Interacting with a shrine, and a home")
    //
    // Capture 239 ("Emberspring SetHome TheThrumchurn") has the whole
    // exchange: a 78 (`ServerInteractWithInteractableComponent`) names the
    // shrine, this server answers with a 146 prompting to make it home
    // (`handle_shrine_interact`); a 142 answers it, and this server sets the
    // home, then sends 92, 145 and HomeAttunement in that order
    // (`handle_set_home_attunement`, capture 239 frame 231's own order).
    // What each RPC's parameters are is protocol/emit/home_attunement_codec.h;
    // what a 142 decides is net/character/emberspring_attunement.h,
    // `decide_home_attune`.
    //
    // The same 78 is also how a rider gets on a mount left standing, which a
    // summon now always is: retail's own client sends it, ZoneID 2, naming
    // the mount's own InteractableComponent (docs/mounts.md, "getting on";
    // mount_mounting_raptor 3.501). `handle_shrine_interact` asks the sink
    // first (`IEmberspringSink::ride_own_mount`), since a mount's component
    // is never one of the placed shrines'.
    // ------------------------------------------------------------------

    /// 78: the client names an InteractableComponent it interacted with.
    /// Only a shrine's own is answered; anything else -- a crate, a vendor,
    /// a component this server does not track -- is only logged, since
    /// matching it to something else would need a catalog this server has
    /// no other use for. Remembers the shrine as this connection's cached
    /// prompt (retail's `CachedHomeAttuneChoice`) and prompts for it with a
    /// 146, reliably. The prompt is also dropped, unanswered, the moment
    /// that shrine's channel closes for this connection
    /// (`net::home_attune_prompt_closed`): this server's own rule, since no
    /// capture holds a 142 that late.
    void handle_shrine_interact(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);

    /// 142: bYes answers the last prompt. The cache is cleared first,
    /// whatever it answers, as retail's own copy of this function does;
    /// then, only with bYes and a cached prompt, the player attuned to the
    /// prompted shrine sets it home and is told with 92 and 145 -- in that
    /// order, then HomeAttunement, capture 239 frame 231's own order. Not
    /// attuned is retail's `AttunePlayerToIndex` branch, which no capture
    /// shows and this server does not attempt; declining, or answering a
    /// prompt that is no longer cached, sends nothing, as retail's
    /// client-side copy of the rule does.
    void handle_set_home_attunement(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                    const uint8_t* data, size_t pos, uint64_t payload_bits);

private:
    /// A discovery, the way retail makes one (capture 237 frames 141 and
    /// 143): attuned and stored, then the callout on screen, the grown
    /// WorldAttunements and the chat line, in that order.
    void announce_discovery(ClientState& cs, const std::string& client_key, const aoc::world::Emberspring& shrine);

    /// Where a dead character nobody picks for is sent (`respawn_on_departure`,
    /// `hold_dead_respawn`): the corruption respawn a corrupted one is put at,
    /// else the shrine a respawn on its way chose, else `server_respawn_pick`
    /// from where the body lies. A corruption respawn: the choice on its way
    /// when that is one, else the one the window was offered
    /// (`PlayerRespawn::corruption`), else, when nothing was offered for this
    /// death and the character is corrupted, one picked now. `how` says which,
    /// for the log; with no place to go, `why_none` says why there is none.
    struct DeadRespawnPick {
        const aoc::world::Emberspring* shrine = nullptr;
        std::optional<aoc::world::CorruptionRespawnPoint> corruption;
        std::string how, why_none;
    };
    DeadRespawnPick dead_respawn_pick(const ClientState& cs, const aoc::world::CharacterSnapshot& state);

    /// The shrines a respawn is offered from and a character's attunements
    /// are numbered against: the placed ones, or the file `!goto` falls back
    /// on with --no-embersprings. None when even that file cannot be read,
    /// which leaves every respawn where the player lies and every attunement
    /// untold -- said once, not on every offer or every heartbeat.
    ///
    /// One accessor where there used to be two, `respawn_shrines` and
    /// `attunement_shrines`, each wrapping `goto_shrines()` and only the
    /// second remembering a failed load (found in review). A respawn offered
    /// while the file is missing now goes quiet after the first failure the
    /// same way an attunement already did, instead of re-reading the file
    /// and logging on every death.
    const aoc::world::EmberspringSet* usable_shrines();

    /// The corruption respawn a dead character is put at, if retail's rule
    /// applies to it: the sink says it is corrupted (`respawn_corrupted`), the
    /// server knows where the body lies, that place is in a ZOI (`zoi_at`) and
    /// the set has points in the ZOI. One roll of `rng_` is drawn only when
    /// there is a point to pick among. Nothing otherwise, and a corrupted
    /// character that is stopped by the ZOI is said so in the log -- one that
    /// is not corrupted, and a feature that is off, are not worth a word.
    std::optional<aoc::world::CorruptionRespawnPoint> roll_corruption_point(
            const ClientState& cs, const aoc::world::CharacterSnapshot& state);

    /// config/world/respawn-spawn.json, read once. Empty when it could not
    /// be read: standing up then grants nothing, and says so once.
    void ensure_respawn_catalog();
    aoc::world::RespawnProtectionCatalog respawn_catalog_;
    bool respawn_catalog_loaded_ = false;

    /// The PlayerInfo sub-object of this connection's pawn: the player
    /// block's base + 21, stably named and exported at bootstrap -- where
    /// CharacterReplicationCodec sends the identity handles.
    uint64_t player_info_guid(const std::string& client_key) { return sink_.allocate_player_block(client_key).base + 21; }

    // Pawn RPC indices come from the generated class net cache table, the
    // same one `GameServer::pawn_field` reads (net/game_server/game_server.h);
    // duplicated here rather than threaded through the sink because the
    // lookup is a pure function of the client's own data, not of anything a
    // running server holds.
    static uint32_t pawn_field(std::string_view name);
    inline static const uint32_t kSendClientRespawnChoices = pawn_field("SendClientRespawnChoices");
    inline static const uint32_t kSendClientPromptForHomeAttunement = pawn_field("SendClientPromptForHomeAttunement");
    inline static const uint32_t kClientNotifyHomeAttune = pawn_field("ClientNotifyHomeAttune");
    inline static const uint32_t kSendClientHomeAttuneResult = pawn_field("SendClientHomeAttuneResult");

    const aoc::world::EmberspringSet& shrines_;
    const std::vector<aoc::net::EmberspringPlacement>& placements_;
    IEmberspringSink& sink_;

    // The shrines `!goto` names, when the placed set is not loaded
    // (--no-embersprings): the same file, read for this alone.
    aoc::world::EmberspringSet goto_shrines_;
    bool shrines_missing_ = false;

    // The corruption respawns, null for the feature off (`set_corruption_respawns`), and the roll that
    // picks among a ZOI's (`seed_corruption_rolls`): this service's own, no global generator.
    const aoc::world::CorruptionRespawnSet* corruption_respawns_ = nullptr;
    std::mt19937 rng_{static_cast<std::mt19937::result_type>(aoc::util::random_seed64())};
};

}  // namespace aoc::net
