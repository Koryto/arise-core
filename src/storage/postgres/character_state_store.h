#pragma once
// Where a character stands, what it has learned, what it prefers, which
// Embersprings it is attuned to and what coin it carries (docs/persistence.md).
//
// Three files became three tables, and each keeps the shape its JSON store
// had, so the callers in GameServer did not have to change how they think:
// a position is read for one character in one world, a skill build is written
// whole, a preference is absent until the player changes it. What changed is
// that a write no longer rewrites every other character's row to save one.
//
// Every statement is a call of a function of migration 149 (player.character_*,
// node.character_node_roles_*, economy.character_currencies_of; docs/persistence.md
// "Database functions"): the store never names a table. A function runs in
// the caller's transaction, so the atomicity each method had is the function's.
#include "net/character/character_position.h"
#include "net/character/character_preferences.h"
#include "protocol/emit/actionbar_codec.h"
#include "storage/postgres/connection.h"
#include "storage/postgres/money_tag.h"
#include "storage/postgres/wallet_adjust.h"
#include "world/character.h"
#include "world/game_clock.h"
#include "features/nodes/data/node_mayor.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::storage::pg {

// The spawn position of a character in one world. A position stored for a
// different world is no position for this one — the character has never been
// there — which is why the world is part of the read and not just a column.
class PositionStore {
public:
    explicit PositionStore(Database& database) : database_(database) {}

    std::optional<aoc::net::CharacterPosition> load(const std::string& id, const std::string& world) {
        auto session = database_.session();
        const auto rows = session.exec("select * from player.character_position_load($1, $2)", {id, world});
        if (rows.empty()) return std::nullopt;
        const aoc::net::CharacterPosition position{rows.real(0, 0), rows.real(0, 1), rows.real(0, 2)};
        // A stored position that is no longer plausible is dropped, not
        // returned: the character then spawns where a new one would.
        return aoc::net::valid_character_position(position) ? std::optional(position) : std::nullopt;
    }

    void save(const std::string& id, const std::string& world, const aoc::net::CharacterPosition& position) {
        if (id.empty() || world.empty() || !aoc::net::valid_character_position(position))
            throw std::invalid_argument("Invalid character position or identity");
        auto session = database_.session();
        session.exec("select player.character_position_save($1, $2, $3::double precision, $4::double precision, $5::double precision)",
                     {id, world, std::to_string(position[0]), std::to_string(position[1]),
                      std::to_string(position[2])});
    }

private:
    Database& database_;
};

// The skill ranks a character bought (docs/abilities.md). A build is saved
// whole because that is how the world holds it; inside one transaction the
// replacement is atomic, so a failed save leaves the previous build standing.
// Experience on every clock but adventuring: one row per leveling type the
// character has earned on (docs/experience-progress.md). The level is derived
// from the type's curve, so only the experience is stored.
class LevelingStore {
public:
    std::map<uint64_t, int64_t> load(const std::string& id) {
        auto session = database_.session();
        const auto rows = session.exec("select * from player.character_leveling_load($1)", {id});
        std::map<uint64_t, int64_t> experience;
        for (int row = 0; row < rows.rows(); ++row)
            experience[rows.identifier(row, 0)] = rows.integer(row, 1);
        return experience;
    }

    void save(const std::string& id, uint64_t leveling_type, int64_t experience) {
        if (id.empty() || !leveling_type) throw std::invalid_argument("A leveling row needs a character and a type");
        if (experience < 0) throw std::invalid_argument("Experience must be nonnegative");
        auto session = database_.session();
        session.exec("select player.character_leveling_save($1, $2::numeric, $3::bigint)",
                     {id, std::to_string(leveling_type), std::to_string(experience)});
    }

    explicit LevelingStore(Database& database) : database_(database) {}
private:
    Database& database_;
};

class SkillStore {
public:
    explicit SkillStore(Database& database) : database_(database) {}

    std::vector<world::SkillPurchase> load(const std::string& id) {
        auto session = database_.session();
        const auto rows = session.exec("select * from player.character_skills_load($1)", {id});
        std::vector<world::SkillPurchase> purchases;
        purchases.reserve(static_cast<size_t>(rows.rows()));
        for (int row = 0; row < rows.rows(); ++row)
            purchases.push_back({rows.identifier(row, 0), rows.identifier(row, 1), rows.identifier(row, 2),
                                 rows.identifier(row, 3), rows.identifier(row, 4), rows.identifier(row, 5)});
        return purchases;
    }

