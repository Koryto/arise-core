#pragma once
// Who exists: the character list the lobby owns and the progress the world
// writes, in one row per character (docs/persistence.md).
//
// These were two files. `characters.json` held the list, and because the lobby
// rewrote the whole array on every create and delete, any field it did not
// know about was lost — `game_master`, which nothing but a hand edit ever set,
// disappeared the next time a character was made. Experience therefore lived
// in a second file per character so the world could write it without the lobby
// overwriting it. One row with one column per fact ends both problems: each
// writer updates its own columns and leaves the rest standing.
#include "features/accounts/net/game_token_resolver.h"
#include "net/world_state/character_repository.h"
#include "storage/postgres/connection.h"
#include "world/character.h"

#include <cmath>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::storage::pg {

/// What the lobby accepts of a CreateCharacterRequest, checked BEFORE the blob is copied, decoded or logged.
/// - The creation blob: the largest real one on record is 6631 bytes (docs/SESSION-2026-04-24-DEEP-RE-FINDINGS.md:50, a Mage's
///   CreateCharacterInfo); we allow four times that. Larger: refused (ICS_STATUS_CODE_ERROR_REQUEST_FAILED).
/// - The name: NO SOURCE gives the retail client's limits (docs, captures and the dumps hold none), so these are OUR choice:
///   1 to 32 bytes of UTF-8, no control character (C0, DEL, C1), no leading or trailing space. Postgres rejects invalid UTF-8
///   on its own (any failure of the insert is 205). The test names (up to 12 characters) and every name in the docs fit.
inline constexpr size_t kMaxCreateInfoBytes = 4 * 6631;
inline constexpr size_t kMaxCharacterNameBytes = 32;

inline bool valid_character_name(std::string_view name) {
    if (name.empty() || name.size() > kMaxCharacterNameBytes || name.front() == ' ' || name.back() == ' ') return false;
    for (size_t i = 0; i < name.size(); ++i) {
        const auto c = static_cast<unsigned char>(name[i]);
        if (c < 0x20 || c == 0x7F) return false;
        if (c == 0xC2 && i + 1 < name.size() && static_cast<unsigned char>(name[i + 1]) >= 0x80 &&
            static_cast<unsigned char>(name[i + 1]) <= 0x9F) return false;  // U+0080..U+009F, the C1 controls
    }
    return true;
}

// A character as the lobby knows it: what it shows in the character list and
// what it needs to put the client back into the world.
struct CharacterRecord {
    std::string id, name, world_id, class_name, race_name, gender_name;
    std::string create_info_hex; // the client's opaque creation blob
    uint64_t archetype_id = 0, race_id = 0, gender_id = 0;
    uint32_t level = 1;
    uint64_t created_at_ms = 0;
    bool game_master = false;
    /// The owning account's id, 32 lowercase hex digits (aoc::accounts::canonical_account_id; player.characters.account_id,
    /// migration 74: NOT NULL). The development account's unless the caller says otherwise (docs/accounts.md).
    std::string account = std::string(aoc::accounts::kDevAccountId);
};

class CharacterStore final : public aoc::net::world_state::ICharacterRepository {
public:
    explicit CharacterStore(Database& database) : database_(database) {}

    // ── The world's view (ICharacterRepository) ──────────────────────────────
    std::optional<world::CharacterIdentity> find(const std::string& id) const override {
        auto session = database_.session();
        const auto rows = session.exec("select * from player.character_identity($1)", {id});
        if (rows.empty()) return std::nullopt;
        return world::CharacterIdentity{rows.text(0, 0), rows.text(0, 1), rows.text(0, 2), rows.text(0, 3),
                                        rows.identifier(0, 4), static_cast<uint32_t>(rows.unsigned_integer(0, 5)),
                                        rows.boolean(0, 6)};
    }

    /// The owning account of a character, 32 lowercase hex digits (canonical_account_id); nullopt for a character that is not stored.
    std::optional<std::string> account_of(const std::string& id) const {
        auto session = database_.session();
        const auto rows = session.exec("select player.character_account_of($1)", {id});
        if (rows.null(0, 0)) return std::nullopt;
        return rows.text(0, 0);
    }

