#pragma once
// A player's PvP flag (docs/pvp-flag.md, issue #11 step 1).
//
// Retail flags a player by swapping one alignment in the pawn's `UAlignmentComponent::Alignments`: NonCombatant ->
// Combatant (purple) -> Corrupted (red), and back. The tier takes NonCombatant's slot, the other alignments stay
// put, and while Combatant the container carries one instance timer, `SetTimeStamp` on the world clock, refreshed by
// every hostile act. The whole container is resent on every change, to the player and to every client that has the
// pawn open. The switch to Combatant comes with `NotifyFlaggingReason` (361) on the player's controller, in the same
// packet. All of it from the ten retail PvP captures (docs/pvp-flag.md "Evidence").
//
// This holds the tier per character, in memory (a relog keeps it, a restart does not: whether retail keeps the tier
// is not known), and the rule of what the alignments carry for it. It decides no permission itself: the tier is one
// input of who may harm whom, `GameServer::pair_permissions` (features/pvp/data/combat_permissions.h), which every class
// asks. What sets the tier is the GM command `!pvp` and a hostile or helpful act on another player (`acted`, which
// reads the hit one's alignment for whether the act flags) and taking from another player's ash pile (`took_from_pile`,
// which flags whoever the owner is). What takes Combatant off is the alignment record's own
// `RemovalTimer` (`expire`) and a death (`died`). Corrupted is Corruption's (docs/pvp-corruption.md): the character
// who kills a NonCombatant player (`killed`) or a NonCombatant's mount (`killed_mount`) takes Corruption (and Blight for
// a player), is told with NotifyCorruptionDeltaForKill (359), and stands Corrupted while Corruption is above 0; each of
// their deaths takes some off (`corruption_lost`, NotifyCorruptionLostForDying, 360) and NonCombatant returns when it
// reaches 0. Corruption and Blight are kept with the character through the sink (`store_corruption`) and read back at
// the login (`restore`). The record ids and the rules are the design data's, asked for by name, never constants.
//
// A lawless zone of influence holds a character apart from all of that (docs/lawless-zones.md, `zone_enter` and
// `zone_leave`): while held, the tier is Combatant, the character's list keeps NonCombatant and carries Combatant as a
// second entry with the zone's instance guid and no timer (the sf08 and Corsair cuts), `expire` leaves it alone, and the
// PvP flag's own form -- Combatant swapped into NonCombatant's slot, the all-zero guid, one timer -- is not written.
// When this class decides to call them is not here: the zone pass asks (features/lawless/net/lawless_zones.h).
//
// A world event's run holds a character the same way (the world events' DESIGN.md D21, M4c: Lawless PvP's SetAlignment
// Combatant): `run_enter` and `run_leave`, one hold per run, kept beside the zone's and never read by the zone pass
// (which reads `State::zone` alone). While any hold stands -- the zone's or a run's -- the tier is Combatant with no
// timer, `zone_leave` keeps it, and `apply` appends Combatant once with every hold's guid.
//
// Every send goes through IPvpFlagSink, which GameServer implements (net/game_server/pvp.inl). Every call is made
// with the server's client_mu_ held.
#include "features/pvp/wire/pvp_rpc_codec.h"
#include "protocol/emit/alignment_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "world/npc.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::pvp {

enum class PvpTier : uint8_t { NonCombatant, Combatant, Corrupted };

/// An alignment instance's guid, the four words `emit::Alignment::instances` carries.
using InstanceGuid = std::array<uint32_t, 4>;

/// The alignment's own name in design/character-relationships.json: "NonCombatant", "Combatant", "Corrupted".
std::string_view tier_name(PvpTier tier);
/// The tier a word names, any case ("combatant", "NonCombatant", ...); nothing for any other word.
std::optional<PvpTier> tier_named(std::string_view word);

