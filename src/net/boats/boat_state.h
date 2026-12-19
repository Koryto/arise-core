#pragma once
// What one connection knows about its player's boats (docs/boats.md 4.2):
// the boat out in the world, at most one -- a Corsair (or the Caravel) or a
// Rowboat, retail's AlreadyActiveVehicleLaunch -- and the session's harbour
// state. ClientState carries both (`active_boat`, `boats`), and a fresh
// connection forgets them: the boat's actors were that connection's, as a
// mount is. The ships themselves are rows (world/boats/stabled_vehicles.h,
// migration 57); this is only what is out, and where.
#include "net/boats/ship_view.h"
#include "net/character/character_position.h"
#include "protocol/emit/intrepid_netguid.h"
#include "world/boats/ship_combat_policy.h"
#include "world/boats/stabled_vehicles.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// One actor a boat flow has open on a boat channel.
struct BoatActor {
    protocol::emit::FIntrepidNetworkGUID actor{};
    uint32_t channel = 0;
    std::string class_path;
    // A fish tank's or the radar's own CharacterGuid, and its own Combatant's guid while a lawless zone holds its ship (all
    // zero: none): what its AlignmentComponent is written again with (net/boats/ship_open.h, part_alignment_block).
    std::array<uint32_t, 4> character_guid{};
    std::array<uint32_t, 4> zone_combatant{};
};

enum class BoatKind : uint8_t { Ship, Rowboat };

/// Where the boat is in its life on this connection.
enum class BoatPhase : uint8_t {
    Deploying,   // the deployable stands; the boat rises at `spawn_at`
    Afloat,      // the boat is open; it may be ridden, anchored, docked
    Leaving      // docked or despawned: its actors close at `close_at`
};

/// A fish tank on the Corsair: the slot its part is in, the actor, and what
/// it may hold.
struct BoatTank {
    uint8_t slot = 0;                      // 62 Auxiliary_1, 63 Auxiliary_2
    BoatActor actor;
    uint32_t max_fish = 2;
    uint32_t sizes_mask = 6;               // EFishSize bits: Small 2 | Medium 4
};

/// A manned weapon attachment on a ship: the Corsair's radar station (slot 57,
/// BP_RadarStation) or a Caravel potion launcher (slots 62..65,
/// BP_PotionLauncherBase; docs/boats.md 4.16).
struct BoatWeapon {
    uint8_t slot = 0;                      // 57 Radar (Corsair), 62..65 Auxiliary_1..4 (Caravel)
    aoc::world::boats::BoatAttachment::Kind kind = aoc::world::boats::BoatAttachment::Kind::Radar;
    BoatActor actor;
    // The connection manning this weapon, the owner's or a party member's (empty: nobody).
    // That connection's own side of it is its `ClientState::manning`.
    std::string gunner_key;
};