    void save(const std::string& id, const std::vector<world::SkillPurchase>& purchases) {
        if (id.empty()) throw std::invalid_argument("A skill build needs a character id");
        auto session = database_.session();
        // One call for the whole build, not one per rank: the function deletes the old build and inserts the
        // new one in the caller's transaction, so a failed save leaves the previous build standing.
        std::string rows = "[";
        for (const auto& purchase : purchases) {
            // A purchase without a rank or a tree is not one; the JSON store
            // dropped those on read, and they are refused here on write.
            if (!purchase.rank || !purchase.tree) continue;
            rows += (rows.size() > 1 ? ",{\"rank\":" : "{\"rank\":") + std::to_string(purchase.rank) +
                    ",\"rank_type\":" + std::to_string(purchase.rank_type) + ",\"tree\":" + std::to_string(purchase.tree) +
                    ",\"tree_type\":" + std::to_string(purchase.tree_type) + ",\"leveling\":" + std::to_string(purchase.leveling) +
                    ",\"leveling_type\":" + std::to_string(purchase.leveling_type) + "}";
        }
        session.exec("select player.character_skills_replace($1, $2::jsonb)", {id, rows + "]"});
    }

private:
    Database& database_;
};

// The action bar a character last had (docs/abilities.md). In retail it
// travels in the character persistence payload next to equipment and
// backpack, so it belongs to the character rather than to the session: the
// client owns the layout while playing and tells the server about every
// change, the server hands it back at login.
//
// Written whole, like a skill build: the client sends one slot at a time but
// the bar is what it is, and replacing it inside one transaction means a
// failed save leaves the previous bar standing rather than half of it.
class ActionbarStore {
public:
    using Slot = aoc::protocol::emit::ActionbarSlot;

    explicit ActionbarStore(Database& database) : database_(database) {}

    std::vector<Slot> load(const std::string& id) {
        auto session = database_.session();
        const auto rows = session.exec("select * from player.character_actionbar_load($1)", {id});
        std::vector<Slot> slots;
        slots.reserve(static_cast<size_t>(rows.rows()));
        for (int row = 0; row < rows.rows(); ++row) {
            Slot slot;
            slot.bank = static_cast<int32_t>(rows.integer(row, 0));
            slot.slot = static_cast<int32_t>(rows.integer(row, 1));
            slot.use_type = static_cast<uint8_t>(rows.integer(row, 2));
            slot.instigator = static_cast<uint8_t>(rows.integer(row, 3));
            slot.ability_id = rows.identifier(row, 4);
            slot.skill_rank_id = rows.identifier(row, 5);
            slot.pet_command_id = rows.identifier(row, 6);
            slot.item_record_id = rows.identifier(row, 7);
            slot.item_guid = guid_from_text(rows.text(row, 8));
            slot.rarity = static_cast<uint8_t>(rows.integer(row, 9));
            slot.quality = static_cast<int32_t>(rows.integer(row, 10));
            slot.combo_button = static_cast<uint8_t>(rows.integer(row, 11));
            // An empty slot is never stored; one that arrives anyway is no bar entry.
            if (!slot.empty()) slots.push_back(slot);
        }
        return slots;
    }