/// `EFlaggableActions` (client type layout), the bits of an alignment record's `FlaggingActions`
/// (FCharacterAlignmentRecordBase +0x200): the acts against a character of that alignment which flag the one who does
/// them. Combatant holds Attack and Support (3), NonCombatant Attack (1), Corrupted Support (2)
/// (design/character-relationships.json): hitting a Corrupted flags no one, helping a Combatant or a Corrupted flags.
/// The enum's third bit, Kill (4), is read by nothing here: no alignment record holds it, and a kill's Corruption is
/// the GameStatProfile's rule (features/pvp/data/corruption_rules.h).
namespace flagging_action {
inline constexpr uint8_t kAttack = 1;
inline constexpr uint8_t kSupport = 2;
}  // namespace flagging_action

/// What the flag reads of one alignment record, by name.
struct AlignmentRules {
    uint8_t flagging_actions = 0;            // `FlaggingActions`
    std::optional<float> removal_timer;      // `RemovalTimer` in seconds; none or 0 is never
};

class IPvpFlagSink {
public:
    virtual ~IPvpFlagSink() = default;
    /// The alignment record of that name in the relationship catalog; zero when the design data has none.
    virtual uint64_t alignment_named(std::string_view name) = 0;
    /// What the alignment record of that name says of flagging: its `FlaggingActions` and `RemovalTimer`; none when
    /// the design data has no such record.
    virtual std::optional<AlignmentRules> rules_of(std::string_view name) = 0;
    /// The synchronized clock (GameServer::synchronized_seconds), the one every absolute time this server states to
    /// a client is read on: what SetTimeStamp is stated on (docs/pvp-flag.md).
    virtual double synchronized_seconds() = 0;
    /// The connection's own pawn sent its AlignmentComponent again, whole: the list the login and the guild send,
    /// with `PvpFlags::apply` in it. True once it went out.
    virtual bool send_own(const std::string& client_key) = 0;
    /// One reliable RPC on the connection's player controller.
    virtual bool send_controller_rpc(const std::string& client_key, uint32_t field,
                                     const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// The tier to every view of the character's body (RemotePlayers::pvp_changed); how many it went to.
    virtual size_t send_views(const std::string& char_id, const aoc::world::PvpAlignment& pvp) = 0;
    /// Keeps the character's `Corruption` and `Corruption_Blight` (the character record, written with the live change)
    /// and the stats that follow them. False when it could not be stored: PvpFlags then changes nothing.
    virtual bool store_corruption(const std::string& char_id, float corruption, float blight) = 0;
};

class PvpFlags {
public:
    explicit PvpFlags(IPvpFlagSink& sink) : sink_(sink) {}

    struct State {
        PvpTier tier = PvpTier::NonCombatant;
        double set_at = 0;   // the world clock when it was last set
        /// The instance guid of the Combatant a lawless zone gives (`zone_enter`); set means the character is held: the
        /// tier is Combatant, and `set_at` is not read (no timer runs). Never set on any other tier.
        std::optional<InstanceGuid> zone;
        /// D21 (M4c): the world-event runs that hold the character Combatant (`run_enter`), by the guid each gave, in the
        /// order they did. Never set on any other tier.
        std::vector<InstanceGuid> runs;
        /// Held by a zone or a run: Combatant, no timer.
        bool held() const { return zone.has_value() || !runs.empty(); }
    };
    State state(const std::string& char_id) const;

    /// What the AlignmentComponent carries for the character's tier: the record in NonCombatant's slot and, while
    /// Combatant, the timer. NonCombatant is the default (nothing to change). A held character gives Combatant with
    /// NO timer; its list is `apply`'s, which does not use the slot for it, so this is the closest form of the
    /// players' bodies (PlayerBody::alignments swaps the slot), INFERRED: no capture shows another player's view of a
    /// held character (docs/lawless-zones.md, question 4).
    aoc::world::PvpAlignment alignment(const std::string& char_id);

    /// Puts the tier into a pawn's alignment list as retail does: the record that holds NonCombatant's slot (or
    /// another tier's) becomes the tier's, everything else stays where it is; while Combatant, its timer is added.
    /// A list with no tier slot takes the tier second, after Player, where retail has it.
    /// A held character is the other form (sf08 pkt 1589, the Corsair's inherited list): NonCombatant stays where it
    /// is and Combatant is APPENDED with the zone's one guid and no timer. A character both held and flagged has
    /// no capture; it gets this form alone, never both (the flag's timer does not run while held).
    void apply(const std::string& char_id, std::vector<aoc::protocol::emit::Alignment>& alignments,
               std::vector<aoc::protocol::emit::AlignmentTimer>& timers);

