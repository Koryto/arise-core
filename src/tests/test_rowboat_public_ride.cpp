// Rowboat Public ride: seat a non-owner at another player's Rowboat helm (t_4e00a757, docs/boats.md 4.14).
// Verifies routing, the guest's seat, moves, relay, dismount, Individual refusal -- and the ten things the reviews of MR 20
// found broken in the card's versions: docs/boats.md 4.14 says what each was and what it is now, and numbers them 1-10
// (the first review's five, the second's four, the regressions review's one); each pin below carries its number.
// A fix to any of them that is undone fails here: the pins read the code GameServer needs a database to run, as
// test_class_pass_pins.cpp does, and the behaviour the rules rest on is driven on ActiveBoat's helm (test_boat_state),
// ClientState (here), RemotePlayers (6 and 7: test_remote_players) and `ship_rider_step` (8 and 9: test_ship_views).
// 11 is what the client then showed (a guest was offered no helm): `ship_viewer_maps` is driven in test_ship_views,
// `helm_open_to_guests` in test_boat_state, and the call that sends a viewer the helm's maps is pinned here.
#include "net/boats/boat_state.h"
#include "net/connection/client_state.h"
#include "tests/source_pins.h"

#undef NDEBUG
#include <cassert>
#include <filesystem>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    using namespace source_pins;
    namespace fs = std::filesystem;

    // --- 1. ClientState's seats (ActiveBoat's own helm is driven in test_boat_state) ---
    {
        // ClientState RiddenBoat & reset
        ClientState cs;
        assert(!cs.riding_boat.has_value());
        // 1. Positional, as the struct is declared: the owner's key, then the boat's channel. The first version had a
        // `boat_actor_id` between them, and `{owner_key, rider_boat_channel}` put the channel there: channel 0.
        cs.riding_boat = ClientState::RiddenBoat{"owner_key_999", 42};
        assert(cs.riding_boat.has_value());
        assert(cs.riding_boat->owner_key == "owner_key_999");
        assert(cs.riding_boat->channel == 42);

        // 4. `at_a_boat_helm`: this player's own seat, at their boat's or as a guest at another's.
        {
            ClientState owner;
            assert(!owner.at_a_boat_helm());
            owner.active_boat = aoc::net::ActiveBoat{};
            assert(!owner.at_a_boat_helm());
            owner.active_boat->seat_owner();
            assert(owner.at_a_boat_helm());
            owner.active_boat->clear_helm();
            owner.active_boat->seat_guest("rider_key_123", "char_guid_456");
            assert(!owner.at_a_boat_helm());   // a guest sails it: the owner is at none
            assert(cs.at_a_boat_helm());       // and the guest is
        }

        // 6, 7. What a connection was shown seated at a helm: a viewer's ship view (`rider_sent`) or, as the boat's owner, the
        // guest at its own boat's helm (`guest_body_shown`). Both hold the body's own movement back, and both are forgotten
        // together when RemotePlayers closes or unseats the body, so that the next pass seats it again if it still sits.
        {
            ClientState viewer;
            assert(!viewer.ship_seats_body(0x55) && !viewer.ship_seats_body(0));
            aoc::net::ShipView view;
            view.actor = {0x9000, 60, 1};
            view.rider_sent = 0x55;
            viewer.ship_views.emplace(view.actor.ObjectId, view);
            assert(viewer.ship_seats_body(0x55) && !viewer.ship_seats_body(0x56));
            viewer.forget_ship_seat_of(0x56);   // another body: this one stays
            assert(viewer.ship_seats_body(0x55));
            viewer.forget_ship_seat_of(0x55);
            assert(!viewer.ship_seats_body(0x55) && !viewer.ship_views.at(0x9000).rider_sent.has_value());
            viewer.ship_views.at(0x9000).rider_sent = 0;   // told "nobody": no body is seated, and 0 is never one
            assert(!viewer.ship_seats_body(0));

            ClientState owner;
            owner.active_boat = aoc::net::ActiveBoat{};
            owner.active_boat->seat_guest("rider_key_123", "char_guid_456");
            assert(!owner.ship_seats_body(0x66));
            owner.active_boat->guest_body_shown = 0x66;
            assert(owner.ship_seats_body(0x66) && !owner.ship_seats_body(0x67));
            owner.forget_ship_seat_of(0x66);
            assert(owner.active_boat->guest_body_shown == 0 && !owner.ship_seats_body(0x66));
            assert(owner.active_boat->guest_at_helm());   // what is forgotten is what the client was shown, not the boat's helm
        }

        cs.riding_boat.reset();
        assert(!cs.riding_boat.has_value());
        assert(!cs.at_a_boat_helm());
    }

    // --- 2. Source Pins on GameServer Implementation ---
    const fs::path root = argc > 1 ? fs::path(argv[1])
#ifdef AOC_REPO_ROOT
                                   : fs::path(AOC_REPO_ROOT);
