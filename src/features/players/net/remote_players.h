#pragma once
// Another player's character, drawn for the players near it (docs/remote-players.md).
//
// Every connected character that has a snapshot and a position is a subject; every real (non-bot)
// connection past its world entry is a viewer. A viewer is sent a subject's PlayerPawn open
// (PlayerBody::build_open, the shape `!bot look player` already proved live) while the two are within the
// open radius, and a relevancy close once the subject is beyond 1.25x that radius or gone. Nobody is shown
// their own body. A bot (ClientState::bot) is a subject like any other and a viewer of nothing: it has no
// client to send to.
//
// The population's shape (net/game_server/monster_population.inl) without its combat half: channels come
// out of the same per-connection pool, an open is never started while the actor's last channel is still
// closing (PopulationChannelPool::may_open), and a subject is NEVER registered with npc_combat_ -- no
// creature, no PvP, no on_npc_spawned. One NetGUID block per character, shared by all viewers and the
// same across a relog, so a reopen is the same actor again.
//
// The split GatherableActors and SkeletalMeshActors follow: this class owns the rule and builds the
// bunches; every send and every channel goes through IRemotePlayerSink, which GameServer implements with a
// thin relay.
#include "features/players/data/dev_observer_disguise.h"
#include "features/players/data/landscape_floor.h"
#include "features/players/net/move_stream.h"
#include "features/players/wire/active_target_view.h"
#include "net/connection/client_state.h"
#include "net/npc/population_delivery.h"
#include "protocol/emit/active_ability_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/crowd_control_state_codec.h"
#include "protocol/emit/effect_instance_codec.h"
#include "protocol/emit/gathering/foliage_gathering_codec.h"
#include "protocol/emit/stat_float_array_codec.h"
#include "protocol/net_guid_allocator.h"
#include "world/character.h"
#include "world/monster_definition.h"
#include "world/npc.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::util { class TickWorkers; }

namespace aoc::net {

class IRemotePlayerSink {
public:
    virtual ~IRemotePlayerSink() = default;

    /// The channel this connection uses for `actor`, taking one from the population pool if it has none
    /// (GameServer::acquire_channel). Zero: none free.
    virtual uint32_t acquire_channel(ClientState& cs, uint64_t actor) = 0;
    /// The first ChSequence for an open on `channel`, continuing this connection's own reliable count there
    /// (GameServer::next_open_sequence).
    virtual uint32_t open_sequence(ClientState& cs, uint32_t channel) = 0;
    /// Pushes what `delivery` still has (GameServer::deliver_open). True once all of it went out.
    virtual bool deliver(ClientState& cs, const std::string& client_key, uint32_t channel,
                         PopulationDelivery& delivery) = 0;
    /// Hands back every released channel whose close the client acknowledged (GameServer::reclaim_channels).
    virtual size_t reclaim_channels(ClientState& cs) = 0;
    /// Sends the empty, reliable, kept close of `channel` with `reason` and gives the channel back to the
    /// pool, or abandons it when the close cannot go out (GameServer::close_or_abandon_population_channel).
    /// True once the close went out.
    virtual bool close_and_release(ClientState& cs, const std::string& client_key, uint32_t channel,
                                   uint64_t actor, uint32_t reason) = 0;
    /// A server-minted NetGUID block for `key`, the same one every time (GameServer::allocate_player_block).
    virtual aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key) = 0;
    /// The character `client_key` plays (WorldState::snapshot). Asked only until a subject's look is cached.
    virtual std::optional<aoc::world::CharacterSnapshot> snapshot(const std::string& client_key) = 0;
    /// One unreliable block on `channel`, not kept (GameServer::send_unreliable_block).
    virtual bool send_unreliable(ClientState& cs, const std::string& client_key, uint32_t channel,
                                 const aoc::protocol::emit::BunchWriter& body) = 0;
    /// The clock handle 31 of a movement update is stated on (GameServer::world_seconds).
    virtual double world_seconds() = 0;
    /// One reliable package-map export bunch on the open actor `channel` (GameServer::send_export_bunch): a floor chain
    /// that is new to this connection, sent ahead of the update that names it.
    virtual bool send_export(ClientState& cs, const std::string& client_key, uint32_t channel,
                             const aoc::protocol::emit::BunchWriter& exports) = 0;
    /// The landscape's ground height under (x, y), world cm (GameServer::terrain), nothing where the heights file has none.
    virtual std::optional<double> ground(double x_cm, double y_cm) = 0;
    /// Content blocks as one reliable, kept send on the open actor `channel` (GameServer::send_reliable_blocks).
    virtual bool send_reliable(ClientState& cs, const std::string& client_key, uint32_t channel,
                               const aoc::protocol::emit::BunchWriter& blocks) = 0;
    /// The Montage reference of `ability`'s `step` as this connection can resolve it, the asset exported to it
    /// first (GameServer::montage_reference over CastSectionCatalog::montage). Empty: it cannot be named.
    virtual aoc::protocol::emit::ObjectReference montage(ClientState& cs, const std::string& client_key,
                                                         const std::string& ability, int32_t step) = 0;
    /// The Montage reference of a named asset rather than a step's -- a branch the server took onto another
    /// montage (GameServer::take_branch) -- exported to this connection first. Empty: it cannot be named; a
    /// sink that does not override it names none, and the jump is not shown to that viewer.
    virtual aoc::protocol::emit::ObjectReference montage_asset(ClientState& cs, const std::string& client_key,
                                                               const aoc::abilities::CastSectionCatalog::Montage& asset) {
        (void)cs; (void)client_key; (void)asset;
        return {};
    }
    /// Whether `viewer` has the creature `actor` open (GameServer::npc_observed).
    virtual bool observes(const ClientState& viewer, uint64_t actor) = 0;
    /// A targeted Cleric cast names its actual recipient's primitive on each viewer's connection.
    /// True means handled; an empty result means that recipient is not open and the update is skipped.
    /// False keeps the existing creature-target path for other casts (docs/cleric-fixes.md).
    virtual bool cast_target_references(ClientState& /*viewer*/, const std::string& /*viewer_key*/,
                                    const std::string& /*ability*/, uint64_t /*actor*/,
                                    std::vector<aoc::protocol::emit::ObjectReference>& /*targets*/) {
        return false;
    }
    /// The PvP tier the character's alignments carry now (features/pvp/net/pvp_flags.h): what a new open draws.
    /// NonCombatant unless a sink says otherwise.
    virtual aoc::world::PvpAlignment pvp_alignment(const std::string& /*char_id*/) { return {}; }
    /// The name of the guild the character is in now (the guild registry): what a new open draws as GuildName. Nothing
    /// for a character in no guild, and unless a sink says otherwise.
    virtual std::optional<std::string> guild_name(const std::string& /*char_id*/) { return std::nullopt; }
    /// The guild the character is in, as its alignment (`kGuildMemberAlignment` + guild guid, #2011); none when in no guild.
    virtual std::optional<aoc::world::PlayerBodyGroup> guild_alignment(const std::string& /*char_id*/) { return std::nullopt; }
    /// The group the character is in, as its alignment (`aoc::world::PlayerBodyGroup`); none when it is in no party.
    virtual std::optional<aoc::world::PlayerBodyGroup> group_alignment(const std::string& /*char_id*/) { return std::nullopt; }
    /// The caravan events the character is in, each as its alignment (`PlayerBodyLook::events`); none unless a sink says otherwise.
    virtual std::vector<aoc::world::PlayerBodyGroup> event_alignments(const std::string& /*char_id*/) { return {}; }
    /// Optional batch-read lifecycle hooks around `RemotePlayers::refresh_subjects` (62.5 Hz):
    /// allows a host to snapshot GM visibility/tag flags under a single `WorldState` lock instead
    /// of locking twice per seated player per tick. Default no-ops preserve stub test sinks.
    virtual void begin_subject_refresh() {}
    virtual void end_subject_refresh() {}
    /// Whether the character `client_key` plays is hidden by a GM (`!hide`, Character::gm_hidden): nobody else is shown its
    /// body. Read each pass, so the flag is one lock and one bool, not a snapshot. False unless a sink says otherwise.
    virtual bool gm_hidden(const std::string& /*client_key*/) { return false; }
    /// Whether the character `client_key` plays shows its GM tag now (UPlayerInfo.bShowGMTag, Character::gm_tag_shown):
    /// what every view of its body is told (docs/remote-players.md "The GM tag"). Read each pass like `gm_hidden`.
    /// False unless a sink says otherwise.
    virtual bool gm_tag_shown(const std::string& /*client_key*/) { return false; }
    /// Whether the character `client_key` plays shows its DEV tag now (UPlayerInfo.CharacterTitle h26 = "DEV",
    /// Character::dev_tag_shown). Read each pass like `gm_tag_shown`. False unless a sink says otherwise.
    virtual bool dev_tag_shown(const std::string& /*client_key*/) { return false; }
    /// Non-staff CharacterTitle (UPlayerInfo.CharacterTitle h26, e.g. opt-in Supporter badge) for `client_key`.
    /// Empty unless a sink says otherwise (`dev_tag_shown` / `gm_tag_shown` always take precedence).
    virtual std::string character_title(const std::string& /*client_key*/) { return {}; }
    /// Whether observer-only developer gear disguise is active for `client_key` (`commands.dev` account with
    /// `<DEV>` tag off; never plain `!gm` or regular players). Read each pass like `dev_tag_shown`.
    virtual bool observer_disguised(const std::string& /*client_key*/) { return false; }
    /// Maps a rarity-tiered set-bonus effect record id to its Common-tier counterpart when observer disguise
    /// is active (SetBonusCatalog::common_effect_for). Returns `record_id` unchanged unless overridden.
    virtual uint64_t disguise_effect_record(uint64_t record_id) { return record_id; }
    /// The player pawn the connection `client_key` has itself (GameServer::pawn_reference): what a player's target is
    /// named as on the connection of the player it targets. Empty (null) unless a sink says otherwise.
    virtual aoc::protocol::emit::ObjectReference pawn_reference(const std::string& /*client_key*/) { return {}; }
    /// Whether `viewer` holds whole the ship one of whose parts is `part` (GameServer::deck_ship_of, ship_known_to): a
    /// walker on that deck is told to it as a place on the part (h23-h30), and to a viewer that does not hold it as a place
    /// in the world with no base (docs/remote-players.md "The floor base"). False unless a sink says otherwise.
    virtual bool knows_ship_part(ClientState& /*viewer*/, const aoc::protocol::emit::FIntrepidNetworkGUID& /*part*/) {
        return false;
    }
    /// Whether `client_key` currently drives a caravan or raft: its moves arrive on the wagon's channel, not the pawn's.
    virtual bool drives_caravan(const std::string& /*client_key*/) { return false; }
    /// The StealthPerceptionLevel of the character `client_key` plays (its sheet's row, its level without one;
    /// anticheat/data/stealth_hide.h): the observer's half of the client's StealthDetection. Unknown (the default): the stealth
    /// hide treats the observer as one who may perceive, and withholds nothing from it.
    virtual std::optional<double> stealth_perception_level(const std::string& /*client_key*/) { return std::nullopt; }
    /// Whether the characters `a` and `b` are in the same party or raid (the group the client exempts from the stealth check,
    /// IsPlayerInGroupByGUID protocol-ref). False unless a sink says otherwise.
    virtual bool in_same_group(const std::string& /*a*/, const std::string& /*b*/) { return false; }
    /// One effect standing on a character: its CurrentEffects item and the entry its own client was sent for it.
    struct StandingEffect {
        uint32_t item = 0;
        aoc::protocol::emit::EffectInstance entry;
        std::string name;   // for the log
    };
    /// Every effect standing on the character `char_id` that its views are shown (GameServer::standing_character_effects),
    /// each as the entry its own client was sent: what a view opened after the effect went on still owes
    /// (`RemotePlayers::effects_owed`). None unless a sink says otherwise.
    virtual std::vector<StandingEffect> standing_effects(const std::string& /*char_id*/) { return {}; }
};

