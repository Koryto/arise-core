// The item ledger in the database (migration 84, docs/item-ledger.md): item.replace_inventory books the movements
// between the stored inventory and the saved one into item.ledger_entries, inside the save's one statement, with the
// caller's reason (PostgresInventoryRepository::with_reason); the rows it books are the ones the C++ reading of the
// same difference (items/inventory_ledger.h, movements()) gives, across every container, the quest storage (migration
// 82's container 3) among them, which is booked as quest:<slot>, a place of its own; a save that changes nothing books
// nothing; one instance in two slots is refused and nothing is written; a direct call whose p_items names one instance
// or one slot twice is refused (23505) and leaves the revision, the inventory, the registry and the ledger as they
// were; a save refused with AR002 books nothing; the rows outlive their character; and item.ledger_entries refuses
// UPDATE, DELETE and TRUNCATE (AR003), even to its owner.
//
// Needs the operator's database: set AOC_DATABASE_URL to run it. It works in a database of its own
// (aoc::test::OwnDatabase, pg_test_schema.h). Every check throws rather than assert()s, so a failed one still leaves
// through OwnDatabase's destructor, which drops the database.
#include "tests/pg_test_schema.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/schema.h"

#include <cstdlib>
#include <exception>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::storage::pg;
using namespace aoc::items;