#else
                                   : fs::current_path();
#endif

    const auto boats = without_comments(read_source(root / "src/net/game_server/boats.cpp"));
    const auto boats_inl = without_comments(read_source(root / "src/net/game_server/boats.inl"));
    const auto inbound = without_comments(read_source(root / "src/net/game_server/game_server_inbound.cpp"));
    const auto receive = without_comments(read_source(root / "src/net/game_server/game_server_receive.cpp"));
    const auto views = without_comments(read_source(root / "src/net/game_server/ship_views.cpp"));
    const auto server = without_comments(read_source(root / "src/net/game_server/game_server.cpp"));
    const auto client_state = without_comments(read_source(root / "src/net/connection/client_state.h"));
    const auto remote_players = without_comments(read_source(root / "src/features/players/net/remote_players.cpp"));
    const auto caravan_service = without_comments(read_source(root / "src/features/caravans/net/caravan_service.cpp"));
    const auto parked = without_comments(read_source(root / "src/net/boats/parked_ships.cpp"));
    // The two functions several rules below read, cut out once.
    const auto board = between(boats, "void GameServer::board_boat(ClientState& cs, const std::string& client_key, uint16_t zone, ClientState& owner_cs,",
                               "\nvoid GameServer::unboard_boat(", "board_boat seats rider");
    const auto board_sq = squash(board);
    const auto shown = between(views, "bool GameServer::show_ship_rider(", "\n}", "show_ship_rider");

    // 1. Routing & Individual Refusal
    {
        const auto interact = between(boats, "bool GameServer::handle_boat_interact(", "\n}",
                                      "handle_boat_interact routes helm to owner's boat");
        pin(has(interact, "for (auto& [owner_key, owner_cs] : clients_)"),
            "handle_boat_interact searches clients for the boat's owner");
        pin(has(interact, "const auto view_it = cs.ship_views.find(boat.ship->actor.ObjectId);"),
            "routing checks that viewer holds a ship_view of the boat");
        // The zone and the afloat-and-not-docked checks are `helm_answers`', asked once for the owner's own helm and once for a
        // foreign one. Who may take it is `board_boat`'s alone (pinned below): the interaction refuses nobody itself.
        pin(occurrences(interact, "helm_answers(boat)") == 2 &&
                has(squash(interact), "if (helm_answers(boat)) board_boat(cs, client_key, zone, cs, client_key);") &&
                has(squash(interact), "if (helm_answers(boat) && boat.kind == aoc::net::BoatKind::Rowboat) board_boat(cs, client_key, zone, owner_cs, owner_key);"),
            "both helms ask helm_answers, then hand the interaction to board_boat: the owner's own, and a Rowboat's seen on a ship view");
        pin(has(interact, "if (zone != aoc::protocol::emit::MountLinkCodec::kRiderZone) return false;") &&
                occurrences(interact, "aoc::net::BoatPhase::Afloat") == 1,
            "the rider zone and the afloat check are written once, in helm_answers");
        pin(!has(interact, "is already occupied") && !has(interact, "boat.ridden") && !has(interact, "public_ride") &&
                !has(interact, "refused"),
            "handle_boat_interact refuses nobody itself: a taken helm and an Individual Rowboat are board_boat's");
    }

    // 2. Non-owner Seating
    {
        pin(has(board, "const bool is_owner = (client_key == owner_key);"),
            "board_boat differentiates owner vs non-owner rider");
        // A taken helm (anybody's seat: `ridden`) and an Individual Rowboat are refused here, for the owner's boat and a foreign
        // one alike: this is the single place the rule is written.
        pin(has(board, "owner_cs.active_boat->ridden) return;") &&
                has(board_sq, "if (boat.kind == aoc::net::BoatKind::Rowboat && !boat.public_ride && boat.owner != boat_guid_words(state->identity.id)) { spdlog::info(\"[Boat] {} is {}'s, not {}'s; refused\", boat.name, boat.name, state->identity.name); return; }"),
            "board_boat refuses a taken helm, and a Rowboat that is Individual to somebody else");
        pin(has(board_sq, "if (cs.at_a_boat_helm() || cs.manning) { boat_dismount(cs, client_key, \"the player takes a boat's helm\"); }"),
            "board_boat dismounts the helm or the radar station this player already sits at, its own boat's or a guest's");
        pin(has(board, "const uint32_t rider_boat_channel = is_owner"),
            "board_boat assigns rider boat channel: owner's channel or rider's population channel");
        pin(has(board, "send_component_rpc(cs, cs.addr, client_key, rider_boat_channel, part(aoc::net::ShipLayout::kInteractable)"),
            "climb animation is sent on rider_boat_channel");
        pin(has(board, "send_on_mount_channel(cs, client_key, rider_boat_channel,\n                          ShipOpenCodec::driven_by(2,"),
            "driven_by(2) is sent on rider_boat_channel");
        pin(has(board, "send_on_mount_channel(cs, client_key, rider_boat_channel, aoc::net::NpcEmitter::rider_block(ship, rider_guid));"),
            "rider_block sent on rider_boat_channel");
        // 4. The seat goes through the helpers, never a field at a time.
        pin(has(board_sq, "if (is_owner) { boat.seat_owner(); } else { boat.seat_guest(client_key, state->identity.id);"),
            "the owner's seat and a guest's are told apart where they are taken (ActiveBoat::seat_owner, seat_guest)");
        pin(!has(boats, "boat.ridden = true") && !has(boats, ".ridden = false") && !has(boats, "boat.guest_key =") &&
                !has(boats, "boat.guest_char =") && !has(boats, "boat.guest_helm ="),
            "no boat.cpp code writes the helm's fields itself: a seat is taken by seat_owner/seat_guest, left by clear_helm");
        // 1. The guest's `riding_boat` is given its fields by name (pinned with the guest's seat, below), so that its order
        // cannot be mixed up again.
        pin(!has(boats, "RiddenBoat{owner_key") && !has(boats, "RiddenBoat{ owner_key"),
            "no positional RiddenBoat in boats.cpp (the first version put the channel in the wrong field)");
        // 5. The owner's client is sent nothing that names the guest's own pawn: its seat is `sync_own_boat_helm`'s.
        pin(occurrences(board, "send_on_mount_channel(owner_cs, owner_key,") == 1 &&
                has(board, "send_on_mount_channel(owner_cs, owner_key, boat.ship->channel, stat_block)"),
            "the one thing board_boat sends the owner's connection is the owner sheet");
        pin(!has(board, "owner_cs.population_channels.channel_of(rider.object_id)"),
            "the guest's body on the owner's connection is not found by the guest's own pawn GUID");
        pin(!has(board, "send_on_mount_channel(owner_cs, owner_key, boat.ship->channel, ride_taken)") &&
                !has(board, "send_on_mount_channel(owner_cs, owner_key, boat.ship->channel, aoc::net::NpcEmitter::rider_block(ship, rider_guid))"),
            "the owner is not sent the helm's rider or its ride input by the guest's own pawn GUID");
        pin(has(board_sq, "boat.seat_guest(client_key, state->identity.id); cs.riding_boat = ClientState::RiddenBoat{.owner_key = owner_key, .channel = rider_boat_channel}; sync_own_boat_helm(owner_cs, owner_key); }"),
            "the guest sits (its riding_boat holds the channel in the channel field, by name), and then the owner's client is shown "
            "the guest by sync_own_boat_helm");
        pin(!has(boats, "+ 197.0"),
            "no second unseat of the guest on the owner's connection: the observer path's (show_ship_rider) is the one");
    }

    // 3. Moves & Movement ACKs
    {
        pin(has(inbound, "bool boat_rider_move_channel = false;"),
            "inbound recognizes boat rider move channel");
        pin(has(inbound, "if (cs && cs->riding_boat && cs->riding_boat->channel == ch_idx) {\n                        boat_rider_move_channel = true;\n                    }"),
            "inbound detects moves on ridden boat channel");
        pin(has(inbound, "const bool vehicle_move_channel = mount_move_channel || wagon_move_channel || boat_rider_move_channel;"),
            "vehicle_move_channel includes boat_rider_move_channel");
        pin(has(inbound, "if (it && it->riding_boat && it->riding_boat->channel == ch_idx) {"),
            "inbound routes ridden boat moves to owner's boat");
        // The owner's moves and a guest's are taken by the one `sail_boat`: the boat's place and facing, its move stream, and the
        // helmsman judged and followed with it. The owner's branch hands it the owner, the guest's the guest and the owner's boat.
        const auto inbound_sq = squash(inbound);
        pin(has(inbound_sq, "boat.where = move->location; boat.facing = move->yaw_deg; boat.moves.take(*move);") &&
                occurrences(inbound, "boat.moves.take(*move)") == 1,
            "a boat's move updates where, facing, and feeds moves.take, in sail_boat alone");
        pin(has(inbound_sq, "sail_boat(*it, *it->active_boat);") &&
                has(inbound_sq, "if (owner && owner->active_boat && owner->active_boat->ship) sail_boat(*it, *owner->active_boat);") &&
                occurrences(inbound, "sail_boat(") == 2,
            "the owner's moves and a guest's, on the guest's riding_boat channel, are both sailed by sail_boat: the guest's on the owner's boat");

        // Move ACK in receive: one `answer_ride_move`, a mount's, the owner's boat's and a guest's alike.
        const auto receive_sq = squash(receive);
        pin(has(receive_sq, "const auto answer_ride_move = [&] { return send_unreliable_block(cs, client_addr, key, move.channel, aoc::protocol::emit::MountMoveAckCodec::block( static_cast<uint32_t>(sm_ts))); };") &&
                occurrences(receive, "MountMoveAckCodec::block(") == 1 && occurrences(receive, "answer_ride_move()") == 3 &&
                has(receive_sq, "if (cs.active_mount && cs.active_mount->channel == move.channel && answer_ride_move()) ++cs.active_mount->answered_moves;"),
            "receive answers a mount's and a boat's moves with MountMoveAckCodec on move.channel, written once and called from the mount's and both boat branches");
        pin(has(receive_sq, "else if (cs.riding_boat && cs.riding_boat->channel == move.channel && answer_ride_move()) {") &&
                has(receive, "if (auto* owner = clients_.find(cs.riding_boat->owner_key)) {\n                                if (owner->active_boat) ++owner->active_boat->answered_moves;\n                            }"),
            "receive answers a guest's moves on its riding_boat channel and increments the owner's answered_moves counter");
        // 4. The owner's own acks are the owner's at their own helm, not a guest's sailing their boat.
        pin(has(squash(receive), "cs.active_boat->ship->channel == move.channel && cs.active_boat->owner_at_helm() &&"),
            "receive answers the owner's own moves on the boat only while the owner sits at its helm");
        pin(!has(receive, "active_boat->ridden"), "receive reads no bare `ridden` of a boat");
    }

    // 4. Relay to Owner and Observers
    {
        const auto relays = between(views, "void GameServer::tick_ship_relays() {", "\n}",
                                    "tick_ship_relays relays boat movement");
        pin(has(relays, "const std::string helmsman_key = boat.helmsman_key(owner_key);"),
            "relay identifies helmsman (rider or owner)");
        const auto relays_sq = squash(relays);
        pin(has(relays_sq, "if (helmsman_key != owner_key) { if (const auto* block = movement_block(false)) send_unreliable_block(owner, owner.addr, owner_key, boat.ship->channel, *block); }"),
            "relay checks if owner is not helmsman, then sends the owner the movement update (without the input handle) on boat.ship->channel");
        pin(occurrences(relays, "NpcEmitter::movement_update(") == 1 &&
                has(relays_sq, "const auto* block = movement_block(tell_input); if (!block) break;"),
            "the movement update is built in one place (movement_block), once per variant for the owner and every observer");
        pin(has(relays, "if (viewer_key == helmsman_key || viewer_key == owner_key) continue;"),
            "relay excludes helmsman and owner from observer loop");

        const auto sync = between(views, "void GameServer::sync_ship_views(", "\n}",
                                  "sync_ship_views synchronizes ship views");
        const auto sync_sq = squash(sync);
        // 3. The guest sailing a boat holds it through its ship view (its boat channel IS the view's channel): the
        // view is wanted whatever the guest is, and only what a helmsman is not told is skipped.
        pin(!has(sync, "if (viewer_key == helmsman_key) continue;") && !has(sync, "helmsman_key"),
            "sync_ship_views does not skip the helmsman before the view is wanted (the guest's own view was closed)");
        pin(has(sync, "const bool viewer_at_helm = boat.helmsman_is(owner_key, viewer_key);"),
            "sync_ship_views knows when the viewer is the guest sailing the boat");
        pin(in_order(sync, "const bool viewer_at_helm = boat.helmsman_is(owner_key, viewer_key);",
                     "wanted.emplace(boat.ship->actor.ObjectId, Desired{&boat, seen_body, viewer_at_helm, false, owner_key});"),
            "the view is wanted, with the viewer's part in it");
        // (4-space indent: the loop's own closing brace; `sync` ends with it, so no newline is asked after it.)
        const auto wanted_loop = between(sync, "for (const auto& [actor, desired] : wanted) {", "\n    }",
                                         "the loop over the views that are wanted");
        pin(in_order(wanted_loop, "sync_ship_parts(viewer, viewer_key, view, boat, channel, limit, attempted);",
                     "if (!desired.viewer_at_helm &&") &&
                in_order(wanted_loop, "if (!desired.viewer_at_helm &&",
                         "aoc::net::NpcEmitter::movement_update(boat.where[0], boat.where[1], boat.where[2],"),
            "a helmsman's view keeps its parts but is sent no place of the ship");
        // 8. ...and is not skipped past the helm's rider step: a rider its view was shown before it sat is taken off (the
        // whole loop body's `continue` skipped that, and the owner who had just got off stayed seated and frozen).
        pin(!has(wanted_loop, "if (desired.viewer_at_helm) continue;") && !has(wanted_loop, "viewer_at_helm) continue"),
            "a helmsman's view is not left by a continue before the rider step");
        pin(in_order(wanted_loop, "aoc::net::NpcEmitter::movement_update(boat.where[0], boat.where[1], boat.where[2],",
                     "const auto step = aoc::net::ship_rider_step(view.rider_sent, rider_now, desired.viewer_at_helm);") &&
                has(squash(wanted_loop), "if (step && view.movement_sent &&") &&
                has(squash(wanted_loop), "show_ship_rider(viewer, viewer_key, view, step->rider, &boat, 0, step->keep_ship_rider)") &&
                has(wanted_loop, "view.rider_sent = step->rider;"),
            "the viewer at the helm still gets the rider step: a rider shown before it sat is unseated, its own RiderPtr kept");
        pin(!has(wanted_loop, "owner_key"),
            "the loop over wanted views names no owner_key: it is the owners' loop's, out of scope here (a compile error)");
        pin(has(sync, "const std::string rider_char = boat.helmsman_char(owner.char_id);"),
            "observer view tracks rider character body when ridden");
        pin(has(sync_sq, "step->rider ? (boat.guest_at_helm() ? \"its rider seated\" : \"its owner seated\") : \"nobody\");"),
            "observer view logs 'its rider seated' when non-owner rides");
        pin(has(sync, "sync_own_boat_helm(viewer, viewer_key);"),
            "every pass seats the guest for the owner's client, when it holds the guest's body");
        pin(!has(sync, "boat.guest_key"), "sync_ship_views reads the helm through ActiveBoat's methods");
    }

    // 4. The readers of `ridden`: each asks the question it means.
    {
        pin(has(squash(views), "if (cs.active_boat && cs.active_boat->owner_at_helm() && cs.active_boat->phase == aoc::net::BoatPhase::Afloat &&"),
            "the owner's pet stands on the deck of the boat they sit at the helm of, not one a guest sails");
        pin(has(squash(remote_players), "cs.at_a_boat_helm() || sink_.drives_caravan(client_key))"),
            "the body of a player at a helm, its own or a guest's, is not fed by the pawn's moves; the owner of a guest's boat is");
        pin(!has(remote_players, "active_boat->ridden"), "remote_players reads no bare `ridden` of a boat");
        pin(has(caravan_service, "if (cs.at_a_boat_helm()) return \"it is at a boat's helm\";") &&
                !has(caravan_service, "active_boat->ridden"),
            "the wagon is refused to a player at a helm, not to the owner of a boat a guest sails");
        const auto sq_boats = squash(boats);
        pin(occurrences(sq_boats, "(cs.active_mount && cs.active_mount->ridden) || cs.at_a_boat_helm()) return true;") == 1 &&
                occurrences(sq_boats, "(cs.active_mount && cs.active_mount->ridden) || cs.at_a_boat_helm()) return {};") == 1,
            "the ship climb and the climb spline's deck move refuse a player at a helm, not the owner of a boat a guest sails");
        pin(!has(boats, "(cs.active_boat && cs.active_boat->ridden)"),
            "no player-at-a-helm question in boats.cpp reads the boat's `ridden`");
        // The ones that mean "somebody sits there" keep `ridden`: the helm taken, the Rowboat left behind, a seat to clear.
        pin(has(boats, "if (cs.active_boat->ridden) unboard_boat(cs, client_key, why, false);"),
            "closing a boat takes whoever sits at its helm off");
        pin(has(boats, "!boat.ridden &&\n        cs.position_current"),
            "a Rowboat somebody sails is not left behind");
        // (a taken helm is not taken again: board_boat's refusal, pinned in "Non-owner Seating")
    }

    // 5. Dismount, Death, Teleport, Logoff
    {
        // Dismount
        const auto dismount = between(boats, "bool GameServer::boat_dismount(ClientState& cs, const std::string& client_key, const std::string& why) {",
                                      "\n}", "boat_dismount handles ridden boat");
        pin(has(dismount, "if (cs.riding_boat) {"),
            "boat_dismount detects riding_boat on client");
        pin(has(dismount, "guest_leaves_helm(cs, why);"),
            "boat_dismount takes a guest off through guest_leaves_helm");
        // "Find the owner, unboard its boat, or only forget the seat when the owner has gone" is written once, for the guest's own
        // dismount and for the teleport that moves it away.
        const auto leaves = between(boats, "void GameServer::guest_leaves_helm(", "\n}", "guest_leaves_helm");
        pin(has(squash(leaves), "auto* owner_cs = clients_.find(guest.riding_boat->owner_key); if (!owner_cs) { guest.riding_boat.reset(); return; } unboard_boat(*owner_cs, guest.riding_boat->owner_key, why, false, place);"),
            "guest_leaves_helm forwards unboard to the owner's connection, or forgets the guest's riding_boat when the owner is gone");
        pin(!has(dismount, "clients_.find") && !has(dismount, "unboard_boat(*"),
            "boat_dismount has no owner lookup of its own for the guest");
        // 4. The owner's dismount does not take a guest off their boat: it finds nothing ridden, as an owner who sits at
        // no helm always did (ServerDismountInteraction, the dismount abilities, death).
        pin(has(dismount, "if (!cs.active_boat || !cs.active_boat->owner_at_helm()) return false;") &&
                !has(dismount, "active_boat->ridden"),
            "boat_dismount takes only the owner at their own helm off their boat");

        // Unboard cleanup
        const auto unboard = between(boats, "void GameServer::unboard_boat(ClientState& owner_cs,",
                                     "\nvoid GameServer::guest_leaves_helm(", "unboard_boat cleans up");
        const auto unboard_sq = squash(unboard);
        pin(has(unboard, "const std::string rider_key = boat.helmsman_key(owner_key);"),
            "unboard_boat finds rider_key");
        pin(has(unboard, "rider_cs->riding_boat.reset();"),
            "unboard_boat resets rider's riding_boat");
        pin(has(unboard, "boat.clear_helm();"),
            "unboard_boat empties the helm through ActiveBoat::clear_helm");
        // 10. The vehicle bar's clear (S>C 138) is the guest's alone at getting off. The owner's own guest-less ride sent it
        // only on boarding (`board_boat`, as before the card), and the card put it into `unboard_boat` for every rider:
        // the owner leaving the helm (dismount, dock, death, disconnect) got a message nothing cited shows retail sending.
        {
            const auto guest_branch = between(unboard, "if (!is_owner) {", "rider_cs->riding_boat.reset();",
                                              "unboard_boat's guest branch");
            pin(has(guest_branch, "if (kClientClearActionbars) {") && has(guest_branch, "ActionbarCodec::clear_for_instigators(") &&
                    has(guest_branch, "ActionbarCodec::kVehicleBar"),
                "the guest, and only the guest, is sent the vehicle bar's clear when it leaves the helm");
            pin(occurrences(unboard, "if (kClientClearActionbars)") == 1 && occurrences(unboard, "clear_for_instigators(") == 1,
                "unboard_boat sends the clear once, in the guest's branch: the owner's way off sends none");
            pin(has(board, "if (kClientClearActionbars)") && has(board, "ActionbarCodec::clear_for_instigators("),
                "boarding still clears the vehicle bar for owner and guest alike, ahead of the boat's own bar");
        }
        // What a connection that was shown the helm's driver is sent when the driver leaves is written once (`close_out`), for
        // the guest's own connection and the owner's alike; the guest's is never the docked one (a Rowboat never docks).
        pin(occurrences(unboard, "close_out(") == 2 && occurrences(unboard, "rider_block(ship, {})") == 1 &&
                has(unboard, "if (rider_boat_channel) close_out(*rider_cs, rider_key, rider_boat_channel, false);"),
            "unboard_boat closes out the guest's connection and the owner's through the one close_out");
        // 2. The key it keeps using after that reset is a copy: callers hand it `cs.riding_boat->owner_key`.
        pin(has(boats, "void GameServer::unboard_boat(ClientState& owner_cs, std::string owner_key, const std::string& why, bool docked,") &&
                !has(boats, "unboard_boat(ClientState& owner_cs, const std::string& owner_key") &&
                has(boats_inl, "void unboard_boat(ClientState& owner_cs, std::string owner_key, const std::string& why, bool docked,") &&
                !has(boats_inl, "const std::string& owner_key, const std::string& why, bool docked"),
            "unboard_boat takes the owner's key by value: the guest's riding_boat, where callers read it from, is reset inside");
        pin(in_order(unboard, "rider_cs->riding_boat.reset();", "close_out(owner_cs, owner_key, boat.ship->channel, docked);"),
            "the owner's key is used after the guest's riding_boat is reset, which is why it is a copy");
        // 5. The owner's client takes the guest off by the body it holds, the way a viewer's is.
        pin(has(unboard_sq, "boat.clear_helm(); sync_own_boat_helm(owner_cs, owner_key, &at);"),
            "the guest is taken off the owner's client by sync_own_boat_helm, at the place they were put down");
        pin(!has(unboard, "+ 197.0") && !has(unboard, "population_channels.channel_of(rider.object_id)") &&
                !has(unboard, "PlayerBody::at("),
            "unboard_boat has no unseat of its own for the guest on the owner's connection");

        // The owner's client's view of the guest, ship_views.cpp: the body it holds, on the boat's own channel.
        const auto own = between(views, "void GameServer::sync_own_boat_helm(", "\n}", "sync_own_boat_helm");
        pin(has(own, "boat.guest_at_helm()") && has(own, "remote_players_.body_of(boat.guest_char)") &&
                has(own, "owner.remote_player_views.find(body->ObjectId)") && has(own, "known->second.opened"),
            "the guest is seated for the owner only while the owner's connection holds the guest's body");
        pin(has(squash(own), "const auto step = aoc::net::ship_rider_step(boat.guest_body_shown, rider_now, boat.owner_at_helm()); if (!step) return;") &&
                has(squash(own), "show_ship_rider(owner, owner_key, own, step->rider, &boat, boat.ship->channel, step->keep_ship_rider)") &&
                has(own, "boat.guest_body_shown = step->rider;"),
            "it is told once, on the boat's own channel, and taken back by the same path");
        // 9. While the owner sits at their own helm the guest is unseated as a body only: the ship's RiderPtr is the owner's
        // own pawn (`board_boat`), and an empty one over it, sent by the retry of a failed unseat, would clear it.
        pin(has(own, "boat.owner_at_helm()") && !has(own, "rider_now == boat.guest_body_shown"),
            "the owner's own seat decides whether the ship's RiderPtr may be cleared when the guest is taken off");
        pin(!has(own, "pawn_reference") && !has(own, "population_channels.channel_of(rider"),
            "it never names the guest's own pawn");
        pin(has(squash(shown), "const auto ship_channel = ship_channel_override ? ship_channel_override : viewer.population_channels.channel_of(view.actor.ObjectId);"),
            "show_ship_rider takes the ship's channel from the caller when the viewer holds the ship on a boat channel");
        pin(has(parked, "boat.clear_helm();"), "a ship parked with its owner's logout has nobody at its helm, a guest included");

        // Teleport
        const auto teleported = between(boats, "void GameServer::boats_teleported(const std::string& client_key) {",
                                        "\n}", "boats_teleported unseats rider");
        pin(has(squash(teleported), "if (cs->riding_boat) guest_leaves_helm(*cs, \"the rider was moved away\", cs->position_current ? &*cs->position_current : nullptr);") &&
                !has(teleported, "riding_boat->owner_key") && !has(teleported, "unboard_boat("),
            "boats_teleported unseats teleporting rider, at its destination, through guest_leaves_helm");
        pin(has(squash(boats), "const bool is_owner = !cs.active_boat->guest_at_helm(); if (cs.active_boat->ridden) unboard_boat(cs, client_key, why, false, is_owner ? rider_place : nullptr);"),
            "rowboat_put_away only forwards rider_place if owner is rider");

        // Death
        pin(has(server, "if (state->dead && cs.riding_boat)\n        boat_dismount(cs, client_key, \"its rider died\");"),
            "death handler unseats riding boat rider");

        // Logoff in forget_connection_locked
        const auto forget = between(server, "aoc::net::Departure GameServer::forget_connection_locked(const std::string& key, bool erase) {",
                                    "\n    party_service_.forget(key);", "forget_connection_locked cleans up ridden boat");
        pin(has(forget, "if (leaving_cs->riding_boat || leaving_cs->manning) {\n            boat_dismount(*leaving_cs, key, erase ? \"its rider left the world\" : \"its rider's client restarted\");\n        }"),
            "forget_connection_locked unseats departing rider, at a helm or a radar station");
        pin(has(forget, "if (leaving_cs->active_boat && leaving_cs->active_boat->ridden) {\n            unboard_boat(*leaving_cs, key, erase ? \"its owner left the world\" : \"its owner's client restarted\", false);\n        }"),
            "forget_connection_locked unboards rider when owner departs");
    }

    // 6. The type that holds the guest's seat has no field for the owner's key to land in by mistake.
    {
        const auto ridden = between(client_state, "struct RiddenBoat {", "};", "ClientState::RiddenBoat");
        pin(has(ridden, "std::string owner_key;") && has(ridden, "uint32_t channel = 0;") && !has(ridden, "boat_actor_id") &&
                in_order(ridden, "std::string owner_key;", "uint32_t channel = 0;"),
            "RiddenBoat is {owner_key, channel}: nothing between them for a positional init to put the wrong value in");
    }

    // 7. The owner's client's view of the guest, as the second review of MR 20 found it wrong.
    {
        // 6. RemotePlayers forgets a seat a connection was shown a body at when the body is unseated or closed there, the owner's
        // `guest_body_shown` with a viewer's `rider_sent`: through ClientState, from every place a body leaves a seat.
        const auto unseat = between(remote_players, "bool RemotePlayers::unseat_body(", "\n}", "RemotePlayers::unseat_body");
        pin(has(squash(unseat), "if (unseated) cs.forget_ship_seat_of(subject.actor);") &&
                in_order(unseat, "const bool unseated =", "cs.forget_ship_seat_of(subject.actor);") &&
                in_order(unseat, "cs.forget_ship_seat_of(subject.actor);", "MountLinkCodec::mounted_at(interact_info, {})"),
            "an unseated body's ship seat is forgotten, so the next pass tells it again (the guest that took a helm from a kept mount)");
        pin(has(remote_players, "cs.forget_ship_seat_of(closed_actor);") && has(remote_players, "cs.forget_ship_seat_of(actor);") &&
                occurrences(remote_players, "forget_ship_seat_of(") == 3,
            "a body closed on a connection, out of range or by a jump, forgets its ship seat there: three places, one helper");
        pin(!has(remote_players, "rider_sent"),
            "remote_players.cpp names no ship view's rider_sent: ClientState::ship_seats_body and forget_ship_seat_of are the question");
        // 7. The h7 hold-back reads both seats.
        pin(has(squash(remote_players), "if (cs.ship_seats_body(actor)) { view.update_owed = false; return; }"),
            "a body seated at a helm, on a ship view or on the owner's own boat, is sent no movement of its own");
        // 7b. The floor settle that came with develop asks the same question. Its own loop over the ship views saw a viewer's
        // seat only, so the owner's connection would have settled the guest at its helm onto a floor (the pin above was red
        // on the merge e3b044e1b).
        const auto floor_settle = between(remote_players, "void RemotePlayers::floor_nudge(", "\n}", "RemotePlayers::floor_nudge");
        pin(has(squash(floor_settle), "if (subject && !seated) seated = cs.ship_seats_body(actor);") &&
                in_order(floor_settle, "cs.ship_seats_body(actor);", "subject->deck_part != 0 || seated) {"),
            "the floor settle counts a body at a helm as seated, on a ship view or on the owner's own boat");

        // 9. The owner's connection takes the guest off before its boat's channel closes, as close_ship_view does a viewer's.
        const auto closing = between(boats, "void GameServer::close_boat_actors(", "\n}", "close_boat_actors");
        pin(in_order(closing, "unboard_boat(cs, client_key, why, false);", "sync_own_boat_helm(cs, client_key);") &&
                in_order(closing, "sync_own_boat_helm(cs, client_key);", "boat.guest_body_shown = 0;") &&
                in_order(closing, "boat.guest_body_shown = 0;", "send_channel_close(cs, cs.addr, client_key, channel, CloseKept::NotKept)"),
            "a boat put away takes the guest the owner's client was shown off the ship (a failed unseat tried once more) before the channel closes");
        const auto views_inl = squash(without_comments(read_source(root / "src/net/game_server/ship_views.inl")));
        pin(has(squash(shown), "bool ok = keep_ship_rider || send_on_mount_channel(viewer, viewer_key, ship_channel, aoc::net::NpcEmitter::rider_block(view.actor, {}));") &&
                has(views_inl, "uint32_t ship_channel_override = 0, bool keep_ship_rider = false);"),
            "a take-off that keeps the ship's RiderPtr unseats the body alone");
    }

    // 11. Found in the client (round 1 of MR 20, 2026-11-25, and the two-client probe of 11-27): a guest was offered no
    // helm. A viewer was sent the state maps of the Corsair's ramps and ladder only; the helm's entry was the owner's.
    {
        const auto sync = squash(between(views, "void GameServer::sync_ship_views(", "\n}", "GameServer::sync_ship_views"));
        pin(has(sync, "const bool helm_open = !desired.parked && boat.helm_open_to_guests();") &&
                has(sync, "for (const auto& owed : aoc::net::ship_viewer_maps(helm_open, climb_parts)) {"),
            "a viewer of a Rowboat a guest may take is sent the helm's state maps: not of a boat whose owner logged off");
        pin(has(sync, "const bool climb_parts = boat.kind == aoc::net::BoatKind::Ship && boat_settings().ship_extra_components;"),
            "the Corsair's ramps and ladder go to a viewer by the rule they went by before");
        pin(has(sync, "aoc::net::ShipLayout::at(boat.ship->actor, owed.part), owed.input, *viewer_guid, owed.visible, owed.usable);"),
            "each entry is written under the viewer's own CharacterGuid, with the part, key and values ship_viewer_maps names");
        pin(in_order(sync, "send_on_mount_channel_with_exports(viewer, viewer_key, channel, extras)", "aoc::net::ship_viewer_maps(") &&
                in_order(sync, "aoc::net::ship_viewer_maps(", "view.extras_sent = true;"),
            "the maps follow the extras that export the components, once per view");
        pin(has(sync, "bool parked = false;") && has(sync, "Desired{&parked.boat, nullptr, false, true}") &&
                has(sync, "Desired{&boat, seen_body, viewer_at_helm, false, owner_key}"),
            "a parked ship's view says so, a live boat's does not");
        // The values a guest is sent are the owner's own: this line and ship_viewer_maps' helm entry change together.
        const auto owner_maps = squash(between(boats, "void GameServer::send_boat_maps(", "\n}", "GameServer::send_boat_maps"));
        pin(has(owner_maps, "append(ShipOpenCodec::ic_maps(aoc::net::ShipLayout::at(ship, aoc::net::ShipLayout::kInteractable), 2, owner, false, true));"),
            "the owner's helm entry is the rider zone, not visible, usable: what ship_viewer_maps gives a guest (test_ship_views)");
    }

    std::cout << "test_rowboat_public_ride: ok\n";
    return 0;
}