class RemotePlayers {
public:
    explicit RemotePlayers(IRemotePlayerSink& sink) : sink_(sink) {}

    /// A character's look as its open draws it: name, class, level, CharacterGuid and the worn appearance with
    /// its customization -- what the `!bot look player` open of GameServer's test bots is built from -- and the
    /// ability `records` its ReplicatedRecordsToLoad names. Nothing for a character id that is no FGuid.
    static std::shared_ptr<const aoc::world::PlayerBodyLook> look_of(const aoc::world::CharacterSnapshot& state,
                                                                     const std::vector<uint64_t>& records = {},
                                                                     const aoc::world::PvpAlignment& pvp = {},
                                                                     std::optional<std::string> guild_name = std::nullopt,
                                                                     std::optional<aoc::world::PlayerBodyGroup> group = std::nullopt,
                                                                     std::vector<aoc::world::PlayerBodyGroup> events = {},
                                                                     std::optional<aoc::world::PlayerBodyGroup> guild = std::nullopt);

    /// The actor of the character called `name` whose body `viewer` holds a completed open of
    /// (`RemotePlayerView::opened`), never `viewer` itself: what a watching bot may select.
    std::optional<uint64_t> viewed_actor(const ClientState& viewer, const std::string& name) const;

    /// How often a subject's movement is sampled and, when it changed, sent: retail's own spacing for another
    /// player's updates, about 67 ms (docs/game/re/actor-control.md "A. Bot movement"; median gap 67-68 ms).
    static constexpr std::chrono::milliseconds kMovementPeriod{64};
    /// A position step beyond this between two samples is a teleport: the view is closed and opened again
    /// instead of gliding (no retail example exists; the engine snaps a simulated proxy that is too far
    /// from its replicated location, docs/game/re/actor-control.md "A", point 4).
    static constexpr double kTeleportStepCm = 1500.0;
    /// Samples of no movement before a walk is called stopped: one more than a single missed client move
    /// would cause, so a late packet does not stutter the legs.
    static constexpr int kStopSamples = 2;
    /// One step of the yaw byte (360 / 256): a smaller turn is not sent. The rotation is one byte per axis
    /// (NpcEmitter::rep_movement, npc_emitter.h "a byte of yaw"; actor-control.md:65, "one byte (1.4 deg) at a
    /// time", :79; FRotator::SerializeCompressed at byte quantisation, docs/replicated-movement.md "The rotation").
    static constexpr double kYawStepDeg = 360.0 / 256.0;

    /// On the population's cadence (`structure_ms`): closes what a viewer is out of range of or what has gone,
    /// finishes an open still in flight, then opens up to `opens_per_tick` per viewer within `radius_cm`.
    /// On every call (the combat tick, 16 ms) for a subject that follows its owner's moves (every human character): one update for a new move
    /// (the newest if several came since), at its velocity, input bits and clock, to the viewers that have its open;
    /// at rest as soon as a move says the player let go. Every `kMovementPeriod`, for a subject that is sampled: derives
    /// its velocity from its own last sample and sends the update the same way.
    void tick(::ClientTable& clients, std::chrono::steady_clock::time_point now, double radius_cm,
              int opens_per_tick, int structure_ms);

    /// The pool `tick` serves the viewers on (util/tick_workers.h, AOC_TICK_WORKERS): the structure pass's walk over each
    /// viewer and the movement pass's updates to each viewer, one job per viewer. Null (the default) is the single-threaded
    /// path, as before. The caller holds client_mu_ throughout `tick`; a job never takes it, touches only the connection it
    /// was given plus read-only state, and every write to shared state (the pending flags, the subjects' `open_failed`
    /// and the like) is collected per job and applied on the calling thread, in connection order, afterwards. The sink's
    /// methods run on the pool's threads then, each for its own connection: they must not share unguarded state between
    /// connections.
    void set_workers(aoc::util::TickWorkers* workers) { workers_ = workers; }