    void save(const std::string& id, const std::vector<Slot>& slots) {
        if (id.empty()) throw std::invalid_argument("An action bar needs a character id");
        auto session = database_.session();
        std::string rows = "[";
        for (const auto& slot : slots) {
            if (slot.empty()) continue;
            // The guid is digits and dashes, so it needs no JSON escaping.
            rows += std::string(rows.size() > 1 ? "," : "") + "{\"bank\":" + std::to_string(slot.bank) + ",\"slot\":" + std::to_string(slot.slot) +
                    ",\"use_type\":" + std::to_string(static_cast<unsigned>(slot.use_type)) +
                    ",\"instigator\":" + std::to_string(static_cast<unsigned>(slot.instigator)) +
                    ",\"ability\":" + std::to_string(slot.ability_id) + ",\"skill_rank\":" + std::to_string(slot.skill_rank_id) +
                    ",\"pet_command\":" + std::to_string(slot.pet_command_id) + ",\"item\":" + std::to_string(slot.item_record_id) +
                    ",\"item_guid\":\"" + guid_to_text(slot.item_guid) + "\",\"rarity\":" + std::to_string(static_cast<unsigned>(slot.rarity)) +
                    ",\"quality\":" + std::to_string(slot.quality) + ",\"combo_button\":" + std::to_string(static_cast<unsigned>(slot.combo_button)) + "}";
        }
        session.exec("select player.character_actionbar_replace($1, $2::jsonb)", {id, rows + "]"});
    }

private:
    // The item instance guid is the client's four 32-bit words. It is an
    // identity, never arithmetic, so it is stored the way it is read.
    static std::string guid_to_text(const std::array<uint32_t, 4>& guid) {
        std::string out;
        for (const auto part : guid) out += (out.empty() ? "" : "-") + std::to_string(part);
        return out;
    }
    static std::array<uint32_t, 4> guid_from_text(const std::string& text) {
        std::array<uint32_t, 4> guid{};
        size_t begin = 0;
        for (size_t part = 0; part < guid.size() && begin <= text.size(); ++part) {
            const auto dash = text.find('-', begin);
            const auto piece = text.substr(begin, dash == std::string::npos ? dash : dash - begin);
            if (!piece.empty()) guid[part] = static_cast<uint32_t>(std::stoul(piece));
            if (dash == std::string::npos) break;
            begin = dash + 1;
        }
        return guid;
    }
    Database& database_;
};

// The Embersprings a character is attuned to, by attune record, in the order
// it attuned (docs/embersprings.md, "Discovery and attunement"). Written
// whole, like a skill build: the set is small -- 64 shrines in this world --
// and replacing it inside one transaction leaves the previous set standing
// if the save fails. A discovery adds one; `!attune` can take them all away.
class AttunementStore {
public:
    explicit AttunementStore(Database& database) : database_(database) {}

    std::vector<uint64_t> load(const std::string& id) {
        auto session = database_.session();
        const auto rows = session.exec("select * from player.character_attunements_load($1)", {id});
        std::vector<uint64_t> records;
        records.reserve(static_cast<size_t>(rows.rows()));
        for (int row = 0; row < rows.rows(); ++row) records.push_back(rows.identifier(row, 0));
        return records;
    }

    void save(const std::string& id, const std::vector<uint64_t>& records) {
        if (id.empty()) throw std::invalid_argument("Attunements need a character id");
        auto session = database_.session();
        std::string rows = "[";
        for (size_t at = 0; at < records.size(); ++at) {
            const auto record = records[at];
            const auto before = records.begin() + static_cast<std::ptrdiff_t>(at);
            // 0 is no record, and a record twice is one attunement, kept
            // where it came first.
            if (!record || std::find(records.begin(), before, record) != before) continue;
            rows += std::string(rows.size() > 1 ? "," : "") + "{\"record\":" + std::to_string(record) + ",\"ordinal\":" + std::to_string(at) + "}";
        }
        session.exec("select player.character_attunements_replace($1, $2::jsonb)", {id, rows + "]"});
    }

private:
    Database& database_;
};

// The Emberspring set as home, by attune record (docs/embersprings.md,
// "Interacting with a shrine, and a home"). One row or none: a character that
// never set one has never had a 142 answered `SetHome` for it.
class HomeAttunementStore {
public:
    explicit HomeAttunementStore(Database& database) : database_(database) {}

    /// What the row holds: the home (0: none) and when a respawn at a home was
    /// last taken (HomeAttunementLastUsed, game clock; 0: never).
    struct Row {
        uint64_t attune_record = 0;
        double respawn_used_at = 0;
        bool operator==(const Row&) const = default;
    };

    /// The zero row for a character with no home and no respawn at one, or one
    /// nobody has restored yet.
    Row load_row(const std::string& id) {
        auto session = database_.session();
        const auto rows = session.exec("select * from player.character_home_load($1)", {id});
        if (rows.rows() == 0) return {};
        // The stamp is kept in Unix seconds (migration 232), held on the synchronized clock (world/game_clock.h).
        return {rows.identifier(0, 0), aoc::world::GameClock::from_unix(rows.real(0, 1))};
    }

