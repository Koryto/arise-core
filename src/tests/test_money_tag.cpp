// The names of MoneyReason (storage/postgres/money_tag.h): the ledger's spelling, one per reason, none repeated, the game
// master's first with gm_. No database; test_money_ledger_db checks the same names against the table's CHECK.
#include "storage/postgres/money_tag.h"

#include <cassert>
#include <cctype>
#include <iostream>
#include <set>
#include <string>

using namespace aoc::storage::pg;

int main() {
    std::set<std::string> seen;
    for (const auto reason : kMoneyReasons) {
        const std::string name(money_reason_name(reason));
        assert(!name.empty());
        for (const char c : name) assert(std::islower(static_cast<unsigned char>(c)) || c == '_');
        assert(seen.insert(name).second);
    }
    assert(seen.size() == kMoneyReasons.size());
    // kMoneyReasons lists the enum in order, last one OpeningBalance: a reason added without a line there ends the walk early.
    for (size_t i = 0; i < kMoneyReasons.size(); ++i) assert(static_cast<size_t>(kMoneyReasons[i]) == i);
    assert(kMoneyReasons.back() == MoneyReason::OpeningBalance);
    assert(money_reason_name(MoneyReason::PlayerTrade) == "player_trade");
    assert(kMoneyReasons.size() == 39 && money_reason_name(MoneyReason::NodeMaintenance) == "node_maintenance" &&
           money_reason_name(MoneyReason::FreeholdUpkeep) == "freehold_upkeep");  // migrations 205, 220
    for (const auto reason : {MoneyReason::GmSet, MoneyReason::GmGive, MoneyReason::GmNodeGold, MoneyReason::GmNodeSet})
        assert(money_reason_name(reason).rfind("gm_", 0) == 0);
    assert(party_kind_name(PartyKind::System) == "system" && party_kind_name(PartyKind::Guild) == "guild");
    std::cout << "test_money_tag: ok (" << kMoneyReasons.size() << " reasons)\n";
    return 0;
}