    // Nothing stored means the character has never been awarded experience;
    // that is not the same as zero, which is why the column is read through an
    // existence check rather than defaulted.
    std::optional<int64_t> experience(const std::string& id) const override {
        auto session = database_.session();
        const auto rows = session.exec("select experience from player.character_progress_of($1)", {id});
        if (rows.empty()) return std::nullopt;
        return rows.integer(0, 0);
    }

    std::optional<int64_t> experience_debt(const std::string& id) const override {
        auto session = database_.session();
        const auto rows = session.exec("select experience_debt from player.character_progress_of($1)", {id});
        if (rows.empty()) return std::nullopt;
        return rows.integer(0, 0);
    }

    std::optional<aoc::net::world_state::StoredCorruption> corruption(const std::string& id) const override {
        auto session = database_.session();
        const auto rows = session.exec("select corruption, corruption_blight from player.character_progress_of($1)", {id});
        if (rows.empty()) return std::nullopt;
        return aoc::net::world_state::StoredCorruption{static_cast<float>(rows.real(0, 0)),
                                                       static_cast<float>(rows.real(0, 1))};
    }

    // Both values in one statement (docs/pvp-corruption.md). A float goes in as its nine significant digits, which
    // is exact for a float4 column, so what is read back is the float that was written.
    void save_corruption(const std::string& id, float corruption, float blight) override {
        if (!std::isfinite(corruption) || !std::isfinite(blight) || corruption < 0 || blight < 0)
            throw std::invalid_argument("Corruption and Blight must be finite and nonnegative");
        const auto text = [](float value) {
            char buffer[32];
            std::snprintf(buffer, sizeof buffer, "%.9g", static_cast<double>(value));
            return std::string(buffer);
        };
        auto session = database_.session();
        const auto rows = session.exec("select player.character_set_corruption($1, $2::real, $3::real)",
                                       {id, text(corruption), text(blight)});
        if (!rows.boolean(0, 0)) throw DatabaseError("No character " + id + " to store Corruption for");
    }

    void save_experience(const std::string& id, int64_t total) override {
        if (total < 0) throw std::invalid_argument("Experience must be nonnegative");
        auto session = database_.session();
        const auto rows = session.exec("select player.character_save_experience($1, $2::bigint)", {id, std::to_string(total)});
        if (!rows.boolean(0, 0)) throw DatabaseError("No character " + id + " to award experience to");
    }

    // Writes only the name; the database's per-world unique index decides collisions atomically.
    void save_name(const std::string& id, const std::string& name) override;

    // The XP total and the level it reaches in one statement; `characters.level` was written only by the lobby's
    // old list sync, so the account's highest level (citizenship dues) never followed a level-up.
    void save_progress(const std::string& id, int64_t total, uint32_t level) override {
        if (total < 0) throw std::invalid_argument("Experience must be nonnegative");
        auto session = database_.session();
        const auto rows = session.exec("select player.character_save_progress($1, $2::bigint, $3::integer, $4::bigint)",
                                       {id, std::to_string(total), std::to_string(level), std::nullopt});
        if (!rows.boolean(0, 0)) throw DatabaseError("No character " + id + " to award experience to");
    }

    void save_progress(const std::string& id, int64_t total, uint32_t level, int64_t debt) override {
        if (total < 0 || debt < 0) throw std::invalid_argument("Experience and debt must be nonnegative");
        auto session = database_.session();
        const auto rows = session.exec("select player.character_save_progress($1, $2::bigint, $3::integer, $4::bigint)",
                                       {id, std::to_string(total), std::to_string(level), std::to_string(debt)});
        if (!rows.boolean(0, 0)) throw DatabaseError("No character " + id + " to award experience to");
    }

    /// The highest level among the characters of `id`'s account; 0 for no such character (the caller then uses the
    /// character's own). Reads the stored `characters.level`, so the caller takes the max with the live level.
    int32_t highest_account_level(const std::string& id) const {
        auto session = database_.session();
        const auto rows = session.exec("select player.character_highest_level($1)", {id});
        if (rows.null(0, 0)) return 0;
        return static_cast<int32_t>(rows.integer(0, 0));
    }

