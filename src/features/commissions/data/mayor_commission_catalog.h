#pragma once
// The mayor's Commissions tab as design data (docs/mayor-commissions.md; design/mayor-commissions.json, trimmed by
// design generator): what a purchase costs and lasts, how often a node's hand is redrawn, the
// reward every captured entry carried, and -- per node and level -- the NCS commission ids a hand is drawn from and
// the slot counts (the sum over the node's NodeModification records at that level). Ids are the file's hex strings.
// A record with a row in design/commissions.json costs and lasts what that row says, its own CommissionData (the War
// ones: 500000 copper, 24 h, a 72 h cooldown); the file's one purchase term is the rest's.
// `record_overrides` names the bDisabled records: never dealt (docs/mayor-commissions.md "Costs and durations").
#include <cstdint>
#include <filesystem>
#include <map>
#include <vector>

namespace aoc::world {

class CommissionCatalog;  // world/commission_catalog.h

struct MayorCommissionTerms {
    int64_t money_cost = 0;            // copper, debited from the node treasury
    int64_t expiration_seconds = 0;    // an active commission's lifetime
    int64_t cooldown_seconds = 0;      // how long an expired one keeps its cooling entry
    int64_t hand_refresh_seconds = 0;  // MayoralCommissionHandRefreshTimes: one entry
    bool operator==(const MayorCommissionTerms&) const = default;
};

/// FRewardInstance of a hand/active entry, as design data (docs/mayor-commissions.md "Reward").
struct MayorCommissionReward {
    struct Item { uint64_t item = 0; uint32_t quantity = 0; uint32_t quality = 0; };
    struct Amount { uint64_t id = 0; uint64_t type = 0; int32_t amount = 0; };
    struct Ref { uint64_t id = 0; uint64_t type = 0; };
    std::vector<Item> items;
    int32_t node_experience = 0;
    int32_t guild_experience = 0;
    std::vector<Amount> experience;
    std::vector<Ref> sources;
};

/// What a node's modifications give it at one level.
struct MayorCommissionPool {
    std::vector<uint64_t> ids;  // sorted, each once
    int32_t slots = 0;          // NodeModification.CommissionSlots: actives at once
    int32_t hand_slots = 0;     // NodeModification.CommissionHandSlots: entries in the hand
};

class MayorCommissionCatalog {
public:
    /// Throws std::runtime_error when the file cannot be read or is malformed. Every record is held to the file's one
    /// purchase term.
    static MayorCommissionCatalog load(const std::filesystem::path& path);
    /// The same, and each record with a mayoral row in `records` (design/commissions.json "mayoral", CacheDB t365
    /// CommissionData) is held to that row's MoneyCost, Expiration and Cooldown instead. GameServer loads it so.
    static MayorCommissionCatalog load(const std::filesystem::path& path, const CommissionCatalog& records);

    /// The file's one purchase term (design/mayor-commissions.json "purchase": 50000 copper, 48 h, a 6 h cooldown, what
    /// 321 of the 326 records state) and the hand's refresh time.
    const MayorCommissionTerms& terms() const { return terms_; }
    /// What buying `record` costs, how long it then runs and how long it cools after: its row's own terms where `load`
    /// was given one (a War record: 500000 copper, 24 h, 72 h), else terms(). The hand's refresh time is always terms()'s.
    MayorCommissionTerms terms(uint64_t record) const;
    /// A bDisabled record: never dealt, and dropped from a hand stored before it was marked.
    bool disabled(uint64_t record) const;
    const MayorCommissionReward& reward() const { return reward_; }
    /// The t215 node reward `record` gives its node when it is done (CommissionData.RewardId), 0 for a record with no row (`load`
    /// without the rows knows none) or one whose row names none.
    uint64_t node_reward(uint64_t record) const;
    /// MayoralCompletionCount of `record`'s row, 0 for a record with no row (its count is unknown).
    int32_t completion_count(uint64_t record) const;
    /// Whether this server plays `record`: it has a mayoral row (the 382 refuses a card without one). A catalog `load`ed
    /// without the rows knows none and takes every record.
    bool played(uint64_t record) const { return !rows_ || record_counts_.count(record) > 0; }

    /// The modifications of every level up to and including `level` that `node` has a NodeLevelDetails record for
    /// (docs/mayor-commissions.md "Pool": cumulative is an inference). Empty for a node the file does not know.
    /// A bDisabled record is left out of `ids`.
    MayorCommissionPool pool(int64_t node, uint8_t level) const;

private:
    struct Modification {
        std::vector<uint64_t> ids;
        int32_t slots = 0;
        int32_t hand_slots = 0;
    };
    MayorCommissionTerms terms_;
    std::map<uint64_t, MayorCommissionTerms> record_terms_;  // record -> its row's terms (hand_refresh_seconds: terms_')
    std::vector<uint64_t> disabled_;  // sorted
    std::map<uint64_t, uint64_t> record_rewards_;            // record -> its row's node reward
    std::map<uint64_t, int32_t> record_counts_;              // record -> its row's MayoralCompletionCount
    bool rows_ = false;                                       // `load` was given the rows
    MayorCommissionReward reward_;
    std::map<int64_t, std::map<uint8_t, std::vector<Modification>>> nodes_;  // node -> level -> modifications
};

}  // namespace aoc::world