    struct Outcome {
        std::string refused;      // non-empty: nothing changed, and why
        bool changed = false;     // false: it already had that tier (Combatant is refreshed and resent anyway)
        bool reason_sent = false; // NotifyFlaggingReason went out (a switch to Combatant)
        bool own_sent = false;
        size_t views = 0;
        bool corruption_sent = false;  // NotifyCorruptionDeltaForKill or NotifyCorruptionLostForDying went out
        float corruption = 0;          // what the character holds afterwards (killed, corruption_lost, set_corruption)
        float blight = 0;
    };
    /// Sets the character's tier now and sends what retail sends: NotifyFlaggingReason (`intention`, `target`) first
    /// when the switch is to Combatant, then the own pawn's container, then the views'. Combatant again refreshes the
    /// timer and resends. `target` is the character the act was on; none for a GM switch, which is a Harm. `name` is
    /// for the log. A zone's hold survives a Combatant refresh (the tier is the same, the form on the wire stays the
    /// zone's) and goes with any other tier: Corrupted is never held, NonCombatant ends it. `reason` false sends no
    /// NotifyFlaggingReason (`flagging_interaction`).
    Outcome set(const std::string& client_key, const std::string& char_id, const std::string& name, PvpTier tier,
                const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& target = std::nullopt,
                TargetingIntention intention = TargetingIntention::Harm, bool reason = true);

    /// The shortest time between two refreshes of a Combatant's timer by hostile acts, in seconds of the sink's
    /// synchronized clock. This server's own, not cited: retail resends the container on each hostile act (Go Corrupt
    /// pkts 115, 185, 250, 276: SetTimeStamp 1.17, 1.00 and 0.37 s apart, docs/pvp-flag.md), which shows no period, and
    /// a damage-over-time or an area swing on several players would otherwise send the container every blow. One
    /// second is the capture's usual spacing.
    static constexpr double kHarmRefreshSeconds = 1.0;

    /// The character did something to another player: struck them (`Harm`, a hostile hit, damage or not) or helped them
    /// (`Support`, a healing or beneficial effect). It flags only when the hit one's current alignment says so: the
    /// tier of `target_char_id` (NonCombatant when unknown), its record's `FlaggingActions` holding the act's bit
    /// (`flagging_action::kAttack` for `Harm`, `kSupport` for `Support`). So striking a NonCombatant or a Combatant flags, striking a Corrupted does not; helping
    /// a Combatant or a Corrupted flags, helping a NonCombatant does not.
    /// When it flags, NonCombatant turns Combatant with NotifyFlaggingReason (`intention`, `target`, the character
    /// that was hit) first and the container with the timer after, as `set` does. A Combatant's timer is refreshed
    /// and the container resent, at most once every `kHarmRefreshSeconds` per character, and NotifyFlaggingReason is
    /// not repeated: retail's per-act 361 is not known. A Corrupted actor changes nothing and is sent nothing.
    /// `target` is none when the actor's client holds no body for the one hit (the parameter is then left null).
    /// `name` is for the log.
    Outcome acted(const std::string& client_key, const std::string& char_id, const std::string& name,
                  const std::string& target_char_id,
                  const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& target,
                  TargetingIntention intention);

    /// The character took something from another player's ash pile (docs/player-death-ashes.md R2, the owner's rule: anyone
    /// may loot a pile, "but if they take from a pile thats not theirs they flag for pvp"). It flags whatever the pile
    /// owner's tier or presence is, which is why it is not `acted`: striking a Corrupted flags no one, and `acted` needs
    /// the other side to have a session. NonCombatant turns Combatant with NotifyFlaggingReason (Harm, `owner_body`) first
    /// and the container with the timer after, as `set` does; a Combatant's timer is refreshed and the container resent,
    /// at most once every `kHarmRefreshSeconds`, with no second 361; a Corrupted taker changes nothing and is sent
    /// nothing. Taking from one's own pile (`char_id` is `owner_char_id`) flags no one. `owner_body` is the pile owner's
    /// body as the taker's client holds it, none when it holds none (the owner offline, or out of sight): the parameter is
    /// then left null. For every class: nothing here reads one.
    /// The caller reports a take that happened: once an item has moved out of the pile. A take the pile refused (the pile
    /// gone, the bag full, nothing moved) is not reported, so it flags no one. `name` is for the log.
    Outcome took_from_pile(const std::string& client_key, const std::string& char_id, const std::string& name,
                           const std::string& owner_char_id,
                           const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& owner_body);