    /// A character's ability use, drawn on the views of it (docs/remote-players.md "Casts"). `item` is the caster's
    /// own ReplicatedActiveAbilities item as it was sent to the caster; the view's item is that, addressed to the
    /// remote actor. Reliable, only to views whose open is complete, never to the caster or a bot. Callers hold
    /// client_mu_ and the sink's sends are the `_locked` ones: nothing here may take the lock or ask for a snapshot.
    /// `aimed_actor` is the creature the use is aimed at (0: none); its Targets go only to a viewer that has it open.
    /// Start: the item with the step's montage and the branch flag at retail's 1 (actor-control.md:131). `montage`,
    /// when given, is the asset the caster was sent instead of a step's -- sport fishing's cast and counters, whose
    /// montages come from design/sport-fishing.json rather than the cast sections -- exported to each viewer.
    void cast_started(::ClientTable& clients, const std::string& char_id, const std::string& ability, int32_t step,
                      const aoc::protocol::emit::ActiveAbility& item, uint64_t aimed_actor,
                      const aoc::abilities::CastSectionCatalog::Montage* montage = nullptr);
    /// The montage moved to its next section (release_cast's jump, or the caster's own branch): to the views that
    /// were sent this ability's start. `montage`, when given, is the asset the jump plays instead of the step's
    /// own -- a branch the server took onto another montage (the Climactic Whirlwind's final swing) -- and each
    /// viewer is sent that one (IRemotePlayerSink::montage_asset).
    void cast_jumped(::ClientTable& clients, const std::string& char_id, const std::string& ability, int32_t step,
                     const aoc::protocol::emit::ActiveAbility& item, uint64_t aimed_actor,
                     const aoc::abilities::CastSectionCatalog::Montage* montage = nullptr);
    /// The use is over: the same item with a null montage and the counter one higher (actor-control.md:121,135), to
    /// the views whose item is still this ability; a stale end (another cast replaced it) is dropped.
    void cast_ended(::ClientTable& clients, const std::string& char_id, uint64_t ability_id, int64_t instance);

    /// A character's weapons or weapon set changed (called with each fresh snapshot of its own connection, under
    /// client_mu_): the cached look takes them, and the views whose open is complete are sent what changed -- HeldItems
    /// as complete state with a bumped key, CombatInfo's bIsUsingRangedWeapon alone -- reliably on the subject's
    /// channel (docs/remote-players.md "Held weapons"). Nothing for a character that is no subject, or no change.
    /// A weapon taken off is not sent: the fast array would need a deleted id, and the own pawn has the same limit.
    void hands_changed(::ClientTable& clients, const std::string& char_id, const aoc::world::CharacterSnapshot& state);

    /// A character's worn gear changed -- a crate delivered, dropped or picked up, armor put on or taken off, a helmet
    /// or cape hidden (called with each fresh snapshot of its own connection, under client_mu_): the cached look takes
    /// the snapshot's AppearanceIDs, and every view whose open is complete and that has not been told them is sent
    /// Character Appearance's AppearanceIDs (h3, the whole array: PlayerBody::appearance) reliably on the subject's
    /// channel (docs/remote-players.md "Worn gear"). An open still in flight drew the old array and is sent the new one
    /// once it completes; a send that fails stays owed for the next call, as `name_changed` does. Never to the
    /// subject's own connection (its pawn is sent the same array by the CharacterReplicator) or a bot. Returns how many
    /// views it went to; nothing for a character that is no subject, a snapshot that declares no appearance, or while
    /// `appearance_views` is off.
    size_t appearance_changed(::ClientTable& clients, const std::string& char_id,
                              const aoc::world::CharacterSnapshot& state);
    /// Whether `appearance_changed` runs (off by dev setting AOC_REMOTE_APPEARANCE_OFF; the caller keeps it current).
    /// Off, the look is the one the first open cached until the subject leaves, as before the change.
    bool appearance_views = true;
    /// Whether developer observer disguise runs when `<DEV>` is off (off by dev setting
    /// AOC_DEV_OBSERVER_DISGUISE_OFF; the caller keeps it current).
    bool dev_observer_disguise = true;

    /// A character's active target changed (ServerSetActiveTarget, pawn field 178; GameServer::handle_active_target, under
    /// client_mu_), or was cleared (`named` empty). `named` is the actor as THAT client names it, `sender_pawn_object` the
    /// object id of its own pawn. Every view of the character whose open is complete is sent CombatInfo's ActiveTargets
    /// (handle 7, MountLinkCodec::active_targets) with Offensive mapped per watcher (ActiveTargetView::for_watcher) and
    /// Defensive null, reliably on the subject's channel, so a watcher's target frame can show the target's target
    /// (#467). A view whose open is still in flight is sent it once the open completes (`target_owed`); the open
    /// itself carries null refs, as retail's (docs/game/re/other-player-layout.json:8149). The target goes with the
    /// character when it leaves. Returns how many views it went to; nothing for a character that is no subject.
    size_t target_changed(::ClientTable& clients, const std::string& char_id,
                          const aoc::protocol::emit::FIntrepidNetworkGUID& named, uint64_t sender_pawn_object);

    /// Keep observer bInStealth and the actual sheet StealthLevel current. Public stat field6
    /// precedes flag handle66 on each reliable channel, with independent per-view keys/shadows.
    /// An in-flight open finishes on its original snapshot, then receives any correction.
    /// Failed sends remain owed and tick retries them even without another owner change.
    /// A missing level leaves the cached value alone. Never sends to the owner; callers hold client_mu_.
    void stealth_changed(::ClientTable& clients, const std::string& char_id, bool in_stealth,
                         std::optional<float> stealth_level = std::nullopt);

    /// Ranger_Camouflage stands on the character now (or not): the cached look takes it, nothing is sent -- the client learns it from
    /// the effect itself; it is StealthDetection's InCamo term and exempts the subject from the stealth hide. A change makes the
    /// next `tick` run the structure pass, which closes or reopens the views that follow.
    void camouflage_changed(const std::string& char_id, bool in_camo);

    /// Layer 2 (anticheat/data/stealth_hide.h, docs/anticheat.md): with `hide` on, a stealthed subject is not shown to a viewer who
    /// could not perceive it, `margin_cm` nearer than the client's own StealthDetection distance: the structure pass closes the
    /// view (reason 3, as out of range) and opens none, so neither its position nor anything else of the body reaches the viewer
    /// until it can perceive it again. Off by default here; the server sets it from config/anticheat.json in native mode only, so
    /// the replay path never hides.
    void set_stealth_hide(bool hide, double margin_cm) { stealth_hide_ = hide; stealth_margin_cm_ = margin_cm; }

    /// A character died or was stood up again. The cached look takes `dead`, and every view whose open is complete is
    /// sent CombatInfo's bIsDead (handle 5) alone at the body's CombatInfo (+6), reliably on the subject's channel. It
    /// is the bit a viewer's client lays the body down by: `UCharacterCombatInfo::OnRep_IsDead` (client_routine.txt) calls the
    /// pawn's OnDeath when it is set and its resurrection when it clears, with no check whose pawn it is
    /// (docs/remote-players.md "Death"). An open still in flight is owed it when it completes (`dead_owed`). Nothing
    /// for a character that is no subject, or no change; never to the subject's own connection (its own pawn is told by
    /// GameServer::settle_player_death). Callers hold client_mu_.
    void dead_changed(::ClientTable& clients, const std::string& char_id, bool dead);
    /// Replicates PlayerCombatInfo bInCombat (h16) and bInPVPCombat (h17) changes to open observer views.
    void combat_changed(::ClientTable& clients, const std::string& char_id, bool in_combat, bool in_pvp_combat);
    /// The stats component's bRemovePVPOptInProtection (h3, docs/game/re/other-player-layout.json layout 32; retail's opens
    /// of other players carry it) to open observer views when it changes, so their HasPVPOptInProtection (protocol-ref) and
    /// its buff agree with the server's (features/pvp/data/opt_in_protection.h). An open carries none: a view that opens
    /// while it stands is told on completion (`opt_in_removed_owed`). Callers hold client_mu_.
    void opt_in_removed_changed(::ClientTable& clients, const std::string& char_id, bool removed);

