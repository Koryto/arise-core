// pg::WaitLedger (storage/postgres/wait_ledger.h): a watched thread's waits are counted into its ledger, an unwatched
// thread's are not, and the minute's log line names the statements that cost the most, largest first, by their first
// line. No database: the timer is what Connection::exec and Database::session wrap their round trips in.
#undef NDEBUG
#include <cassert>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "storage/postgres/wait_ledger.h"

using namespace aoc::storage::pg;

int main() {
    WaitLedger ledger;

    // 1. An unwatched thread pays nothing into any ledger.
    { WaitTimer t("SELECT 1"); }
    assert(ledger.statements.load() == 0);

    // 2. A watched thread counts every timed wait, with its time.
    watch_waits(&ledger, "combat");
    {
        WaitTimer t("SELECT 1");
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    { WaitTimer t("SELECT 2"); }
    assert(ledger.statements.load() == 2);
    assert(ledger.ns.load() >= 2'000'000);

    // 3. The watch is the thread's own: another thread's waits do not reach this ledger.
    std::thread([] { WaitTimer t("SELECT 3"); }).join();
    assert(ledger.statements.load() == 2);

    // 4. Unwatching stops the count.
    watch_waits(nullptr);
    { WaitTimer t("SELECT 4"); }
    assert(ledger.statements.load() == 2);

    // 5. The summary: the total, then the largest shares first, at most `top` of them.
    std::vector<WaitShare> shares{
        {"UPDATE small", 1'000'000, 1, 1'000'000},
        {"SELECT big", 30'000'000, 10, 9'000'000},
        {"INSERT mid", 5'000'000, 2, 4'000'000},
    };
    const auto line = wait_summary("combat", std::chrono::seconds(60), shares, 2);
    std::cout << line << '\n';
    assert(line.find("the combat thread waited 36.0 ms on the database in 60 s (13 round trips)") != std::string::npos);
    assert(line.find("SELECT big") < line.find("INSERT mid"));
    assert(line.find("30.0 ms x10 (worst 9.0) SELECT big") != std::string::npos);
    assert(line.find("UPDATE small") == std::string::npos);

    std::cout << "test_wait_ledger: 5/5 pass\n";
    return 0;
}
