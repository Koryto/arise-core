// What a crate on the ground does to its row, at the places the server's source does it (#646, migration 190; the user's rule of 2026-11-01: "crates dont disapear, they should exist in
// the world, like a 12 hour timer" -- one clock of 12 hours from the moment the crate touched the ground, never restarted by a relog). CrateGround itself is driven with a recording sink in
// test_crate_ground, the rows in test_ground_crate_store and test_vehicle_crates; GameServer needs a database, so its call sites are pinned by reading the source (the way
// test_player_ashes_pins.cpp pins the ashes):
//   - a LAY (a drop, a logout, a death) writes the row as the companion of the inventory save that takes the crate off the back, and the crate stands in memory only after it; the three
//     roads to it all go through CarriedCrateTransfer::lay_down (features/inventory/net/carried_crate_transfer.h), whose sink's removal is GameServer::remove_carried_crate (the row is its
//     companion) and whose publication is GameServer::publish_carried_crate (the crate stands, on the clock of its row);
//   - a PICK-UP takes the row as the companion of the save that puts the crate on the back, and the crate leaves memory after it; a stale crate (GroundCrateGone) leaves memory too; a
//     memory-only picker's row is deleted FIRST, and a delete that fails refuses the pick-up;
//   - a BREAK-OPEN deletes the crate's row before it marks the crate cracked (a cracked crate lives in memory only, and its row would stand it whole again at the next start); a failed
//     delete refuses the break-open;
//   - EXPIRY goes through the one door out of memory (remove_dropped_crate, memory only) and then deletes the row, best effort;
//   - a despawning MULE's crates stand in memory first and get their rows in the mule's own transaction, with the bags stored without them (one commit: in its bag or in its row, never both);
//   - COLLECT CARGO takes the row in the transaction that stores the crate in the wagon (the `rows` companion, which was `{}`);
//   - the RESTORE is called once by start(), right after restore_loot_piles under the same gate, before the sockets and the threads; the rule of it is CrateGround's, and a crate stood
//     from its row is the row's: stored, with the deadline CrateGround made from the seconds the row has left;
//   - the relay's bodies forward to the stores, and the NetGUID key rule is one function;
//   - no other file adds a crate to the ground or lets one off it, so no road skips the row.
#include "tests/source_pins.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