    /// What a gatherer's InteractInfo says it is channeling (UCharacterSecondaryInfo.ChannelingData, h26, an
    /// FChannelingData: client type layout). The gatherer's own pawn gets it from GameServer::
    /// send_channeling_start / _finish; this is the same state for the players who see its body. A start carries the
    /// clock, duration and tool slots, a finish or a failure none (`ended()`).
    struct Channeling {
        aoc::protocol::emit::FIntrepidNetworkGUID target;   // the node or carcass, as the gatherer's connection names it
        uint8_t status = 0;                                 // InteractableChannelCodec::kChanneling*
        std::optional<double> clock_seconds;
        std::optional<float> duration_seconds;
        std::optional<int64_t> tool_item_id;
        std::optional<std::array<uint32_t, 4>> tool_instance_guid;
        bool ended() const { return !clock_seconds && !duration_seconds && !tool_item_id && !tool_instance_guid; }
    };
    /// A character began, finished or failed a channel (a harvest): the ChannelingData goes reliably to every view whose
    /// open is complete, at the body's InteractInfo, never to the subject's own connection. The target is named to a viewer
    /// only if that viewer has it open (`IRemotePlayerSink::observes`), else it is sent null. A running channel is kept on
    /// the subject so a view that opens (or finishes opening) mid-harvest is sent it; an `ended()` one clears it. Returns
    /// the number of views sent to; nothing for a character that is no subject. INFERRED, not captured: no capture shows a
    /// gatherer's ChannelingData on another player's connection (docs/remote-players.md "Gathering"). Callers hold client_mu_.
    size_t channeling_changed(::ClientTable& clients, const std::string& char_id, const Channeling& channeling);

    /// A character reached a higher level on the clock `leveling_type` (Adventuring, a weapon, a profession): the
    /// level-up aura, drawn on the views of it (docs/remote-players.md "Level-up effect"). The RPC is
    /// `APlayerCharacter::BroadcastPlayLevelUpEffects(Category, InLevel)`, a NetMulticast that is not reliable, field 91
    /// of every APlayerPawn_C -- the own pawn's and another player's alike (docs/game/re/other-player-layout.json) --
    /// so each view is sent the owner's own block, `PawnRpcCodec::block(91, LevelUpEffectsCodec::parameters(...))`,
    /// unreliably on the channel it has the subject open on. Only to views whose open is complete; never to the
    /// subject's own connection (GameServer sends it that on the pawn channel) or a bot. Callers hold client_mu_.
    /// Returns how many views it went to. SDK-based: no capture shows a viewer receiving it (the owner's is retail's).
    /// Nothing is sent while `level_up_views` is off. An Adventuring level-up also moves the cached look's level
    /// and resends the CharacterInfo component's Level (handle 13, the name plate) reliably to every open view,
    /// whatever the switch: before, a view open at the level-up showed the old level until a relog (#91).
    size_t level_up(::ClientTable& clients, const std::string& char_id, uint64_t leveling_type, int32_t level);

    /// A character's PvP tier changed (features/pvp/net/pvp_flags.h, under client_mu_): the cached look takes it and
    /// the views whose open is complete are sent the AlignmentComponent's whole container again, reliably on the
    /// subject's channel -- what the victim's client is sent of the attacker in retail (docs/pvp-flag.md). Never to
    /// the subject's own connection (PvpFlags sends it its own pawn) or a bot. Returns how many views it went to;
    /// nothing for a character that is no subject or no change. An open still in flight drew the old tier, as with
    /// `hands_changed`; a new open asks the sink (`pvp_alignment`).
    size_t pvp_changed(::ClientTable& clients, const std::string& char_id, const aoc::world::PvpAlignment& pvp);

    /// A character's guild changed (it founded, joined, left or was kicked from one, or the guild was disbanded;
    /// features/guilds/net/guild_service.h, under client_mu_): the cached look takes the name and the views whose open is
    /// complete are sent the GuildComponent's GuildName (PlayerBody::guild; "" for a player in no guild) reliably on the
    /// subject's channel, as `pvp_changed` sends the alignments. Never to the subject's own connection (GuildService sends
    /// it its own state) or a bot. Returns how many views it went to; nothing for a character that is no subject or no
    /// change. An open still in flight drew the old name; a new open asks the sink (`guild_name`).
    /// SDK-based, like `pvp_changed`: that a client redraws an already drawn nameplate from it is for a live test.
    size_t guild_changed(::ClientTable& clients, const std::string& char_id, const std::string& guild_name,
                         const std::optional<aoc::world::PlayerBodyGroup>& guild = std::nullopt);
    /// The character joined, left or changed its group (#536): its alignments go again, whole, to every connection
    /// with its body open, as `pvp_changed` sends them. The number of views told; 0 when nothing changed.
    size_t group_changed(::ClientTable& clients, const std::string& char_id,
                         const std::optional<aoc::world::PlayerBodyGroup>& group);
    /// The character joined or left a caravan event, or one ended (features/caravans/net/caravan_event.h): the alignments of its events
    /// (Event_Attacker or Event_Defender, the event's guid) go again, whole, to every connection with its body open, as `group_changed`
    /// sends the group's. The number of views told; 0 when nothing changed.
    size_t events_changed(::ClientTable& clients, const std::string& char_id,
                          const std::vector<aoc::world::PlayerBodyGroup>& events);
    /// The viewer's OWN alignments changed (a node war's flag, docs/node-wars.md): every body it has open that carries one
    /// of `records` among its events is sent its alignments twice, without PVPSuppressed_Perceiver and then whole, as the
    /// GM tag's nudge does (`gm_tag_owed`). The client reads the relationship to a body only when that body's
    /// OnRep_Alignments fires (UpdateNameplateType is bound to the body's own OnAlignmentsChanged, docs/remote-players.md
    /// "The GM tag"), and FAlignmentContainer's Identical keeps an unchanged container from firing it: without this, a
    /// player flagged after an enemy's body last changed kept that enemy friendly and untargetable (#1195). A send that
    /// fails is left owed to `gm_tag_owed` with the subject's `gm_tag_pending`: a failed nudge as `gm_tag_nudge_owed` (it
    /// sends both again), a failed restore as `alignments_nudged` (it sends the restore). The number of bodies re-read.
    size_t reread_alignments(::ClientTable& clients, const std::string& viewer_key, const std::vector<uint64_t>& records);

    /// A durable live rename: update the cached look and resend the existing CharacterInfo identity stream
    /// reliably to complete views. Failed sends and opens built before the rename stay owed for the next call.
    /// The owner's normal CharacterReplicator handles its own connection. Call under client_mu_, using only
    /// the current authoritative snapshot (WorldState publishes a persistent rename after its save succeeds).
    size_t name_changed(::ClientTable& clients, const std::string& char_id, const std::string& name);

    /// A character's trade flag changed (UPlayerInfo.bTradeInProgress; docs/player-trade.md section 10 and "The flags" of section 14).
    /// The views whose open is complete are sent the stream of WorldAttunementsCodec::trade_in_progress
    /// (protocol/emit/world_attunements_codec.h) as the content block of the BaseCharacterInfo component, +4 from the actor
    /// (docs/game/re/other-player-layout.md:88), reliably on the channel each has the subject open on, as `level_up` resends the Level.
    /// Never to the subject's own connection (GameServer sends it the own flag) or a bot; callers hold client_mu_. Returns how many
    /// views it went to; nothing for a character that is no subject.
    /// The stream is captured (the codec names the captures); where it goes is inferred: that the object that takes it in retail,
    /// sub-object 800312, is the partner's BaseCharacterInfo is a reading from timing and block shape, and whether the client reads
    /// another player's flag at all is not shown (docs/player-trade.md:1097-1120, :2441-2448).
    /// Nothing is kept: a view opened in the middle of a trade does not draw the flag (choice, docs/player-trade.md:3206-3207),
    /// and the cached look does not carry it.
    size_t trade_flag_changed(::ClientTable& clients, const std::string& char_id, bool in_progress);

    /// A character's DuelGuid changed (UPlayerInfo handles 62-65; docs/duels.md "DuelGuid on the character"): the views whose open is complete are sent the stream of
    /// WorldAttunementsCodec::duel_guid (all zero when the duel ended) as the content block of the BaseCharacterInfo component, +4 from the actor, reliably on the
    /// channel each has the subject open on, as `trade_flag_changed` sends the trade flag. Retail sent the recipient's to the requester at the accept (frame 264,
    /// captured_duel_guid_view_set_f264) and the zero guid at the end (frame 1694, captured_duel_guid_view_end_f1694). Never to the subject's own connection (GameServer
    /// sends it its own) or a bot; callers hold client_mu_. Returns how many views it went to. Nothing is kept: a view opened in the middle of a duel does not draw it.
    size_t duel_guid_changed(::ClientTable& clients, const std::string& char_id, const std::array<uint32_t, 4>& guid);