/// The boat this player has out.
struct ActiveBoat {
    BoatKind kind = BoatKind::Ship;
    BoatPhase phase = BoatPhase::Deploying;
    std::string name;                      // "Chadnar's Corsair", "Rowboat"
    std::string owner_name;                // raw owner character name ("Chadnar"), carried on parked ships too
    std::string vehicle_guid;              // the ship's row FGuid, or the Rowboat item's instance id
    uint64_t record = 0;                   // the vessel template, or the Rowboat item
    uint64_t home_node = 0;                // the harbour it was launched from (ships)
    std::array<uint32_t, 4> character_guid{};   // the boat's own BaseCharacterInfo CharacterGuid
    std::array<uint32_t, 4> owner{};            // the owner's character FGuid
    // The ship's own Combatant's guid while it stands in a lawless zone that assigns Combatant (GameServer::settle_ship_zones;
    // docs/boats.md 4.3 "Alignments"); all zero: none.
    std::array<uint32_t, 4> zone_combatant{};
    uint64_t block_base = 0;               // the launch's NetGUID block (ship_layout.h, LaunchLayout)
    std::optional<BoatActor> deployable;   // BP_Deployable_Caravel / BP_RowBoat_Deployable while it stands
    std::optional<BoatActor> ship;         // BP_CorsairBase / BP_RowBoatBase once it has risen
    std::vector<BoatTank> tanks;
    std::vector<BoatWeapon> weapons;
    std::optional<std::chrono::steady_clock::time_point> spawn_at;   // the deployable's 10 s, or the Rowboat's 0.47 s
    std::optional<std::chrono::steady_clock::time_point> close_at;   // docked or despawned: when the actors go
    std::optional<std::chrono::steady_clock::time_point> maps_at;    // the input state maps after the open
    aoc::net::CharacterPosition spawn_where{0, 0, 0};
    double spawn_yaw = 0;
    aoc::net::CharacterPosition where{0, 0, 0};   // from the moves on its channel
    double facing = 0;
    // The same moves as a stream (velocity, clock, input), and the relay that tells the players who see the ship
    // (ship_views.inl `tick_ship_relays`, docs/boats.md 4.12 "Movement").
    aoc::players::MoveStream moves;
    ShipRelayState relay;
    // The helm. `ridden`: somebody sits at it -- the owner at their own boat's helm, which is all it meant before a Rowboat
    // could be deployed with Public ride, or a guest at a Public Rowboat's (t_4e00a757). Who it is, is asked through the
    // methods below, never from `ridden` alone: a rule about the owner's own seat (the owner's pet on the deck, their
    // move acks, the wagon they cannot ride beside it) must not fire for a guest's. They are written by seat_owner,
    // seat_guest and clear_helm only. The owner's own connection and character are the boat's (`helmsman_key`,
    // `helmsman_char` take them from the caller); only a guest's are kept here.
    bool ridden = false;
    bool guest_helm = false;                       // the helmsman is not the owner
    std::string guest_key;                         // the guest's connection (while guest_helm)
    std::string guest_char;                        // the guest's character (while guest_helm)
    // The guest's body as the OWNER's connection was last shown it seated at the helm (0: not shown): the owner's client
    // holds that body as the remote player it is (RemotePlayers), not as the pawn the guest's own connection plays
    // (docs/boats.md 4.14, GameServer::sync_own_boat_helm).
    uint64_t guest_body_shown = 0;
    // What other players are shown (ShipView, INFERRED, docs/boats.md section
    // 10): the ship's open as its owner got it, and the seat its helmsman
    // takes (board_boat's socket and zone).
    std::shared_ptr<const ShipObserverOpen> observer_open;
    std::string rider_socket = "MountSocket";
    uint16_t ride_zone = 0;
    bool anchored = false;
    bool docked = false;
    bool public_ride = false;              // the Rowboat's ride input is Public (config/boats.json rowboat_public)
    // The boat AbilityComponent's cooldown array (field 3): its last key and
    // the last item id, and the cooldowns waiting to end.
    uint32_t cooldown_key = 0;
    uint32_t cooldown_item = 0;
    std::vector<std::pair<std::chrono::steady_clock::time_point, uint32_t>> cooldowns_ending;
    // The StatsComponent's arrays: StatRepInt32EveryoneProxy (field 6, the
    // open's key), StatRepInt32Owner (field 3) and CurrentEffects (field 11).
    uint32_t everyone_stat_key = 0;
    uint32_t owner_stat_key = 0;
    uint32_t effects_key = 0;
    uint32_t effect_item = 0;
    uint32_t anchored_item = 0;
    int64_t next_effect_id = 0;
    uint64_t answered_moves = 0;
    /// A Rowboat's next look for its item (rowboat_item.h); epoch = at once.
    std::chrono::steady_clock::time_point item_check_at{};
    std::string deed_instance_id;          // a ship's deed, until the deploy takes it
    // The hull (docs/boats.md 4.15, GameServer::stand_ship_hull): a ship stands in the combat world as a body of its own, at
    // `hull_health` of `hull_max` (the open's Health and MaxHealth rows; 0: no hull yet). Kept through a recovery and a parking,
    // as the ship's wounds are; `hull_sent` is the Health the owner's client was last told on its StatRepInt32EveryoneProxy chain
    // (`everyone_stat_key`). `last_striker`: the connection whose blow came last, whom a sinking charges.
    float hull_health = 0, hull_max = 0, hull_sent = 0;
    bool hull_body = false;
    std::string last_striker;
    // The ship's own combat lock (world/boats/ship_combat_policy.h): stamped on hull hits and PvP launcher hits, replicated
    // to CombatInfo::bInCombat so retail's ABaseNavalVehicle::bMayDockInCombat stays in sync with server-side recall gates.
    aoc::world::boats::ShipCombatState combat;