    /// The character finished an interaction whose input is a flagging action (FInteractionPoint.bIsFlaggingAction 1:
    /// a dropped crate's break-open, ICD_CargoActor input 1, design generator). It flags as an
    /// act does (`flag_for_act`: Corrupted stays, a Combatant is refreshed at most once every `kHarmRefreshSeconds`,
    /// anyone else turns Combatant) but sends NO NotifyFlaggingReason: retail's break-open sends the Alignments
    /// container with the Combatant timer alone, at the channel's end (Lance "Player OPEN Crate crowbar" pkt837, CoA
    /// "aoc inventory CROWBAR item Commodity CRATE" pkt855; no 361 in either capture). `name` is for the log.
    Outcome flagging_interaction(const std::string& client_key, const std::string& char_id, const std::string& name);

    /// Takes Combatant off once the alignment record's `RemovalTimer` has run out since the tier was last set or
    /// refreshed (`State::set_at`): NonCombatant, with the own pawn's container and the views', and no 361. A tier
    /// whose record has no timer (0, or none) never wears off: Corrupted. A clock that went back restarts the timer
    /// from now instead of holding the flag for the difference. Cheap when the character is not flagged; asked from
    /// the connection's upkeep. A character held by a zone is skipped: no timer runs while held (`zone_leave` starts it).
    Outcome expire(const std::string& client_key, const std::string& char_id, const std::string& name);

    /// The character died: Combatant turns NonCombatant (docs/abilities.md, the guard capture, pkt 328), sent as
    /// `expire` sends it. Any other tier stays: a Corrupted one loses its Corruption on its own terms, `corruption_lost`.
    /// A character held by a zone is Combatant, so a death ends the hold too; the zone grants it again when it asks
    /// again (a new guid), which is the zone pass's to decide. D21: a run's hold outlasts the death (INFERRED: the run
    /// gives Combatant again only on a join, and a dead participant stays in it): the zone's guid goes, Combatant stays.
    Outcome died(const std::string& client_key, const std::string& char_id, const std::string& name);

    /// A respawn record's bUnflagCombatants (world/respawn_protection.h, `should_unflag`): the character stood up at a
    /// respawn that clears a combatant, so the PvP flag's own Combatant (the timed one) is NonCombatant, sent as `expire`
    /// sends it. A Combatant a zone or a world-event run HOLDS is not that flag and is left as it is, with every hold and
    /// nothing sent: the hold is the zone's or the run's to end (`zone_leave`, `run_leave`), and `died` already took the
    /// zone's with the death. This server's rule, INFERRED: no source says what retail does with a held participant who
    /// respawns. The tier the caller reads afterwards (`state`) says whether the character is still Combatant, which is
    /// what the respawn buff's requirement asks. Any other tier: nothing.
    Outcome respawn_unflag(const std::string& client_key, const std::string& char_id, const std::string& name);

    /// A lawless zone gives the character Combatant (docs/lawless-zones.md): the character is held. `instance` is the
    /// guid of the entry, a fresh one for every grant, drawn by the caller; the all-zero guid is refused (it is the PvP
    /// flag's own form). The tier becomes Combatant and the own pawn's container and the views are sent, in the form
    /// `apply` writes for a held character. NO NotifyFlaggingReason (361): INFERRED, from the signature (an intention
    /// and a target character, which a zone grant has none of) and from no capture of a grant; the lane's only 361s
    /// are the PvP flag's swap. Already held: nothing changes (the guid it has stays, nothing is sent). A Corrupted
    /// character is never held: refused, nothing changes. A PvP-flagged Combatant becomes held, its timer stops.
    Outcome zone_enter(const std::string& client_key, const std::string& char_id, const std::string& name,
                       const InstanceGuid& instance);