    /// A character's harvest started or ended (UPlayerInfo.FoliageData; docs/gathering-wire.md "`FoliageData`"): the views whose
    /// open is complete are sent the same FoliageData block the harvester's own client gets, at the subject's BaseCharacterInfo
    /// (+4), reliably on the channel each has the subject open on, as `trade_flag_changed` does. Retail sends FoliageData to a
    /// non-owner (docs/game/re/other-player-layout.md section 3, "Only sometimes"), and the client's OnRep_FoliageData plays the
    /// tool's gathering montage from it (docs/gathering-wire.md "Harvest bar"), so without it a watcher sees the harvester stand
    /// still (#469, #501). `fields` empty (`FoliageDataFields{}`) is the reset that ends the montage. Never to the subject's
    /// own connection or a bot; callers hold client_mu_. Nothing is kept: a view opened in the middle of a harvest does not draw it.
    size_t foliage_changed(::ClientTable& clients, const std::string& char_id,
                           const aoc::protocol::emit::FoliageDataFields& fields);

    /// The body other connections are shown for `char_id` (the server's own mint, one per character and the
    /// same on every view), while it is present; null before its first sight or after it left. What a third
    /// party's hit confirmation names as the struck when a creature hits this player (GameServer's
    /// `tell_hit_watchers`), since the player's own pawn guid means nothing on another connection.
    const aoc::protocol::emit::FIntrepidNetworkGUID* body_of(const std::string& char_id) const {
        const auto found = subjects_.find(char_id);
        return found == subjects_.end() || !found->second.present ? nullptr : &found->second.guid;
    }
    /// Whether `level_up` reaches the views (off by dev setting AOC_REMOTE_LEVEL_UP_OFF; the caller keeps it current):
    /// the fan-out's own switch, so it can be stopped while the owner keeps the aura retail sends it.
    bool level_up_views = true;

    /// A character's health, from each fresh snapshot of its own connection (under client_mu_): the views whose open is
    /// complete and that were last told another number are sent the stats array -- MaxHealth and Health, the shape the
    /// open draws (PlayerBody::build_payload) and a creature's `replicate_npc_health` sends -- reliably on the subject's
    /// channel, at most once per `kVitalsPeriod` per subject (a regenerating body changes every pass). Later opens draw
    /// the new maximum. Nothing for a character that is no subject (docs/remote-players.md "Health").
    void vitals_changed(::ClientTable& clients, const std::string& char_id, const aoc::world::CharacterSnapshot& state,
                        std::chrono::steady_clock::time_point now);
    /// Lightweight overload taking just the four vital figures (plus optional Common +0 maxima for disguised
    /// developer subjects) so callers that did not copy a full `CharacterSnapshot` can still flush
    /// throttled/initial remote vitals updates with zero heap allocations.
    void vitals_changed(::ClientTable& clients, const std::string& char_id,
                        double health_current, double health_maximum,
                        double mana_current, double mana_maximum,
                        std::chrono::steady_clock::time_point now,
                        double common_health_max = 0.0, double common_mana_max = 0.0);
    static constexpr std::chrono::milliseconds kVitalsPeriod{200};

    /// An effect put on (`effect_shown`) or taken off (`effect_ended`) a character, drawn on the views of its body: the
    /// CurrentEffects entry its own client is sent, addressed to the body's stats component (EffectInstanceCodec, the
    /// owner-triple form a creature's buff takes). Only to views whose open is complete; an end only where its start went.
    /// `effect_rekeyed` moves a standing entry from `old_item` to `new_item` while keeping its existing wire ReplicationID
    /// so a 1-for-1 same-record/same-duration refresh updates in place (`PostReplicatedChange`) without VFX teardown/respawn.
    /// A view opened after the start is sent the effects already standing on the movement period after its open
    /// (`effects_owed`).
    void effect_shown(::ClientTable& clients, const std::string& char_id, uint32_t item,
                      const aoc::protocol::emit::EffectInstance& entry, const std::string& name);
    void effect_ended(::ClientTable& clients, const std::string& char_id, uint32_t item, const std::string& name);
    void effect_rekeyed(::ClientTable& clients, const std::string& char_id, uint32_t old_item, uint32_t new_item);

    /// The subject's TempHealth shield(s), on the everyone-visible float array (StatFloatArrayCodec::
    /// kEveryoneProxyField) rather than the owner-only one its own client is sent (GameServer::replicate_shields):
    /// a shield that only reaches its holder never shows on anyone else's health bar (#597). Checked on
    /// every one of the holder's ticks, not only on change, so a view opened after the shield already stands is
    /// caught up once it is told something it was not told before.
    void shields_changed(::ClientTable& clients, const std::string& char_id, uint32_t item,
                         const aoc::protocol::emit::StatFloatArrayEntry& entry);

    /// The subject's standing CrowdControlState changed. Open views get the
    /// same shadow decision a creature's watchers get; a view that opens
    /// later is sent whatever is still standing. The victim's own client is
    /// not a view of its body and is sent by the caller.
    void crowd_control_changed(::ClientTable& clients, const std::string& char_id, bool snare_only,
                               const aoc::protocol::emit::CrowdControlState& state,
                               const std::string& effect_name, const char* what);

    /// The character whose body `actor` is, when it stands in the world now: what another player's selection of it
    /// names (ServerSetActiveTarget carries the body's actor id, never the character's own pawn block).
    std::optional<std::string> character_at(uint64_t actor) const;

    /// How long after an open completes the view's weapon set is flipped and set back: the own pawn's nudge
    /// (GameServer::nudge_weapon_slot, docs/held-items-wire.md "Which set is drawn at login": the client builds
    /// the mesh about six seconds after the spawn and the hand follows only a change after that).
    static constexpr std::chrono::seconds kWeaponNudge{10};
    /// How long after an open completes a post-open GM tag change waits before nudging alignments (`gm_tags_owed`): an open
    /// already carries `bShowGMTag` (h23) when `look.gm_tag` is set (`UNameplateComponent::GetNameplateType` at protocol-ref
    /// reads it at spawn), while a change after the open waits one second if the open just finished so `UNameplateComponent`
    /// is bound to `ABaseCharacter::OnAlignmentsChanged` (+0x0e30) before `OnRep_Alignments` (protocol-ref) fires.
    static constexpr std::chrono::seconds kGmTagAfterOpen{1};
    /// Whether that nudge is sent (off by dev setting AOC_REMOTE_WEAPON_NUDGE_OFF; the caller keeps it current).
    bool nudge_weapons = true;