    // ── The lobby's view: every read and write names the account it acts for (docs/accounts.md, "Characters") ──────────
    /// The account's own characters, oldest first. Another account's never appear.
    std::vector<CharacterRecord> list_for(const std::string& account) const {
        auto session = database_.session();
        return records_of(session.exec("select * from player.characters_of($1)", {account}));
    }

    /// How many characters the account has in `world` (the world's own id, no alias folding).
    int64_t count_for(const std::string& account, const std::string& world) const {
        auto session = database_.session();
        return session.exec("select player.character_count($1, $2)", {account, world}).integer(0, 0);
    }

    /// The character when it exists AND belongs to `account`; nothing otherwise, so a missing id and another account's id
    /// are the same answer (no way to ask whether somebody else's character exists).
    std::optional<CharacterRecord> owned(const std::string& id, const std::string& account) const {
        auto session = database_.session();
        auto records = records_of(session.exec("select * from player.character_owned($1, $2)", {id, account}));
        if (records.empty()) return std::nullopt;
        return std::move(records.front());
    }

    /// Whether a character of another real account already has `name` (case-insensitive) in `world`: exactly the rows the
    /// unique index `characters_name` (migration 74) covers, so "taken" here is what a create would be refused for.
    bool name_taken(const std::string& name, const std::string& world) const {
        auto session = database_.session();
        return session.exec("select player.character_name_taken($1, $2, $3)",
                            {name, world, std::string(aoc::accounts::kDevAccountId)}).boolean(0, 0);
    }

    // Writes what the lobby owns. `game_master` and `experience` are never
    // touched here: they belong to the operator and to the world, and a
    // character create must not reset either.
    // The creation blob of one character, for the appearance component
    // (docs/character-customization-wire.md). Absent when the row has none.
    std::optional<std::string> create_info_of(const std::string& id) const {
        auto session = database_.session();
        const auto rows = session.exec("select player.character_create_info_of($1)", {id});
        if (rows.null(0, 0)) return std::nullopt;
        auto hex = rows.text(0, 0);
        if (hex.empty()) return std::nullopt;
        return hex;
    }

    void save(const CharacterRecord& record) {
        if (record.id.empty()) throw std::invalid_argument("A character needs an id");
        auto session = database_.session();
        // Replaces what the lobby owns of an existing row (the owner included: its callers are tests and the bots' own characters);
        // a create is player.character_create, a plain insert, so a colliding id fails instead of taking somebody's row over.
        session.exec("select player.character_upsert($1, $2, $3, $4, $5, $6, $7, $8::numeric, $9::numeric, $10::numeric,"
                     " $11::integer, $12::bigint, $13)", write_parameters(record));
    }

    enum class Added { Created, Full };

    /// The lobby's create: a NEW character for `record.account`, unless the account already has `cap` characters (then
    /// Full and nothing is written). The count and the insert share one transaction behind an advisory lock on the account,
    /// so two streams of one account creating at once cannot both pass the cap. Throws DatabaseError with SQLSTATE 23505 when
    /// the name is taken in the world (migration 74's index) and on any other failure; none of them changes a row.
    Added add_within(const CharacterRecord& record, int64_t cap) {
        if (record.id.empty()) throw std::invalid_argument("A character needs an id");
        auto session = database_.session();
        // One function, one transaction: the account's advisory lock, the count and the insert. The development account is shared by every
        // tokenless dev client (AOC_AUTH=allow), so the per-account cap does not apply to it.
        auto parameters = write_parameters(record);
        parameters.push_back(std::to_string(cap));
        parameters.push_back(std::string(aoc::accounts::kDevAccountId));
        const auto created = session.exec("select player.character_create($1, $2, $3, $4, $5, $6, $7, $8::numeric, $9::numeric, $10::numeric,"
                                          " $11::integer, $12::bigint, $13, $14::bigint, $15)", parameters);
        return created.boolean(0, 0) ? Added::Created : Added::Full;
    }

    // Deleting a character takes its position, skills, preferences and
    // inventory with it; the schema's foreign keys cascade, so no caller has
    // to remember the other six places its data used to live.
    void remove(const std::string& id) {
        auto session = database_.session();
        session.exec("select player.character_remove($1)", {id});
    }