    /// Its owner sits at the helm of their own boat: what `ridden` alone meant before guests.
    bool owner_at_helm() const { return ridden && !guest_helm; }
    /// A guest sits at the helm of a Rowboat deployed with Public ride.
    bool guest_at_helm() const { return ridden && guest_helm; }
    /// A player who is not its owner may take this boat's helm: a Rowboat deployed with Public ride (docs/boats.md 4.14).
    /// Asked by `sync_ship_views` for the helm's state maps a viewer is sent (`ship_viewer_maps`).
    bool helm_open_to_guests() const { return kind == BoatKind::Rowboat && public_ride; }
    /// The connection at the helm: the guest's, or `owner_key` (this boat's owner, whose connection holds the boat) when
    /// nobody sits there or the owner does.
    std::string helmsman_key(const std::string& owner_key) const { return guest_helm ? guest_key : owner_key; }
    /// Whether `key` is the connection at the helm.
    bool helmsman_is(const std::string& owner_key, const std::string& key) const {
        return ridden && key == helmsman_key(owner_key);
    }
    /// The character the others are shown at the helm: its helmsman's, or `owner_char` when nobody sits there.
    std::string helmsman_char(const std::string& owner_char) const {
        return guest_at_helm() && !guest_char.empty() ? guest_char : owner_char;
    }
    /// The owner takes the helm of their own boat.
    void seat_owner() {
        ridden = true;
        guest_helm = false;
    }
    /// A guest takes the helm of this boat (a Rowboat deployed with Public ride).
    void seat_guest(const std::string& key, const std::string& character) {
        ridden = true;
        guest_helm = true;
        guest_key = key;
        guest_char = character;
    }
    /// Nobody sits at the helm. `guest_body_shown` is the owner's connection's to take back (it knows the body), not this.
    void clear_helm() {
        ridden = false;
        guest_helm = false;
        guest_key.clear();
        guest_char.clear();
    }

    /// The boat as a recovery needs it: who and what it is stays, every actor is gone, and every counter that belongs to
    /// an actor's replicated arrays starts again. The ship that rises next is a NEW actor whose cooldown, stat and effect
    /// arrays begin at key 0: a kept key makes its first delta name a base it never had, and a kept `owner_stat_key`
    /// skips the owner's sheet that actor was never sent.
    void forget_actors() {
        deployable.reset();
        ship.reset();
        observer_open.reset();
        tanks.clear();
        weapons.clear();
        anchored = docked = false;
        clear_helm();
        guest_body_shown = 0;
        cooldown_key = cooldown_item = 0;
        cooldowns_ending.clear();
        owner_stat_key = effects_key = effect_item = anchored_item = 0;
        moves = {};
        relay = {};
        combat.combat_sent = false;
    }
};

/// One connection's seat at a ship weapon station (the Corsair's radar station
/// or a Caravel potion launcher; docs/boats.md 4.16, GameServer::man_ship_weapon):
/// possessed as the helm is. `channel` is the station's on THIS connection: the
/// boat's own ring channel for its owner, a population channel of the ship view
/// for a party member. The launcher's cooldown array on the station's
/// AbilityComponent is this seat's: a fresh seat starts it at key 0 (INFERRED;
/// the anchor's chain on the ship's, `ActiveBoat::cooldown_key`).
struct WeaponSeat {
    std::string owner_key;                 // the connection that holds the ship
    uint64_t weapon = 0;                   // the station's actor ObjectId
    uint32_t channel = 0;
    uint16_t zone = 2;
    double ready_at = 0;                   // synchronized seconds: the launcher's next shot
    uint32_t cooldown_key = 0;
    uint32_t cooldown_item = 0;
    std::vector<std::pair<std::chrono::steady_clock::time_point, uint32_t>> cooldowns_ending;
};

/// A potion launcher's shot in the air: where it lands and when (`GameServer::land_launcher_shot`).
struct LauncherShot {
    std::chrono::steady_clock::time_point due;
    std::array<double, 3> impact{};
    std::string owner_key;
};

/// The harbour state of one session.
struct BoatSession {
    uint32_t launches = 0;                 // NetGUID blocks taken ("boat:<character>:<n>")
    uint32_t next_channel = 0;             // the boat channel ring's position
    uint64_t window_node = 0;              // the harbour the window is open at (510 names it)
    /// What a 286 offered and the 735 or the Deploy_Vehicle cast is to place.
    struct PendingDeploy {
        uint64_t deployable = 0;
        bool rowboat = false;
        bool recovery = false;
        std::string ship_guid;             // a ship's row
        std::string item_instance;         // the deed or the Rowboat item
        uint64_t item_id = 0;
        std::chrono::steady_clock::time_point at{};
    };
    std::optional<PendingDeploy> pending_deploy;
    /// A Deploy_Vehicle or Desummon_Vehicle cast running: what it does when
    /// it ends.
    struct PendingCast {
        bool deploy = true;
        std::chrono::steady_clock::time_point ends{};
        aoc::net::CharacterPosition where{0, 0, 0};
        double yaw = 0;
    };
    std::optional<PendingCast> pending_cast;
    bool stabled_loaded = false;
    std::vector<aoc::world::boats::StabledVehicle> stabled;   // this character's ships
    std::string stabled_owner;             // whose they are
};

}  // namespace aoc::net