    /// The floor table (nullptr: no floors, every open and update is what it was before them) and the switch: off
    /// (dev setting AOC_REMOTE_FLOOR_BASE_OFF=1) names no floor, to test the open without one. The caller keeps both
    /// current; `floor_base` is on by default -- the experiment worked live.
    void set_floor(const aoc::players::LandscapeFloor* floor) {
        if (floor_ == floor) return;
        floor_ = floor;
        for (auto& entry : subjects_) {
            entry.second.floor_pos_cached = false;
            entry.second.mount_floor_pos_cached = false;
        }
    }
    bool floor_base = true;
    /// A landscape component names the floor only while the body stands on the ground: the character's reported z is the
    /// middle of its capsule, `kStandingOverGroundCm` above it, and a body further off than this is
    /// airborne, on a bridge or a building -- retail names no base then (it sends null on a jump or a fall and while
    /// walking on non-landscape geometry). Our tolerance, not retail's. Not applied where the heights file has no ground,
    /// nor to a node town's interim floor, whose surface is not the main landscape's.
    static constexpr double kGroundGateCm = 50.0;
    /// Where the gate is centred: a player's own standing height, its capsule's 96 cm half height read live
    /// (docs/re/actor-capsules.json) and the 2 cm every capsule leaves -- retail's walking bodies stand 98.0-98.8 over the
    /// heights file. It was TerrainHeights::kCapsuleMiddleAboveGroundCm, 74.7, one reading at Lionhold: a body on the
    /// ground sat 23 cm off centre, and running up a slope (the capsule rides higher there, the heights file reads off
    /// by up to ~25 cm) took it past the 50 and back every few steps, so other players saw it hop in and out of the
    /// ground (2026-11-09).
    static constexpr double kStandingOverGroundCm = aoc::world::kPlayerStandingHeightCm;
    /// The smallest bodies stand lower: the 74.7 at Lionhold was one of them (TerrainHeights::kCapsuleMiddleAboveGroundCm).
    /// Centred on 98 alone, a small character on the ground sat 23 cm under centre and a hill took it out of the gate and
    /// back -- the same hop, for small characters only (2026-11-10). So the gate spans both: on the ground from 50 under
    /// the smallest's standing height to 50 over a full-size player's.
    static constexpr double kSmallestStandingOverGroundCm = 74.7;
    /// Whether a body whose capsule middle is `over_cm` over the ground stands on it (`kGroundGateCm` either side of the
    /// standing heights).
    static constexpr bool on_the_ground(double over_cm) {
        return over_cm >= kSmallestStandingOverGroundCm - kGroundGateCm && over_cm <= kStandingOverGroundCm + kGroundGateCm;
    }
    /// How many movement updates after the one that carried a floor change repeat it: an unreliable update can be lost
    /// and the client keeps whatever it last heard, so the next ones say it again (a walking body sends one each 64 ms).
    static constexpr uint8_t kFloorRepeats = 2;
    /// The same for CurrentMovementInput (h67): an update carries it when it changed and then this many more times, so a lost
    /// unreliable update does not leave a viewer's legs in the old state (retail sends it on change only, but retail's
    /// updates are not lost to a viewer that opens late; ours are repeated as the floor's are).
    static constexpr uint8_t kInputRepeats = 2;
    /// A walking subject whose client has sent no move for this long is told to stop: a proxy extrapolates its last velocity
    /// for as long as it is not told otherwise. A client sends a move every 41-97 ms (p10-p90) while it moves, so this is
    /// well past a late one. Ours.
    static constexpr std::chrono::milliseconds kStall{250};
    /// Post-open floor-settle ladder (docs/remote-players.md): a stationary remote pawn opened where collision had not
    /// loaded yet (teleport / grid load streaming) or where no landscape floor table covers the surface (node towns
    /// beyond Kal Torhum, buildings, bridges) sits in MOVE_Falling until a changed replicated location triggers
    /// FindFloor(). Each rung sends `x + floor_nudge_cm` (velocity 0, input 0) and `kFloorSettle` later the true
    /// place; cancelled once the subject moves, leaves walking mode, or seats on a vehicle. Configured via
    /// AOC_REMOTE_FLOOR_NUDGE_LADDER_MS (empty = off).
    static constexpr std::chrono::milliseconds kFloorSettle{250};
    std::vector<std::chrono::milliseconds> floor_ladder;
    uint32_t floor_nudge_cm = 1;
    void set_floor_ladder(const std::string& text);

private:
    struct Subject;
    /// One ChannelingData to one view (open or not: false). The target is named only if the viewer observes it.
    bool send_channeling(::ClientState& cs, const std::string& client_key, const Subject& subject,
                         const Channeling& channeling);
    /// A view whose open just finished is sent the channel its subject is in, if any.
    void channeling_owed(::ClientState& cs, const std::string& client_key, const Subject& subject);
    void send_view_crowd_control(::ClientState& cs, const std::string& client_key, uint32_t channel,
                                 ::ClientState::RemotePlayerView& view, const Subject& subject, bool snare_only,
                                 const aoc::protocol::emit::CrowdControlState& state, const std::string& effect_name,
                                 const char* what);
    // Last combined state per character, so a view that opens while a lock still
    // stands is told it. A cleared state stays here so a later change compares
    // against it; a fresh view is not sent a clear. The entry goes when the
    // character leaves (refresh_subjects): what stood is from before it left.
    std::map<std::string, aoc::protocol::emit::CrowdControlState> crowd_control_standing_;
    struct Subject {
        std::string name;                 // for the log
        uint64_t name_revision = 1;
        bool name_pending = false;
        // The worn gear the same way (`appearance_changed`): one more each time the look's AppearanceIDs change, and
        // whether a view is still owed them (an open in flight, a failed send).
        uint64_t appearance_revision = 1;
        bool appearance_pending = false;
        // ReplicatedRecordsToLoad on the remote AbilityComponent: bumped whenever `ClientState::records_to_load`
        // changes so already-opened views load newly known/learned ability FX and projectiles (#1299).
        uint64_t records_revision = 1;
        bool records_pending = false;
        // A view whose open completed may still owe the effects standing on the character from before it (`effects_owed`).
        bool effects_pending = false;
        std::string char_id;              // the key it is held under in `subjects_`
        uint64_t actor = 0;               // ObjectId; stays across a relog
        aoc::protocol::emit::FIntrepidNetworkGUID guid;
        // Where it stands and faces now, set from the connection each pass; `player_look` is cached from the
        // first open until the subject leaves (no DB read, no snapshot copy per tick), and the fan-outs
        // (`hands_changed`, `appearance_changed`, ...) keep the parts of it that change while it stays.
        aoc::world::NpcPlacement placement;
        bool present = false;
        bool hidden = false;              // a GM hid it (IRemotePlayerSink::gm_hidden), set each pass: no viewer keeps or opens it
        // Its nameplate GM/DEV tag (IRemotePlayerSink::gm_tag_shown / dev_tag_shown), set each pass, and whether a
        // complete view may still be owed it (a change, a failed send): `gm_tags_owed` then visits its views.
        bool gm_tag = false;
        bool dev_tag = false;
        std::string character_title;
        bool gm_tag_pending = false;
        // Developer observer disguise (DevObserverDisguise): active only for `!dev` accounts while `<DEV>` is off.
        // `raw_appearance` / `raw_held_items` preserve real enchantments so toggling `!dev on` restores +20 glow live.
        bool observer_disguised = false;
        bool disguise_appearance_pending = false;
        bool hands_pending = false;
        bool disguise_vitals_pending = false;
        std::vector<aoc::world::AppearanceEntry> raw_appearance;
        std::vector<aoc::world::HeldItemEntry> raw_held_items;
        double last_health_cur = 0.0, last_health_max = 0.0;
        double last_mana_cur = 0.0, last_mana_max = 0.0;
        double common_health_max = 0.0, common_mana_max = 0.0;
        bool opt_in_removed = false;      // bRemovePVPOptInProtection as last told (`opt_in_removed_changed`)
        bool open_failed = false;         // logged once, until it stops failing
        bool stealth_pending = false;     // an opened view still owes a reliable flag/public-stat update
        // The owner's move stream, set each pass from its connection: nullptr for a bot and a rider, which send no
        // moves of their own on the pawn's channel and are sampled instead. `seen_seq` is the last of its moves acted on,
        // `last_move_at` when it came, `sent_pos` where the viewers were last told it stands.
        const aoc::players::MoveStream* moves = nullptr;
        uint64_t seen_seq = 0;
        uint8_t last_mode = aoc::players::MoveStream::kWalking;
        std::chrono::steady_clock::time_point last_move_at{};
        std::array<double, 3> sent_pos{};
        // Movement by sampling (a bot, a rider, or the setting off): the velocity is taken from this component's own
        // last sample.
        bool sampled = false;
        std::array<double, 3> last_pos{};
        std::chrono::steady_clock::time_point last_at{};
        double sent_yaw = 0;              // the yaw the viewers were last told
        bool moving = false;              // the last update said v != 0
        int still = 0;                    // samples without movement while `moving`
        std::chrono::steady_clock::time_point last_moved{};   // last real position change (cancels post-open floor ladder)
        std::chrono::steady_clock::time_point logged_at{};
        // The AnimationCounter of its ability item: one more on every update, whoever it goes to (the client skips
        // an update whose counter it already has, game_server_abilities.inl "release_cast").
        int32_t animation_counter = 0;
        std::string cast_name;            // the ability last started, for the log of its end
        // The floor it stands on now (`refresh_subjects`): nullptr when none is named. `base_id` is retail's per-pawn
        // BaseID counter, +1 on every change of floor and never reset by an open (start value differs per pawn: ours is 1);
        // h23 and h28 always change together.
        const aoc::players::LandscapeFloor::Entry* floor = nullptr;
        bool floor_known = false;
        bool floor_changed = false;       // since the last movement pass: log and force an update
        bool floor_pos_cached = false;
        bool floor_base_cached = false;
        std::array<double, 3> floor_pos{};
        uint16_t base_id = 1;
        aoc::protocol::emit::FIntrepidNetworkGUID floor_guid;   // NpcEmitter::chain_reference of `floor`'s chain
        // The ship's part it stands on (`settle_floor`, docs/boats.md 4.12 "On the deck"): the one its own moves name, or,
        // riding, its mount's (0: none). A deck is no floor -- `floor` is null on one, so no open ever names it -- and
        // getting on, off or onto another deck is a change of base like a floor's.
        uint64_t deck_part = 0;
        aoc::protocol::emit::FIntrepidNetworkGUID deck_guid;
        ActiveTarget target;              // whom it targets now (`target_changed`); cleared when it leaves
        std::optional<Channeling> channeling;   // the harvest it is in now (`channeling_changed`); cleared when it leaves
        uint32_t hands_key = 1;           // the FastArray key of the last HeldItems state sent; the open carries 1
        // When its health last went out to a view, and when that was last written to the log at info (`vitals_changed`).
        std::chrono::steady_clock::time_point vitals_sent_at{}, vitals_logged_at{};
        // The connections that hold a view of this subject (`rebuild_viewers`): the movement pass visits these instead
        // of every connection. Pointers into the connection table's nodes, valid until a connection is erased
        // (ClientTable::erasures()), which rebuilds the lists; and to the view itself, so the movement pass does not
        // look it up per viewer and subject (docs/remote-players.md "Movement cost"). Every erase of a view rebuilds
        // the lists before the next pass (`viewers_dirty_`), and a restart that empties them all is told by
        // `ClientState::remote_views_cleared`.
        struct Viewer {
            const std::string* key;
            ClientState* cs;
            ClientState::RemotePlayerView* view;
            uint64_t cleared;   // the connection's `remote_views_cleared` when `view` was taken
            uint32_t slot;      // the connection's number among those holding a view, 0 .. `viewer_slots_`: one pool job each
        };
        std::vector<Viewer> viewers;
        // The mount it has out, from its connection each pass (nullptr: none, or a bot's). Valid for the pass only.
        const ClientState::ActiveMount* mount = nullptr;
        uint64_t mount_open_failed = 0;   // the mount actor whose open could not be built (logged once, not retried)
        // The mount's own track (docs/remote-players.md "Mounts"): which mount it follows, the last of its moves acted on,
        // where and which way it was last said to stand, and whether it was last said to move.
        uint64_t mount_tracked = 0;
        uint64_t mount_seen_seq = 0;
        std::array<double, 3> mount_sent_pos{};
        double mount_sent_yaw = 0;
        bool mount_moving = false;
        bool mount_was_ridden = false;
        bool mount_leaving = false;       // a dismissed mount is running off
        uint8_t mount_mode = 1;           // the ReplicatedMovementMode byte last relayed for it (1: the ground)
        // The mount's own base on landscape or a ship's deck (`settle_mount_floor`, `mount_pass`): its BaseID counter,
        // +1 on each change (not reset by an open), the landscape component or ship part it stands on, and its O(1) cache.
        const aoc::players::LandscapeFloor::Entry* mount_floor = nullptr;
        bool mount_floor_known = false;
        bool mount_floor_changed = false;
        bool mount_floor_pos_cached = false;
        bool mount_floor_base_cached = false;
        std::array<double, 3> mount_floor_pos{};
        uint64_t mount_floor_actor = 0;
        aoc::protocol::emit::FIntrepidNetworkGUID mount_floor_guid;
        uint16_t mount_base_id = 1;
        uint64_t mount_deck_part = 0;
        bool mount_owed = false;          // some mount view is owed an update at rest
        std::chrono::steady_clock::time_point mount_last_move_at{}, mount_changed_at{};
    };