    /// The character leaves the zone it was held by: Combatant stays, in the PvP flag's form -- the slot, the all-zero
    /// guid, one timer from now -- so it wears off after the alignment record's `RemovalTimer` (60 s) through `expire`.
    /// INFERRED: no capture crosses a border (docs/lawless-zones.md, question 1), and the 60 s are the flag's, not a
    /// zone's. Own pawn and views are sent, no 361. Not held: nothing. D21: while a run still holds the character, the
    /// zone's guid goes from the list and Combatant stays held, with no timer.
    Outcome zone_leave(const std::string& client_key, const std::string& char_id, const std::string& name);

    /// Clears a lawless-zone hold when the character disconnects, sending nothing (#1948). On relog inside a lawless
    /// zone, the client starts NonCombatant during bootstrap and receives a fresh `zone_enter` once world bootstrap
    /// completes so the HUD and nameplate PvP flag visibly activate. Timed PvP Combatant flags, Corrupted state, and
    /// active world-event run holds are untouched. Returns true if a zone hold was cleared.
    bool clear_zone_on_disconnect(const std::string& char_id);

    /// D21 (M4c): a world-event run gives the character Combatant (its SetAlignment): held as a zone holds, by the run's
    /// own guid (`run`, never all zero). The tier becomes Combatant, the own pawn and the views are sent, no 361
    /// (INFERRED, as a zone's grant). The same run again: nothing. A Corrupted character is never held: refused. A
    /// zone's hold and other runs' stay.
    Outcome run_enter(const std::string& client_key, const std::string& char_id, const std::string& name,
                      const InstanceGuid& run);
    /// The run lets the character go (they left it, it cleaned up, it ended): its guid goes. With no hold left, Combatant
    /// stays in the PvP flag's form with a timer from now, as `zone_leave` (INFERRED); else it stays held. Own pawn and
    /// views are sent. Not held by that run: nothing.
    Outcome run_leave(const std::string& client_key, const std::string& char_id, const std::string& name,
                      const InstanceGuid& run);

    /// What the character holds of Corruption and Blight (docs/pvp-corruption.md); both 0 for one who holds none.
    struct Held {
        float corruption = 0;
        float blight = 0;
    };
    Held held(const std::string& char_id) const;

    /// The login: the character's stored Corruption and Blight, as the character record holds them. Above 0 the tier is
    /// Corrupted, whatever it was; nothing is sent (the login's alignments carry it). A character stored at 0 keeps the
    /// tier it has (a GM's `!pvp corrupted` is not Corruption's to take back).
    void restore(const std::string& char_id, float corruption, float blight);

    /// The character killed another player. Only the kill of a NonCombatant (`victim_tier`, read BEFORE the victim's
    /// death changes it) gives Corruption: the Combatant and the Corrupted may be killed for nothing. The killer takes
    /// `corruption_rules::added_on_kill` Corruption, with their Blight as it stood before this kill, and
    /// `blight_on_kill` Blight; both are stored first (a store that fails changes nothing and sends nothing); then
    /// NotifyCorruptionDeltaForKill (the delta, `victim`: the body as the killer's client holds it) and the switch to
    /// Corrupted, in retail's order (Go Corrupt pkt 275, the switch at pkt 279).
    /// `event_opponents` (`GameServer::kill_is_sanctioned`): the killer and the victim are the two sides of one event (an
    /// Attacker and a Defender of the same instance, `corruption_rules::event_opponents`), of a node war or of an active
    /// duel. Such a kill charges nothing: no Corruption, no Blight, no store, no 359
    /// and no change of tier. Nothing else of `killed` moves with it; the flag the killer's blows already earned them
    /// (`acted`) is not this function's to take back.
    Outcome killed(const std::string& client_key, const std::string& char_id, const std::string& name,
                   PvpTier victim_tier, uint32_t killer_level, uint32_t victim_level,
                   const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& victim, bool event_opponents);