    /// The whole row: replaced like `AttunementStore::save`, and removed
    /// outright when there is neither a home nor a respawn stamp to keep. The
    /// stamp is the player's, not the shrine's: a row stays for it with
    /// `attune_record` 0, so changing or clearing the home does not shorten the
    /// 7200 s wait.
    void save(const std::string& id, const Row& row) {
        if (id.empty()) throw std::invalid_argument("A home needs a character id");
        auto session = database_.session();
        char exact_used_at[32];
        std::snprintf(exact_used_at, sizeof exact_used_at, "%.17g", aoc::world::GameClock::to_unix(row.respawn_used_at));
        session.exec("select player.character_home_save($1, $2::numeric, $3::double precision)",
                     {id, std::to_string(row.attune_record), exact_used_at});
    }

private:
    Database& database_;
};

// The mayor/citizen node pair `!mayor` sets on one character's own OwnerInfo
// (protocol notes, "The mayor gate"): `MayorNode` and
// `CitizenNodeGuid` together, because the client's `IsMayor()` reads both and
// is true only when they agree -- nothing that writes this row ever means to
// set one field without the other.
//
// Beside the pair, the Citizenship Manager's own state for the same row
// (migrations 23 and 24, docs/citizenship.md): `cooldown_end` (OwnerInfo
// handle 84, unix seconds) after a renounce, `dues_due_at` the next dues date,
// `join_order` the citizen's monotonic number in the node (never reused; the
// live CitizenshipRank derives from it), `dues_paid` the vouchers paid this
// period, and the dues snapshot (`level_impact`, `rank_impact`, `dues_required`
// -- 0 = none taken yet). A row with every field zero is no row.
struct NodeRoles {
    int64_t citizen = 0;
    int64_t mayor = 0;
    int64_t cooldown_end = 0;
    int64_t dues_due_at = 0;
    int64_t join_order = 0;
    int32_t dues_paid = 0;
    double level_impact = 1.0;
    double rank_impact = 1.0;
    int32_t dues_required = 0;

    bool empty() const {
        return !citizen && !mayor && !cooldown_end && !dues_due_at && !join_order && !dues_paid && !dues_required;
    }
    bool operator==(const NodeRoles&) const = default;
};

// One row or none, replaced whole like `HomeAttunementStore` just above:
// a character that has never been a citizen or a mayor, or whose last
// `!mayor off` cleared both, has no row here at all.
class NodeRoleStore {
public:
    /// A double as Postgres reads it back bit for bit (to_string keeps only six decimals).
    static std::string exact(double value) {
        char text[32];
        std::snprintf(text, sizeof text, "%.17g", value);
        return text;
    }

    explicit NodeRoleStore(Database& database) : database_(database) {}

    /// `{0, 0}` for a character with no row -- never a citizen or a mayor,
    /// or `!mayor off` since.
    NodeRoles load(const std::string& id) {
        auto session = database_.session();
        const auto rows = session.exec("select * from node.character_node_roles_load($1)", {id});
        if (rows.empty()) return {};
        return {static_cast<int64_t>(rows.identifier(0, 0)), static_cast<int64_t>(rows.identifier(0, 1)),
                rows.integer(0, 2), rows.integer(0, 3), rows.integer(0, 4), static_cast<int32_t>(rows.integer(0, 5)),
                rows.real(0, 6), rows.real(0, 7), static_cast<int32_t>(rows.integer(0, 8))};
    }