    /// What `pvp_changed`, `group_changed` and `events_changed` share. `change` gets the look the subject holds and returns the look to hold
    /// instead, or nothing when it already holds what was asked (0 views told). The new look's alignments go, whole, to every
    /// connection with the body open. `noun` and `value` are the log's words ("group alignment", "none").
    using LookChange = std::function<std::optional<aoc::world::PlayerBodyLook>(const aoc::world::PlayerBodyLook&)>;
    size_t look_alignments_changed(::ClientTable& clients, const std::string& char_id, const LookChange& change,
                                   std::string_view noun, const std::string& value);

    enum class Cast { Start, Jump, End };
    // The one ReplicatedActiveAbilities item id a character's view uses: each use replaces it in place (the guard
    // capture, active_ability_codec.h "active_ability_at"; a creature's own uses take a new item each, retail's
    // monster shape, npc_attacks.inl announce_npc_attack).
    static constexpr uint32_t kAbilityItem = 1;
    // A separate server-chosen FastArray handle for concurrent SongGroup;
    // the wire item layout/chain is unchanged (ActiveAbilityCodec).
    static constexpr uint32_t kMusicAbilityItem = 2;
    // A separate server-chosen FastArray handle for concurrent EmoteGroup
    // (e.g. Bard_Misc_Flourish playing alongside a DefaultGroup dance).
    static constexpr uint32_t kEmoteAbilityItem = 3;
    /// One cast update to every view that takes it; returns how many were sent. A Jump and an End go only to
    /// views whose shown item is `item.ability_id`; a Start and a Jump name the step's montage, an End none. A
    /// Jump given `montage` names that asset instead.
    size_t send_cast(::ClientTable& clients, const std::string& char_id, Subject& subject, Cast kind, aoc::protocol::emit::ActiveAbility item,
                     const std::string& ability, int32_t step, uint64_t aimed_actor,
                     const aoc::abilities::CastSectionCatalog::Montage* montage = nullptr);

    /// Collects the characters standing in `clients`: new ones get their NetGUID block and look, present ones
    /// their position, gone ones lose their look.
    void refresh_subjects(::ClientTable& clients);
    void structure(::ClientTable& clients, double radius_cm, int opens_per_tick);
    /// What one viewer's structure walk wants written to shared state (the pending flags, a subject's `open_failed`,
    /// `mount_open_failed`, `stealth_pending`). The walk touches only its connection and collects these; `apply` writes
    /// them, at once on the single thread, in connection order after the pool's run.
    struct StructureEffects;
    struct StructureIndex;
    /// The structure pass for one viewer connection (the body of the loop over `clients`).
    void structure_viewer(const std::string& client_key, ClientState& cs, const StructureIndex& index,
                          double radius_cm, double close_radius, int opens_per_tick, StructureEffects& fx);
    void apply(StructureEffects& fx);
    /// `sampler_due`: this pass is on the `kMovementPeriod` schedule, the one the sampled subjects are visited on; the
    /// subjects that follow their owner's moves are visited on every pass.
    void movement(::ClientTable& clients, std::chrono::steady_clock::time_point now, bool sampler_due);
    /// What a movement pass decided for one subject that the viewers' sends need (the update, who is told what), and what
    /// the sends reported back. Defined in the .cpp.
    struct MovementPass;
    /// What one send of a pass to one viewer reported: whether it went out, whether it told a floor, whether the view is
    /// still owed an update.
    struct MovementOutcome {
        uint32_t sent = 0, floor_told = 0;
        bool owed = false;
    };
    /// One (subject, view) a pool job walks: the pass of the subject, the view entry addressed, and what the send reported.
    struct MovementPair {
        MovementPass* pass;
        const Subject::Viewer* viewer;
        MovementOutcome outcome;
    };
    /// The update of `pass` to one viewer of its subject, if it is due there (the body of the loop over `Subject::viewers`).
    /// `floor_export` is the floor's export bunch, built when a viewer first needs it.
    void movement_view(MovementPass& pass, const Subject::Viewer& one, aoc::protocol::emit::BunchWriter& floor_export,
                       MovementOutcome& out);
    /// A pass's logs once its viewers have been visited (the totals the sends added up to).
    void movement_done(MovementPass& pass, std::chrono::steady_clock::time_point now);
    /// With a pool: sends the update of each of `passes` to its viewers, one job per viewer, each walking its pairs in
    /// subject order, then settles the passes in order and empties them.
    void movement_views_pooled(std::deque<MovementPass>& passes, std::chrono::steady_clock::time_point now);
    /// Refills every subject's `viewers` from the views the connections hold. Only this class creates or erases a
    /// view (structure, a jump), and each sets `viewers_dirty_`; a connection that restarted since is found to have
    /// no view when visited, and skipped; one erased from the table changes `ClientTable::erasures()`.
    void rebuild_viewers(::ClientTable& clients);
    // The connections holding a view of `subject` now: its `viewers`, rebuilt first when a view was made or let go or a
    // connection erased since the last rebuild, as the movement pass does. In the connection table's order. For the calls
    // made on every connection's upkeep (`vitals_changed`, `shields_changed`), which walked every connection each time.
    const std::vector<Subject::Viewer>& viewers_of(::ClientTable& clients, Subject& subject);