    /// The character killed another player's mount (#1306). The owned creature's branch of the same formulas: only the
    /// mount of a NonCombatant owner (`owner_tier`, read when the mount dies) gives Corruption, a flat
    /// `corruption_rules::kOwnedCreatureKillCorruption` with no Blight and no level term; a Combatant's or a Corrupted
    /// owner's mount gives nothing, as the owner would. Stored first, then NotifyCorruptionDeltaForKill (`mount`: the
    /// mount as the killer's client holds it, CorruptionAddedOnKill's GetTarget()) and the switch to Corrupted, as
    /// `killed`. `event_opponents` spares the kill as it spares `killed`'s.
    Outcome killed_mount(const std::string& client_key, const std::string& char_id, const std::string& name,
                         PvpTier owner_tier, const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& mount,
                         bool event_opponents);

    /// The character died holding Corruption: `corruption_rules::reduction_on_death` comes off, stored first (a store
    /// that fails changes nothing: `refused` is set and the caller asks again), then NotifyCorruptionLostForDying (the
    /// amount) and, when nothing is left, NonCombatant (retail: pkt 319, the switch at pkt 321). Corruption left above 0
    /// stays Corrupted. A character who holds none and is not Corrupted is left alone. Once per death: the caller
    /// marks the death settled when `refused` is empty.
    Outcome corruption_lost(const std::string& client_key, const std::string& char_id, const std::string& name);

    /// The GM's `!corruption`: sets the Corruption (Blight stays), stored first, with the tier that follows: Corrupted
    /// above 0, NonCombatant at 0 when it was Corrupted. Nothing goes to the controller (no kill, no death).
    Outcome set_corruption(const std::string& client_key, const std::string& char_id, const std::string& name,
                           float corruption);

    /// CorruptionReductionOnKillNPC: subtracts `amount` from held Corruption when the killer holds Corruption
    /// (Blight stays). Clears Corrupted -> NonCombatant when Corruption reaches 0.
    Outcome reduced_by_npc_kill(const std::string& client_key, const std::string& char_id, const std::string& name,
                                float amount);

    /// Clean-play Blight decay from an XP-eligible NPC kill (config/balance.json "corruption"): runs only when
    /// `corruption == 0`, `blight > 0`, and the clean grace period since the last Corruption gain has elapsed.
    Outcome decay_blight_by_npc_kill(const std::string& client_key, const std::string& char_id,
                                     const std::string& name, float corruption_reduction_amount);

    /// Clean-play passive online Blight decay: accumulates clean online time while `corruption == 0` and
    /// persists once at least 0.05 Blight (or the full remainder) has decayed.
    Outcome tick_online_blight_decay(const std::string& client_key, const std::string& char_id,
                                     const std::string& name, double elapsed_seconds);

private:
    /// The flag a hostile act gives once it is decided to flag: Corrupted stays, a Combatant is refreshed at most once
    /// every `kHarmRefreshSeconds`, anyone else turns Combatant (`set`). Shared by `acted` and `took_from_pile`.
    Outcome flag_for_act(const std::string& client_key, const std::string& char_id, const std::string& name,
                         const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& target,
                         TargetingIntention intention, bool reason = true);
    uint64_t record(PvpTier tier) { return sink_.alignment_named(tier_name(tier)); }
    /// A kill's charge, once `killed` or `killed_mount` decided it is due: `added` Corruption and `blight_added` Blight on
    /// top of what the character holds, stored first, then 359 with `added` and `target`, then Corrupted. `refused` says
    /// why nothing happened (no Corrupted record, a failed store).
    Outcome charge_kill(const std::string& client_key, const std::string& char_id, const std::string& name, float added,
                        float blight_added, const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& target);
    /// Stores through the sink and, once stored, keeps it here; false (and logged) when the sink could not.
    bool store(const std::string& char_id, const std::string& name, float corruption, float blight);
    bool clean_grace_elapsed(const std::string& char_id, double now_seconds) const;

    IPvpFlagSink& sink_;
    std::map<std::string, State, std::less<>> states_;   // by char_id; NonCombatant has no entry
    std::map<std::string, Held, std::less<>> held_;      // by char_id; a character holding none has no entry
    std::map<std::string, double, std::less<>> last_corruption_gain_at_;
    std::map<std::string, double, std::less<>> pending_blight_decay_;
};

}  // namespace aoc::pvp
