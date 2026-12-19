#ifdef NDEBUG
#undef NDEBUG
#endif
// A restore that never ran this session must not let the next save wipe what
// is already stored (docs/persistence.md). `guard` only logs a failed read
// and carries on with an empty in-memory copy; without this, the next
// `save_build`, `save_actionbar`, `save_leveling`, `save_preference` or
// `save_attunements` writes that empty copy over the database, deleting the
// earlier build, bar, leveling row, preferences or attuned set for good.
// `CharacterPersistence` tracks, per character and per store, whether this
// session's own restore has already read that store, and refuses to save it
// until it has.
//
// Needs the operator's database: set AOC_DATABASE_URL to run it, like
// test_postgres_storage, and like it works in a database of its own
// (tests/pg_test_schema.h).
#include "net/character/character_persistence.h"
#include "storage/postgres/schema.h"
#include "tests/pg_test_schema.h"
#include "abilities/skill_tree_catalog.h"
#include <algorithm>
#include <filesystem>

#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <random>

using namespace aoc;

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_character_persistence: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }

    const test::OwnDatabase schema(url, "aoc_test_character_persistence");
    storage::pg::Database database(schema.url());
    const auto version = storage::pg::apply_schema(database);
    assert(version >= 1);

    storage::pg::CharacterStore character_store(database);
    const auto id = "test-persist-" + std::to_string(std::random_device{}());
    struct Cleanup {
        storage::pg::CharacterStore& store;
        std::string id;
        ~Cleanup() { store.remove(id); }   // takes the five stores' rows with it (on delete cascade)
    } cleanup{character_store, id};

    storage::pg::CharacterRecord record;
    record.id = id;
    record.name = "Restoreless";
    record.world_id = "na-east-live-01";
    record.class_name = "Fighter";
    record.race_name = "Kaelar";
    record.gender_name = "Male";
    record.create_info_hex = "0badc0de";
    record.archetype_id = 0x5429e69540ee0138ULL;
    record.level = 5;
    record.created_at_ms = 1757600000000ULL;
    character_store.save(record);

    // What an earlier session left behind in every one of the five stores.
    storage::pg::SkillStore skills(database);
    skills.save(id, {{0x11, 0x12, 0x21, 0x22, 0, 0}, {0x13, 0x12, 0x21, 0x22, 0, 0}});
    assert(skills.load(id).size() == 2);

    storage::pg::LevelingStore leveling(database);
    leveling.save(id, 0x31, 500);
    assert(leveling.load(id).at(0x31) == 500);

    storage::pg::ActionbarStore actionbars(database);
    protocol::emit::ActionbarSlot slot;
    slot.bank = 0; slot.slot = 1; slot.use_type = 1; slot.ability_id = 0x5429e5d3ff670000ULL;
    actionbars.save(id, {slot});
    assert(actionbars.load(id).size() == 1);

    storage::pg::PreferenceStore preferences(database);
    preferences.save(id, {true, false, true});
    assert(preferences.load(id)->gm_tag == true && preferences.load(id)->helmet_visible == false);

    storage::pg::AttunementStore attunements(database);
    attunements.save(id, {0x41, 0x42});
    assert(attunements.load(id).size() == 2);

    storage::pg::NodeRoleStore node_roles(database);
    node_roles.save(id, {0x51, 0x51});
    assert(node_roles.load(id).mayor == 0x51);
    {   // a reputation row (migration 36), which restore() reads once with the rest
        auto session = database.session();
        aoc::storage::pg::NodeReputationStore::add(session, id, 0x5429e82cbafb002bLL, 74646.0f, 639033215431680000LL);
    }

    net::world_state::WorldState world(character_store);
    assert(world.login("conn", id));

    { // A reviewed live rename persists, survives a new WorldState and refuses an offline name collision.
        const std::string owner_a(32, 'a'), owner_b(32, 'b');
        auto session = database.session();
        session.exec("insert into account.accounts(id,username,password_hash,status) values"
                     "($1::uuid,'rename_owner_a','fixture','active'),($2::uuid,'rename_owner_b','fixture','active')", {owner_a, owner_b});
        auto renamed = record;
        renamed.id = id + "-rename"; renamed.name = "BeforeRename"; renamed.account = owner_a;
        auto taken = record;
        taken.id = id + "-taken"; taken.name = "AlreadyTaken"; taken.account = owner_b;
        auto other_world = record;
        other_world.id = id + "-another-world"; other_world.name = "AFTERRENAME";
        other_world.world_id = "another-world"; other_world.account = owner_b;
        character_store.save(renamed); character_store.save(taken); character_store.save(other_world);
        Cleanup rename_cleanup{character_store, renamed.id}, taken_cleanup{character_store, taken.id},
            other_world_cleanup{character_store, other_world.id};
        net::world_state::WorldState connected(character_store);
        assert(connected.login("rename", renamed.id));
        assert(connected.rename(renamed.id, "AfterRename"));
        assert(character_store.find(renamed.id)->name == "AfterRename");
        net::world_state::WorldState reconnected(character_store);
        assert(reconnected.login("rename-relog", renamed.id));
        assert(reconnected.snapshot("rename-relog")->identity.name == "AfterRename");
        const auto before_collision = connected.snapshot("rename")->revision;
        bool collision = false;
        try { connected.rename(renamed.id, "aLrEaDyTaKeN"); }
        catch (const std::invalid_argument&) { collision = true; }
        assert(collision && connected.snapshot("rename")->identity.name == "AfterRename");
        assert(connected.snapshot("rename")->revision == before_collision && character_store.find(renamed.id)->name == "AfterRename");
        assert(character_store.find(taken.id)->name == "AlreadyTaken");
        bool invalid_name = false;
        try { connected.rename(renamed.id, std::string(33, 'x')); }
        catch (const std::invalid_argument&) { invalid_name = true; }
        assert(invalid_name && connected.snapshot("rename")->revision == before_collision);
    }

    net::CharacterPersistence stored(database, world, character_store);

    // node_roles(id): {0, 0} before this session's own restore has read it
    // -- the cache the receive-path dispatch and node_commands.inl now read
    // instead of a database call (review finding #1).
    assert(stored.node_roles(id).mayor == 0 && stored.node_roles(id).citizen == 0);
    assert(stored.node_reputation(id).empty());

    // No restore() has run yet this session. The world's character has none
    // of the above -- no ranks, no leveling row, default preferences, an
    // empty bar -- and a save right now must not carry that emptiness into
    // the database.
    stored.save_build(id);
    assert(skills.load(id).size() == 2);              // untouched

    stored.save_leveling(id, 0x31, 999);
    assert(leveling.load(id).at(0x31) == 500);        // untouched, not overwritten with 999

    stored.save_actionbar(id);
    assert(actionbars.load(id).size() == 1);          // untouched, not wiped to empty

    stored.save_gm_tag(id, false);
    assert(preferences.load(id)->gm_tag == true);     // untouched
    assert(preferences.load(id)->helmet_visible == false);

    stored.save_attunements(id);
    assert(attunements.load(id).size() == 2);         // untouched, not wiped to empty

    // Once restore() has actually read a store, saving it again works, and
    // carries what restore put into the world state.
    stored.restore(id);

    // A save that goes through has to actually carry what changed, not just
    // fail to clobber what was already there -- the two assertions this
    // replaces held after `restore()` whether the save wrote or refused,
    // because they checked the same counts the rows already had.
    assert(world.purchase_skill(id, {0x14, 0x12, 0x21, 0x22, 0, 0}, true));
    stored.save_build(id);
    assert(skills.load(id).size() == 3);              // the third, freshly bought rank is stored

    stored.save_leveling(id, 0x31, 999);
    assert(leveling.load(id).at(0x31) == 999);

    protocol::emit::ActionbarSlot second_slot;
    second_slot.bank = 0; second_slot.slot = 2; second_slot.use_type = 1;
    second_slot.ability_id = 0x5429e5d3ff670001ULL;
    stored.bar(id).push_back(second_slot);
    stored.save_actionbar(id);
    assert(actionbars.load(id).size() == 2);          // the dragged second slot is stored

    stored.save_gm_tag(id, false);
    assert(preferences.load(id)->gm_tag == false && preferences.load(id)->dev_tag == false);

    // DEV tag preference persists and is mutually exclusive with gm_tag.
    stored.save_dev_tag(id, true);
    assert(preferences.load(id)->dev_tag == true && preferences.load(id)->gm_tag == false);
    stored.restore(id);
    assert(world.find(id)->dev_tag_wanted == true && world.find(id)->gm_tag_wanted == false);
    stored.save_gm_tag(id, true);
    assert(preferences.load(id)->gm_tag == true && preferences.load(id)->dev_tag == false);
    stored.save_gm_tag(id, false);
    assert(preferences.load(id)->gm_tag == false && preferences.load(id)->dev_tag == false);

    assert(world.set_attunements(id, {0x41, 0x42, 0x43}));
    stored.save_attunements(id);
    assert(attunements.load(id).size() == 3);         // the freshly discovered shrine is stored

    // restore() cached what node_roles.save seeded above.
    assert(stored.node_roles(id).mayor == 0x51 && stored.node_roles(id).citizen == 0x51);
    // ... and the reputation the same way: read at restore, then only a committed grant changes it.
    assert(stored.node_reputation(id).size() == 1 &&
           stored.node_reputation(id).at(0x5429e82cbafb002bLL).amount == 74646.0f);
    stored.adopt_node_reputation(id, 0x5429e82cbafb002bLL, {75312.0f, 639033215431680000LL});
    assert(stored.node_reputation(id).at(0x5429e82cbafb002bLL).amount == 75312.0f);

    // save_node_roles: the database first, the cache only once it succeeded.
    assert(stored.save_node_roles(id, {0x52, 0x52}));
    assert(stored.node_roles(id).mayor == 0x52 && stored.node_roles(id).citizen == 0x52);
    assert(node_roles.load(id).mayor == 0x52);

    // reload_node_roles: the stored row into the cache and back, whatever the cache held. A row written behind the
    // cache's back (an SQL edit, another character's save demoting this one -- NodeRoleStore::save) is picked up, every
    // column of it, which is what !setmayor builds its write on; a character with no row reads as the default pair.
    {
        storage::pg::NodeRoles behind;
        behind.citizen = 0x61;
        behind.mayor = 0;
        behind.cooldown_end = 1770149241;
        behind.dues_due_at = 1770318447;
        behind.join_order = 7;
        behind.dues_paid = 3;
        behind.level_impact = 1.25;
        behind.rank_impact = 0.5;
        behind.dues_required = 9;
        node_roles.save(id, behind);
        assert(stored.node_roles(id).citizen == 0x52);   // the cache is stale until it is read again
        const auto reloaded = stored.reload_node_roles(id);
        assert(reloaded.has_value() && *reloaded == behind);
        assert(stored.node_roles(id) == behind);          // and the cache now holds it
        // Reading again changes nothing; a row that is not there comes back as the default, and is cached as such.
        assert(stored.reload_node_roles(id) == reloaded);
        const auto none = stored.reload_node_roles("no-roles-row");
        assert(none.has_value() && none->empty() && stored.node_roles("no-roles-row").empty());
        node_roles.save(id, {0x52, 0x52});                // back to what the lines below expect
        assert(stored.reload_node_roles(id)->mayor == 0x52);
    }

    // t_f962688f: the same rank bought in two weapon trees is two picks, and
    // both come back. 82 of a weapon tree's 85 ranks have the same id in all
    // fourteen weapon trees (Weapon_Passive_Finisher_Damage's first rank in a
    // Sword and in a Great Axe here); the store keys a row by (rank, tree), so
    // neither may overwrite or drop the other -- not on a relog, not after a
    // server restart.
    {
        constexpr uint64_t kSword = 0x5429e5c630440011ULL, kAxe = 0x5429e5c630880014ULL;
        constexpr uint64_t kFinisherRank = 0x5429e67051d30012ULL;
        const auto holds = [&](const std::vector<world::SkillPurchase>& purchases, uint64_t tree) {
            return std::count_if(purchases.begin(), purchases.end(), [&](const world::SkillPurchase& held) {
                       return held.rank == kFinisherRank && held.tree == tree;
                   }) == 1;
        };
        const auto both_held = [&](const std::vector<world::SkillPurchase>& purchases) {
            return holds(purchases, kSword) && holds(purchases, kAxe);
        };
        const auto before = skills.load(id).size();
        assert(world.purchase_skill(id, {kFinisherRank, 0x22, kSword, 0x22, 0, 0}, true));
        assert(world.purchase_skill(id, {kFinisherRank, 0x22, kAxe, 0x22, 0, 0}, true));
        stored.save_build(id);
        assert(skills.load(id).size() == before + 2);
        assert(both_held(skills.load(id)));

        // Relog: the same server, the character seated again and restored.
        world.logout("conn");
        assert(world.login("conn", id));
        stored.restore(id);
        assert(both_held(world.find(id)->skills));
        stored.save_build(id);                            // a save right after the relog keeps both
        assert(skills.load(id).size() == before + 2 && both_held(skills.load(id)));

        // Restart: a new world and a new persistence over the same database.
        world.logout("conn");
        net::world_state::WorldState restarted(character_store);
        assert(restarted.login("conn", id));
        net::CharacterPersistence reread(database, restarted, character_store);
        reread.restore(id);
        assert(both_held(restarted.find(id)->skills));
        assert(restarted.find(id)->skills.size() == before + 2);
        reread.save_build(id);
        assert(skills.load(id).size() == before + 2 && both_held(skills.load(id)));

        // Refunding one tree's pick leaves the other tree's alone.
        assert(restarted.purchase_skill(id, {kFinisherRank, 0x22, kAxe, 0x22, 0, 0}, false));
        reread.save_build(id);
        assert(holds(skills.load(id), kSword) && !holds(skills.load(id), kAxe));
        restarted.logout("conn");
    }

    // Rogue poison ranks in both authored rows round-trip through the real
    // CharacterPersistence/SkillStore save-and-restore path used after a
    // confirmed build. This is a database relog regression, not a UI test.
    const auto docs = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "design";
    const auto catalog = abilities::SkillTreeCatalog::load(docs / "skill-trees.json");
    const auto* rogue = catalog.find("Rogue");
    assert(rogue);
    std::vector<const abilities::SkillTreeNode*> poison_rows;
    for (const auto& node : rogue->nodes)
        if (node.slot_name == "Rogue_Poison_Choice1" || node.slot_name == "Rogue_Poison_Choice2")
            poison_rows.push_back(&node);
    assert(poison_rows.size() == 2);
    for (const auto* row : poison_rows) assert(row->choices.size() == 4);
    for (std::size_t choice = 0; choice < 4; ++choice) {
        auto poison_character = record;
        poison_character.id = id + "-poison-" + std::to_string(choice);
        poison_character.class_name = "Rogue";
        character_store.save(poison_character);
        Cleanup poison_cleanup{character_store, poison_character.id};
        std::vector<world::SkillPurchase> selected;
        for (const auto* row : poison_rows) {
            const auto& rank = row->choices[choice].ranks.at(0);
            selected.push_back({rank.id, catalog.rank_type(), rogue->id, catalog.tree_type(), 0, 0});
        }
        {
            net::world_state::WorldState connected(character_store);
            assert(connected.login("poison", poison_character.id));
            net::CharacterPersistence session(database, connected, character_store);
            session.restore(poison_character.id);
            for (const auto& rank : selected)
                assert(connected.purchase_skill(poison_character.id, rank, true));
            session.save_build(poison_character.id);
            const auto saved = skills.load(poison_character.id);
            assert(saved.size() == 2);
            for (const auto& rank : selected)
                assert(std::any_of(saved.begin(), saved.end(), [&](const auto& stored_rank) {
                    return stored_rank.rank == rank.rank && stored_rank.tree == rank.tree;
                }));
        }
        { // A fresh WorldState and persistence object, no in-memory ranks reused.
            net::world_state::WorldState reconnected(character_store);
            assert(reconnected.login("poison-relog", poison_character.id));
            net::CharacterPersistence session(database, reconnected, character_store);
            session.restore(poison_character.id);
            const auto restored = reconnected.snapshot("poison-relog");
            assert(restored && restored->skills.size() == 2);
            for (const auto& rank : selected)
                assert(std::any_of(restored->skills.begin(), restored->skills.end(), [&](const auto& restored_rank) {
                    return restored_rank.rank == rank.rank && restored_rank.tree == rank.tree;
                }));
            session.save_build(poison_character.id);
            assert(skills.load(poison_character.id).size() == 2);
        }
    }

    std::cout << "test_character_persistence: ok (schema version " << version << ")\n";
    return 0;
}