    /// The whole row: replaced like `HomeAttunementStore::save`, and removed
    /// outright when every field is zero -- there is no "citizen and mayor of nothing"
    /// row to keep. One mayor per node: installing `id` as `roles.mayor`'s
    /// mayor clears `mayor_node` for every OTHER character who held it,
    /// inside this same transaction -- their own `citizen_node` is left
    /// alone, so a demoted mayor stays a citizen. A displaced character's
    /// own cached `NodeRoles` (`CharacterPersistence::node_roles_cache_`)
    /// is not touched here; NodeMayorService reads it again
    /// (`reload_node_roles`) and tells its connection.
    void save(const std::string& id, const NodeRoles& roles) {
        auto session = database_.session();
        save(session, id, roles);
    }
    /// The same on the caller's open transaction -- the row stored with the goods it goes with (a citizenship's
    /// vouchers: PostgresInventoryRepository::with_companion). One statement or two, and none opens its own.
    /// `only_if_free`: a join. The upsert's update branch applies only to a row that is a citizen and a mayor of
    /// nothing (a stored cooldown is no hindrance), so a character that is a citizen or mayor in the database while
    /// the server's cache is stale cannot take a second node; no row affected throws, and the join's transaction
    /// rolls back with its number.
    static void save(Session& session, const std::string& id, const NodeRoles& roles, bool only_if_free = false) {
        if (id.empty()) throw std::invalid_argument("Node roles need a character id");
        if (roles.empty()) {
            session.exec("select node.character_node_roles_clear($1)", {id});
            return;
        }
        // One function, so one transaction: the demotion of the node's previous mayor (other characters' rows only)
        // and the upsert of this row. It answers whether the row was written.
        const auto written = session.exec(
            "select node.character_node_roles_save($1, $2::numeric, $3::numeric, $4::bigint, $5::bigint, $6::bigint, $7::integer,"
            " $8::double precision, $9::double precision, $10::integer, $11::boolean)",
            {id, std::to_string(static_cast<uint64_t>(roles.citizen)),
             std::to_string(static_cast<uint64_t>(roles.mayor)), std::to_string(roles.cooldown_end),
             std::to_string(roles.dues_due_at), std::to_string(roles.join_order),
             std::to_string(roles.dues_paid), exact(roles.level_impact), exact(roles.rank_impact),
             std::to_string(roles.dues_required), only_if_free ? "true" : "false"});
        if (only_if_free && !written.boolean(0, 0))
            throw DatabaseError("character " + id + " is already a citizen or a mayor of a node; no second settlement");
    }

    /// The join_order the next citizen of `node` takes, from the node's counter: one past the last handed out,
    /// never reused even after the highest citizen left (migration 24; 1 for a node's first citizen). One upsert on
    /// the caller's transaction (CharacterPersistence::node_roles_companion, a join): it locks the counter row until
    /// that transaction ends, so two joins of one node get two numbers and the second waits for the first's commit; a
    /// join that rolls back gives its number back.
    static int64_t next_join_order(Session& session, int64_t node) {
        const auto rows = session.exec("select node.next_join_order($1::numeric)",
                                       {std::to_string(static_cast<uint64_t>(node))});
        return rows.integer(0, 0);
    }

    /// The citizens of `node` who joined before `join_order` and are still there (a row with join_order 0 -- a
    /// `!mayor` citizen -- has no place in the order): the live position is one more than this.
    int32_t citizens_before(int64_t node, int64_t join_order) {
        auto session = database_.session();
        const auto rows = session.exec("select node.citizens_before($1::numeric, $2::bigint)",
                                       {std::to_string(static_cast<uint64_t>(node)), std::to_string(join_order)});
        return static_cast<int32_t>(rows.integer(0, 0));
    }

    /// Every node's citizen count (a row's `citizen_node`; a mayor is a citizen too): idx 29's value, read once
    /// by NodeLevelService's load and again for a node after each join or renounce -- never per tick.
    std::map<int64_t, uint32_t> citizen_counts() {
        auto session = database_.session();
        const auto rows = session.exec("select * from node.citizen_counts()");
        std::map<int64_t, uint32_t> out;
        for (int row = 0; row < rows.rows(); ++row)
            out[static_cast<int64_t>(rows.identifier(row, 0))] = static_cast<uint32_t>(rows.integer(row, 1));
        return out;
    }
    uint32_t citizen_count(int64_t node) {
        auto session = database_.session();
        const auto rows = session.exec("select node.citizen_count($1::numeric)",
                                       {std::to_string(static_cast<uint64_t>(node))});
        return static_cast<uint32_t>(rows.integer(0, 0));
    }

    /// Every node with a mayor right now, joined against `characters` for
    /// the display name `NodeLevels` needs to fill `NodeIDToClientNodeData`'s
    /// own `Mayor` (features/nodes/net/node_levels.h, docs/re-mayor-and-
    /// buildings.md "The node table's Mayor field"). `save()` above keeps
    /// this table to one mayor row per node, so the join never doubles up.
    std::map<int64_t, aoc::world::NodeMayor> mayors() {
        auto session = database_.session();
        const auto rows = session.exec("select * from node.mayors()");
        std::map<int64_t, aoc::world::NodeMayor> out;
        for (int row = 0; row < rows.rows(); ++row)
            out[static_cast<int64_t>(rows.identifier(row, 0))] = {rows.text(row, 1), rows.text(row, 2)};
        return out;
    }

private:
    Database& database_;
};