int main() {
    using namespace source_pins;
    const std::filesystem::path root = AOC_REPO_ROOT;
    // The bodies are in the .cpp files since develop's split of the GameServer .inl files (b041b2ed8); the .inl files keep the declarations.
    const auto drop = without_comments(read_source(root / "src/net/game_server/crate_drop.cpp"));
    const auto caravans = without_comments(read_source(root / "src/net/game_server/caravans.cpp"));
    const auto callers = [&](std::string_view needle) { return source_pins::callers(root, needle); };

    // ---- LAY: the row is the companion of the save that takes the crate off the back ----
    // The removal and the publication are the two halves of the sink of CarriedCrateTransfer / CarriedCrateDrop, which own the lay: the removal writes the row, the publication stands the crate.
    const auto lay = squash(between(drop, "std::optional<aoc::items::InventorySnapshot> GameServer::remove_carried_crate(", "bool GameServer::publish_carried_crate(", "remove_carried_crate"));
    const auto publish = squash(between(drop, "bool GameServer::publish_carried_crate(", "void GameServer::release_carried_crate_allocation(", "publish_carried_crate"));
    pin(has(lay, "if (!commit_gate) { take_off_back(); return after; }") &&
            has(lay, "auto dropped = build_dropped_crate(request.item, request.owner_id, request.name, request.landing, request.allocation, request.guid_key, std::string(), request.died, true);"),
        "a crate is laid with a row unless its dropper's bags are memory only: the transfer asks the sink (memory_held) and hands the answer in as `commit_gate`", "remove_carried_crate does not build the crate stored when it has a commit gate");
    pin(has(lay, "postgres_inventory().with_companion( [&](aoc::storage::pg::Session& session) { postgres_inventory().lock_commit(session, request.owner_id); crate_ground_relay_.lay_row(session, dropped); }, take_off_back);") &&
            occurrences(lay, "lay_row(") == 1,
        "the crate's row is written as the companion of the inventory save that takes the crate off the back: on the back or in its row, never both, never neither",
        "remove_carried_crate does not write the row with with_companion(... lay_row(session, dropped) ..., take_off_back)");
    // The read-back after a removal whose outcome is unknown (CarriedCrateDrop's reread of the instance, which tries the owner's commit gate) is a try-lock: without the lock taken in the companion it always
    // succeeds, and a COMMIT still in flight is read as a rollback (the crate on the back, the row not there yet), a crate laid twice if it lands after.
    pin(occurrences(lay, "lock_commit(") == 1 && in_order(lay, "with_companion(", "lock_commit(session, request.owner_id);") && in_order(lay, "lock_commit(session, request.owner_id);", "lay_row(session, dropped);"),
        "the lay's companion takes the dropper's commit lock (the ashes' companion does the same) before it writes the row, so the read-back cannot mistake a COMMIT in flight for a rollback",
        "remove_carried_crate's companion does not take lock_commit(session, request.owner_id) before lay_row");
    pin(has(lay, "with_reason({aoc::storage::pg::ItemReason::CrateDrop}, [&] { return equipment_service().remove_item(request.owner_id, request.class_name, kBackpackStorage.capacity, request.item.id); });"),
        "the save the row goes with is the crate's removal from the back, under the CrateDrop reason of the item ledger", "the removal is not with_reason(CrateDrop, remove_item(... request.item.id))");
    pin(in_order(lay, "if (!commit_gate)", "with_companion(") && occurrences(lay, "take_off_back()") == 1,
        "a crate with no row (memory-only bags) is taken off the back without a companion, which a held transient inventory refuses", "remove_carried_crate does not branch on commit_gate before its companion");
    pin(!has(lay, "dropped_crates_") && !has(lay, "allocate_crate_block(") && !has(lay, "release_player_block("),
        "the removal puts nothing on the ground and takes no NetGUID block: the crate stands only when it is published, and the block is given back by the component", "remove_carried_crate touches the ground or the NetGUID blocks");
    // The memory-only question is one predicate: `commit_gate` is the transfer's `!memory_held(owner)` and the row's `stored` is `!bags_are_memory_only(owner)`; both ask the held transient inventory.
    pin(has(squash(between(drop, "bool GameServer::CarriedCrateTransferRelay::memory_held(", "std::optional<aoc::items::InventorySnapshot> GameServer::CarriedCrateTransferRelay::remove_crate(", "memory_held")), "return server.inventory_repository().holds(owner_id);"),
        "the transfer's memory-only question is the held transient inventory, as the row's (CrateGroundRelay::bags_are_memory_only)", "CarriedCrateTransferRelay::memory_held is not inventory_repository().holds(owner_id)");
    // The read-back of a removal whose COMMIT answer was lost: the removal's own row registers the crate (the row's insert, migration 190), so a crate that left the bags and is registered by a row of THIS
    // owner's is the committed removal's, and the drop is published; a registration anywhere else (another dropper's row, another owner's bags) is another writer's and stays unresolved.
    const auto ground_row = squash(between(drop, "bool GameServer::CarriedCrateTransferRelay::registered_as_ground_row(", "bool GameServer::CarriedCrateTransferRelay::nothing_committed(", "registered_as_ground_row"));
    pin(has(ground_row, "const auto row = server.crate_ground_relay_.find_row(request.item.id); return row && row->crate.dropped_by_id == request.owner_id; }"),
        "the transfer's 'registered by its own ground row' is the row under the crate's instance id laid by the request's owner", "CarriedCrateTransferRelay::registered_as_ground_row is not find_row(request.item.id) with dropped_by_id == request.owner_id");
    // PUBLISH: the crate stands once, after the removal, on the clock of the row it was removed with (found, not made again: a removal that was proven by a reread has the same row).
    pin(has(publish, "const bool stored_bags = !crate_ground_relay_.bags_are_memory_only(request.owner_id); if (stored_bags) row = crate_ground_relay_.find_row(request.item.id);") &&
            has(publish, "auto dropped = build_dropped_crate(request.item, request.owner_id, request.name, request.landing, request.allocation, request.guid_key, std::string(), request.died, row.has_value());"),
        "a published crate is stored when its row is there, and a crate whose row cannot be read is not published (the exception goes back to CarriedCrateDrop, which tries again)", "publish_carried_crate does not build the crate stored = its row found");
    pin(has(publish, "dropped.row_dropped_at = row->crate.row_dropped_at;") && has(publish, "dropped.expires_at = aoc::net::CrateGround::deadline(std::chrono::steady_clock::now(), row->remaining_seconds);"),
        "the crate stands on the row's drop and the seconds the row has left: one 12-hour clock from the moment it touched the ground", "publish_carried_crate does not take the row's drop and seconds left");
    pin(in_order(publish, "find_row(", "dropped_crates_.add(std::move(dropped));") && occurrences(publish, "dropped_crates_.add(") == 1 && in_order(publish, "dropped_crates_.add(std::move(dropped));", "return true;"),
        "the crate stands in memory after the row is read, once, and nothing can throw after it", "dropped_crates_.add comes before the row is read in publish_carried_crate, or there is more than one");
    pin(callers("carried_crate_transfer_.lay_down(") == std::vector<std::string>{"net/game_server/crate_drop.cpp"} && occurrences(drop, "carried_crate_transfer_.lay_down(") == 1 &&
            callers("remove_carried_crate(") == std::vector<std::string>{"net/game_server/crate_drop.cpp", "net/game_server/crate_drop.inl"},
        "a carried crate is laid down through CarriedCrateTransfer only: GameServer's drop calls lay_down (the logout and the death are the component's own), and the removal is called by the transfer's relay alone",
        "carried_crate_transfer_.lay_down( or remove_carried_crate( is called from another file, or from another place");
    const auto build = squash(between(drop, "aoc::world::DroppedCrate GameServer::build_dropped_crate(", "bool GameServer::mule_out_elsewhere(", "build_dropped_crate"));
    pin(has(build, "dropped.stored = stored;") &&
            has(build, "const double lies = aoc::world::dropped_crate_lifetime_seconds(crate_drop_settings(), mule_died); dropped.expires_at = now + std::chrono::milliseconds(static_cast<int64_t>(std::llround(lies * 1000.0)));"),
        "every crate is built with its row's state and one clock, dropped_crate_seconds from now", "build_dropped_crate does not set stored and the 12 hour deadline");

    // ---- one key rule: a crate's NetGUID block is made at one place, for a lay, a despawning mule's crate and the start's restore ----
    const auto block_rule = squash(between(drop, "aoc::net::CarriedCrateBlock GameServer::allocate_crate_block(", "void GameServer::restore_dropped_crates() {", "allocate_crate_block"));
    pin(callers("\"dropped-crate:") == std::vector<std::string>{"net/game_server/crate_drop.cpp"} && occurrences(drop, "\"dropped-crate:") == 1 && has(block_rule, "\"dropped-crate:") &&
            occurrences(drop, "++crate_guid_blocks_") == 1 && has(block_rule, "++crate_guid_blocks_"),
        "the key \"dropped-crate:<instance id>:<n>\" is formatted, and the count n taken, in allocate_crate_block and nowhere else in src/", "a \"dropped-crate: format string or ++crate_guid_blocks_ stands outside allocate_crate_block");

    // ---- the mule's crates: in memory first, their rows in the mule's own transaction ----
    const auto mule = squash(between(drop, "size_t GameServer::drop_mule_cargo(", "std::optional<uint64_t> GameServer::lay_wagon_crate(", "drop_mule_cargo"));
    pin(has(mule, "const bool rows = !crate_ground_relay_.bags_are_memory_only(id);") &&
            has(mule, "dropped_crates_.add(build_dropped_crate( crate, id, who, landing, block.block, block.key, fmt::format(\"saddle bag {} of {}\", bag + 1, mule_name), false, rows, mule_died));") &&
            occurrences(mule, "dropped_crates_.add(") == 1,
        "a despawning mule's crates are built stored unless their owner's bags are memory only (the sink says which), like a drop's", "drop_mule_cargo does not build its crates with stored = !crate_ground_relay_.bags_are_memory_only(id)");
    pin(has(mule, "block = allocate_crate_block(crate.id);") && occurrences(drop, "allocate_crate_block(") == 7,
        "a despawning mule's crate takes its block from the shared rule, as a lay does (crate_drop.cpp holds its definition, the carried crate's relay (a definition and its call), drop_mule_cargo's, lay_wagon_crate's, the world relic's and drop_ship_cargo's; the start's restore calls it from game_server.cpp)", "drop_mule_cargo does not call allocate_crate_block(crate.id)");
    pin(has(mule, "added.mule_lost = lost;") && in_order(mule, "dropped_crates_.add(build_dropped_crate(", "added.mule_lost = lost;") && in_order(mule, "added.mule_lost = lost;", "ground_rows = ["),
        "a despawning mule's crate has its flags (mule_died from the build, mule_lost here) set in memory before its row is made: the row is CrateGround::to_row of the crate in memory",
        "drop_mule_cargo does not set mule_lost on the crate before the rows are written");
    pin(has(mule, "const auto with_rows = world::mule_ground_rows(before, laid, rows);") && has(mule, "crate_ground_relay_.lay_row(session, *laid_crate);") && occurrences(mule, "lay_row(") == 1 &&
            has(mule, "auto* laid_crate = dropped_crates_.find(serials[bag]);") && !has(mule, "lock_commit(") && has(mule, "if (!with_rows[bag]) continue;"),
        "the row of each crate that leaves its bag is written by the relay's lay_row (the same as a drop's) and of no crate that stays in it", "drop_mule_cargo does not write the rows of mule_ground_rows with lay_row");
    pin(has(mule, "stored = stored_.store_mule_cargo_emptied(id, mule_item, emptied, ground_rows);") && occurrences(mule, "store_mule_cargo_emptied(") == 1 && in_order(mule, "ground_rows = [", "store_mule_cargo_emptied("),
        "the rows are the companion of the one store that empties the bags: ONE transaction, the crate in its bag or in its row, never both, never neither", "drop_mule_cargo does not hand the rows to store_mule_cargo_emptied");
    pin(in_order(mule, "dropped_crates_.add(", "store_mule_cargo_emptied(") && in_order(mule, "store_mule_cargo_emptied(", "emptied_bags_read(") && in_order(mule, "emptied_bags_read(", "case world::EmptiedBagsRead::Unknown:"),
        "memory first (nobody has seen the crate), then the transaction, then the read of a store whose outcome is unknown", "drop_mule_cargo does not lay in memory, store, then judge an unknown store");
    pin(!has(mule, "remove_row(") && !has(mule, "ground_crate_store_") && has(mule, "remove_dropped_crate(serials[bag], fmt::format(\"{}'s mule {} could not be stored with saddle bag {} \""),
        "a crate put back leaves memory only: a refused store wrote no row (one transaction) and an unknown one is left to the next start, which finds the crate in its bag row or in its ground row",
        "drop_mule_cargo deletes a row where it puts a crate back");
    pin(has(mule, "bag row or in their ground row, and the next start decides"),
        "an unknown store says where the crates are: in their bag row or in their ground row, the next start decides", "drop_mule_cargo's unknown-store text does not say where the crates are");

    // ---- PICK-UP: the row is the companion of the save that puts the crate on the back ----
    const auto pickup = squash(between(drop, "void GameServer::finish_crate_pickup(", "const aoc::commodity_crates::CrateLootCatalog& GameServer::crate_loot() {", "finish_crate_pickup"));
    pin(has(pickup, "const auto write = crate_ground_.pickup_write(crate->stored, id);"), "how the pick-up writes the row is CrateGround's call: from whether the crate has one and whether the picker's bags can run a companion",
        "finish_crate_pickup does not ask crate_ground_.pickup_write(crate->stored, id)");
    pin(has(pickup, "postgres_inventory().with_companion( [&](aoc::storage::pg::Session& session) { aoc::items::PostgresInventoryRepository::lock_commit(session, id); aoc::storage::pg::GroundCrateStore::take(session, crate->item.id); }, place);") &&
            occurrences(pickup, "GroundCrateStore::take(") == 1,
        "the crate's row is taken as the companion of the inventory save that puts it on the back", "finish_crate_pickup does not take the row with with_companion(... GroundCrateStore::take ..., place)");
    // The same gate as the lay's: CrateGround::after_failed_pickup reads the picker's bags back with resync_after_commit, which finds the row still there (a refusal) while the COMMIT that is taking
    // it is still in flight, unless the companion holds the picker's lock until the transaction ends.
    pin(occurrences(pickup, "lock_commit(") == 1 && in_order(pickup, "with_companion(", "lock_commit(session, id);") && in_order(pickup, "lock_commit(session, id);", "GroundCrateStore::take(session, crate->item.id);"),
        "the pick-up's companion takes the picker's commit lock before it takes the row, so the read-back cannot report a refusal for a pick-up whose COMMIT is still in flight",
        "finish_crate_pickup's companion does not take PostgresInventoryRepository::lock_commit(session, id) before GroundCrateStore::take");
    pin(occurrences(drop, "with_companion(") == 2 && occurrences(drop, "lock_commit(session, id);") == 1 && occurrences(drop, "lock_commit(session, request.owner_id);") == 1,
        "crate_drop.cpp has two companions of a character's inventory save, the lay's and the pick-up's, and both take the commit lock", "crate_drop.cpp has a with_companion that takes no lock_commit, or a lock_commit that is not in one");
    pin(has(pickup, "const auto place = [&] { postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Pickup}, [&] { grant = equipment_service().place_equipped(") && occurrences(pickup, "place_equipped(") == 1,
        "the save the row goes with is the one place_equipped, under the Pickup reason", "place_equipped is not the one save under with_reason(Pickup)");
    pin(has(pickup, "auto verdict = write == aoc::net::PickupWrite::WithTake ? crate_ground_.after_failed_pickup(ex, crate->item.id, id) : row_stale ? aoc::net::PickupVerdict::Gone : aoc::net::PickupVerdict::Refused;"),
        "a pick-up that threw is read back by CrateGround when a row was in the transaction, and a memory-only picker's stale crate (no row of its drop) is Gone as a take over a missing row is", "finish_crate_pickup does not use after_failed_pickup, or does not say Gone for row_stale");
    pin(has(pickup, "if (gone) remove_dropped_crate(serial,") && in_order(pickup, "if (gone) remove_dropped_crate(serial,", "remove_dropped_crate(serial, \"picked up by \" + who);") && occurrences(pickup, "remove_dropped_crate(") == 2,
        "a crate whose row is gone leaves memory (it was stale), and a crate picked up leaves it after the write: the two ways out of memory, nothing else", "finish_crate_pickup lets a crate off the ground at another place");
    // A memory-only picker has no companion to carry the take: the row of the crate's own drop goes FIRST, in a statement of its own, and a delete that failed (or whose outcome is not known) refuses
    // the pick-up through the one refusal below, the crate staying on the ground with its row. The old order (place, then a best-effort delete) left a stale row beside a crate on a back.
    pin(has(pickup, "else { if (write == aoc::net::PickupWrite::RowFirst) { const auto first = crate_ground_.take_row_first(crate->item.id, crate->row_dropped_at); row_kept = first == aoc::net::RowFirstVerdict::Refused; row_stale = first == aoc::net::RowFirstVerdict::Gone; if (row_kept) throw std::runtime_error(\"the crate's row could not be deleted, so it stays on the ground\"); if (row_stale) throw std::runtime_error(\"the crate has no row of its drop any more\"); row_taken = true; } place(); }") &&
            occurrences(pickup, "take_row_first(") == 1 && occurrences(pickup, "place();") == 1 && in_order(pickup, "take_row_first(", "place();"),
        "a memory-only picker's row, of the crate's own drop, is deleted BEFORE the crate is placed, a delete that failed throws into the pick-up's refusal, and a crate with no row of its drop (stale) throws into the Gone one", "the RowFirst delete is gone, does not name the drop, does not come before place(), or does not tell a stale crate from a kept row");
    pin(!has(pickup, "RowAfter") && !has(pickup, "remove_row(") && in_order(pickup, "} catch (const std::exception& ex) {", "remove_dropped_crate(serial, \"its row is gone; picked up by another or removed\"); return; } } aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, grant.inventory);"),
        "no row is deleted after the place: the one refusal returns before the client is told, and nothing but the first delete touches a memory-only picker's row", "finish_crate_pickup deletes a row after the place, or the refusal does not return before the client's Add");
    pin(has(pickup, "row_kept ? std::string(\"The pick-up was interrupted.\")") && has(pickup, "if (row_taken) { crate->stored = false; crate->row_dropped_at = 0;") && in_order(pickup, "row_taken = true;", "if (row_taken) {"),
        "a pick-up refused for a row that could not be deleted says so (not that the back is full), and a crate whose row is gone but whose place failed is a memory-only crate from then on", "finish_crate_pickup's refusal for a kept row, or its memory-only crate after a failed place, is gone");

    // ---- BREAK-OPEN: the crate's row is deleted BEFORE it is cracked ----
    // A cracked crate is emptied by its looter and lives in memory only: a row it kept would stand it whole again at the next start, to be looted twice. A delete that failed (or whose outcome is not
    // known) refuses the break-open, the crate stays whole with its row.
    const auto crack = squash(between(drop, "void GameServer::finish_crate_break_open(", "\n}", "finish_crate_break_open"));
    pin(has(crack, "const auto cracking = crate_ground_.before_crack(crate->stored, crate->item.id, crate->row_dropped_at); if (cracking == aoc::net::CrackVerdict::Gone) { send_crate_channeling(cs, client_key, *crate, Codec::kChannelFinished, Codec::kBreakOpenZone); refuse_crate_pickup(cs, client_key, who, std::string(aoc::world::crate_pickup_callout(aoc::world::CratePickupRefusal::Gone)), \"breaking it open: its row is gone (another pick-up got there first, or it was removed), so the crate leaves the ground\"); remove_dropped_crate(serial, \"its row is gone; found when it was broken open\"); return; } if (cracking == aoc::net::CrackVerdict::Refused) { send_crate_channeling(cs, client_key, *crate, Codec::kChannelFinished, Codec::kBreakOpenZone); refuse_crate_pickup(cs, client_key, who, \"The break-open was interrupted.\", \"breaking it open: its row could not be deleted, so the crate stays whole\"); return; } crate->stored = false; crate->row_dropped_at = 0; crate->cracked = true;") &&
            occurrences(crack, "before_crack(") == 1 && occurrences(crack, "remove_dropped_crate(") == 1 && occurrences(drop, "cracked = true;") == 1,
        "a crate's row is deleted (CrateGround::before_crack) before the crate is marked cracked, a refused delete ends the break-open with the crate whole, a stale crate (no row of its drop) leaves the ground and is not cracked, and a cracked crate is a memory-only one (stored = false)",
        "finish_crate_break_open does not ask before_crack before it sets cracked, or does not refuse, or does not take a stale crate off the ground, or leaves stored set");
    pin(in_order(crack, "before_crack(", "crate->cracked = true;") && in_order(crack, "crate->cracked = true;", "send_crate_loot_window(cs, client_key, *crate, false)") && !has(crack, "remove_row("),
        "the row is gone before anything of the break-open is shown to a client, and the break-open deletes through the component only", "finish_crate_break_open tells a client before it deletes the row, or deletes it by itself");

    // ---- EXPIRY: memory first through the one door, then the row ----
    const auto door = squash(between(drop, "void GameServer::remove_dropped_crate(uint64_t serial, const std::string& why) {", "void GameServer::tick_dropped_crates() {", "remove_dropped_crate"));
    pin(!has(door, "crate_ground_") && !has(door, "ground_crate_store_"), "remove_dropped_crate is the door out of memory and nothing else: it touches no row", "remove_dropped_crate reaches the row");
    const auto tick = squash(between(drop, "void GameServer::tick_dropped_crates() {", "const bool views_due", "tick_dropped_crates"));
    pin(has(tick, "const std::string row = expired && expired->stored ? expired->item.id : std::string();") &&
            has(tick, "const int64_t row_dropped_at = expired && expired->stored ? expired->row_dropped_at : 0;") &&
            has(tick, "const char* why = expired && expired->emptied ? \"broken open and emptied\" : \"its time on the ground is up\";") &&
            in_order(tick, "remove_dropped_crate(serial, why);", "if (!row.empty()) crate_ground_.remove_row(row, row_dropped_at, why);"),
        "a crate whose time is up (a cracked one emptied, 1 s on, as well) leaves memory, then the row of ITS drop is deleted, best effort (a row that stays is past its time and the next start deletes it; the row a later drop of the same id wrote is not touched)",
        "tick_dropped_crates does not delete the row of the crate's drop after remove_dropped_crate");
    pin(occurrences(drop, "crate_ground_.remove_row(") == 1 && occurrences(drop, "remove_row(row, row_dropped_at,") == 1 && occurrences(drop, "take_row_first(crate->item.id, crate->row_dropped_at)") == 1 &&
            occurrences(drop, "before_crack(crate->stored, crate->item.id, crate->row_dropped_at)") == 1,
        "the three deletes of a row -- the expiry's (best effort), a memory-only picker's (first), a break-open's (before the crack) -- all name the drop: no delete by instance id alone", "crate_drop.cpp deletes a row without naming the drop");

    // ---- COLLECT CARGO: the row goes in the wagon's transaction ----
    const auto collect = squash(between(caravans, "aoc::net::CrateStored GameServer::caravan_collect_store(", "bool GameServer::handle_caravan_collect_request(", "caravan_collect_store"));
    pin(has(collect, "rows = [this, row = *ground_row](aoc::storage::pg::Session& session) { aoc::storage::pg::GroundCrateStore::take(session, row); };") && has(collect, "store_vehicle_crates_with_rows(id, vehicle_guid, next, rows)"),
        "Collect Cargo takes the crate's row in the transaction that stores the crate in the wagon: the `rows` companion, no longer `{}`", "caravan_collect_store does not pass the take of the row");

    // ---- RESTORE: once at the start, where the loot piles are restored, before any client or thread ----
    const auto server = without_comments(read_source(root / "src/net/game_server/game_server.cpp"));
    const auto piles = without_comments(read_source(root / "src/net/game_server/loot_piles.cpp"));
    const std::string gate = "if (!config_.native_mode || is_relay_mode()) return;";
    const auto start = squash(between(server, "bool GameServer::start() {", "thread_ = std::thread([this]() { run_loop(); });", "start"));
    pin(occurrences(start, "restore_dropped_crates();") == 1 && has(start, "restore_loot_piles(); restore_dropped_crates();"),
        "start() restores the crates on the ground once, right after the loot piles", "start() does not call restore_dropped_crates() right after restore_loot_piles()");
    pin(in_order(start, "restore_dropped_crates();", "init_sockets();"),
        "the crates stand before the sockets are made, so before any client can connect, and before run_loop and combat_loop (the end of the stretch read) start", "restore_dropped_crates() comes after init_sockets()");
    pin(occurrences(server, "restore_dropped_crates(") == 1 && callers("restore_dropped_crates(") == std::vector<std::string>{"net/game_server/crate_drop.cpp", "net/game_server/crate_drop.inl", "net/game_server/game_server.cpp"},
        "nobody but start() calls the restore", "restore_dropped_crates( is called from another file or place");
    const auto loot_restore = squash(between(piles, "void GameServer::restore_loot_piles() {", "GameServer::LootPileEntry* GameServer::find_loot_pile_by_container(", "restore_loot_piles"));
    pin(has(loot_restore, "void GameServer::restore_loot_piles() { " + gate + " "), "the gate the crates follow: native mode, not a relay", "restore_loot_piles' gate is no longer its first statement");
    const auto restore = squash(between(drop, "void GameServer::restore_dropped_crates() {", "std::optional<aoc::items::InventorySnapshot> GameServer::remove_carried_crate(", "restore_dropped_crates"));
    pin(has(restore, "void GameServer::restore_dropped_crates() { " + gate + " "), "restore_dropped_crates is under restore_loot_piles' gate: a native-world default must not change replay or relay startup",
        "restore_dropped_crates does not open with the gate of restore_loot_piles");
    pin(has(restore, "crate_ground_.restore(std::chrono::steady_clock::now());") && occurrences(restore, "restore(") == 1 && !has(restore, "dropped_crates_") && !has(restore, "ground_crate_store_") && !has(restore, "client_mu_"),
        "the rule is CrateGround's, once, on the steady clock the deadlines are made from; the function touches neither the ground nor the table, and takes no lock (no thread runs yet)",
        "restore_dropped_crates is more than crate_ground_.restore(steady now)");
    const auto stand = squash(between(server, "bool GameServer::CrateGroundRelay::stand(", "#endif", "CrateGroundRelay::stand"));
    pin(!has(stand, "stored =") && !has(stand, "expires_at ="),
        "a crate stood from its row is the row's: stored (ground_row_of), with the deadline CrateGround made from the seconds the row has left; stand sets neither again", "CrateGroundRelay::stand sets stored or expires_at");

    // ---- no road skips the row: the ground has two doors in and one out ----
    // The two that carry no row have no bag to write it in: a killed wagon's crate (lay_wagon_crate) and a relic spawned in the world (tick_relic_world_spawns), both built stored = false.
    pin(callers("dropped_crates_.add(") == std::vector<std::string>{"net/game_server/crate_drop.cpp", "net/game_server/game_server.cpp"} && occurrences(drop, "dropped_crates_.add(") == 5 &&
            occurrences(drop, "\"relic world spawn\", false, false))") == 1 && occurrences(drop, "wagon.owner_name), false, false));") == 1 &&
            occurrences(drop, "fmt::format(\"tank {} of {}\", fish.tank_slot, boat.name), false, rows));") == 1,
        "a crate is added to the ground at six places: a carried crate's publication (with its row, or without it for memory-only bags), a despawning mule and a sunk ship (with rows), a killed wagon's and a world relic (memory only, no bag to hold a row) in crate_drop.cpp, and the start's restore (CrateGroundRelay::stand)", "dropped_crates_.add( is called from another file or place");
    pin(callers("dropped_crates_.remove(") == std::vector<std::string>{"net/game_server/crate_drop.cpp"} && occurrences(drop, "dropped_crates_.remove(") == 1,
        "a crate leaves the ground at one place, remove_dropped_crate", "dropped_crates_.remove( is called from another file or place");
    pin(callers("remove_dropped_crate(") == std::vector<std::string>{"net/game_server/crate_drop.cpp", "net/game_server/crate_drop.inl", "net/game_server/game_server.h"},
        "remove_dropped_crate is called by crate_drop.cpp (crate_drop.inl declares it) and by the Collect relay's lift (game_server.h) only", "remove_dropped_crate( is called from another file");

    // ---- the relay and the key rule, where the component expects them ----
    {
        const auto relay = squash(between(server, "bool GameServer::CrateGroundRelay::bags_are_memory_only(", "#endif", "CrateGroundRelay"));  // the end of region 3, where the relay's bodies are the last
        pin(has(squash(between(server, "bool GameServer::bags_are_memory_only(", "bool GameServer::PlayerAshesRelay::bags_are_memory_only(", "bags_are_memory_only")), "return transient_inventories_ && transient_inventories_->holds(char_id);"),
            "the memory-only question is the held transient inventory (a bot), asked in one place (GameServer::bags_are_memory_only)");
        pin(has(relay, "return server.bags_are_memory_only(char_id);") && has(squash(between(server, "bool GameServer::PlayerAshesRelay::bags_are_memory_only(", "uint8_t GameServer::PlayerAshesRelay::corruption_tier(", "bags_are_memory_only")), "return server.bags_are_memory_only(char_id);"),
            "the crate ground's relay asks it as the ashes' relay does, from that one place");
        pin(has(relay, "return aoc::net::CharacterPersistence::nothing_committed(error);"), "nothing_committed is the server's verdict, not a copy of it");
        pin(has(relay, "dynamic_cast<const aoc::storage::pg::GroundCrateGone*>(&error) != nullptr"), "row_gone is the store's own exception");
        pin(has(relay, "if (!server.postgres_inventory().resync_after_commit(char_id)) throw aoc::storage::pg::DatabaseError("),
            "the resync waits for a COMMIT in flight and throws while one is, as the ashes' relay does");
        pin(has(relay, "server.ground_crate_store_.find(instance_id)") && has(relay, "server.ground_crate_store_.remove(instance_id, dropped_at)") && has(relay, "server.ground_crate_store_.load()"),
            "find_row, remove_row and load_rows are the store's find, remove (of one drop) and load");
        pin(has(relay, "const auto block = server.allocate_crate_block(crate.item.id);") && has(relay, "server.dropped_crates_.add(std::move(crate))"),
            "a crate is stood under the same NetGUID key rule a laid crate has, and added to the ground");
        // The key rule is one function: a crate laid down asks it, and it holds the format.
        pin(has(block_rule, "fmt::format(\"dropped-crate:{}:{}\", instance_id, ++crate_guid_blocks_)") && has(block_rule, "allocate_player_block(key)"), "the key rule is in allocate_crate_block");
        const auto transfer_block = squash(between(drop, "aoc::net::CarriedCrateBlock GameServer::CarriedCrateTransferRelay::allocate_crate_block(", "bool GameServer::CarriedCrateTransferRelay::in_world(", "allocate_crate_block"));
        pin(has(transfer_block, "return server.allocate_crate_block(crate.id);") && !has(transfer_block, "dropped-crate:") && !has(transfer_block, "crate_guid_blocks_"),
            "a carried crate takes its block from the shared rule and holds no copy of it");
        // The lay's companion: the row is CrateGround's row of the crate, written for CrateGround's seconds on the database's clock; the rule of both is the component's (driven in
        // test_crate_ground), the relay only forwards. A crate read from its row is a stored one, which CrateGround::from_row sets.
        pin(has(relay, "crate.row_dropped_at = aoc::storage::pg::GroundCrateStore::insert(session, aoc::net::CrateGround::to_row(crate), aoc::net::CrateGround::row_seconds(crate, server.crate_drop_settings()));") &&
                occurrences(relay, "GroundCrateStore::insert(") == 1,
            "lay_row inserts CrateGround's row of the crate for CrateGround's seconds, measured on the database's clock, and the crate keeps the drop the insert returned");
        pin(has(relay, "return aoc::net::CrateGround::from_row(std::move(*row));") && has(relay, "out.push_back(aoc::net::CrateGround::from_row(std::move(row)));") && occurrences(relay, "from_row(") == 2,
            "find_row and load_rows hand the component the crate CrateGround::from_row makes of a row: a stored one, which keeps the drop its row is");
        pin(!has(server, "ground_row_of(") && !has(server, "ground_crate_row_of(") && !has(server, "dropped_crate_seconds") && !has(server, "GroundCrateRow row;") && !has(server, ".died = row.died"),
            "GameServer holds no copy of the rule that turns a crate into a row and back, nor of the row's clock: they are CrateGround's, where a test drives them");
    }

    // ---- No crate opens for a client whose world is loading (client round of 2026-11-23: opened during the login hold, the crate fell out of the client's world) ----
    {
        const auto views = squash(between(drop, "void GameServer::tick_crate_views(", "for (const auto serial : close)", "tick_crate_views"));
        pin(has(views, "const bool world_loading = cs.teleport && cs.teleport->world_may_be_loading();") &&
                has(views, "} else if (view != cs.crate_drop.views.end() || aoc::world::crate_opens_for(crate, distance, world_object_radius_cm_, world_loading)) {") &&
                occurrences(views, "open.push_back(serial);") == 1,
            "a crate a client does not have yet opens only where crate_opens_for says so, with the client's own teleport or login hold as its loading world",
            "tick_crate_views opens a fresh crate without asking crate_opens_for, or does not hand it PlayerTeleport::world_may_be_loading");
    }

    std::puts("test_crate_ground_pins: all pins hold");
    return 0;
}
