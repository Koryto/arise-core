#ifdef NDEBUG
#undef NDEBUG
#endif
// Round-trips every store against a real Postgres (docs/persistence.md).
//
// The database is the one the operator hosts, so this test needs a connection
// string and skips without one: set AOC_DATABASE_URL to run it. It applies the
// schema in a database of its own (tests/pg_test_schema.h), writes one character
// with a unique id, checks what comes back, and drops that database again, so it
// can run against a shared database without meeting or leaving anything there.
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/character_store.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/schema.h"
#include "tests/pg_test_schema.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <random>

using namespace aoc::storage::pg;

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_postgres_storage: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }

    const aoc::test::OwnDatabase schema(url, "aoc_test_postgres_storage", aoc::test::OwnDatabase::Mode::Empty);
    Database database(schema.url());
    const auto version = apply_schema(database);
    assert(version >= 1);

    // ── apply_schema: a migration runs because it is missing, not because it
    //    is newer ──────────────────────────────────────────────────────────
    // A dedicated empty scratch database, because apply_schema writes to
    // public.schema_version (migration 229): applying a throwaway {1,3} list
    // against `database` above would find core versions already recorded and
    // (correctly, per the same rule this is testing) refuse to run.
    const aoc::test::OwnDatabase scratch_owned(url, "aoc_test_postgres_storage_scratch",
                                               aoc::test::OwnDatabase::Mode::Empty);
    Database scratch(scratch_owned.url());
    const std::vector<Migration> with_a_gap{
        {1, "t1", "create table t1 (id int)"},
        {3, "t3", "create table t3 (id int)"},
    };
    assert(apply_schema(scratch, with_a_gap) == 3);
    const std::vector<Migration> gap_filled{
        {1, "t1", "create table t1 (id int)"},
        {2, "t2", "create table t2 (id int)"},
        {3, "t3", "create table t3 (id int)"},
    };
    // The old rule (skip anything <= max(version)) would have skipped 2
    // forever, since max(version) was already 3. This one fills it in.
    assert(apply_schema(scratch, gap_filled) == 3);
    {
        auto session = scratch.session();
        const auto t2 = session.exec("select count(*) from information_schema.tables"
                                     " where table_schema = 'public' and table_name = 't2'");
        assert(t2.integer(0, 0) == 1);
    }
    // A list missing a version the database has already applied (3, from
    // `with_a_gap` above) is a sibling build's migration this one does not
    // know — refused, not silently skipped.
    const std::vector<Migration> missing_one{
        {1, "t1", "create table t1 (id int)"},
        {2, "t2", "create table t2 (id int)"},
    };
    bool schema_refused = false;
    try { apply_schema(scratch, missing_one); } catch (const DatabaseError&) { schema_refused = true; }
    assert(schema_refused);

    // ── Prepared statements: a repeated statement text is prepared once per connection and keeps answering
    //    after a migration changed its result type (the server's "cached plan must not change result type") ──
    {
        auto session = scratch.session();
        session.exec("create table prep_probe (id int, tag text)");
        const std::string select_all = "select * from prep_probe where id = $1";
        for (int i = 1; i <= 8; ++i)   // past the server's five custom plans
            session.exec("insert into prep_probe (id, tag) values ($1, $2)", {std::to_string(i), "t" + std::to_string(i)});
        for (int i = 1; i <= 8; ++i) {
            const auto rows = session.exec(select_all, {std::to_string(i)});
            assert(rows.rows() == 1 && rows.columns() == 2 && rows.text(0, 1) == "t" + std::to_string(i));
        }
        session.exec_script("alter table prep_probe add column extra int default 7");
        const auto widened = session.exec(select_all, {"3"});
        assert(widened.rows() == 1 && widened.columns() == 3 && widened.integer(0, 2) == 7);
        bool failed = false;
        try { session.exec("select * from prep_probe where nonsense = $1", {"1"}); } catch (const DatabaseError&) { failed = true; }
        assert(failed);
        assert(session.exec(select_all, {"4"}).rows() == 1);   // the connection is still good after the error
    }

    CharacterStore characters(database);
    const auto id = "test-" + std::to_string(std::random_device{}());
    struct Cleanup {
        CharacterStore& store;
        std::string id;
        ~Cleanup() { store.remove(id); }
    } cleanup{characters, id};

    // ── Identity ────────────────────────────────────────────────────────────
    assert(!characters.find(id));
    CharacterRecord record;
    record.id = id;
    record.name = "Testarian";
    record.world_id = "na-east-live-01";
    record.class_name = "Cleric";
    record.race_name = "Kaelar";
    record.gender_name = "Female";
    record.create_info_hex = "0badc0de";
    record.archetype_id = 0x5429e69540ee0138ULL; // a full 64-bit design id
    record.level = 7;
    record.created_at_ms = 1757600000000ULL;
    characters.save(record);

    const auto identity = characters.find(id);
    assert(identity);
    assert(identity->name == "Testarian" && identity->world_id == "na-east-live-01");
    assert(identity->class_name == "Cleric" && identity->level == 7);
    assert(identity->archetype_id == 0x5429e69540ee0138ULL);
    assert(!identity->game_master);

    // The flag the JSON list lost on every character create: set it, save the
    // record again as the lobby does, and it must still be there.
    characters.set_game_master(id, true);
    record.name = "Testarian the Renamed";
    characters.save(record);
    assert(characters.find(id)->game_master);
    assert(characters.find(id)->name == "Testarian the Renamed");

    // ── Experience ──────────────────────────────────────────────────────────
    assert(characters.experience(id) == std::optional<int64_t>(0));
    characters.save_experience(id, 123456);
    assert(characters.experience(id) == std::optional<int64_t>(123456));
    bool refused = false;
    try { characters.save_experience(id, -1); } catch (const std::invalid_argument&) { refused = true; }
    assert(refused);
    // The level-up path writes the level with the total, so the account's highest level follows it.
    characters.save_progress(id, 5000, 9);
    assert(characters.experience(id) == std::optional<int64_t>(5000) && characters.find(id)->level == 9);
    characters.save_progress(id, 123456, record.level);
    assert(characters.experience(id) == std::optional<int64_t>(123456) && characters.find(id)->level == record.level);
    assert(characters.experience_debt(id) == std::optional<int64_t>(0));
    characters.save_progress(id, 123456, record.level, 87817);
    assert(characters.experience_debt(id) == std::optional<int64_t>(87817));
    characters.save_progress(id, 123456, record.level); // An ordinary XP write preserves debt.
    characters.save_experience(id, 123456);
    assert(characters.experience_debt(id) == std::optional<int64_t>(87817));
    characters.save_progress(id, 123686, record.level, 0); // Repayment excess and zero debt land together.
    assert(characters.experience(id) == std::optional<int64_t>(123686));
    assert(characters.experience_debt(id) == std::optional<int64_t>(0));
    refused = false;
    try { characters.save_progress(id, 123456, record.level, -1); }
    catch (const std::invalid_argument&) { refused = true; }
    assert(refused && characters.experience(id) == std::optional<int64_t>(123686));
    assert(!characters.experience_debt("missing-character"));
    characters.save_progress(id, 123456, record.level, 0);

    // Corruption and Corruption_Blight (migration 114): zero for a new character, written together, exact floats.
    {
        const auto fresh = characters.corruption(id);
        assert(fresh && fresh->corruption == 0.0f && fresh->blight == 0.0f);
        characters.save_corruption(id, 1.5f, 0.5f);
        const auto held = characters.corruption(id);
        assert(held && held->corruption == 1.5f && held->blight == 0.5f);
        characters.save_corruption(id, 0.1f, 2.3f); // not representable in binary: the float must come back identical
        const auto fraction = characters.corruption(id);
        assert(fraction && fraction->corruption == 0.1f && fraction->blight == 2.3f);
        bool refused_corruption = false;
        try { characters.save_corruption(id, -1.0f, 0.0f); } catch (const std::invalid_argument&) { refused_corruption = true; }
        assert(refused_corruption);
        refused_corruption = false;
        try { characters.save_corruption(id, 1.0f, std::nanf("")); } catch (const std::invalid_argument&) { refused_corruption = true; }
        assert(refused_corruption);
        refused_corruption = false;
        try { characters.save_corruption("missing-character", 1.0f, 0.0f); } catch (const aoc::storage::pg::DatabaseError&) { refused_corruption = true; }
        assert(refused_corruption);
        assert(characters.corruption(id)->corruption == 0.1f); // refusals changed nothing
        assert(!characters.corruption("missing-character"));
        characters.save_corruption(id, 0.0f, 0.0f);
    }

    const std::string dev_account(aoc::accounts::kDevAccountId);
    const auto listed = characters.list_for(dev_account);
    assert(std::any_of(listed.begin(), listed.end(), [&](const CharacterRecord& c) {
        return c.id == id && c.race_name == "Kaelar" && c.create_info_hex == "0badc0de" && c.game_master;
    }));

    // ── Account (migration 74: account_id, NOT NULL) ────────────────────────
    // A character belongs to the development account by default; the account's highest level is the maximum over its
    // characters, and a character that does not exist has none (the caller uses its own level).
    assert(std::any_of(listed.begin(), listed.end(), [&](const CharacterRecord& c) {
        return c.id == id && c.account == dev_account;
    }));
    {
        const std::string someone = "00000000-0000-0000-0000-0000000000b1";
        database.session().exec("insert into account.accounts (id, username, password_hash) values ($1, 'Someone_Else', '!')", {someone});
        CharacterRecord twin = record, other = record;
        twin.id = id + "-twin"; twin.level = 21;
        other.id = id + "-other"; other.level = 40; other.account = "000000000000000000000000000000b1";   // the same id in the 32-digit spelling
        characters.save(twin);
        characters.save(other);
        assert(characters.highest_account_level(id) == 21);         // 7 and 21 share the development account; 40 is another's
        assert(characters.highest_account_level(other.id) == 40);
        assert(characters.highest_account_level("no-such-character") == 0);
        assert(characters.list_for(other.account).size() == 1);      // the other account sees only its own
        for (const auto& extra : {twin.id, other.id}) characters.remove(extra);
        database.session().exec("delete from account.accounts where id = $1", {someone});
    }

    // ── Position ────────────────────────────────────────────────────────────
    PositionStore positions(database);
    assert(!positions.load(id, "na-east-live-01"));
    positions.save(id, "na-east-live-01", {1234.5, -6789.25, 42.0});
    const auto position = positions.load(id, "na-east-live-01");
    assert(position && (*position)[0] == 1234.5 && (*position)[1] == -6789.25 && (*position)[2] == 42.0);
    assert(!positions.load(id, "another-world")); // stored for one world only
    refused = false;
    try { positions.save(id, "na-east-live-01", {1e18, 0, 0}); } catch (const std::invalid_argument&) { refused = true; }
    assert(refused);

    // ── Skills ──────────────────────────────────────────────────────────────
    SkillStore skills(database);
    assert(skills.load(id).empty());
    skills.save(id, {{0x11, 0x12, 0x21, 0x22, 0x31, 0x32}, {0x41, 0x42, 0x51, 0x52, 0x61, 0x62}});
    assert(skills.load(id).size() == 2);
    skills.save(id, {{0x11, 0x12, 0x21, 0x22, 0x99, 0x32}}); // a build is replaced whole
    const auto build = skills.load(id);
    assert(build.size() == 1 && build[0].leveling == 0x99);

    // ── Preferences ─────────────────────────────────────────────────────────
    PreferenceStore preferences(database);
    assert(!preferences.load(id)); // never changed one
    preferences.save(id, {false});
    assert(preferences.load(id) && !preferences.load(id)->gm_tag);
    preferences.save(id, {true});
    assert(preferences.load(id)->gm_tag);
    // A write that never touches the weapon set (a helmet, cape or GM-tag
    // toggle: `CharacterPersistence::save_preference` rebuilds the row from
    // only those three fields) must not clear a set the player already
    // drew. It used to write NULL and erase it (docs/persistence.md).
    aoc::net::CharacterPreferences ranged{true, true, true};
    ranged.ranged_weapon = true;
    preferences.save(id, ranged);
    assert(preferences.load(id)->ranged_weapon == std::optional<bool>(true));
    preferences.save(id, {false, false, true}); // helmet toggled, ranged_weapon left unset
    assert(!preferences.load(id)->gm_tag && !preferences.load(id)->helmet_visible);
    assert(preferences.load(id)->ranged_weapon == std::optional<bool>(true));

    // ── Action bar ──────────────────────────────────────────────────────────
    ActionbarStore actionbar(database);
    assert(actionbar.load(id).empty()); // a character that never touched its bar
    aoc::protocol::emit::ActionbarSlot ability;
    ability.bank = 0; ability.slot = 3; ability.use_type = 1; ability.ability_id = 0x5429e5d3ff670000ULL;
    aoc::protocol::emit::ActionbarSlot item;
    item.bank = 2; item.slot = 11; item.use_type = 3; item.item_record_id = 0x5429e866a9490106ULL;
    item.item_guid = {3622926580u, 1954996095u, 3529907213u, 3861370557u};
    item.rarity = 5; item.quality = 100;
    aoc::protocol::emit::ActionbarSlot empty; // never stored, whatever the caller hands over
    actionbar.save(id, {ability, item, empty});
    const auto bar = actionbar.load(id);
    assert(bar.size() == 2);
    assert(bar[0].bank == 0 && bar[0].slot == 3 && bar[0].ability_id == 0x5429e5d3ff670000ULL);
    assert(bar[1].bank == 2 && bar[1].slot == 11 && bar[1].item_record_id == 0x5429e866a9490106ULL);
    // The item instance guid is an identity: it has to come back word for word.
    assert(bar[1].item_guid == item.item_guid && bar[1].rarity == 5 && bar[1].quality == 100);
    // A bar is replaced whole, the way the skill build is.
    actionbar.save(id, {item});
    assert(actionbar.load(id).size() == 1);
    refused = false;
    try { actionbar.save("", {item}); } catch (const std::invalid_argument&) { refused = true; }
    assert(refused);

    // ── Emberspring attunements ─────────────────────────────────────────────
    // The attuned set comes back in the order it was attuned, which is the
    // order the client's WorldAttunements lists (docs/embersprings.md).
    AttunementStore attunements(database);
    assert(attunements.load(id).empty()); // attuned to nothing yet
    const uint64_t thrumchurn = 0x5429e93180e20003ULL, lionhold = 0x5429e66719c30004ULL,
                   flame = 0x5429e7053459002eULL;
    attunements.save(id, {thrumchurn, lionhold, flame});
    assert((attunements.load(id) == std::vector<uint64_t>{thrumchurn, lionhold, flame}));
    // Saved whole: a discovery adds one, !attune none takes them all; a
    // record twice or a 0 is no second attunement.
    attunements.save(id, {thrumchurn, lionhold, flame, lionhold, 0});
    assert((attunements.load(id) == std::vector<uint64_t>{thrumchurn, lionhold, flame}));
    attunements.save(id, {});
    assert(attunements.load(id).empty());
    attunements.save(id, {flame});
    refused = false;
    try { attunements.save("", {flame}); } catch (const std::invalid_argument&) { refused = true; }
    assert(refused);

    // ── Home attunement and its respawn cooldown ────────────────────────────
    // The row carries the home and the game-clock time of the last respawn at a
    // home (HomeAttunementLastUsed, docs/embersprings.md, "The home's respawn
    // cooldown"). The stamp is the player's: it outlives a cleared home.
    HomeAttunementStore homes(database);
    assert((homes.load_row(id) == HomeAttunementStore::Row{}));
    homes.save(id, {thrumchurn, 0});
    assert((homes.load_row(id) == HomeAttunementStore::Row{thrumchurn, 0}));
    homes.save(id, {thrumchurn, 13782542.0716});
    assert((homes.load_row(id) == HomeAttunementStore::Row{thrumchurn, 13782542.0716}));
    homes.save(id, {0, 13782542.0716});   // home cleared, the wait stays
    assert((homes.load_row(id) == HomeAttunementStore::Row{0, 13782542.0716}));
    homes.save(id, {0, 0});               // neither: no row
    assert((homes.load_row(id) == HomeAttunementStore::Row{}));
    refused = false;
    try { homes.save("", {thrumchurn, 0}); } catch (const std::invalid_argument&) { refused = true; }
    assert(refused);

    // ── Wallet ──────────────────────────────────────────────────────────────
    // WalletStore round trip (docs/player-wallet.md): no row is no coin; economy.adjust is the only writer.
    constexpr uint64_t kCopperDef = 0x5429e4107d6e0000ULL;  // OwnerInfoCodec::kCopperCurrencyDef
    WalletStore wallets(database);
    assert(wallets.load(id).empty());
    wallets.adjust(id, kCopperDef, 12996, aoc::test::kSeedMoney);
    assert((wallets.load(id) == std::map<uint64_t, uint64_t>{{kCopperDef, 12996}}));
    refused = false;
    try { wallets.adjust("", kCopperDef, 1, aoc::test::kSeedMoney); } catch (const std::invalid_argument&) { refused = true; }
    assert(refused);

    // ── Node roles ──────────────────────────────────────────────────────────
    // NodeRoleStore round trip, and 0/0 deletes the row rather than merely
    // zeroing it (protocol notes, "The mayor gate").
    NodeRoleStore node_roles(database);
    const auto fresh_roles = node_roles.load(id);
    assert(fresh_roles.citizen == 0 && fresh_roles.mayor == 0); // never a citizen or a mayor
    const int64_t kJoeva = 0x62d025765679LL; // Verra_RVR_Joeva (protocol notes)
    node_roles.save(id, {kJoeva, kJoeva}); // !mayor <node>: citizen = mayor = the node
    const auto set_roles = node_roles.load(id);
    assert(set_roles.citizen == kJoeva && set_roles.mayor == kJoeva);
    node_roles.save(id, {0, 0}); // !mayor off
    const auto off_roles = node_roles.load(id);
    assert(off_roles.citizen == 0 && off_roles.mayor == 0);
    {
        auto session = database.session();
        const auto rows = session.exec("select count(*) from character_node_roles where character_id = $1", {id});
        assert(rows.integer(0, 0) == 0); // the row itself is gone, not merely zeroed
    }
    // Migration 23's citizenship fields (docs/citizenship.md): a citizen who joined as the 123rd, paid 20 vouchers
    // and is due 1770318447; after a renounce only the cooldown end (1770149246) is left, and that alone keeps
    // the row; the row goes only when every field is zero.
    {
        NodeRoles citizen{kJoeva, 0, 0, 1770318447, 123, 20};
        citizen.level_impact = 4.2;  // migration 24's snapshot: 4.2 x 4.92 -> 20, stored as doubles
        citizen.rank_impact = 4.92;
        citizen.dues_required = 20;
        node_roles.save(id, citizen);
        const auto back = node_roles.load(id);
        assert(back.citizen == kJoeva && back.mayor == 0 && back.cooldown_end == 0);
        assert(back.dues_due_at == 1770318447 && back.join_order == 123 && back.dues_paid == 20);
        assert(back.level_impact == 4.2 && back.rank_impact == 4.92 && back.dues_required == 20 && back == citizen);
        // The counter is monotonic per node and never reuses a number; the position counts who is still there.
        {
            auto session = database.session();
            Transaction transaction(session);
            const auto first = NodeRoleStore::next_join_order(session, kJoeva + 7);
            assert(first == 1 && NodeRoleStore::next_join_order(session, kJoeva + 7) == 2 &&
                   NodeRoleStore::next_join_order(session, kJoeva + 8) == 1);
            transaction.commit();
        }
        assert(node_roles.citizens_before(kJoeva, 124) == 1 && node_roles.citizens_before(kJoeva, 123) == 0);
        node_roles.save(id, {0, 0, 1770149246, 0, 0, 0});
        const auto renounced = node_roles.load(id);
        assert(renounced.citizen == 0 && renounced.cooldown_end == 1770149246 && renounced.join_order == 0);
        node_roles.save(id, {});
        assert(node_roles.load(id).empty());
        // A join (only_if_free, migration 149's p_only_if_free): it takes a free character and is refused for a citizen, the row left as it was.
        {
            auto join_session = database.session();
            NodeRoleStore::save(join_session, id, citizen, true);
            assert(node_roles.load(id) == citizen);
            bool second_settlement = false;
            try { NodeRoleStore::save(join_session, id, {kJoeva + 1, 0, 0, 0, 5}, true); } catch (const DatabaseError&) { second_settlement = true; }
            assert(second_settlement && node_roles.load(id) == citizen);
            node_roles.save(id, {});
        }
        auto session = database.session();
        assert(session.exec("select count(*) from character_node_roles where character_id = $1", {id})
                   .integer(0, 0) == 0);
    }
    refused = false;
    try { node_roles.save("", {kJoeva, kJoeva}); } catch (const std::invalid_argument&) { refused = true; }
    assert(refused);

    // ── Node roles: mayors() and the one-mayor-per-node clear ──────────────
    // NodeRoleStore::mayors() (protocol notes, "The node
    // table's Mayor field") joins character_node_roles against characters
    // for the display name NodeLevels needs; save()'s own "one mayor per
    // node" rule clears a displaced character's mayor_node in the same
    // transaction and leaves their citizen_node alone.
    {
        const auto id2 = "test2-" + std::to_string(std::random_device{}());
        CharacterRecord second;
        second.id = id2;
        second.name = "Zedoru";
        characters.save(second);
        struct Cleanup2 {
            CharacterStore& store;
            std::string id;
            ~Cleanup2() { store.remove(id); }
        } cleanup2{characters, id2};

        assert(node_roles.mayors().count(kJoeva) == 0); // nobody is mayor of Joeva yet
        node_roles.save(id, {kJoeva, kJoeva}); // id becomes citizen and mayor of Joeva
        {
            const auto mayors = node_roles.mayors();
            const auto it = mayors.find(kJoeva);
            assert(it != mayors.end() && it->second.character_id == id && it->second.name == characters.find(id)->name);
        }

        // id2 becomes mayor of the same node: id's own mayor_node clears,
        // its citizen_node does not -- a demoted mayor stays a citizen.
        node_roles.save(id2, {kJoeva, kJoeva});
        {
            const auto mayors = node_roles.mayors();
            const auto it = mayors.find(kJoeva);
            assert(it != mayors.end() && it->second.character_id == id2 && it->second.name == "Zedoru");
        }
        const auto displaced = node_roles.load(id);
        assert(displaced.mayor == 0 && displaced.citizen == kJoeva);

        node_roles.save(id2, {0, 0}); // !mayor off
        assert(node_roles.mayors().count(kJoeva) == 0);
        node_roles.save(id, {0, 0}); // back to no row for either character
    }

    // ── Inventory ───────────────────────────────────────────────────────────
    aoc::items::PostgresInventoryRepository inventory(database);
    assert(!inventory.load(id));
    aoc::items::InventorySnapshot snapshot;
    snapshot.owner_id = id;
    snapshot.class_name = "Cleric";
    snapshot.backpack_capacity = 30;
    snapshot.starting_equipment_granted = true;
    snapshot.revision = 9;  // not stored: the revision is the database's (item.replace_inventory), 1 after a first save
    snapshot.backpack.emplace(0, aoc::items::ItemInstance{"inst-a", {0x5429e50c59040156ULL, 0}, std::nullopt, 3});
    snapshot.backpack.emplace(7, aoc::items::ItemInstance{
        "inst-b", {0x5429e69540ee0138ULL, 2}, aoc::items::ItemCreationState{100, 12.5f, 638000000000000000ULL}, 1});
    snapshot.backpack.at(7).enchantment = 7;
    snapshot.equipment.emplace(aoc::items::EquipSlot::Chest,
                               aoc::items::ItemInstance{"inst-c", {0x5429e5675beb001dULL, 0}, std::nullopt, 1});
    snapshot.equipment.at(aoc::items::EquipSlot::Chest).enchantment = 9;
    snapshot.resource_bags[aoc::items::EquipSlot::ResourceBag].emplace(
        2, aoc::items::ItemInstance{"inst-d", {0x634d4a1d5689ULL, 0}, std::nullopt, 250});
    inventory.save(snapshot);

    const auto loaded = inventory.load(id);
    assert(loaded && loaded->revision == 1);
    snapshot.revision = loaded->revision;
    assert(*loaded == snapshot); // every container, quantity and creation state
    assert(loaded->backpack.at(7).enchantment == 7);
    assert(loaded->equipment.at(aoc::items::EquipSlot::Chest).enchantment == 9);

    snapshot.backpack.erase(0);
    inventory.save(snapshot);
    assert(inventory.load(id)->backpack.size() == 1); // a save replaces, never merges
    assert(inventory.load(id)->revision == 2);

    // ── Deleting a character takes the rest with it ─────────────────────────
    characters.remove(id);
    assert(!characters.find(id));
    assert(!positions.load(id, "na-east-live-01"));
    assert(skills.load(id).empty());
    assert(!preferences.load(id));
    assert(attunements.load(id).empty());
    assert(!inventory.load(id));

    std::cout << "test_postgres_storage: ok (schema version " << version << ")\n";
    return 0;
}