namespace {

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

template <class F>
std::string sqlstate_of(F&& action) {
    try {
        action();
    } catch (const DatabaseError& error) {
        return error.sqlstate().empty() ? "?" : error.sqlstate();
    }
    return "";
}

template <class F>
bool refused_as_invalid(F&& action) {
    try {
        action();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

std::string id_of(uint64_t n) {
    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::setw(32) << n;
    return out.str();
}

// The one item every test row is, its variation 0.
constexpr uint32_t kWareItem = 0x3001;

ItemInstance ware(uint64_t n, uint32_t quantity = 1) {
    return ItemInstance{id_of(n), {kWareItem, 0}, ItemCreationState{1, 100.0f, 777}, quantity};
}

int64_t count(Database& database, const std::string& statement, const Parameters& values = {}) {
    return database.session().exec(statement, values).integer(0, 0);
}

// One row of the ledger as "instance quantity from>to reason", the reason "-" when NULL, in the order booked.
std::string rows_of(Database& database, const std::string& character) {
    const auto rows = database.session().exec(
        "select instance_id, quantity, moved_from, moved_to, coalesce(reason, '-') from item.ledger_entries"
        " where character_id = $1 order by id",
        {character});
    std::string out;
    for (int row = 0; row < rows.rows(); ++row) {
        if (!out.empty()) out += "; ";
        out += rows.text(row, 0).substr(28) + " " + rows.text(row, 1) + " " + rows.text(row, 2) + ">" +
               rows.text(row, 3) + " " + rows.text(row, 4);
    }
    return out;
}

// Everything an item.replace_inventory call could change, as one string: the character's header row and every column
// of its rows, whole; the ledger's size, last id and a digest of every row; the registry's size and a digest of every row.
std::string state_of(Database& database, const std::string& character) {
    return database.session()
        .exec("select concat_ws(' | ',"
              " (select h::text from item.inventories h where h.character_id = $1),"
              " (select string_agg(r::text, ', ' order by r.container, r.bag_slot, r.slot)"
              "    from item.inventory_items r where r.character_id = $1),"
              " (select count(*) || '/' || coalesce(max(l.id), 0) || '/' ||"
              "         md5(coalesce(string_agg(l::text, ',' order by l.id), '')) from item.ledger_entries l),"
              " (select count(*) || '/' || md5(coalesce(string_agg(x::text, ',' order by x::text), ''))"
              "    from item.instances x))",
              {character})
        .text(0, 0);
}

// One p_items record in the server's own JSON shape, every key PostgresInventoryRepository's items_json spells, in the
// backpack unless `container` names another (2 a resource bag, 3 the quest storage); `bag_slot` is meaningless outside
// the resource bags and only varied to spell one slot two ways. The item is ware()'s: kWareItem, and its creation
// state, so a record for a stored instance changes nothing but what the caller varies.
std::string record(uint32_t slot, uint64_t instance, uint32_t quantity, uint32_t bag_slot = 0, uint32_t container = 0) {
    return "{\"container\":" + std::to_string(container) + ",\"bag_slot\":" + std::to_string(bag_slot) +
           ",\"slot\":" + std::to_string(slot) +
           ",\"instance_id\":\"" + id_of(instance) + "\",\"item_id\":" + std::to_string(kWareItem) + ",\"variation_id\":0,\"quantity\":" +
           std::to_string(quantity) +
           ",\"quality\":1,\"durability\":100,\"creation_time\":777,\"crate_guid\":null,"
           "\"node_purchased_from\":null,\"custom_data\":null}";
}

// The rows booked after `from_id` as the C++ movements() spells them, in the order booked.
std::vector<LedgerMovement> booked_after(Database& database, const std::string& character, int64_t from_id) {
    const auto rows = database.session().exec(
        "select instance_id, item_id::text, variation_id::text, quantity, moved_from, moved_to from item.ledger_entries"
        " where character_id = $1 and id > $2::bigint order by id",
        {character, std::to_string(from_id)});
    std::vector<LedgerMovement> out;
    for (int row = 0; row < rows.rows(); ++row)
        out.push_back({rows.text(row, 0),
                       {std::stoull(rows.text(row, 1)), std::stoull(rows.text(row, 2))},
                       rows.integer(row, 3), rows.text(row, 4), rows.text(row, 5)});
    return out;
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_item_ledger_db: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    try {
        const aoc::test::OwnDatabase owned(url, "aoc_test_item_ledger_db");
        Database database(owned.url());
        apply_schema(database);
        for (const char* id : {"anna", "bert"}) database.session().exec("insert into characters (id) values ($1)", {id});
        PostgresInventoryRepository repository(database);

        // The first save books every stack as appearing, with the reason the caller gave.
        InventorySnapshot anna;
        anna.owner_id = "anna";
        anna.class_name = "Fighter";
        anna.backpack_capacity = 10;
        anna.backpack.emplace(0, ware(1, 5));
        anna.backpack.emplace(1, ware(2));
        repository.with_reason({ItemReason::Pickup}, [&] { anna.revision = repository.save_from(anna, 0); });
        check(rows_of(database, "anna") == "0001 5 >backpack:0 pickup; 0002 1 >backpack:1 pickup",
              "the first save books both stacks as appeared: " + rows_of(database, "anna"));
        const auto at = database.session().exec("select count(distinct at) from item.ledger_entries").integer(0, 0);
        check(at == 1, "every row of one save carries the save's time");
        std::cout << "  [ok] a first save books what appeared, with its reason\n";

        // The same items again: nothing moved, nothing booked. The revision still moves (the function's own rule).
        anna.revision = repository.save_from(anna, anna.revision);
        check(count(database, "select count(*) from item.ledger_entries") == 2, "an unchanged save books nothing");
        std::cout << "  [ok] an unchanged save books nothing\n";

        // A move, a stack that shrank, and one that left; no reason given, so 'unspecified'.
        anna.backpack.erase(0);
        anna.backpack.emplace(4, ware(1, 3));
        anna.backpack.erase(1);
        anna.revision = repository.save_from(anna, anna.revision);
        check(rows_of(database, "anna") ==
                  "0001 5 >backpack:0 pickup; 0002 1 >backpack:1 pickup; 0001 -2 backpack:0>backpack:4 unspecified; "
                  "0002 -1 backpack:1> unspecified",
              "the move with its shrink and the departure are booked: " + rows_of(database, "anna"));
        std::cout << "  [ok] moves, shrinks and departures are booked with signed quantities\n";

        // An unconditional save() books against what is stored, not against what the caller loaded.
        InventorySnapshot fresh = anna;
        fresh.backpack.emplace(2, ware(3));
        repository.save(fresh);
        anna = *repository.load("anna");
        check(rows_of(database, "anna").ends_with("0003 1 >backpack:2 unspecified"), "save() books the new stack");
        std::cout << "  [ok] save() books like save_from\n";

        // One instance in two slots: refused before anything is written.
        const auto before = count(database, "select count(*) from item.ledger_entries");
        const auto revision = count(database, "select revision from inventories where character_id = 'anna'");
        InventorySnapshot doubled = anna;
        doubled.backpack.emplace(7, ware(3));
        check(refused_as_invalid([&] { repository.save_from(doubled, anna.revision); }),
              "one instance in two slots is refused");
        check(count(database, "select count(*) from item.ledger_entries") == before &&
                  count(database, "select revision from inventories where character_id = 'anna'") == revision,
              "the refused save wrote neither ledger rows nor inventory");
        std::cout << "  [ok] one instance in two slots is refused, nothing written\n";

        // A stale save (AR002) books nothing: the ledger and the inventory roll back together.
        InventorySnapshot stale = anna;
        stale.backpack.emplace(8, ware(9));
        check(sqlstate_of([&] { repository.save_from(stale, anna.revision - 1); }) == kStaleRevision,
              "a save from an old revision is refused with AR002");
        check(count(database, "select count(*) from item.ledger_entries") == before,
              "the refused save booked nothing");
        std::cout << "  [ok] a stale save books nothing\n";

        // The companion's failure rolls the ledger back with the inventory: one transaction.
        InventorySnapshot companioned = anna;
        companioned.backpack.emplace(8, ware(10));
        check(sqlstate_of([&] {
                  repository.with_companion(
                      [](Session& session) { session.exec("select 1/0"); },
                      [&] { repository.save_from(companioned, anna.revision); });
              }) == "22012",  // division_by_zero: the companion's own `select 1/0`, not the ledger
              "a failing companion fails the save");
        check(count(database, "select count(*) from item.ledger_entries") == before,
              "the failed companion's save booked nothing");
        std::cout << "  [ok] the ledger commits with the save's companion or not at all\n";

        // The function is the write boundary, and a direct caller never meets require_unique_instances: p_items that
        // names one instance twice, or one slot twice, is refused by the function itself (23505), by the rule the
        // message names, and nothing changes -- not the header, a row, the registry or the ledger. The refusal comes
        // before the revision check: given a stale revision as well, the same payload is still the duplicate's 23505,
        // not AR002 (a check placed after the lock and the revision would answer AR002 here).
        // Stored now: 0001 x3 at backpack:4, 0003 x1 at backpack:2.
        {
            const auto direct = [&](const std::string& items, int64_t behind = 0) -> std::string {
                const auto stored = count(database, "select revision from item.inventories where character_id = 'anna'");
                try {
                    database.session().exec(
                        "select item.replace_inventory('anna', $1::bigint, 'Fighter', 10, false, $2::jsonb, 'consume')",
                        {std::to_string(stored - behind), items});
                } catch (const DatabaseError& error) {
                    return error.sqlstate() + " " + error.what();
                }
                return "";
            };
            const auto unchanged = state_of(database, "anna");
            const std::string twice_1 = "holds instance " + id_of(1) + " twice";
            const std::string twice_4 = "holds slot backpack:4 twice";
            struct Case {
                std::string what, items, refusal;
            };
            const std::vector<Case> ambiguous{
                // one instance twice in its own slot, two counts: the row would take one, the ledger both (the
                // instance rule answers first)
                {"one instance twice in one slot", "[" + record(4, 1, 6) + "," + record(4, 1, 7) + "," + record(2, 3, 1) + "]",
                 twice_1},
                // a second instance in a taken slot: the INSERT would skip it, the ledger book it
                {"two instances in one slot", "[" + record(4, 1, 3) + "," + record(4, 0x77, 9) + "," + record(2, 3, 1) + "]",
                 twice_4},
                // the same, the slot spelled with another bag_slot: the key holds both rows, the server loads one
                {"two instances in one slot, two spellings",
                 "[" + record(4, 1, 3) + "," + record(4, 0x77, 9, 1) + "," + record(2, 3, 1) + "]", twice_4},
                // one instance in two slots, which the repository refuses before the call
                {"one instance in two slots", "[" + record(4, 1, 3) + "," + record(5, 1, 3) + "," + record(2, 3, 1) + "]",
                 twice_1},
            };
            for (const auto& [what, items, refusal] : ambiguous) {
                for (const int64_t behind : {0, 1}) {
                    const auto label = what + (behind ? " (stale revision)" : "");
                    const auto refused = direct(items, behind);
                    check(refused.starts_with("23505 ") && refused.find(refusal) != std::string::npos,
                          label + ": refused with 23505 '" + refusal + "', got '" + refused + "'");
                    check(state_of(database, "anna") == unchanged,
                          label + ": nothing changed: " + state_of(database, "anna") + " vs " + unchanged);
                }
            }
            // The stale revision alone is AR002, so the cases above did reach the point a later check would refuse.
            check(direct("[" + record(4, 1, 3) + "," + record(2, 3, 1) + "]", 1).starts_with("AR002 "),
                  "the stale revision alone is AR002");
            // The same function, given a payload that names each once, still saves and books, and keeps the stored
            // creation state.
            check(direct("[" + record(4, 1, 3) + "," + record(2, 3, 1) + "," + record(6, 0x78, 2) + "]").empty(),
                  "an unambiguous direct call saves");
            check(rows_of(database, "anna").ends_with("0078 2 >backpack:6 consume"),
                  "the direct call booked its one row: " + rows_of(database, "anna"));
            check(count(database, "select count(*) from item.ledger_entries where reason = 'consume'") == 1,
                  "the direct call booked one row only");
            check(count(database, "select count(*) from item.inventory_items where character_id = 'anna' and quality = 1"
                                  " and creation_time = 777 and durability = 100") == 3,
                  "the direct call kept the creation state");

            // The quest storage (container 3, migration 82) is a place of its own, quest:<slot>. Its row and a resource
            // bag's row with the same bag_slot and slot are two places and are saved together; its slot spelled with
            // two bag_slots is one slot, as the backpack's is. Booked as a bag's, the first payload would be refused as
            // one slot twice, and every quest item would carry a bag's name in a book nobody can correct.
            const std::string held = record(4, 1, 3) + "," + record(2, 3, 1) + "," + record(6, 0x78, 2);
            const std::string in_quest = record(4, 0x79, 1, 0, 3), in_bag = record(4, 0x7a, 1, 0, 2);
            const auto both_places = direct("[" + held + "," + in_quest + "," + in_bag + "]");
            check(both_places.empty(), "a quest row and a bag's row with the same numbers are two places: " + both_places);
            check(rows_of(database, "anna").ends_with("0079 1 >quest:4 consume; 007a 1 >bag0:4 consume"),
                  "the quest row is booked as quest:4, the bag's as bag0:4: " + rows_of(database, "anna"));
            const auto with_quest = state_of(database, "anna");
            const auto respelled = direct("[" + held + "," + in_quest + "," + in_bag + "," + record(4, 0x7b, 1, 1, 3) + "]");
            check(respelled.starts_with("23505 ") && respelled.find("holds slot quest:4 twice") != std::string::npos,
                  "a quest slot spelled with two bag_slots is one slot, refused by name: " + respelled);
            check(state_of(database, "anna") == with_quest, "the refused quest payload changed nothing");
            const auto emptied = direct("[" + held + "]");
            check(emptied.empty() && rows_of(database, "anna").ends_with("0079 -1 quest:4> consume; 007a -1 bag0:4> consume"),
                  "both leave from their own places: " + emptied + rows_of(database, "anna"));

            // A container the ledger has no name for has no place, and the save that brings a row into one is refused
            // by the ledger's own check before a row is written, not booked under a bag's name. The table's container
            // check refuses such a row today; this is what holds when a migration widens that check, as 82 did, and
            // the ledger is not told.
            check(database.session().exec("select item.inventory_place(4, 0, 1) is null").boolean(0, 0),
                  "a container without a name has no place");
            const auto without_quest = state_of(database, "anna");
            const auto unnamed = direct("[" + held + "," + record(1, 0x7c, 1, 0, 4) + "]");
            check(unnamed.starts_with("23514 ") && unnamed.find("ledger_entries_moves") != std::string::npos,
                  "a row in a container without a name is refused by the ledger's check: " + unnamed);
            check(state_of(database, "anna") == without_quest, "the refused container changed nothing");
            anna = *repository.load("anna");
        }
        std::cout << "  [ok] a direct call naming an instance or a slot twice is refused first, by name, nothing written\n";
        std::cout << "  [ok] a quest storage row is booked as quest:slot, a place no resource bag's row shares; a "
                     "container without a name is refused\n";

        // A move from one character to another books the departure on one side and the arrival on the other.
        InventorySnapshot bert;
        bert.owner_id = "bert";
        bert.class_name = "Mage";
        bert.backpack_capacity = 10;
        bert.revision = repository.save_from(bert, 0);
        anna.backpack.erase(2);
        bert.backpack.emplace(0, ware(3));
        repository.with_reason({ItemReason::PlayerTrade}, [&] {
            anna.revision = repository.save_from(anna, anna.revision);
            bert.revision = repository.save_from(bert, bert.revision);
        });
        check(rows_of(database, "anna").ends_with("0003 -1 backpack:2> player_trade") &&
                  rows_of(database, "bert") == "0003 1 >backpack:0 player_trade",
              "a trade books both sides: " + rows_of(database, "bert"));
        bool passed_on = false;
        try {
            repository.with_reason({ItemReason::Destroy}, [] { throw std::runtime_error("out"); });
        } catch (const std::runtime_error&) {
            passed_on = true;
        }
        check(passed_on, "with_reason passes an operation's exception on");
        bert.backpack.emplace(1, ware(11));
        bert.revision = repository.save_from(bert, bert.revision);
        check(rows_of(database, "bert").ends_with("000b 1 >backpack:1 unspecified"),
              "the reason does not outlive with_reason, even one that threw");
        // A nested reason names its own saves; the outer one is back for the saves after it.
        repository.with_reason({ItemReason::PlayerTrade}, [&] {
            repository.with_reason({ItemReason::VendorSell}, [&] {
                bert.backpack.emplace(2, ware(12));
                bert.revision = repository.save_from(bert, bert.revision);
            });
            bert.backpack.emplace(3, ware(13));
            bert.revision = repository.save_from(bert, bert.revision);
        });
        check(rows_of(database, "bert").ends_with("000c 1 >backpack:2 vendor_sell; 000d 1 >backpack:3 player_trade"),
              "a nested reason gives the outer one back: " + rows_of(database, "bert"));
        std::cout << "  [ok] a transfer books both sides; the reason ends with its operation, thrown or not, nested or not\n";

        // The SQL derivation and the C++ one agree on every container: equipment, a resource bag and the quest storage,
        // a stack that moves between containers, one whose item changes in place, one that grows, one that shrinks,
        // one that leaves, one that comes.
        InventorySnapshot carl;
        carl.owner_id = "bert";
        carl = *repository.load("bert");
        carl.equipment.emplace(EquipSlot::Chest, ware(20));
        carl.resource_bags[EquipSlot::ResourceBag].emplace(3, ware(21, 4));
        carl.backpack.emplace(5, ware(22, 2));
        carl.quest.emplace(3, ware(25, 2));                                    // the bag row's slot number, another place
        carl.revision = repository.save_from(carl, carl.revision);
        check(rows_of(database, "bert").ends_with("0019 2 >quest:3 unspecified"),
              "a quest item that arrives is booked to quest:3: " + rows_of(database, "bert"));
        check(repository.load("bert")->quest.count(3) == 1, "and is read back into the quest storage");
        auto later = carl;
        later.equipment.erase(EquipSlot::Chest);
        later.resource_bags[EquipSlot::ResourceBag].emplace(0, ware(20));      // equipment -> bag
        later.resource_bags[EquipSlot::ResourceBag].at(3).quantity = 9;        // grows in place
        later.backpack.at(5).variant = ItemVariant{0x3002, 7};                 // its item changes in place
        later.backpack.erase(0);                                               // 0003 leaves
        later.equipment.emplace(EquipSlot::Chest, ware(23));                   // a new one comes
        later.quest.at(3).quantity = 1;                                        // a quest stack shrinks in place
        later.quest.emplace(1, later.backpack.at(1));                          // backpack -> quest storage (000b),
        later.backpack.erase(1);                                               // as the login's sort moves one
        const auto last = count(database, "select coalesce(max(id), 0) from item.ledger_entries");
        later.revision = repository.save_from(later, carl.revision);
        const auto expected = movements(carl, later);
        check(expected.size() == 7, "the oracle sees seven movements, got " + std::to_string(expected.size()));
        check(booked_after(database, "bert", last) == expected,
              "item.replace_inventory books what movements() reads: " + rows_of(database, "bert"));
        check(rows_of(database, "bert").find("000b 0 backpack:1>quest:1 unspecified") != std::string::npos &&
                  rows_of(database, "bert").find("0019 -1 quest:3>quest:3 unspecified") != std::string::npos,
              "the move into the quest storage and the quest stack's shrink are booked by place: " +
                  rows_of(database, "bert"));
        std::cout << "  [ok] the SQL derivation agrees with movements() across backpack, equipment, bags and quest storage\n";

        // A save stays one statement with the ledger: the function books inside its own call.
        const auto statements = database.statements();
        later.backpack.emplace(6, ware(24));
        later.revision = repository.save_from(later, later.revision);
        check(database.statements() - statements == 1, "a save that books a row is still one statement");
        std::cout << "  [ok] a save that books the ledger is one statement\n";

        // Migration 133: the reason is a fixed list, a game master's reasons carry their actor and no other does, and a minted instance can name the one it
        // came from. Every name of ItemReason is booked (a new item appears in a new slot of "dora" with each), the five spellings the previous binary books
        // too, and anything else is refused with 23514 (check_violation).
        {
            database.session().exec("insert into characters (id) values ('dora')");
            std::vector<std::string> held;
            const auto save = [&](const std::string& reason, const std::string& actor, const std::vector<std::string>& extra = {}) {
                const auto n = held.size() + 1;
                std::string payload = "[";
                for (const auto& record_text : held) payload += record_text + ",";
                const auto added = record(static_cast<uint32_t>(n), 0x1000 + n, 1);
                payload += added;
                for (const auto& more : extra) payload += "," + more;
                payload += "]";
                const auto stored = count(database, "select coalesce(max(revision), 0) from item.inventories where character_id = 'dora'");
                const auto state = sqlstate_of([&] {
                    database.session().exec(
                        "select item.replace_inventory('dora', $1::bigint, 'Fighter', 100, false, $2::jsonb, $3, $4)",
                        {stored ? std::to_string(stored) : std::string("0"), payload, reason,
                         actor.empty() ? Parameter{} : Parameter{actor}});
                });
                if (state.empty()) held.push_back(added);
                return state;
            };
            for (const auto reason : kItemReasons) {
                const std::string name(item_reason_name(reason));
                check(save(name, name.rfind("gm_", 0) == 0 ? "gm-char" : "").empty(), "the ledger accepts " + name);
            }
            for (const char* legacy : {"player trade", "mail claim", "marketplace list", "marketplace buy", "marketplace remove"})
                check(save(legacy, "").empty(), std::string("the ledger still accepts the previous binary's '") + legacy + "'");
            check(save("x", "") == "23514" && save("Pickup", "") == "23514", "a reason outside the list is refused with 23514");
            check(save("gm_give", "") == "23514", "a gm_ reason without an actor is refused with 23514");
            check(save("pickup", "gm-char") == "23514", "an actor on a reason that is not a game master's is refused with 23514");
            check(count(database, "select count(*) from item.ledger_entries where reason = 'gm_take' and actor = 'gm-char'") == 1 &&
                      count(database, "select count(*) from item.ledger_entries where character_id = 'dora' and (actor is not null) <> (reason like 'gm\\_%')") == 0,
                  "the actor is booked on the game master's rows and on no other");

            // from_instance: kept on a row that appeared, dropped on one that only moved, dropped when it names the row's own instance or is empty.
            const auto from_of = [&](uint64_t instance) {
                return database.session()
                    .exec("select coalesce(string_agg(coalesce(from_instance, '-'), ','  order by id), 'none') from item.ledger_entries where instance_id = $1",
                          {id_of(instance)})
                    .text(0, 0);
            };
            const auto with_from = [&](uint32_t slot, uint64_t instance, const std::string& from) {
                std::string text = record(slot, instance, 1);
                text.pop_back();
                return text + ",\"from_instance\":" + (from.empty() ? std::string("null") : "\"" + from + "\"") + "}";
            };
            const auto parent = id_of(0x1001);
            check(save("pickup", "", {with_from(200, 0x2001, parent)}).empty() && from_of(0x2001) == parent,
                  "an instance that appeared keeps the one it came from: " + from_of(0x2001));
            check(save("pickup", "", {with_from(201, 0x2002, id_of(0x2002))}).empty() && from_of(0x2002) == "-",
                  "an instance cannot be its own origin: " + from_of(0x2002));
            check(save("pickup", "", {with_from(202, 0x2003, "")}).empty() && from_of(0x2003) == "-", "an empty origin is none: " + from_of(0x2003));
            held.push_back(with_from(200, 0x2001, parent));
            held.push_back(with_from(201, 0x2002, ""));
            held.push_back(with_from(202, 0x2003, ""));
            // 0x1002 moves from slot 2 to slot 300 and names an origin: a move is no appearance, so the ledger drops it.
            held[1] = with_from(300, 0x1002, parent);
            check(save("move", "").empty() && from_of(0x1002).find(parent) == std::string::npos,
                  "an origin on a row that only moved is dropped: " + from_of(0x1002));
            // A player's split of a stack, as game_server_inventory.cpp books it: the new stack's id is minted before the save and paired with the stack it was split off.
            {
                database.session().exec("insert into characters (id) values ('fred')");
                InventorySnapshot fred;
                fred.owner_id = "fred";
                fred.class_name = "Fighter";
                fred.backpack_capacity = 10;
                fred.backpack.emplace(0, ware(0x5001, 5));
                repository.with_reason({ItemReason::Pickup}, [&] { fred.revision = repository.save_from(fred, 0); });
                fred.backpack.at(0).quantity = 3;
                fred.backpack.emplace(1, ware(0x5002, 2));
                ItemTag split{ItemReason::Move};
                split.from.emplace(id_of(0x5002), id_of(0x5001));
                repository.with_reason(split, [&] { fred.revision = repository.save_from(fred, fred.revision); });
                check(from_of(0x5002) == id_of(0x5001) && from_of(0x5001) == "-,-",
                      "a split books the new stack as made from the old one, and the old one names none: " + from_of(0x5002) + " / " + from_of(0x5001));
            }
            std::cout << "  [ok] 133: the reason list, the actor on gm_ reasons and the lineage of an appeared instance\n";

            // The seven-argument signature stays one release for the previous binary (no actor, no lineage), and so does the six-argument call of before 84.
            database.session().exec("insert into characters (id) values ('emil')");
            database.session().exec("select item.replace_inventory('emil', null, 'Fighter', 10, false, $1::jsonb, 'consume')", {"[" + record(1, 0x3001, 1) + "]"});
            database.session().exec("select item.replace_inventory('emil', null, 'Fighter', 10, false, $1::jsonb)", {"[" + record(1, 0x3001, 1) + "," + record(2, 0x3002, 1) + "]"});
            check(count(database, "select count(*) from item.ledger_entries where character_id = 'emil' and actor is null and from_instance is null") == 2 &&
                      count(database, "select count(*) from item.ledger_entries where character_id = 'emil' and reason = 'consume'") == 1 &&
                      count(database, "select count(*) from item.ledger_entries where character_id = 'emil' and reason is null") == 1,
                  "the seven-argument call books its reason and the six-argument one none, both without actor and lineage");
            std::cout << "  [ok] 133: the previous binary's seven- and six-argument calls still book\n";
        }

        // Append-only, for every role: the owner here. UPDATE, DELETE and TRUNCATE are refused with AR003.
        for (const char* statement : {"update item.ledger_entries set quantity = 0", "delete from item.ledger_entries",
                                      "truncate item.ledger_entries"})
            check(sqlstate_of([&] { database.session().exec(statement); }) == kAppendOnly,
                  std::string("refused with AR003: ") + statement);
        std::cout << "  [ok] the ledger refuses UPDATE, DELETE and TRUNCATE\n";

        // The rows outlive the character: character_id is not a foreign key.
        const auto anna_rows = count(database, "select count(*) from item.ledger_entries where character_id = 'anna'");
        database.session().exec("delete from inventory_items where character_id = 'anna'");
        database.session().exec("delete from inventories where character_id = 'anna'");
        database.session().exec("delete from characters where id = 'anna'");
        check(count(database, "select count(*) from item.ledger_entries where character_id = 'anna'") == anna_rows,
              "a deleted character's ledger stays");
        std::cout << "  [ok] the ledger outlives its character\n";

        std::cout << "test_item_ledger_db: ok\n";
    } catch (const std::exception& error) {
        std::cerr << "test_item_ledger_db: FAILED: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
