// ActiveBoat::forget_actors (net/boats/boat_state.h), which a recovery (991, boats.inl boat_recover_placed) calls: what it
// keeps of the boat it recovers and what it starts again. The correctness review of MR !142 found that the recovered ship's
// NEW actor was opened with the old actor's replication counters: the owner's sheet was never sent to it (the board's
// `!owner_stat_key` gate was already closed) and its first cooldown and effect deltas named bases it never had.
#include "net/boats/boat_state.h"
#include "net/boats/rowboat_item.h"

#include <array>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

}  // namespace

int main() {
    using namespace aoc::net;
    try {
        ActiveBoat boat;
        boat.kind = BoatKind::Ship;
        boat.phase = BoatPhase::Afloat;
        boat.name = "Anna's Corsair";
        boat.vehicle_guid = "0000000000000000000000000000abcd";
        boat.record = 0x5429e8c0aa000001ULL;
        boat.home_node = 0x5429e8c0bb000001ULL;
        boat.character_guid = {1, 2, 3, 4};
        boat.owner = {5, 6, 7, 8};
        boat.block_base = 4096;
        boat.deployable = BoatActor{{}, 11, "deployable"};
        boat.ship = BoatActor{{}, 12, "ship"};
        boat.tanks.push_back(BoatTank{62, BoatActor{{}, 13, "tank"}, 2, 6});
        boat.weapons.push_back(
            BoatWeapon{57, aoc::world::boats::BoatAttachment::Kind::Radar, BoatActor{{}, 14, "radar"}, "gunner_1"});
        boat.weapons.push_back(BoatWeapon{62, aoc::world::boats::BoatAttachment::Kind::PotionLauncher,
                                          BoatActor{{}, 15, "launcher"}, "gunner_2"});
        boat.anchored = boat.docked = true;
        boat.seat_guest("remote_rider_key", "00000000000000000000000000001234");
        boat.guest_body_shown = 0x77;
        boat.cooldown_key = 4;
        boat.cooldown_item = 3;
        boat.cooldowns_ending.push_back({std::chrono::steady_clock::now(), 3});
        boat.everyone_stat_key = 19;
        boat.owner_stat_key = 1;
        boat.effects_key = 6;
        boat.effect_item = 2;
        boat.anchored_item = 2;

        boat.forget_actors();

        check(!boat.deployable && !boat.ship && boat.tanks.empty() && boat.weapons.empty(), "every actor is gone");
        check(!boat.ridden && !boat.anchored && !boat.docked, "nobody rides it, it is not anchored or docked");
        check(!boat.guest_helm && boat.guest_key.empty() && boat.guest_char.empty() && boat.guest_body_shown == 0,
              "forget_actors clears a guest's seat, key and character, and what the owner's client was shown of it");
        check(boat.cooldown_key == 0 && boat.cooldown_item == 0 && boat.cooldowns_ending.empty(),
              "the cooldown array starts again");
        check(boat.owner_stat_key == 0, "the owner's sheet is sent to the new actor (the board's gate is open again)");
        check(boat.effects_key == 0 && boat.effect_item == 0 && boat.anchored_item == 0,
              "the effects array starts again, with no anchor effect on it");
        // Who and what it is stays: the recovery launches this boat again.
        check(boat.kind == BoatKind::Ship && boat.name == "Anna's Corsair" && boat.vehicle_guid == "0000000000000000000000000000abcd" &&
                  boat.record == 0x5429e8c0aa000001ULL && boat.home_node == 0x5429e8c0bb000001ULL &&
                  boat.character_guid == std::array<uint32_t, 4>{1, 2, 3, 4} && boat.owner == std::array<uint32_t, 4>{5, 6, 7, 8} &&
                  boat.block_base == 4096,
              "the boat keeps its identity");

        // Who sits at the helm (ActiveBoat::seat_owner, seat_guest, clear_helm; docs/boats.md 4.14). `ridden` is anybody's
        // seat; the owner's own rules (their pet on the deck, their move acks, the wagon they cannot ride) are asked of
        // owner_at_helm, which a guest at a Public Rowboat's helm does not satisfy.
        {
            ActiveBoat rowboat;
            rowboat.kind = BoatKind::Rowboat;
            rowboat.public_ride = true;
            const std::string owner_key = "owner_key", guest_key = "guest_key", other_key = "viewer_key";
            check(!rowboat.ridden && !rowboat.owner_at_helm() && !rowboat.guest_at_helm(), "an empty helm is nobody's");
            // Whose helm a guest may take (helm_open_to_guests): what a viewer is sent the helm's state maps by
            // (`ship_viewer_maps`; docs/boats.md 4.14, 11).
            {
                ActiveBoat individual;
                individual.kind = BoatKind::Rowboat;
                ActiveBoat ship;
                ship.kind = BoatKind::Ship;
                ship.public_ride = true;
                check(rowboat.helm_open_to_guests(), "a Rowboat deployed with Public ride: its helm is open to a guest");
                check(!individual.helm_open_to_guests(), "an Individual Rowboat's helm is its owner's");
                check(!ship.helm_open_to_guests(), "a ship's helm is its owner's, whatever the flag reads");
            }
            check(rowboat.helmsman_key(owner_key) == owner_key && !rowboat.helmsman_is(owner_key, owner_key),
                  "with nobody at it the helm is not anybody's, though its boat is the owner's");
            check(rowboat.helmsman_char("owner_char") == "owner_char", "nobody at the helm shows the owner's character");

            rowboat.seat_owner();
            check(rowboat.ridden && rowboat.owner_at_helm() && !rowboat.guest_at_helm(), "the owner at their own helm");
            check(rowboat.helmsman_is(owner_key, owner_key) && !rowboat.helmsman_is(owner_key, guest_key),
                  "the owner is the helmsman");
            check(rowboat.helmsman_char("owner_char") == "owner_char", "and the owner's character is shown");
            rowboat.clear_helm();

            rowboat.seat_guest(guest_key, "guest_char");
            check(rowboat.ridden, "a guest at the helm: the helm is taken");
            check(rowboat.guest_at_helm() && !rowboat.owner_at_helm(),
                  "a guest at the helm is not the owner at theirs: the owner's rules do not fire for the guest's seat");
            check(rowboat.helmsman_key(owner_key) == guest_key, "the guest is the connection at the helm");
            check(rowboat.helmsman_is(owner_key, guest_key) && !rowboat.helmsman_is(owner_key, owner_key) &&
                      !rowboat.helmsman_is(owner_key, other_key),
                  "a viewer is the helmsman only when it is the guest: its ship view is kept, the owner's and a bystander's are not");
            check(rowboat.helmsman_char("owner_char") == "guest_char", "the guest's character is the one shown seated");
            rowboat.guest_body_shown = 0x55;
            rowboat.clear_helm();
            check(!rowboat.ridden && !rowboat.owner_at_helm() && !rowboat.guest_at_helm() &&
                      rowboat.guest_key.empty() && rowboat.guest_char.empty() &&
                      rowboat.helmsman_key(owner_key) == owner_key && !rowboat.helmsman_is(owner_key, guest_key) &&
                      rowboat.helmsman_char("owner_char") == "owner_char",
                  "clear_helm empties the seat: the guest is no longer the helmsman, the owner's key and character are the fallbacks");
            check(rowboat.guest_body_shown == 0x55,
                  "what the owner's client was shown is the owner's connection's to take back: clear_helm leaves it");

            // The owner's seat after a guest's is the owner's again, whichever came first.
            rowboat.seat_owner();
            check(rowboat.owner_at_helm() && !rowboat.guest_at_helm(), "a guest's seat leaves nothing on the owner's");

            // A seat set the way every older caller and witness sets it (`ridden` alone) is the owner's.
            ActiveBoat plain;
            plain.ridden = true;
            check(plain.owner_at_helm() && !plain.guest_at_helm(), "ridden alone is the owner at the helm, as it always was");
        }

        // rowboat_item_held (net/boats/rowboat_item.h): the Rowboat out stays while its item is anywhere its owner holds
        // it, and goes once it is not (traded, destroyed, dropped).
        {
            using aoc::items::EquipSlot;
            using aoc::items::InventorySnapshot;
            using aoc::items::ItemInstance;
            const std::string id = "0000000000000000000000000000beef";
            ItemInstance rowboat;
            rowboat.id = id;
            ItemInstance other;
            other.id = "0000000000000000000000000000cafe";
            InventorySnapshot inventory;
            inventory.backpack[3] = other;
            check(!rowboat_item_held(inventory, id), "an inventory without the item does not hold it");
            inventory.backpack[4] = rowboat;
            check(rowboat_item_held(inventory, id), "the item in the backpack is held");
            inventory.backpack.erase(4);
            inventory.resource_bags[EquipSlot::Back][7] = rowboat;
            check(rowboat_item_held(inventory, id), "the item in a worn resource bag is held");
            inventory.resource_bags.clear();
            inventory.equipment[EquipSlot::Primary] = rowboat;
            check(rowboat_item_held(inventory, id), "the item worn is held");
            inventory.equipment.clear();
            check(!rowboat_item_held(inventory, id), "the item gone from every place is not held");
        }
        // rowboat_owner_moved_away (net/boats/rowboat_item.h): a teleport puts the Rowboat away only past the
        // left-behind distance from the boat; a Grapple's pull of a few metres keeps it out.
        {
            const aoc::net::CharacterPosition boat{1000.0, 2000.0, 0.0};
            check(!rowboat_owner_moved_away({1200.0, 2000.0, 0.0}, boat, 10000.0), "a 2 m pull keeps the Rowboat");
            check(!rowboat_owner_moved_away({1000.0, 12000.0, 0.0}, boat, 10000.0), "exactly 100 m keeps it");
            check(rowboat_owner_moved_away({1000.0, 12001.0, 0.0}, boat, 10000.0), "past 100 m puts it away");
            check(rowboat_owner_moved_away({1000.0, 2000.0, 10001.0}, boat, 10000.0), "the height counts too");
            // The distance comes back with a true answer (the heartbeat logs it), measured in 3D, and a false one leaves it alone.
            double apart = -1.0;
            check(!rowboat_owner_moved_away({1000.0, 12000.0, 0.0}, boat, 10000.0, &apart) && apart == -1.0,
                  "a pull that keeps the Rowboat leaves the distance alone");
            check(rowboat_owner_moved_away({1000.0, 12001.0, 0.0}, boat, 10000.0, &apart) && apart == 10001.0,
                  "past 100 m hands back how far");
            check(rowboat_owner_moved_away({1000.0 + 6000.0, 2000.0 + 8000.0, 10000.0}, boat, 10000.0, &apart) &&
                      apart > 14142.0 && apart < 14143.0,
                  "that distance has the height in it");
        }
        std::cout << "test_boat_state: ok\n";
    } catch (const std::exception& error) {
        std::cerr << "test_boat_state: FAILED: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