    /// The lobby's delete: ONE statement, so ownership and deletion cannot part. False when no such character belongs to
    /// `account` (missing and somebody else's are the same), and then nothing changed.
    bool remove_owned(const std::string& id, const std::string& account) {
        auto session = database_.session();
        return session.exec("select player.character_remove_owned($1, $2)", {id, account}).boolean(0, 0);
    }

    // The operator's own switch: who may use the chat GM commands
    // (docs/chat-commands.md).
    void set_game_master(const std::string& id, bool game_master) {
        auto session = database_.session();
        const auto rows = session.exec("select player.character_set_game_master($1, $2::boolean)", {id, game_master ? "true" : "false"});
        if (!rows.boolean(0, 0)) throw DatabaseError("No character " + id);
    }

    /// What `!setgm` did: the names it changed, or -- when a name matched more than one character (in different worlds; the
    /// unique index allows that) -- how many matched and that nothing was changed.
    struct GameMasterChange {
        std::vector<std::string> changed;
        int64_t ambiguous = 0;
    };

    /// The characters that carry `name`, case-insensitive, at most two: one is the character meant, two are enough to
    /// tell a caller the name is ambiguous (the unique index is per world, so the same name can exist in several). The
    /// one lookup of a character by name -- `!setgm` below, `!setmayor` (NodeMayorService) -- so what "the same name"
    /// means is written once.
    std::vector<CharacterRecord> named(const std::string& name) const {
        auto session = database_.session();
        return named(session, name);
    }
    /// The same on a session the caller already holds (no second pooled connection).
    static std::vector<CharacterRecord> named(Session& session, const std::string& name) {
        return records_of(session.exec("select * from player.characters_named($1)", {name}));
    }

    // The same switch by character name, case-insensitive, or for every character when `name` is "all" -- what `!setgm`
    // asks for. A name that more than one character carries is refused (`ambiguous`, nothing written): the one row that is
    // meant cannot be known from the name, and the write below names the matched id, never the name.
    GameMasterChange set_game_master_named(const std::string& name, bool game_master) {
        auto session = database_.session();
        GameMasterChange change;
        const auto rows = session.exec("select * from player.character_set_game_master_named($1, $2::boolean)",
                                       {name, game_master ? "true" : "false"});
        // One row (n, null) is the refusal of a name n characters carry; every other row names a character that changed.
        for (int row = 0; row < rows.rows(); ++row) {
            if (rows.null(row, 1)) change.ambiguous = rows.integer(row, 0);
            else change.changed.push_back(rows.text(row, 1));
        }
        return change;
    }

private:
    // player.characters_of, character_owned and characters_named return the columns of a CharacterRecord, in its order. The owner reads
    // back as 32 hex digits, the spelling of the lobby's callers and of the entry tickets (uuid text has dashes).
    static std::vector<CharacterRecord> records_of(const Result& rows) {
        std::vector<CharacterRecord> records;
        records.reserve(static_cast<size_t>(rows.rows()));
        for (int row = 0; row < rows.rows(); ++row)
            records.push_back({rows.text(row, 0), rows.text(row, 1), rows.text(row, 2), rows.text(row, 3),
                               rows.text(row, 4), rows.text(row, 5), rows.text(row, 6), rows.identifier(row, 7),
                               rows.identifier(row, 8), rows.identifier(row, 9),
                               static_cast<uint32_t>(rows.unsigned_integer(row, 10)), rows.unsigned_integer(row, 11),
                               rows.boolean(row, 12), rows.text(row, 13)});
        return records;
    }

    // The thirteen values player.character_create and player.character_upsert take, in their order.
    static Parameters write_parameters(const CharacterRecord& record) {
        return {record.id, record.name, record.world_id, record.class_name, record.race_name, record.gender_name,
                record.create_info_hex, std::to_string(record.archetype_id), std::to_string(record.race_id),
                std::to_string(record.gender_id), std::to_string(record.level), std::to_string(record.created_at_ms),
                record.account};
    }

    Database& database_;
};
}
