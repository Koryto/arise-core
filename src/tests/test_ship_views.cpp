// Ship observer views (net/boats/ship_view.h): the receipt's rules. INFERRED
// design (docs/boats.md section 4.12), modelled on the caravan and Cleric pet
// views.
#include "net/boats/ship_view.h"
#include "features/anticheat/data/vehicle_rules.h"
#include "net/boats/ship_layout.h"
#include "net/boats/parked_ships.h"
#include "tests/source_pins.h"

#undef NDEBUG
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    using aoc::net::ShipView;

    // Inline default subobjects must retain their physical origin and become valid observer component references.
    {
        using Move = aoc::wire::PackedCharacterMove;
        using Base = Move::BaseSubobject;
        using aoc::net::ShipLayout;
        const aoc::protocol::emit::FIntrepidNetworkGUID ship{0x5000, 60, 1234};
        for (const bool rowboat : {false, true}) {
            for (const auto component : {Base::CharacterMesh0, Base::CollisionCylinder, Base::WaterShapeComponent}) {
                Move move;
                move.based = move.base_inline = true;
                move.base_object = ship.ObjectId;
                move.base_server = ship.ServerId;
                move.base_randomizer = ship.Randomizer;
                move.base_subobject = component;
                move.location = {100, 200, 300};
                assert(aoc::net::normalize_ship_deck_base(ship, rowboat, move));
                const auto part = aoc::net::ship_part_of(ship, move.base_object, move.base_server, move.base_randomizer);
                assert(part && !move.base_inline && move.base_object != ship.ObjectId);
                assert(*part == (component == Base::CharacterMesh0 ? ShipLayout::kMesh : ShipLayout::kWaterShape));
                const auto where = aoc::net::deck_world_point_below({1000, 2000, 4000}, 90, move.location,
                    aoc::net::deck_base_below_root_cm(*part, rowboat));
                const double origin = component == Base::WaterShapeComponent ? 0.0 :
                    (rowboat ? (component == Base::CharacterMesh0 ? 63.75 : 7.5) : 502.10852);
                assert(std::abs(where[0] - 800) < 0.001 && std::abs(where[1] - 2100) < 0.001);
                assert(std::abs(where[2] - (4300 - origin)) < 0.001);
            }
        }
        Move bone;
        bone.based = bone.base_inline = bone.has_base_bone = bone.base_bone_root = true;
        bone.base_object = ship.ObjectId;
        bone.base_server = ship.ServerId;
        bone.base_randomizer = ship.Randomizer;
        bone.base_subobject = Base::CharacterMesh0;
        bone.location = {1, 2, 112.95};
        assert(aoc::net::normalize_ship_deck_base(ship, true, bone) && bone.base_bone_root &&
               bone.location[2] == 112.95 && bone.base_object == ship.ObjectId + ShipLayout::kMesh);
        bone.base_inline = true;
        bone.base_object = ship.ObjectId;
        bone.base_subobject = Base::CollisionCylinder;
        assert(!aoc::net::normalize_ship_deck_base(ship, true, bone));
        bone.has_base_bone = false;
        bone.base_subobject = Base::Unknown;
        assert(!aoc::net::normalize_ship_deck_base(ship, false, bone));
        bone.base_subobject = Base::CharacterMesh0;
        ++bone.base_randomizer;
        assert(!aoc::net::normalize_ship_deck_base(ship, false, bone));

        // #1333: BP_CorsairBase walkable StaticMeshComponents (SM_Hull, SM_Wheel, SM_Rudder) normalize both inline and
        // exported on ships, never on Rowboats or with a bone name, and SM_Hull shares CharacterMesh0's -502.10852 Z origin.
        for (const auto& [sub, expected_part] : {
                 std::pair{Base::SmHull, ShipLayout::kSmHull},
                 std::pair{Base::SmWheel, ShipLayout::kSmWheel},
                 std::pair{Base::SmRudder, ShipLayout::kSmRudder}}) {
            Move sm;
            sm.based = sm.base_inline = true;
            sm.base_object = ship.ObjectId;
            sm.base_server = ship.ServerId;
            sm.base_randomizer = ship.Randomizer;
            sm.base_subobject = sub;
            sm.location = {940.7, -153.6, 441.0};
            assert(!aoc::net::normalize_ship_deck_base(ship, true, sm));
            sm.has_base_bone = true;
            assert(!aoc::net::normalize_ship_deck_base(ship, false, sm));
            sm.has_base_bone = false;
            assert(aoc::net::normalize_ship_deck_base(ship, false, sm));
            assert(!sm.base_inline && sm.base_object == ship.ObjectId + expected_part);
            // Already-exported non-inline GUID also normalizes cleanly.
            assert(aoc::net::normalize_ship_deck_base(ship, false, sm));
            assert(!aoc::net::normalize_ship_deck_base(ship, true, sm));
        }
        const auto hull_pt = aoc::net::ship_deck_world_point({1000, 2000, 4000}, 90, {940.7, -153.6, 441.0}, ShipLayout::kSmHull, false);
        const auto mesh_pt = aoc::net::ship_deck_world_point({1000, 2000, 4000}, 90, {940.7, -153.6, 441.0}, ShipLayout::kMesh, false);
        assert(std::abs(hull_pt[0] - mesh_pt[0]) < 0.001 && std::abs(hull_pt[1] - mesh_pt[1]) < 0.001 &&
               std::abs(hull_pt[2] - mesh_pt[2]) < 0.001);
        const auto wheel_pt = aoc::net::ship_deck_world_point({0, 0, 0}, 0, {0, 0, 0}, ShipLayout::kSmWheel, false);
        assert(std::abs(wheel_pt[0] + 1145.2639) < 0.01 && std::abs(wheel_pt[1] - 0.0848) < 0.01 &&
               std::abs(wheel_pt[2] - (577.13214 - 502.10852)) < 0.01);
        const auto rudder_pt = aoc::net::ship_deck_world_point({0, 0, 0}, 0, {0, 0, 0}, ShipLayout::kSmRudder, false);
        assert(std::abs(rudder_pt[0] + 1212.448) < 0.01 && std::abs(rudder_pt[1]) < 0.01 &&
               std::abs(rudder_pt[2] - (140.88156 - 502.10852)) < 0.01);
    }

    // A receipt is known only once opened, for its own launch, while not retiring.
    {
        using aoc::net::ShipLayout;
        using Move = aoc::wire::PackedCharacterMove;
        const aoc::protocol::emit::FIntrepidNetworkGUID ship{0x5000, 60, 1234};
        for (const auto interactable : {ShipLayout::kRampInteract1, ShipLayout::kRampInteract2, ShipLayout::kLadderInteract1}) {
            const auto* climb = aoc::net::ship_climb_by_interactable(interactable);
            assert(climb && aoc::net::ship_climb_by_base(climb->spline_part) == climb);
            Move move;
            move.based = true;
            move.base_object = ship.ObjectId + climb->spline_part;
            move.base_server = ship.ServerId;
            move.base_randomizer = ship.Randomizer;
            move.location = {100, 0, 0};
            assert(aoc::net::normalize_ship_deck_base(ship, false, move));
            assert(move.base_object == ship.ObjectId + climb->spline_part && move.location[0] == 100 && !move.has_base_bone);
            assert(!aoc::net::normalize_ship_deck_base(ship, true, move));
            move.has_base_bone = true;
            assert(!aoc::net::normalize_ship_deck_base(ship, false, move));
            const auto point = aoc::net::ship_deck_world_point({1000, 2000, 4000}, 90, {0, 0, 0}, climb->spline_part, false);
            assert(std::abs(point[0] - (1000 - climb->spline_origin[1])) < 0.001);
            assert(std::abs(point[1] - (2000 + climb->spline_origin[0])) < 0.001);
            assert(std::abs(point[2] - (4000 + climb->spline_origin[2] - 502.10852)) < 0.001);
        }
        const auto up = aoc::net::ship_deck_world_point({0, 0, 0}, 0, {100, 0, 0}, ShipLayout::kLadderSpline1, false);
        const auto back = aoc::net::ship_deck_world_point({0, 0, 0}, 0, {0, 0, 100}, ShipLayout::kLadderSpline1, false);
        assert(std::abs(up[0] - 465) < 0.001 && std::abs(up[1] + 390) < 0.001 && std::abs(up[2] + 537.10852) < 0.001);
        assert(std::abs(back[0] - 465) < 0.001 && std::abs(back[1] + 490) < 0.001 && std::abs(back[2] + 637.10852) < 0.001);
        assert(!aoc::net::ship_climb_by_interactable(ShipLayout::kInteractable) && !aoc::net::ship_climb_by_base(ShipLayout::kMesh));
        // Caravel side ladders (BP_CaravelBase: ClimbSpline1/2, LadderInteractable1/2) use Caravel's CollisionCylinder
        // offset (X +99.59579, Z -196.078) and reject Corsair-only SM_Hull/SM_Wheel/SM_Rudder bases.
        for (const auto interactable : {ShipLayout::kCaravelLadderInteract1, ShipLayout::kCaravelLadderInteract2}) {
            const auto* climb = aoc::net::ship_climb_by_interactable(interactable);
            assert(climb && aoc::net::ship_climb_by_base(climb->spline_part) == climb);
            Move move;
            move.based = true;
            move.base_object = ship.ObjectId + climb->spline_part;
            move.base_server = ship.ServerId;
            move.base_randomizer = ship.Randomizer;
            move.location = {100, 0, 0};
            assert(aoc::net::normalize_ship_deck_base(ship, false, move, true));
            assert(!aoc::net::normalize_ship_deck_base(ship, true, move, false));
            const auto pt = aoc::net::ship_deck_world_point({0, 0, 0}, 0, {0, 0, 0}, climb->spline_part, false, true);
            assert(std::abs(pt[0] - (climb->spline_origin[0] + aoc::net::kCaravelMeshForwardCm)) < 0.001);
            assert(std::abs(pt[1] - climb->spline_origin[1]) < 0.001);
            assert(std::abs(pt[2] - (climb->spline_origin[2] - aoc::net::kCaravelMeshBelowRootCm)) < 0.001);
        }
        const auto caravel_mesh = aoc::net::ship_deck_world_point({1000, 2000, 4000}, 0, {10, 20, 300}, ShipLayout::kMesh, false, true);
        assert(std::abs(caravel_mesh[0] - (1000 + 10 + aoc::net::kCaravelMeshForwardCm)) < 0.001);
        assert(std::abs(caravel_mesh[2] - (4000 + 300 - aoc::net::kCaravelMeshBelowRootCm)) < 0.001);
        assert(aoc::net::ship_caravel_climb_maps().size() == 2);
    }

    ShipView view;
    view.actor = {4100, 60, 1234};
    view.launch = 0x5000;
    assert(!view.known(0x5000));
    view.opened = true;
    assert(view.known(0x5000));
    assert(!view.known(0x6000));   // a new launch is a new view
    view.retiring = true;
    assert(!view.known(0x5000));
    view.retiring = false;
    view.actor = {};
    assert(!view.known(0x5000));

    // Range: inclusive, 3-D, a negative radius is none.
    assert(aoc::net::ship_in_view({0, 0, 0}, {300, 400, 0}, 500));
    assert(!aoc::net::ship_in_view({0, 0, 0}, {300, 400, 1}, 500));
    assert(aoc::net::ship_in_view({10, 10, 10}, {10, 10, 10}, -1));
    assert(!aoc::net::ship_in_view({0, 0, 0}, {1, 0, 0}, -1));

    // Kept further than it opens (branch Ship-View-Fix-Kenways): as far as RemotePlayers keeps the owner's body
    // (x1.25). Before, a viewer between the two radii was shown the ship go and its helmsman stay on the water.
    assert(aoc::net::ship_view_radius(10000, false) == 10000);
    assert(aoc::net::ship_view_radius(10000, true) == 12500);
    assert(aoc::net::ship_view_radius(10000, true, false) == 10000);   // AOC_SHIP_VIEW_KEEP_RADIUS_OFF
    assert(aoc::net::ship_view_radius(-5, true) == 0);
    assert(!aoc::net::ship_in_view({0, 0, 0}, {11000, 0, 0}, aoc::net::ship_view_radius(10000, false)));   // not opened
    assert(aoc::net::ship_in_view({0, 0, 0}, {11000, 0, 0}, aoc::net::ship_view_radius(10000, true)));     // kept
    assert(aoc::net::ship_in_view({0, 0, 0}, {12500, 0, 0}, aoc::net::ship_view_radius(10000, true)));     // inclusive
    assert(!aoc::net::ship_in_view({0, 0, 0}, {12501, 0, 0}, aoc::net::ship_view_radius(10000, true)));    // gone
    assert(!aoc::net::ship_in_view({0, 0, 0}, {11000, 0, 0}, aoc::net::ship_view_radius(10000, true, false)));

    // Movement: first sight always, then only a real move or turn.
    std::optional<std::array<double, 4>> sent;
    assert(aoc::net::ship_movement_owed(sent, {0, 0, 0}, 0));
    sent = std::array<double, 4>{100, 100, 0, 90};
    assert(!aoc::net::ship_movement_owed(sent, {101, 101, 0}, 90.5));
    assert(aoc::net::ship_movement_owed(sent, {106, 100, 0}, 90));
    assert(aoc::net::ship_movement_owed(sent, {100, 100, 0}, 92));
    sent = std::array<double, 4>{0, 0, 0, 359.6};
    assert(!aoc::net::ship_movement_owed(sent, {0, 0, 0}, 0.2));    // wraps through 0
    assert(aoc::net::ship_movement_owed(sent, {0, 0, 0}, 1.0));

    // The helm's step (docs/boats.md 4.14; MR 20, second review). A connection that does not sit at the helm itself is told
    // once per change of helmsman, and "nobody" is told too: its step is `rider_now`, with the ship's RiderPtr told.
    {
        using aoc::net::ship_rider_step;
        std::optional<uint64_t> told;
        auto step = ship_rider_step(told, 0, false);
        assert(step && step->rider == 0 && !step->keep_ship_rider);   // nothing yet: "nobody" is told once
        told = 0;
        assert(!ship_rider_step(told, 0, false));
        step = ship_rider_step(told, 77, false);
        assert(step && step->rider == 77 && !step->keep_ship_rider);
        told = 77;
        assert(!ship_rider_step(told, 77, false));
        step = ship_rider_step(told, 0, false);
        assert(step && step->rider == 0 && !step->keep_ship_rider);   // taken off: the ship's RiderPtr cleared with it
        step = ship_rider_step(told, 88, false);
        assert(step && step->rider == 88 && !step->keep_ship_rider);
        // One that sits at the helm itself (the guest sailing the boat; the owner at their own helm): its ship's RiderPtr is
        // its own pawn, so a step never clears it and never shows a body beside it -- 8 (the viewer at the helm was skipped
        // whole, so a rider its view showed before it sat stayed seated) and 9 (the retry of a failed unseat cleared the
        // owner's own RiderPtr).
        told.reset();
        assert(!ship_rider_step(told, 0, true));    // nothing shown, nothing to take off: no empty RiderPtr over its own
        assert(!ship_rider_step(told, 99, true));   // and nobody is shown seated beside it
        told = 0;
        assert(!ship_rider_step(told, 0, true));
        told = 77;
        step = ship_rider_step(told, 0, true);      // a body it was shown seated before it sat is taken off ...
        assert(step && step->rider == 0 && step->keep_ship_rider);   // ... as a body only
        step = ship_rider_step(told, 88, true);
        assert(step && step->rider == 0 && step->keep_ship_rider);
    }

    // The interactables a viewer is sent a state-map entry of its own for (`ship_viewer_maps`; docs/boats.md 4.14, 11).
    // Found in the client, 2026-11-25 and 11-27: a guest beside a Public Rowboat was offered no helm. A viewer was sent
    // the Corsair's ramps and ladder only, and the helm's one entry was under its owner's CharacterGuid.
    {
        using aoc::net::ShipLayout;
        using aoc::net::ShipViewerMap;
        using aoc::net::ship_viewer_maps;
        using Maps = std::vector<ShipViewerMap>;
        // The helm with the owner's own values (GameServer::send_boat_maps; test_rowboat_public_ride pins that line, 11):
        // the rider zone 2, not visible, usable.
        const ShipViewerMap helm{ShipLayout::kInteractable, 2, false, true};
        const Maps climb{{ShipLayout::kRampInteract1, 0, true, true},
                         {ShipLayout::kRampInteract2, 0, true, true},
                         {ShipLayout::kLadderInteract1, 0, true, true}};
        assert(ship_viewer_maps(true, false) == Maps{helm});   // a Public Rowboat: its helm
        assert(ship_viewer_maps(false, false).empty());        // an Individual Rowboat, a boat whose owner logged off
        assert(ship_viewer_maps(false, true) == climb);        // the Corsair as before: a ship's helm is its owner's
        Maps both{helm};
        both.insert(both.end(), climb.begin(), climb.end());
        assert(ship_viewer_maps(true, true) == both);          // the helm first, as the owner's own maps go
    }

    // The Corsair's fish tanks and radar (branch Ship-View-Fix-Kenways): before
    // the fix a viewer was shown the hull alone -- open_boat_attachments opened
    // them for the owner only, and nothing kept them for anyone else.
    {
        const auto part = [](uint64_t object) {
            aoc::net::ShipObserverPart made;
            made.actor = {object, 60, 1};
            return made;
        };
        aoc::net::ShipObserverOpen open;
        open.attachments.push_back(part(0x5000 + 128));   // tank 1 (LaunchLayout +128)
        open.attachments.push_back(part(0x5000 + 160));   // tank 2 (+160)
        open.attachments.push_back(part(0x5000 + 192));   // the radar (+192)
        ShipView ship;
        ship.actor = {0x5000 + 64, 60, 4};
        ship.launch = 0x5000;
        // Nothing before the ship itself is open and its parts went: they hang on its mesh.
        assert(aoc::net::ship_parts_owed(ship, open, 0x5000).empty());
        ship.opened = true;
        assert(aoc::net::ship_parts_owed(ship, open, 0x5000).empty());
        ship.extras_sent = true;
        auto owed = aoc::net::ship_parts_owed(ship, open, 0x5000);
        assert((owed == std::vector<size_t>{0, 1, 2}));
        // One begun is not begun again, opened or not; the rest stay owed, in order.
        aoc::net::ShipPartView first;
        first.actor = 0x5000 + 128;
        ship.parts.push_back(first);
        owed = aoc::net::ship_parts_owed(ship, open, 0x5000);
        assert((owed == std::vector<size_t>{1, 2}));
        aoc::net::ShipPartView radar;
        radar.actor = 0x5000 + 192;
        radar.opened = true;
        ship.parts.push_back(radar);
        owed = aoc::net::ship_parts_owed(ship, open, 0x5000);
        assert((owed == std::vector<size_t>{1}));
        // A view on its way out, or of an old launch, begins none.
        assert(aoc::net::ship_parts_owed(ship, open, 0x6000).empty());
        ship.retiring = true;
        assert(aoc::net::ship_parts_owed(ship, open, 0x5000).empty());
        ship.retiring = false;
        // A Rowboat has none; an attachment with no actor is never opened.
        aoc::net::ShipObserverOpen none;
        assert(aoc::net::ship_parts_owed(ship, none, 0x5000).empty());
        aoc::net::ShipObserverOpen blank;
        blank.attachments.push_back(part(0));
        assert(aoc::net::ship_parts_owed(ship, blank, 0x5000).empty());
    }

    // On the deck (docs/boats.md 4.12 "On the deck"): which part of which ship a based move names, and where in the world
    // that is for the server's own questions.
    {
        const auto near = [](double a, double b) { return std::abs(a - b) < 0.01; };
        const aoc::protocol::emit::FIntrepidNetworkGUID ship{0x1b81b50 - 16, 60, 0x9ce0086d};
        // The live Rowboat's base is the ship's mesh, +16 (ShipLayout::kMesh); the span holds the parts, nothing past it.
        assert(aoc::net::ship_part_of(ship, 0x1b81b50, 60, 0x9ce0086d) == aoc::net::ShipLayout::kMesh);
        assert(aoc::net::ship_part_of(ship, ship.ObjectId, 60, 0x9ce0086d) == uint64_t{0});
        assert(aoc::net::ship_part_of(ship, ship.ObjectId + aoc::net::ShipLayout::kSpan - 1, 60, 0x9ce0086d));
        assert(!aoc::net::ship_part_of(ship, ship.ObjectId + aoc::net::ShipLayout::kSpan, 60, 0x9ce0086d));
        assert(!aoc::net::ship_part_of(ship, ship.ObjectId - 2, 60, 0x9ce0086d));
        assert(!aoc::net::ship_part_of(ship, 0x1b81b50, 21, 0x9ce0086d));   // another server's
        assert(!aoc::net::ship_part_of(ship, 0x1b81b50, 60, 0x2e5d9969));   // another randomizer
        assert(!aoc::net::ship_part_of({}, 16, 0, 0));                      // no ship
        // Retail's Corsair deck sample, on the mesh 502.1 cm under the root, facing 0 and facing 90.
        const auto at0 = aoc::net::deck_world_point_below({0, 0, 0}, 0, {940.7, -153.6, 441.0}, 502.10852);
        assert(near(at0[0], 940.7) && near(at0[1], -153.6) && near(at0[2], 441.0 - 502.10852));
        const auto at90 = aoc::net::deck_world_point_below({1000, 2000, 30}, 90, {940.7, -153.6, 441.0}, 502.10852);
        assert(near(at90[0], 1000 + 153.6) && near(at90[1], 2000 + 940.7) && near(at90[2], 30 + 441.0 - 502.10852));
        // A part that is not the mesh (the root's own box) is not lowered.
        const auto root = aoc::net::deck_world_point_below({0, 0, 0}, 0, {940.7, -153.6, 441.0}, 0.0);
        assert(near(root[2], 441.0));
        // What hangs under the root: a ship's mesh, none of its other parts, and not the Rowboat's mesh (its class was not
        // exported).
        using aoc::net::deck_base_below_root_cm;
        using aoc::net::ShipLayout;
        assert(near(deck_base_below_root_cm(ShipLayout::kMesh, false), 502.10852));
        assert(!deck_base_below_root_cm(0, false) && !deck_base_below_root_cm(ShipLayout::kWaterShape, false));
        assert(near(deck_base_below_root_cm(ShipLayout::kMesh, true), 63.75));
        // A player standing on either boat's deck is where a cast finds the water under the boat: within
        // config/fishing.json's window, the surface at most 800 cm under the feet and 150 cm over them, the feet 98 cm
        // (kPlayerStandingHeightCm) under the capsule's middle.
        const auto in_window = [](double middle, double surface) {
            const double feet = middle - 98.0;
            return surface >= feet - 800.0 && surface <= feet + 150.0;
        };
        // The Rowboat at Joeva's lake as retail's open put it, 96 cm over the deploy at the lake's top, 10502.75
        // (test_boat_codecs), facing 15, and this server's live standing move on its mesh (test_packed_character_move):
        // Apply the Rowboat's 63.75 cm mesh origin; the naval offset would put the feet below the fishing window.
        const auto rowboat = aoc::net::deck_world_point_below({-1010963.2, 572591.37, 10502.75 + 96}, 15, {-0.77, 0, 112.95},
                                                        deck_base_below_root_cm(ShipLayout::kMesh, true));
        assert(near(rowboat[2], 10502.75 + 96 + 112.95 - 63.75) && in_window(rowboat[2], 10502.75));
        assert(!in_window(rowboat[2] - aoc::net::kShipMeshBelowRootCm, 10502.75));
        // The Corsair as retail's open put it, 193.51 cm over the sea's 3800 (test_boat_codecs), and retail's deck
        // sample on its mesh: 34 cm over the sea.
        const auto corsair = aoc::net::deck_world_point_below({-1978273.15, 24341.82, 3993.51}, 0, {940.7, -153.6, 441.0},
                                                        deck_base_below_root_cm(ShipLayout::kMesh, false));
        assert(in_window(corsair[2], 3800.0) && corsair[2] - 98.0 - 3800.0 < 50.0);
        // The deck's bounds (features/anticheat/data/vehicle_rules.h): both samples inside, a wild offset brought to the edge.
        using aoc::anticheat::clamp_deck_offset;
        using aoc::anticheat::deck_offset_in_bounds;
        assert(deck_offset_in_bounds({940.7, -153.6, 441.0}) && deck_offset_in_bounds({-0.77, 0, 112.95}));
        assert(deck_offset_in_bounds({2093.0, -3.0, 557.0}));   // Corsair bowsprit on CharacterMesh0 (+50)
        assert(deck_offset_in_bounds({2500, -800, -800}) && deck_offset_in_bounds({-2500, 800, 1600}));
        assert(!deck_offset_in_bounds({2501, 0, 0}) && !deck_offset_in_bounds({0, -801, 0}) &&
               !deck_offset_in_bounds({0, 0, -801}) && !deck_offset_in_bounds({0, 0, 1601}));
        const auto clamped = clamp_deck_offset({90000, -90000, 90000});
        assert(clamped[0] == 2500 && clamped[1] == -800 && clamped[2] == 1600 && deck_offset_in_bounds(clamped));
    }

    // The relay (docs/boats.md 4.12 "Movement"): one update per 67 ms step while the helmsman's moves arrive, at the stream's
    // own velocity and clock; nothing when nothing is new; one update at rest once the moves stop. Before, the viewers got
    // one reliable update at velocity 0 per 200 ms heartbeat, on the world clock: a ship that stepped instead of sailing.
    {
        using clock = std::chrono::steady_clock;
        using std::chrono::milliseconds;
        const auto near = [](double a, double b) { return std::abs(a - b) < 0.01; };
        const auto helm = [](double stamp, double x, uint8_t input) {
            aoc::wire::PackedCharacterMove move;
            const float f = static_cast<float>(stamp);
            std::memcpy(&move.timestamp_bits, &f, sizeof(f));
            move.location = {x, 0, 0};
            move.movement_mode = 1;
            move.input = input;
            if (input) move.acceleration = {8192.0, 0, 0};
            return move;
        };
        aoc::players::MoveStream moves;
        aoc::net::ShipRelayState relay;
        const auto t0 = clock::now();
        assert(!aoc::net::ship_relay_step(moves, 0, relay, t0));   // no move yet: the open placed it
        assert(!aoc::net::ship_relay_active(relay, t0));
        // Sailing +x at 1000 cm/s, a move every 62.5 ms of client time.
        moves.take(helm(500.0, 0, 1));
        auto update = aoc::net::ship_relay_step(moves, 90, relay, t0);
        assert(update && near(update->location[0], 0) && near(update->yaw, 90) && update->input == 1 && near(update->clock, 500.0));
        assert(aoc::net::ship_relay_active(relay, t0));
        moves.take(helm(500.0625, 62.5, 1));
        assert(!aoc::net::ship_relay_step(moves, 90, relay, t0 + milliseconds(30)));   // inside the 67 ms step: it waits
        update = aoc::net::ship_relay_step(moves, 90, relay, t0 + milliseconds(67));
        assert(update && near(update->location[0], 62.5) && near(update->velocity[0], 1000.0) && near(update->clock, 500.0625));
        assert(!aoc::net::ship_relay_step(moves, 90, relay, t0 + milliseconds(140)));   // nothing new: nothing said
        moves.take(helm(500.125, 125, 1));
        update = aoc::net::ship_relay_step(moves, 90, relay, t0 + milliseconds(140));
        assert(update && near(update->velocity[0], 1000.0));
        // The moves stop: nothing until kShipRelayIdleMs after the last, then one update at rest, and nothing after it.
        assert(!aoc::net::ship_relay_step(moves, 90, relay, t0 + milliseconds(300)));
        update = aoc::net::ship_relay_step(moves, 90, relay, t0 + milliseconds(140 + aoc::net::kShipRelayIdleMs));
        assert(update && near(update->location[0], 125) && update->velocity == (std::array<double, 3>{}) && update->input == 0);
        assert(!aoc::net::ship_relay_step(moves, 90, relay, t0 + milliseconds(800)));
        assert(!aoc::net::ship_relay_active(relay, t0 + milliseconds(140 + 2 * aoc::net::kShipRelayIdleMs)));
        // A helmsman standing at the helm keeps sending moves at rest: where it was, facing the same way, they say nothing;
        // a drift past ship_movement_owed's step is one update at rest.
        moves.take(helm(501.0, 125, 0));
        assert(!aoc::net::ship_relay_step(moves, 90, relay, t0 + milliseconds(1000)));
        moves.take(helm(501.5, 131, 0));   // no neighbour of the last (at rest a helmsman sends one every ~210 ms): no velocity
        update = aoc::net::ship_relay_step(moves, 90, relay, t0 + milliseconds(1200));
        assert(update && near(update->location[0], 131) && update->velocity == (std::array<double, 3>{}));
        assert(!aoc::net::ship_relay_active(relay, t0 + milliseconds(1200)));   // at rest: the heartbeat may settle it
    }

    // A ship whose owner logs off stays at sea for a while (#1247; retail's ABaseVehicle LogoutDespawnTime): only a
    // Corsair or Caravel that is afloat, nobody at its helm, its relay at rest, until its time or its owner's return.
    {
        using aoc::net::ActiveBoat;
        using aoc::net::ParkedShips;
        using std::chrono::milliseconds;
        const auto t0 = std::chrono::steady_clock::time_point{} + std::chrono::hours(1);
        ActiveBoat ship;
        ship.kind = aoc::net::BoatKind::Ship;
        ship.phase = aoc::net::BoatPhase::Afloat;
        ship.ship = aoc::net::BoatActor{{4100, 60, 1234}, 9, "BP_CorsairBase"};
        ship.vehicle_guid = "b897e4e9d1d44219ab145a2a1005f28f";
        ship.name = "Zergg's Corsair";
        ship.ridden = true;
        ship.relay.relay_moving = true;
        assert(ParkedShips::parks(ship));
        auto rowboat = ship;
        rowboat.kind = aoc::net::BoatKind::Rowboat;
        assert(!ParkedShips::parks(rowboat));   // goes with its owner, as it goes 100 m from them
        auto deploying = ship;
        deploying.phase = aoc::net::BoatPhase::Deploying;
        assert(!ParkedShips::parks(deploying));
        auto leaving = ship;
        leaving.phase = aoc::net::BoatPhase::Leaving;
        assert(!ParkedShips::parks(leaving));
        auto unopened = ship;
        unopened.ship.reset();
        assert(!ParkedShips::parks(unopened));

        ParkedShips parked;
        assert(!parked.park("char-a", rowboat, 1, t0, milliseconds(600000)));
        assert(!parked.park("", ship, 1, t0, milliseconds(600000)));
        assert(parked.all().empty());
        assert(!parked.park("char-a", ship, 3, t0, milliseconds(600000)));
        assert(parked.has("char-a") && parked.holds(ship.vehicle_guid) && !parked.holds("another"));
        const auto& kept = parked.all().at("char-a");
        assert(!kept.boat.ridden);                                  // its helmsman left with the connection
        assert(!aoc::net::ship_relay_active(kept.boat.relay, t0));  // it is told at rest, not sailing on
        assert(kept.launches == 3 && kept.despawn_at == t0 + milliseconds(600000));
        assert(parked.expire(t0 + milliseconds(599999)).empty());
        // A second ship for the same character hands the first back, for its views to be closed.
        auto second = ship;
        second.vehicle_guid = "c3facb1b000000000000000000000000";
        const auto displaced = parked.park("char-a", second, 4, t0, milliseconds(1000));
        assert(displaced && displaced->boat.vehicle_guid == ship.vehicle_guid);
        assert(parked.holds(second.vehicle_guid) && !parked.holds(ship.vehicle_guid));
        // Its time comes: taken out, once.
        const auto gone = parked.expire(t0 + milliseconds(1000));
        assert(gone.size() == 1 && gone[0].boat.vehicle_guid == second.vehicle_guid && parked.all().empty());
        assert(parked.expire(t0 + milliseconds(5000)).empty());
        // Its owner is back first: taken out with the launch count.
        assert(!parked.park("char-b", ship, 7, t0, milliseconds(600000)));
        const auto back = parked.take("char-b");
        assert(back && back->launches == 7 && back->boat.name == "Zergg's Corsair" && !parked.has("char-b"));
        assert(!parked.take("char-b"));

        // Left on its deck (docs/boats.md 4.13 "Relog at sea"): the login stands the character at its place on the deck
        // as the ship lies now. The place is CLOCKWOO's last on the deck before the relog of 2026-12-08 17:55, which put
        // them back at the shore 4.7 km away (live log); the ship's place and facing are this test's.
        using aoc::net::DeckSpot;
        ship.where = {-1857000, 1420500, 4222};
        ship.facing = 37.0;
        const aoc::net::CharacterPosition stood{-1857042.7, 1420476.0, 3937.0};
        const DeckSpot spot = aoc::net::deck_spot_on(ship, stood, t0 + milliseconds(600000));
        assert(spot.ship == ship.vehicle_guid && spot.until == t0 + milliseconds(600000));
        const auto near = [](const aoc::net::CharacterPosition& a, const aoc::net::CharacterPosition& b) {
            return std::abs(a[0] - b[0]) < 1e-6 && std::abs(a[1] - b[1]) < 1e-6 && std::abs(a[2] - b[2]) < 1e-6;
        };
        const auto on_deck = aoc::net::deck_login_point(spot, &ship, t0);
        assert(on_deck && near(*on_deck, stood));   // the ship lies where it was left: the very place
        // A ship sailed and turned since (a guest's, its owner at the helm): the same place on its deck, where it is now.
        auto sailed = ship;
        sailed.where = {-1847000, 1420500, 4222};
        sailed.facing = 37.0 + 90.0;
        const auto carried = aoc::net::deck_login_point(spot, &sailed, t0);
        assert(carried && std::abs(std::hypot((*carried)[0] - sailed.where[0], (*carried)[1] - sailed.where[1]) -
                                   std::hypot(stood[0] - ship.where[0], stood[1] - ship.where[1])) < 1e-6);
        const double ax = stood[0] - ship.where[0], ay = stood[1] - ship.where[1];
        assert(near(*carried, {sailed.where[0] - ay, sailed.where[1] + ax, stood[2]}));   // turned a quarter
        // Nothing once the ship is gone or the spot is out of time: the stored checkpoint stands.
        assert(!aoc::net::deck_login_point(spot, nullptr, t0));
        assert(!aoc::net::deck_login_point(spot, &ship, spot.until));
        assert(!aoc::net::deck_login_point(spot, &second, t0));      // another ship
        assert(!aoc::net::deck_login_point(spot, &rowboat, t0));     // the Rowboat went with its owner
        assert(!aoc::net::deck_login_point(spot, &leaving, t0));
    }

    // Runtime wiring needs a GameServer (a database); pin the server's use of
    // these rules and the population-channel paths instead (source probes,
    // not a runtime test: the two-client round in manual-test-steps.md is).
    assert(argc > 1 && "pass the repository root");
    const std::filesystem::path root = argv[1];
    using namespace source_pins;
    const auto views = without_comments(read_source(root / "src/net/game_server/ship_views.inl") + "\n" + read_source(root / "src/net/game_server/ship_views.cpp"));
    // An afloat boat in range, by its own place (#800: BP_NavalVehicleBase's own NetCullDistanceSquared). The owner's
    // body only seats the helm, and only when this viewer is shown it; the old owner gate stays behind a switch.
    pin(has(views, "boat.phase != aoc::net::BoatPhase::Afloat || !boat.ship || !boat.observer_open"),
        "Only an afloat boat, in range");
    pin(has(views, "viewer.remote_player_views.find(body->ObjectId)") &&
            has(views, "if (!seen_body && owner_gate && !viewer_at_helm) continue;") &&
            has(views, "aoc::config::dev_settings::flag(\"AOC_SHIP_VIEW_OWN_PLACE_OFF\")"),
        "A boat is shown by its own place unless AOC_SHIP_VIEW_OWN_PLACE_OFF");
    pin(has(views, "const uint64_t rider_now = boat.ridden && desired.owner_body ? desired.owner_body->ObjectId : 0;"),
        "The helm seats only an owner this viewer is shown");
    pin(has(views, "aoc::net::ship_in_view(*viewer.position_current, boat.where,"),
        "Only an afloat boat, in range");
    // A ship it holds is kept as far as the owner's body is (RemotePlayers::structure), with a switch.
    pin(has(views, "aoc::net::ship_view_radius(radius, held, hysteresis)"),
        "A ship a viewer holds is kept to the owner's body's radius");
    pin(has(views, "const bool held = viewer.ship_views.count(boat.ship->actor.ObjectId) != 0;"),
        "A ship a viewer holds is kept to the owner's body's radius");
    pin(has(views, "aoc::config::dev_settings::flag(\"AOC_SHIP_VIEW_KEEP_RADIUS_OFF\")"),
        "A ship a viewer holds is kept to the owner's body's radius");
    pin(has(views, "static_assert(aoc::net::kShipKeepRadiusScale == aoc::world::MonsterPopulation::kCloseRadiusScale,"),
        "A ship a viewer holds is kept to the owner's body's radius");
    pin(has(views, "population_opens_per_tick_"),
        "Only an afloat boat, in range");
    // A new launch retires the old view; an incomplete open finishes first.
    pin(has(views, "desired->second.boat->block_base != view.launch) view.retiring = true"),
        "A new launch retires the old view; an incomplete open finishes first");
    pin(has(views, "if (!found->second.opened) continue;"),
        "A new launch retires the old view; an incomplete open finishes first");
    pin(has(views, "if (!view.known(boat.block_base)) continue;"),
        "A new launch retires the old view; an incomplete open finishes first");
    // The owner's own open, its parts once, movement and the helm.
    pin(has(views, "aoc::net::NpcEmitter::open_pieces(open.payload, open.split, channel"),
        "The owner's own open, its parts once, movement and the helm");
    pin(has(views, "view.extras_sent = true"),
        "The owner's own open, its parts once, movement and the helm");
    pin(has(views, "aoc::net::ship_movement_owed(view.movement_sent, boat.where, boat.facing)"),
        "The owner's own open, its parts once, movement and the helm");
    pin(has(views, "aoc::net::ship_rider_step(view.rider_sent, rider_now, desired.viewer_at_helm)"),
        "The owner's own open, its parts once, movement and the helm");
    // A seat waits for a sent position; an unseat never uses the origin.
    pin(has(views, "if (step && view.movement_sent &&"),
        "A seat waits for a sent position; an unseat never uses the origin");
    pin(has(views, "body && body_channel && view.movement_sent"),
        "A seat waits for a sent position; an unseat never uses the origin");
    pin(!has(views, "value_or(std::array<double, 4>{0, 0, 0, 0})"),
        "A seat waits for a sent position; an unseat never uses the origin");
    // A kept close, the shown helmsman taken off first.
    pin(has(views, "CloseKept::Kept"),
        "A kept close, the shown helmsman taken off first");
    pin(has(views, "release_channel(viewer, actor)"),
        "A kept close, the shown helmsman taken off first");
    pin(has(views, "viewer.population_channels.abandon(actor)"),
        "A kept close, the shown helmsman taken off first");
    pin(has(views, "if (view.rider_sent && *view.rider_sent) show_ship_rider(viewer, viewer_key, view, 0, nullptr)"),
        "A kept close, the shown helmsman taken off first");

    // The fish tanks and radar: each on a channel of its own once the ship's
    // parts went, the ship's port pointed at it once its open is out, closed
    // before the ship, and a switch that shows the hull alone.
    pin(has(views, "sync_ship_parts(viewer, viewer_key, view, boat, channel, limit, attempted);"),
        "A viewer is shown the Corsair's fish tanks and radar");
    pin(has(views, "aoc::net::ship_parts_owed(view, open, boat.block_base)"),
        "A viewer is shown the Corsair's fish tanks and radar");
    pin(has(views, "aoc::net::NpcEmitter::open_pieces(part.payload, part.split, channel,"),
        "A viewer is shown the Corsair's fish tanks and radar");
    pin(has(views, "send_on_mount_channel(viewer, viewer_key, ship_channel, part.port)"),
        "A viewer is shown the Corsair's fish tanks and radar");
    pin(has(views, "aoc::config::dev_settings::flag(\"AOC_SHIP_VIEW_PARTS_OFF\")"),
        "A viewer is shown the Corsair's fish tanks and radar");
    {
        const auto close = between(views, "void GameServer::close_ship_view(", "void GameServer::close_ship_parts(",
                                   "The fish tanks and radar close before the ship");
        const auto parts_at = close.find("close_ship_parts(viewer, viewer_key, view);");
        const auto ship_at = close.find("send_channel_close(viewer, viewer.addr, viewer_key, channel, CloseKept::Kept)");
        pin(parts_at != std::string::npos && ship_at != std::string::npos && parts_at < ship_at,
            "The fish tanks and radar close before the ship");
        const auto parts = between(views, "void GameServer::close_ship_parts(", "void GameServer::sync_ship_parts(",
                                   "A part whose open is part-way out is finished before its close");
        pin(has(parts, "if (!part.opened && part.next > 0) deliver_open(viewer, viewer_key, channel, part);"),
            "A part whose open is part-way out is finished before its close");
    }

    // The log lines a two-client round is read from (docs/boats.md 4.12 "Log").
    pin(has(views, "\"[Boat] {} is shown to {} on channel {} (launch {:#x}){}\""), "A view's begin is logged");
    pin(has(views, "\"[Boat] {}'s part {:#x} is shown to {} on channel {}\""), "A part's open is logged");
    pin(has(views, "\"[Boat] {}'s helm, as shown to {}: {}\""), "A change of the helm is logged");
    pin(has(views, "\"[Boat] ship {:#x} is no longer shown to {} (channel {} {}; {} part(s) closed before it)\""),
        "A view's close is logged");

    const auto boats = without_comments(read_source(root / "src/net/game_server/boats.cpp"));
    pin(has(boats, "boat.observer_open = std::move(observer_open);"),
        "boats.cpp keeps the receipt");
    pin(has(boats, "open_boat_attachments(cs, client_key, *state, boat, *row, attachments, open, observer_open.get());"),
        "boats.cpp keeps the fish tanks and radar for the viewers");
    pin(has(boats, "observer->attachments.push_back(") &&
            has(boats, "{open.actor, std::move(payload), split, std::move(pointed),"),
        "boats.cpp keeps the fish tanks and radar for the viewers");
    // Observer interactable state maps (fields 9/10) for climb interactables and attachments, plus passenger fish tank access.
    // Which of the ship's own interactables: `ship_viewer_maps`, driven above (the ramps and the ladder among them).
    pin(has(views, "aoc::protocol::emit::ShipOpenCodec::ic_maps(") &&
            has(views, "aoc::net::ship_viewer_maps(helm_open, climb_parts)") &&
            has(views, "part.interact_zone, *viewer_guid, true, true"),
        "ship_views.cpp sends per-viewer ic_maps for climb interactables and ship attachments");
    pin(has(boats, "find_tank_by_interactable(request.interactable)") &&
            has(boats, "find_tank_by_storage(") &&
            has(boats, "party_service_.same_group(state.identity.id, owner_char_id)") &&
            has(boats, "broadcast_fish_tank_storage(target, ship);"),
        "boats.cpp allows permitted passengers to interact with fish tanks and broadcasts storage updates");
    {
        // Kept before the receipt is handed to the boat, so a viewer never sees one without its parts.
        const auto raise = between(boats, "void GameServer::raise_boat(", "void GameServer::open_boat_attachments(",
                                   "boats.cpp keeps the fish tanks and radar for the viewers");
        const auto parts_at = raise.find("observer_open.get()");
        const auto kept_at = raise.find("boat.observer_open = std::move(observer_open);");
        pin(parts_at != std::string::npos && kept_at != std::string::npos && parts_at < kept_at,
            "boats.inl keeps the fish tanks and radar for the viewers");
    }
    pin(has(boats, "sync_ship_views(cs, client_key);"),
        "boats.inl keeps the receipt");
    pin(has(boats, "if (boat.ship) close_ship_views(boat.ship->actor.ObjectId);"),
        "boats.inl keeps the receipt");
    pin(has(boats, "boat.rider_socket = socket;"),
        "boats.inl keeps the receipt");
    const auto state = without_comments(read_source(root / "src/net/boats/boat_state.h"));
    pin(has(state, "observer_open.reset();"),
        "boat_state.h clears the observer");

    // #1784: a ship inherits its owner's live alignments and carries its own Combatant in a lawless zone (docs/boats.md 4.3
    // "Alignments"). The blocks are pinned bit for bit in test_boat_codecs; here, where the server sends them.
    {
        const auto pvp = without_comments(read_source(root / "src/net/game_server/pvp.cpp"));
        const auto own = between(pvp, "bool GameServer::pvp_send_own(", "\n}\n", "the owner's resend resends its ship's");
        pin(in_order(own, "const bool sent = send_pawn_blocks(", "refresh_ship_alignment(client_key, false);"),
            "every resend of the owner's alignments (the PvP flag among them) resends its ship's");
        const auto block = between(pvp, "GameServer::ship_alignment_block_of(", "\n}\n", "the ship's block");
        pin(has(block, "guild_service_ ? guild_service_->alignments(owner_key, cs->char_id) : pawn_alignments(owner_key)") &&
                has(block, "aoc::net::boats::ship_alignment_block(boat.ship->actor, owner, boat.character_guid, boat.zone_combatant)"),
            "the ship's block inherits the list the owner's own pawn carries");
        const auto refresh = between(pvp, "size_t GameServer::refresh_ship_alignment(", "\n}\n", "the ship's refresh");
        const char* order[] = {"aoc::config::dev_settings::flag(\"AOC_SHIP_ALIGNMENT_REFRESH_OFF\")",
                               "boat.phase != aoc::net::BoatPhase::Afloat || !boat.ship",
                               "send_on_mount_channel(*cs, client_key, boat.ship->channel, block)",
                               "if (parts) {",
                               "!at->second.known(boat.block_base) || !at->second.extras_sent",
                               "send_on_mount_channel(viewer, key, viewer.population_channels.channel_of(ship), block)",
                               "if (shown.opened && shown.port_sent)"};
        size_t at = 0;
        for (const char* step : order) {
            const auto found = refresh.find(step, at);
            pin(found != std::string::npos, "the ship's refresh: the switch, its owner's channel, then every viewer holding it", step);
            at = found;
        }
        pin(has(views, "ship_alignment_block_of(desired.owner_client, boat)") &&
                has(views, "ship_part_alignment_block(boat, shown.actor)") &&
                occurrences(views, "aoc::config::dev_settings::flag(\"AOC_SHIP_ALIGNMENT_REFRESH_OFF\")") == 2,
            "a view that opens takes the ship's and its parts' lists as they stand now, behind the same switch");
        const auto raise = between(boats, "void GameServer::raise_boat(", "bool GameServer::boat_in_lawless_zone(",
                                   "the open carries the live lists");
        pin(in_order(raise, "hold_boat_in_zone(boat, boat_in_lawless_zone(boat.spawn_where));",
                     "open.owner_alignments = guild_service_ ? guild_service_->alignments(client_key, cs.char_id) : pawn_alignments(client_key);") &&
                has(raise, "open.zone_combatant = boat.zone_combatant;") &&
                !has(raise, "starting->alignments"),
            "the ship's open inherits the owner's live list and its own zone Combatant, not the starting alignments");
        pin(has(boats, "lawless_zones_->holds(lawless_zoi_at(where[0], where[1], where[2]))") &&
                has(boats, "const bool in = boat_in_lawless_zone(boat.where);") &&
                has(boats, "for (const auto& key : changed) refresh_ship_alignment(key, true);") &&
                has(boats, "open.ship_zone_combatant = boat.zone_combatant;") &&
                has(boats, "opened->zone_combatant = open.zone_combatant;"),
            "a ship is judged by its own place, its parts get guids of their own, and a change is sent");
        const auto server = without_comments(read_source(root / "src/net/game_server/game_server.cpp"));
        pin(in_order(server, "const bool passed = lawless_zones_->tick(", "if (passed) settle_ship_zones();"),
            "the ships' zones are settled after every lawless pass");
        const auto pairs = without_comments(read_source(root / "src/features/pvp/net/game_server_pair_permissions.cpp"));
        pin(in_order(pairs, "target = mount_side_for(*owner, target_actor);", "target = ship_side_for(*owner, target_actor);") &&
                has(pairs, "aoc::net::boats::boat_own_alignments(boat.zone_combatant, {boat.character_guid})"),
            "a ship's pair side is its owner's, with its own alignments");
    }

    // On the deck: a based pawn move that is no lift's goes to ride_deck, and is answered as a lift's is.
    {
        const auto inbound = without_comments(read_source(root / "src/net/game_server/game_server_inbound.cpp"));
        const auto lift = inbound.find("if (ride_elevator(*it, *client_key, *based, position_moves, elevator_rides, accept_movement)) {");
        const auto deck = inbound.find("} else if (ride_deck(*it, *client_key, *based, position_moves, elevator_rides, accept_movement)) {");
        pin(lift != std::string::npos && deck != std::string::npos && lift < deck,
            "a based pawn move that is no lift's goes to ride_deck");
        const auto answer = inbound.find("*sm_ts_out = (uint64_t{1} << 63) | based->timestamp_bits;", deck);
        const auto channel = inbound.find("if (sm_channel_out) *sm_channel_out = ch_idx;", deck);
        pin(answer != std::string::npos && channel != std::string::npos && answer < inbound.find("// Detect ServerMove", deck),
            "a deck move is answered as a lift's is");
        const auto deck_move = between(boats, "GameServer::DeckMove GameServer::deck_move(", "bool GameServer::ride_deck(", "deck_move resolves a deck move");
        // The rules, in order: off switch, a ship that is out, Root or no bone, a ship this connection holds, the bounds, the
        // world point, the stale packet's answer, the boarding gate, the ride.
        const char* order[] = {"AOC_SHIP_DECK_OFF", "deck_ship_of(based.base_object, based.base_server, based.base_randomizer)",
                               "if (based.has_base_bone && !based.base_bone_root && !(part == aoc::net::ShipLayout::kMesh && based.base_bone_hull)) return {};",
                               "if (!ship_known_to(cs, *boat)) return {};",
                               "aoc::anticheat::deck_offset_in_bounds(offset)", "offset = aoc::anticheat::clamp_deck_offset(offset);",
                               "const double below_root = aoc::net::deck_base_below_root_cm(part, is_rowboat, is_caravel);",
                               "aoc::net::ship_deck_world_point(boat->where, boat->facing, offset, part,",
                               "if (!accept_movement) return {true, std::nullopt};", "if (reach > kDeckBoardReachCm) {",
                               "cs.deck_ship = ship.ObjectId;", "in_world.on_deck = true;"};
        size_t at = 0;
        for (const char* step : order) {
            const auto found = deck_move.find(step, at);
            pin(found != std::string::npos, "deck_move takes its steps in order", step);
            at = found;
        }
        pin(has(deck_move, "\"[Boat] {}{} stands on {}: relative ({:.1f}, {:.1f}, {:.1f}) on part +{} is ({:.1f}, {:.1f}, {:.1f})\""),
            "a new ride on a deck is logged");
        const auto ride = between(boats, "bool GameServer::ride_deck(", "\n}", "ride_deck puts the move where the receive path takes it");
        pin(has(ride, "teleport_moves->push_back(*deck.in_world);") && has(ride, "rides->push_back(*deck.in_world);") &&
                !has(ride, "cs.moves.take("),
            "ride_deck puts the move where the receive path takes it, once the packet's order is known");
        // A ridden mount's based move goes through the same resolver and is answered on the mount's channel, which the
        // receive path answers with MountMoveAckCodec; its fall is still dropped first.
        const auto mounted = between(inbound, "} else if (mount_move_channel && client_key) {", "} else if (ch_idx == kPawnChannel && client_key) {",
                                     "a mount on a deck is resolved");
        const auto dropped = mounted.find("if (it && it->active_mount && it->active_mount->channel == ch_idx) it->active_mount->fall.reset();");
        const auto resolved = mounted.find("const auto deck = deck_move(*it, *client_key, *based, accept_movement, \"'s mount\");");
        pin(dropped != std::string::npos && resolved != std::string::npos && dropped < resolved, "a mount on a deck is resolved");
        pin(has(mounted, "*sm_ts_out = (uint64_t{1} << 63) | based->timestamp_bits;") && has(mounted, "if (sm_channel_out) *sm_channel_out = ch_idx;"),
            "a mount's deck move is answered on the mount's channel");
        pin(has(mounted, "ride.moves.take(on_deck);") && has(mounted, "ride.where = on_deck.location;") &&
                has(mounted, "aoc::abilities::follow_move(it->position_current, it->last_moved_at, on_deck.location, now);") &&
                !has(mounted, "judge_vehicle(") && !has(mounted, "position_writer_.submit(") && !has(mounted, "ridden_moves->push_back("),
            "a mount's deck move moves the mount and the rider, and is neither judged, saved nor fed to its fall");
        // The same native compressed rotation as a world move: an absent yaw is zero, not the previous facing.
        // Captured zero/nonzero decoding is covered by test_packed_character_move; pin the new deck consumer too.
        pin(has(mounted, "ride.facing = on_deck.yaw_deg;") && !has(mounted, "on_deck.has_yaw"),
            "a mounted deck move applies decoded zero yaw instead of retaining the old facing");
        // The relay: the combat loop runs the relay right after the caravans'; it sends unreliably to placed views; and the
        // heartbeat's reliable update waits while it relays. (That the helm's moves feed the boat's stream is pinned in
        // test_rowboat_public_ride, 3.)
        const auto server = without_comments(read_source(root / "src/net/game_server/game_server.cpp"));
        const auto caravans = server.find("tick_caravans();");
        const auto next = caravans == std::string::npos ? std::string::npos
                                                        : server.find_first_not_of(" \n", caravans + std::strlen("tick_caravans();"));
        pin(next != std::string::npos && server.compare(next, std::strlen("tick_ship_relays();"), "tick_ship_relays();") == 0,
            "tick_ship_relays follows tick_caravans");
        const auto relays = between(views, "void GameServer::tick_ship_relays() {", "\n}", "the relay sends unreliably");
        pin(has(relays, "aoc::net::ship_relay_step(boat.moves, boat.facing, boat.relay, now)") &&
                has(relays, "send_unreliable_block(viewer, viewer.addr, viewer_key, viewer.population_channels.channel_of(actor), *block)") &&
                has(relays, "!view.movement_sent") && has(relays, "view.settle_owed = true;") && has(relays, "AOC_SHIP_RELAY_OFF"),
            "the relay sends unreliably, to placed views only, and leaves the settle owed");
        const auto sync = between(views, "void GameServer::sync_ship_views(", "\n}", "the heartbeat waits while the relay carries the ship");
        pin(has(sync, "const bool relaying = relay_on && aoc::net::ship_relay_active(boat.relay, std::chrono::steady_clock::now());") &&
                has(sync, "(!relaying && (view.settle_owed || aoc::net::ship_movement_owed(view.movement_sent, boat.where, boat.facing)))") &&
                has(sync, "view.settle_owed = false;"),
            "the heartbeat waits while the relay carries the ship, then settles it once, reliably");
        // The ship a deck names: a part of an afloat boat, held whole by this connection (the helm seat's own condition).
        pin(has(views, "if (aoc::net::ship_part_of(boat.ship->actor, object, server, randomizer)) return &boat;") &&
                has(views, "view->second.known(boat.block_base) && view->second.extras_sent"),
            "the deck's ship is one this connection holds whole");

        // A ride resumed after a gap is measured from where the ship has carried the player since the last move on its
        // deck, so a stall at sea never locks him out: the carried place comes before the reach, and every taken move
        // keeps where it put him.
        const auto carried = deck_move.find("if (cs.deck_ship == ship.ObjectId && at == cs.deck_where)");
        const auto carried_at = deck_move.find("at = aoc::net::ship_deck_world_point(boat->where, boat->facing, cs.deck_offset, cs.deck_base_part,");
        const auto reach = deck_move.find("if (reach > kDeckBoardReachCm) {");
        pin(carried != std::string::npos && carried_at != std::string::npos && reach != std::string::npos &&
                carried < carried_at && carried_at < reach,
            "a resumed ride is measured from where the ship carried the player");
        const auto kept = deck_move.find("cs.deck_ship = ship.ObjectId;");
        pin(kept != std::string::npos && deck_move.find("cs.deck_where = world;", kept) != std::string::npos &&
                deck_move.find("cs.deck_offset = offset;", kept) != std::string::npos &&
                deck_move.find("cs.deck_below_root_cm = below_root;", kept) != std::string::npos,
            "a taken deck move keeps where it put the player");

        // A move off the deck ends the ride: the next deck move is new and passes the boarding gate again, on the same ship
        // within 2 s too, while the "stands on" line is said at a boarding only. Without it a client that holds a ship put a
        // move anywhere between deck moves under 2 s apart, and the walk's and the vehicle's gates, anchored again at each,
        // judged none. Set where a move off the deck is followed: the walk, a lift, a mount's and a wagon's ride in the world.
        const auto boarding = deck_move.find(
            "const bool boarding = cs.deck_ship != ship.ObjectId || now - cs.deck_at > std::chrono::seconds(2);");
        const auto stepped = deck_move.find("const bool new_ride = boarding || cs.deck_stepped_off;");
        const auto said = deck_move.find("if (boarding)\n");
        pin(boarding != std::string::npos && stepped != std::string::npos && boarding < stepped &&
                deck_move.find("if (new_ride && cs.position_current) {", stepped) != std::string::npos &&
                said != std::string::npos && said < deck_move.find("\"[Boat] {}{} stands on {}") && !has(deck_move, "if (new_ride)\n"),
            "a deck move after a move off the deck is a new ride, said only at a boarding");
        pin(kept != std::string::npos && deck_move.find("cs.deck_stepped_off = false;", kept) != std::string::npos,
            "a taken deck move is on the deck again");
        const auto receive = without_comments(read_source(root / "src/net/game_server/game_server_receive.cpp"));
        const auto walked = between(receive, "if (!hold_walks && !judged) {", "if (position_in_order) cs.moves.take(*teleport.trusted);",
                                    "the walk ends a deck ride");
        pin(has(walked, "teleport.trusted->location, std::chrono::steady_clock::now());") &&
                has(walked, "if (!teleport.trusted->on_deck) cs.deck_stepped_off = true;"),
            "a followed walk off the deck ends a deck ride");
        const auto lifts = without_comments(read_source(root / "src/net/game_server/elevators.cpp"));
        const auto taken = between(lifts, "void GameServer::take_elevator_rides(", "\n}", "a lift's ride ends a deck ride");
        pin(has(taken, "if (!take.newest->on_deck) cs.deck_stepped_off = true;"), "a lift's ride ends a deck ride");
        const auto in_world = between(inbound, "if (accept_movement && mount_move_channel && client_key", "} else if (mount_move_channel && client_key) {",
                                      "a ride in the world ends a deck ride");
        const auto ridden = in_world.find("move->location, now);");
        const auto wagon = in_world.find("caravans_.drove(*it, *client_key, ch_idx, *move, accept_movement && !refused);");
        pin(ridden != std::string::npos && in_world.find("it->deck_stepped_off = true;", ridden) < in_world.find("} else if (it && it->active_boat", ridden) &&
                wagon != std::string::npos && in_world.find("it->deck_stepped_off = true;", wagon) != std::string::npos &&
                !has(mounted, "deck_stepped_off"),
            "a mount's and a wagon's ride in the world end a deck ride, a mount's on the deck does not");

        // A mount nobody rides on a deck goes with the ship: carried each combat tick after the relay, told to its owner
        // with the deck as its base, left on the deck at a dismount there, summoned onto one, and not run off one.
        const auto relayed = server.find("tick_ship_relays();");
        const auto carry = server.find("carry_deck_mounts();");
        pin(relayed != std::string::npos && carry != std::string::npos && relayed < carry, "carry_deck_mounts follows the relay");
        const auto carrier = between(views, "void GameServer::carry_deck_mounts() {", "\n}", "a mount on a deck is carried");
        pin(has(carrier, "if (!cs.active_mount || cs.active_mount->ridden || !cs.active_mount->deck) continue;") &&
                has(carrier, "mount.where = deck_place_now(*boat, deck);") && has(carrier, "mount.deck.reset();") &&
                has(carrier, "tell_mount_base(cs, key, mount);"),
            "a mount nobody rides on a deck is carried, and let go with the ship");
        // Its place as the ship is now uses the same model-specific mesh origin as the walker's.
        const auto place_now = between(views, "std::array<double, 3> GameServer::deck_place_now(", "\n}", "a deck place as the ship is now");
        pin(has(place_now, "aoc::net::ship_deck_world_point(boat.where, boat.facing, deck.relative,") &&
                has(place_now, "part.value_or(aoc::net::ShipLayout::kWaterShape)"),
            "a deck place as the ship is now hangs under the root only on a ship's mesh");
        const auto told = between(views, "void GameServer::tell_mount_base(", "\n}", "the owner is told the mount's base");
        pin(has(told, "base.object = {mount.deck->object, mount.deck->server, mount.deck->randomizer};") &&
                has(told, "uint8_t{0}, &base)"),
            "the owner is told the mount's deck, or the null base");
        const auto inventory = without_comments(read_source(root / "src/features/inventory/net/game_server_inventory.cpp"));
        const auto dismount = between(inventory, "void GameServer::dismount_mount(", "\n}", "a dismount on a deck");
        const auto left_on = dismount.find("mount.deck = on;");
        const auto seat_now = dismount.find("seat = deck_place_now(*boat, on);");
        const auto unseat = dismount.find("aoc::protocol::emit::MountLinkCodec::unseated(");
        pin(left_on != std::string::npos && seat_now != std::string::npos && unseat != std::string::npos && seat_now < unseat &&
                has(dismount, "if (mount.deck || mount.base_id != 0)") && has(dismount, "tell_mount_base(cs, client_key, mount);"),
            "a dismount on a deck leaves the mount on it, the rider at its place as the ship is now");
        const auto ride_on = between(inventory, "void GameServer::ride_mount(", "\n}", "a ride from a deck");
        pin(has(ride_on, "mount.moves.deck = mount.deck;"), "a ride starts on the deck the mount stands on");
        pin(has(inventory, "const auto summoned_on = summon_deck(cs, step_x, step_y);") && has(inventory, "out.deck = summoned_on;") &&
                has(inventory, "if (cs.active_mount->deck) tell_mount_base(cs, client_key, *cs.active_mount);"),
            "a mount summoned on a deck stands on it");
        const auto effects = between(inventory, "void GameServer::settle_mount_effects(", "\n}", "no run-off on a deck");
        const auto no_run = effects.find("if (mount.deck) return;");
        const auto run = effects.find("mount.where[0] += step * std::cos(bearing);");
        pin(no_run != std::string::npos && run != std::string::npos && no_run < run, "a mount on a deck does not run off it");
    }

    // #1247: a logout does not take a ship out of reach. The departure parks it, the heartbeat shows it, ends it on
    // time and raises it again for its owner, and the read of the owner's ships does not stable a ship that is parked.
    {
        const auto server = without_comments(read_source(root / "src/net/game_server/game_server.cpp"));
        const auto departure = between(server, "aoc::net::Departure GameServer::forget_connection_locked(", "\n}",
                                       "a departure parks the ship out");
        const auto parks = departure.find("park_departing_ship(*leaving_cs, key);");
        const auto forgets = departure.find("aoc::net::forget_connection(clients_");
        pin(parks != std::string::npos && forgets != std::string::npos && parks < forgets,
            "a departure parks the ship out before the connection is forgotten");
        const auto boats_inl = without_comments(read_source(root / "src/net/game_server/boats.inl"));
        const auto boats = without_comments(read_source(root / "src/net/game_server/boats.cpp"));
        pin(has(boats_inl, "aoc::net::ParkedShips parked_ships_;"), "the server keeps the parked ships");
        const auto park = between(boats, "void GameServer::park_departing_ship(", "\n}", "a departure parks the ship out");
        pin(has(park, "parked_ships_.park(cs.char_id, std::move(*cs.active_boat), cs.boats.launches,") &&
                has(park, "boat_settings().logout_despawn_ms") && has(park, "cs.active_boat.reset();") &&
                has(park, "close_ship_views(displaced->boat.ship->actor.ObjectId)"),
            "a departure parks the ship out for logout_despawn_ms");
        const auto settle = between(boats, "void GameServer::settle_boats(", "\n}", "the heartbeat settles the parked ships");
        const auto settles = settle.find("settle_parked_ships(cs, client_key);");
        const auto own = settle.find("if (!cs.active_boat) return;");
        pin(settles != std::string::npos && own != std::string::npos && settles < own,
            "the heartbeat settles the parked ships before the connection's own boat");
        const auto parked = between(boats, "void GameServer::settle_parked_ships(", "\n}", "the heartbeat settles the parked ships");
        pin(has(parked, "parked_ships_.expire(std::chrono::steady_clock::now())") &&
                has(parked, "close_ship_views(gone.boat.ship->actor.ObjectId);"),
            "a parked ship whose time came goes from every view");
        pin(has(parked, "parked_ships_.take(cs.char_id)") && has(parked, "close_ship_views(boat.ship->actor.ObjectId);") &&
                has(parked, "boat.forget_actors();") && has(parked, "boat.spawn_where = boat.where;") &&
                has(parked, "cs.boats.launches = std::max(cs.boats.launches, parked->launches);") &&
                has(parked, "start_boat_launch(cs, client_key, *state, std::move(boat))"),
            "an owner back in time gets the ship again where it lay, on a NetGUID block of its own");
        pin(has(parked, "!cs.world_bootstrap_complete"), "the ship rises again only once its owner's world is up");
        const auto read = between(boats, "std::vector<aoc::world::boats::StabledVehicle>* GameServer::stabled_ships(", "\n}",
                                  "a parked ship is not stabled");
        pin(has(read, "!parked_ships_.holds(ship.guid)"), "a parked ship is not stabled by the read of its owner's ships");
        const auto deck = between(views, "const aoc::net::ActiveBoat* GameServer::deck_ship_of(uint64_t object, uint32_t server, uint32_t randomizer) const {",
                                  "\n}", "a parked ship is a deck");
        pin(has(deck, "for (const auto& [_, parked] : parked_ships_.all())"), "a parked ship stays a deck to walk on");
        const auto sync = between(views, "void GameServer::sync_ship_views(", "\n}", "a parked ship is shown");
        pin(has(sync, "for (const auto& [_, parked] : parked_ships_.all())") &&
                has(sync, "Desired{&parked.boat, nullptr, false, true}"),
            "a parked ship is shown, nobody at its helm, and marked parked: its helm is offered to nobody");
        const auto settings = read_source(root / "src/world/boats/boat_settings.h");
        pin(has(settings, "uint32_t logout_despawn_ms = 600000;") && has(settings, "count(\"logout_despawn_ms\", s.logout_despawn_ms);"),
            "logout_despawn_ms is CaravanConstants' DespawnTime, 600000");
        pin(has(read_source(root / "config/boats.json"), "\"logout_despawn_ms\": 600000"), "config/boats.json names logout_despawn_ms");

        // Relog at sea: the deck spot is kept at the departure, alive and before the helm is left, and the login asks for
        // it before the stored checkpoint (docs/boats.md 4.13 "Relog at sea").
        const auto dead_first = departure.find("respawn_departing_dead(*leaving_cs, key);");
        const auto noted = departure.find("note_departing_deck(*leaving_cs);");
        const auto helm_left = departure.find("boat_dismount(*leaving_cs, key,");
        pin(dead_first < noted && noted < helm_left && noted < parks, "a departure keeps the deck spot before the helm is left");
        const auto login = between(server, "std::optional<aoc::net::CharacterPosition> GameServer::saved_character_position(",
                                   "\n}", "a login on the deck");
        const auto asks = login.find("if (const auto deck = deck_login_position(cs.char_id)) {");
        pin(asks != std::string::npos && asks < login.find("if (saved) {"), "a login asks for the deck before the checkpoint");
        const auto note = between(boats, "void GameServer::note_departing_deck(", "\n}", "the deck spot");
        pin(has(note, "deck_logouts_.erase(cs.char_id);") && has(note, "cs.position_held_for_death()") &&
                has(note, "aoc::config::dev_settings::flag(\"AOC_SHIP_DECK_RELOG_OFF\")") &&
                has(note, "aoc::net::ParkedShips::parks(*ship)") && has(note, "at = cs.deck_where;") &&
                has(note, "aoc::net::ship_helm_dismount_point(boat.where, boat.facing, offset)") && has(note, "} else if (cs.manning) {"),
            "only a live character on a ship that is out keeps its deck spot (the helm's is where leaving it puts it), with a switch");
        const auto deck_login = between(boats, "std::optional<aoc::net::CharacterPosition> GameServer::deck_login_position(", "\n}",
                                        "the deck login");
        pin(has(deck_login, "now < parked.despawn_at") && has(deck_login, "aoc::net::deck_login_point(spot->second, ship, now)"),
            "a parked ship past its time is no deck to log in on");

        // #1338: helmsman seating clears stale deck MovementBase + sets MOVE_None (h33=0), gates seating on extras ACK,
        // board_boat clears cs.moves.deck, and Summoner pets carry ship/raft deck MovementBase via carry_deck_mounts.
        pin(has(boats, "cs.moves.deck.reset();") && has(boats, "cs.moves.velocity = {};"),
            "board_boat clears stale pre-helm deck base and velocity (#1338)");
        pin(has(views, "&clear_base, uint8_t{0}") && has(views, "&clear_base, uint8_t{1}") &&
                has(views, "view.extras_checkpoint = viewer.reliable_resend.checkpoint();") &&
                has(views, "pending_through(channel, view.extras_checkpoint)"),
            "show_ship_rider clears MovementBase + MOVE_None before seated_on and waits for extras ACK (#1338)");
        pin(has(views, "owner_pet_deck(") && has(views, "tell_pet_base(") && has(views, "if (cs.active_pet && cs.active_pet->deck)"),
            "carry_deck_mounts carries Summoner pets on ship/raft decks (#1338)");

        // #1975: Rowboats settle onto the waterline at deploy (MOVE_Swimming + bIsSwimmingAtTop) instead of floating
        // +96 cm above water, and mounts summoned onto any vessel deck stay within that vessel's walkable hull bounds.
        assert(std::abs(aoc::net::rowboat_waterline_z(10502.75, 10502.75) - 10560.35) < 1e-6);
        assert(std::abs(aoc::net::rowboat_waterline_z(3825.0, 3800.0) - 3857.6) < 1e-6);
        assert(std::abs(aoc::net::rowboat_waterline_z(10502.75, std::nullopt) - 10560.35) < 1e-6);
        // Live #1975 repro: 620 cm forward summon from a Rowboat gunwale (z=215) stays inside the Rowboat hull at deck floor Z.
        const auto rowboat_mesh = aoc::net::clamp_deck_summon_offset({38.0, 23.0, 215.0}, 620.0, 0.0, 0.0,
                                                                     aoc::net::DeckSummonKind::Rowboat, true);
        assert(rowboat_mesh == (std::array<double, 3>{120.0, 23.0, aoc::net::kRowboatDeckStandZCm}));
        const auto rowboat_aft = aoc::net::clamp_deck_summon_offset({-40.0, 10.0, 171.3}, -620.0, 220.0, 0.0,
                                                                    aoc::net::DeckSummonKind::Rowboat, false);
        assert(rowboat_aft[0] == -120.0 && rowboat_aft[1] == 45.0 &&
               std::abs(rowboat_aft[2] - (aoc::net::kRowboatDeckStandZCm - aoc::net::kRowboatMeshBelowRootCm)) < 1e-6);
        // Corsair ladder-spline mount summon (465 + 620 = 1085, Y=-390) stays unclamped within the ship deck envelope.
        const auto corsair_ladder = aoc::net::clamp_deck_summon_offset({465.0, -390.0, 462.89}, 620.0, 0.0, 0.0,
                                                                       aoc::net::DeckSummonKind::Ship, true);
        assert(corsair_ladder == (std::array<double, 3>{1085.0, -390.0, 462.89}));
        const auto corsair_far = aoc::net::clamp_deck_summon_offset({2400.0, 700.0, 441.0}, 620.0, 620.0, 0.0,
                                                                    aoc::net::DeckSummonKind::Ship, true);
        assert(corsair_far == (std::array<double, 3>{2500.0, 800.0, 441.0}));
        const auto raft_step = aoc::net::clamp_deck_summon_offset({0.0, 0.0, 100.0}, 620.0, -620.0, 0.0,
                                                                  aoc::net::DeckSummonKind::Caravan, true);
        assert(raft_step == (std::array<double, 3>{280.0, -140.0, 100.0}));
        pin(has(boats, "aoc::net::rowboat_waterline_z(cast.where[2], water_surface_z)") &&
                has(boats, "open.movement_mode = aoc::protocol::emit::ShipOpenCodec::kMoveSwimming;") &&
                has(views, "aoc::net::clamp_deck_summon_offset(on.relative, step_x, step_y, deck_yaw_deg, kind, on_mesh)"),
            "rowboat deploys at waterline in MOVE_Swimming and summon_deck clamps mounts to vessel hull (#1975)");

        // #2006: leaving a Caravel or Corsair helm unseats beside the aft helm (SK_Caravel / SK_Ship_Corsair_Mast_0
        // MountSocket + CollisionCylinder + retail capsule height), never at boat.where under the main mast.
        const std::array<double, 3> caravel_off{-1077.518, 0.0, 405.320};
        const auto caravel_east = aoc::net::ship_helm_dismount_point({1000.0, 2000.0, 4000.0}, 0.0, caravel_off);
        assert(std::abs(caravel_east[0] - (1000.0 - 1077.518)) < 1e-6 &&
               std::abs(caravel_east[1] - 2000.0) < 1e-6 &&
               std::abs(caravel_east[2] - 4405.320) < 1e-6);
        const auto caravel_south = aoc::net::ship_helm_dismount_point({1000.0, 2000.0, 4000.0}, 90.0, caravel_off);
        assert(std::abs(caravel_south[0] - 1000.0) < 1e-6 &&
               std::abs(caravel_south[1] - (2000.0 - 1077.518)) < 1e-6 &&
               std::abs(caravel_south[2] - 4405.320) < 1e-6);
        // Retail Corsair dock_unseat_pkt363.bits at yaw 55*360/256 deg: (-1975600.198, 15793.080, 4139.653).
        const auto corsair_retail = aoc::net::ship_helm_dismount_point(
            {-1975491.91, 16253.77, 4222.16}, 55.0 * 360.0 / 256.0, std::array<double, 3>{-473.246, 0.0, -82.507});
        assert(std::abs(corsair_retail[0] - (-1975600.198)) < 5.0 &&
               std::abs(corsair_retail[1] - 15793.080) < 5.0 &&
               std::abs(corsair_retail[2] - 4139.653) < 0.1);
        // Rowboats / vessels without an explicit offset keep the shared +197 cm fallback.
        const auto rowboat_off = aoc::net::ship_helm_dismount_point({100.0, 200.0, 300.0}, 45.0, std::nullopt);
        assert(rowboat_off == (std::array<double, 3>{100.0, 200.0, 497.0}));
        pin(has(boats, "aoc::net::ship_helm_dismount_point(boat.where, boat.facing, dismount_offset)") &&
                has(boats, "emit::MountLinkCodec::unseated(detach_at[0], detach_at[1], detach_at[2],") &&
                has(views, "aoc::net::ship_helm_dismount_point({at[0], at[1], at[2]}, at[3], dismount_offset)"),
            "unboard_boat, note_departing_deck, and show_ship_rider unseat at the vessel's helm dismount point (#2006)");
    }

    std::cout << "test_ship_views: ok\n";
    return 0;
}