    // ---- mounts (docs/remote-players.md "Mounts") ----
    enum class MountStep { None, Pending, Ready };
    /// Makes sure `cs` holds an open view of `subject`'s mount: opens it (before the body, as retail does) or finishes an
    /// open in flight. None: the subject has no mount, or it cannot be shown to this connection (the body is shown without
    /// it); Pending: the open is not all delivered yet; Ready: it is.
    MountStep ensure_mount_view(ClientState& cs, const std::string& client_key, Subject& subject, StructureEffects& fx);
    /// Closes the opened mount views `cs` holds of `subject_actor`'s mounts, with `reason` (never one still being
    /// delivered). The body is closed first by the callers that close it.
    void close_mount_views_of(ClientState& cs, const std::string& client_key, uint64_t subject_actor, uint32_t reason,
                              const std::string& name);
    /// The mount side of one subject, every pass: who is on it is told (get on, get off), and where it stands and runs.
    void mount_pass(Subject& subject, std::chrono::steady_clock::time_point now);
    /// The body's half of getting off, to one viewer: the unseat (RemoteRole 1, detachment at the body's place) and MountPtr
    /// cleared, on the body's channel. False when a block could not be sent.
    bool unseat_body(ClientState& cs, const std::string& client_key, const Subject& subject);
    /// The floor under `subject` from its place now (the table, the height gate); a change bumps `base_id`.
    void settle_floor(Subject& subject);
    /// The landscape floor or deck under `subject`'s mount from its place now; a change bumps `mount_base_id`.
    void settle_mount_floor(Subject& subject);
    /// Sends the due views their nudge (`nudge_weapons`): the weapon set flipped, then set back.
    void nudge_hands(::ClientTable& clients, std::chrono::steady_clock::time_point now);
    /// Sends the due stationary views their post-open floor-settle nudge (`floor_ladder`): x + 1 cm, then true place.
    void floor_nudge(::ClientTable& clients, std::chrono::steady_clock::time_point now);
    /// An open just completed on `view`: it owes the update at rest, and a nudge when the subject holds weapons.
    void opened(ClientState::RemotePlayerView& view, Subject& subject, StructureEffects& fx);
    /// What the stealth hide reads of one viewer, once per structure pass of that viewer: its StealthPerceptionLevel is one lock of the
    /// world state, so it is asked at most once, and only when a stealthed subject is far enough to need it.
    struct ViewerPerception {
        bool loaded = false;
        std::optional<double> level;
    };
    /// The stealth hide for one pair (anticheat/data/stealth_hide.h `hidden_from`): whether the viewer `cs` (played by `client_key`)
    /// may not be shown `subject` now. Distance first, so a pair nearer than the margin costs nothing else; the subject's
    /// StealthLevel unknown (no row, the open omits it) or the viewer's perception unknown never hides.
    bool stealth_hides(const Subject& subject, const std::string& client_key, const ClientState& cs, ViewerPerception& perception);
    /// Send any public-stat/flag difference from this view's reliable snapshot. False keeps it owed.
    bool stealth_owed(ClientState& cs, const std::string& client_key, ClientState::RemotePlayerView& view,
                      const Subject& subject);
    /// The same for bShowGMTag (`RemotePlayerView::gm_tag_sent`, `Subject::gm_tag`): sends CharacterInfo h23
    /// (`PlayerBody::gm_tag` / `PlayerBody::staff_tag`) and `alignments_nudge` on one movement pass, then restores
    /// canonical `alignments` on the next `kMovementPeriod` pass when this view's tag changed after its open and
    /// `gm_tag_due` has come. False keeps it owed (`Subject::gm_tag_pending`).
    bool gm_tag_owed(ClientState& cs, const std::string& client_key, ClientState::RemotePlayerView& view,
                     const Subject& subject, bool& sent);
    /// Every complete view of the subjects whose GM tag is owed somewhere is told it (`gm_tag_owed`), on the movement period.
    void gm_tags_owed(::ClientTable& clients);
    /// Pushes updated ReplicatedRecordsToLoad to one complete view whose `records_revision` trails `subject`'s.
    bool send_records_owed(ClientState& cs, const std::string& client_key, ClientState::RemotePlayerView& view,
                           const Subject& subject);
    /// Every complete view of the subjects whose ReplicatedRecordsToLoad changed is caught up on the movement period.
    void records_owed(::ClientTable& clients);
    /// Every complete view of the subjects with an open completed since is sent each effect standing on the character
    /// (`IRemotePlayerSink::standing_effects`) that it was not shown yet, on the movement period: the open draws none.
    void effects_owed(::ClientTable& clients);
    /// Flushes observer appearance, held-item enchantments, and vitals after a live `<DEV>` disguise toggle.
    void disguise_owed(::ClientTable& clients);
    /// Sends `subject.placement.player_look->appearance` to every complete view whose `appearance_revision` trails.
    size_t flush_appearance(::ClientTable& clients, const std::string& char_id, Subject& subject);
    /// The same for bIsDead (`RemotePlayerView::dead_sent`, `dead_changed`).
    void dead_owed(ClientState& cs, const std::string& client_key, const ClientState::RemotePlayerView& view,
                   const Subject& subject);
    /// bRemovePVPOptInProtection to a view whose open just completed, when it stands (`opt_in_removed_changed`).
    void opt_in_removed_owed(ClientState& cs, const std::string& client_key, const Subject& subject);
    /// ActiveTargets (CombatInfo h7) of `subject` to one watcher whose open is complete: Offensive mapped for it, Defensive
    /// null. False when the send failed, or the watcher's own pawn could not be named. Callers hold client_mu_.
    bool send_target(ClientState& cs, const std::string& client_key, const Subject& subject);
    /// An open just completed on `cs`: it is told the target the subject has now (nothing for none: the open's null refs say so).
    void target_owed(ClientState& cs, const std::string& client_key, const Subject& subject);

    IRemotePlayerSink& sink_;
    const aoc::players::LandscapeFloor* floor_ = nullptr;
    // ponytail: one entry per character ever seen this run, name and NetGUID kept after the player left so a
    // close can still be logged and a relog gets the same actor; upgrade to dropping idle entries if sessions
    // see more than a few thousand distinct characters.
    std::map<std::string, Subject, std::less<>> subjects_;   // by char_id; std::less<>: looked up by string_view
    std::chrono::steady_clock::time_point next_structure_{}, next_movement_{};
    // The stealth hide is decided in the structure pass (the population cadence, `population_tick_ms_`, 500 ms; at once when a stealth
    // state changes). ponytail: one threshold both to open and to close, as the margin already covers a second and a half of walking;
    // a hysteresis band like the radius's 1.25x only if an observer standing on the boundary is seen to flap the view.
    bool stealth_hide_ = false;
    double stealth_margin_cm_ = 2000;
    // ponytail: while a lagging viewer's traffic window stays full, every pass scans all connections for every
    // subject until it drains (a flag, not a count); keep an owed count per subject if that ever shows up.
    bool owed_pending_ = false;   // some view has `update_owed` set
    bool nudge_pending_ = false;  // some view has `nudge_due` set
    bool floor_pending_ = false;  // some view has `floor_due` set
    std::string floor_ladder_text_;   // last text parsed by `set_floor_ladder`
    bool viewers_dirty_ = true;   // a view was created or erased since `rebuild_viewers`
    aoc::util::TickWorkers* workers_ = nullptr;   // `set_workers`
    uint32_t viewer_slots_ = 0;   // connections holding a view at the last `rebuild_viewers`
    struct StandingEntry {
        std::string_view char_id;
        const std::string* client_key = nullptr;
        ClientState* client = nullptr;
    };
    std::vector<StandingEntry> standing_scratch_;  // reused across 62.5 Hz refresh_subjects passes (zero heap allocs)
    std::vector<std::vector<MovementPair>> pair_buckets_;   // by `Viewer::slot`; kept between passes for their capacity
    uint64_t erasures_seen_ = 0;  // ClientTable::erasures() at that rebuild
    std::chrono::steady_clock::time_point now_{};   // the clock of the pass in hand
};

}  // namespace aoc::net