// A character's coin, by CurrencyDef (docs/trading.md 4.3): the whole purse
// WalletReplication tells the client about (net/character/wallet_replication.h),
// kept in develop's character_currencies (migration 16) since the develop sync
// (decision D1, 2026-10-01; migration 46 moved 40's character_wallet rows
// here, 47 dropped that table). `save` writes it whole, like the attuned set: a purchase or a sale changes
// the character first, and what is stored is what it ended up with. `adjust` is for a caller that has a delta
// (a price, a fee): the database adds it, so two writers cannot overwrite each other. A
// currency spent to nothing keeps its row at 0, as it did in character_wallet.
class WalletStore {
public:
    explicit WalletStore(Database& database) : database_(database) {}

    std::map<uint64_t, uint64_t> load(const std::string& id) {
        auto session = database_.session();
        return load(session, id);
    }
    // The same on the caller's session (a worker's own connection or transaction); touches no member.
    static std::map<uint64_t, uint64_t> load(Session& session, const std::string& id) {
        const auto rows = session.exec("select * from economy.character_currencies_of($1)", {id});
        std::map<uint64_t, uint64_t> wallet;
        for (int row = 0; row < rows.rows(); ++row)
            wallet[rows.identifier(row, 0)] = rows.unsigned_integer(row, 1);
        return wallet;
    }

    // One currency moves by `delta` and never below zero: economy.adjust (migration 30, docs/persistence.md
    // "Database functions") updates under the row lock, so two writers add up and no caller reads the balance first.
    // Returns the new balance, which the caller's in-memory wallet adopts after the commit. Throws a DatabaseError
    // with kInsufficientFunds (AR001) when the debit is larger than the balance. The second form runs inside the
    // caller's transaction (PostgresInventoryRepository::with_companion: an item grant and its payment commit
    // together). `tag` says why: the function books the change into economy.money_ledger with it (migration 131).
    int64_t adjust(const std::string& id, uint64_t currency, int64_t delta, const MoneyTag& tag) {
        auto session = database_.session();
        return adjust(session, id, currency, delta, tag);
    }
    static int64_t adjust(Session& session, const std::string& id, uint64_t currency, int64_t delta, const MoneyTag& tag) {
        return adjust_wallet(session, id, currency, delta, tag);
    }

private:
    Database& database_;
};

// What the player chose, not what the account grants (docs/gm-mode.md).
// Nothing stored means the character has never changed a preference.
class PreferenceStore {
public:
    explicit PreferenceStore(Database& database) : database_(database) {}

    std::optional<aoc::net::CharacterPreferences> load(const std::string& id) {
        auto session = database_.session();
        const auto rows = session.exec("select * from player.character_preferences_load($1)", {id});
        if (rows.empty()) return std::nullopt;
        aoc::net::CharacterPreferences preferences{rows.boolean(0, 0), rows.boolean(0, 1), rows.boolean(0, 2)};
        if (!rows.null(0, 3)) preferences.ranged_weapon = rows.boolean(0, 3);
        preferences.dev_tag = rows.boolean(0, 4);
        return preferences;
    }

    void save(const std::string& id, const aoc::net::CharacterPreferences& preferences) {
        if (id.empty()) throw std::invalid_argument("Preferences need a character id");
        auto session = database_.session();
        // `save_preference` (character_persistence.h) rebuilds this row from
        // whichever fields the caller's `change` touched; a helmet or cape
        // toggle, or the GM/DEV tag, never carries `ranged_weapon` and would
        // otherwise write it NULL here, erasing the drawn weapon set every
        // time something else about the character changes
        // (docs/persistence.md). Nothing ever means to clear the set on
        // purpose, so a NULL from this caller keeps whatever is already
        // stored instead of overwriting it.
        session.exec("select player.character_preferences_save($1, $2::boolean, $3::boolean, $4::boolean, $5::boolean, $6::boolean)",
                     {id, preferences.gm_tag ? "true" : "false",
                      preferences.helmet_visible ? "true" : "false",
                      preferences.cape_visible ? "true" : "false",
                      preferences.ranged_weapon ? std::optional<std::string>(*preferences.ranged_weapon ? "true" : "false")
                                                : std::nullopt,
                      preferences.dev_tag ? "true" : "false"});
    }

private:
    Database& database_;
};
}
