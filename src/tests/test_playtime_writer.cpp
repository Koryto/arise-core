// Unit tests for PlaytimeWriter (features/players/storage/playtime_writer.h):
// verifies off-thread delivery, duplicate coalescing while a slow write is in flight,
// exception resilience, and clean shutdown draining without requiring a live Postgres database.
#include "features/players/storage/playtime_writer.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>
#undef NDEBUG
#include <cassert>

using aoc::storage::pg::PlaytimeWriter;

int main() {
    // 1. Basic batch delivery, empty-ID filtering, and sorted deterministic output.
    {
        std::mutex mu;
        std::vector<std::vector<std::string>> seen;
        {
            PlaytimeWriter writer([&](const std::vector<std::string>& ids) {
                std::lock_guard<std::mutex> lk(mu);
                seen.push_back(ids);
            });
            writer.submit({"char-b", "", "char-a", "char-b"});
            writer.submit_one("");
            writer.stop();
            // stop() is idempotent.
            writer.stop();
            const auto stats = writer.stats();
            assert(stats.batches_written == 1);
            assert(stats.characters_touched == 2);
            assert(stats.failures == 0);
            assert(writer.pending() == 0);
        }
        assert(seen.size() == 1);
        assert(seen[0] == (std::vector<std::string>{"char-a", "char-b"}));
        std::printf("  [ok] basic submit filters empty IDs, deduplicates, sorts, and drains on stop\n");
    }

    // 2. Coalescing: multiple submits while a slow DB write is in flight collapse into one merged follow-up batch.
    {
        std::mutex gate_mu;
        std::condition_variable gate_cv;
        bool in_first_write = false;
        bool release_first_write = false;
        std::vector<std::vector<std::string>> batches;

        PlaytimeWriter writer([&](const std::vector<std::string>& ids) {
            std::unique_lock<std::mutex> lk(gate_mu);
            batches.push_back(ids);
            if (batches.size() == 1) {
                in_first_write = true;
                gate_cv.notify_all();
                gate_cv.wait(lk, [&] { return release_first_write; });
            }
        });

        writer.submit_one("first");
        {
            std::unique_lock<std::mutex> lk(gate_mu);
            gate_cv.wait(lk, [&] { return in_first_write; });
        }

        // First write is blocked; subsequent heartbeats and departures must not block the caller and must coalesce.
        writer.submit({"char-2", "char-1"});
        writer.submit({"char-3", "char-2"});
        writer.submit_one("char-1");
        assert(writer.pending() == 3);

        {
            std::lock_guard<std::mutex> lk(gate_mu);
            release_first_write = true;
        }
        gate_cv.notify_all();
        writer.stop();

        assert(batches.size() == 2);
        assert(batches[0] == (std::vector<std::string>{"first"}));
        assert(batches[1] == (std::vector<std::string>{"char-1", "char-2", "char-3"}));
        const auto stats = writer.stats();
        assert(stats.batches_written == 2);
        assert(stats.characters_touched == 4);
        assert(stats.failures == 0);
        std::printf("  [ok] concurrent submits coalesce while a slow write is in flight\n");
    }

    // 3. Exception resilience: a failing touch increments failures without killing the worker thread.
    {
        std::atomic<int> calls{0};
        std::mutex mu;
        std::condition_variable cv;
        int delivered = 0;

        PlaytimeWriter writer([&](const std::vector<std::string>&) {
            const int n = ++calls;
            if (n == 1) {
                std::lock_guard<std::mutex> lk(mu);
                ++delivered;
                cv.notify_all();
                throw std::runtime_error("simulated database timeout");
            }
            std::lock_guard<std::mutex> lk(mu);
            ++delivered;
            cv.notify_all();
        });

        writer.submit_one("char-fail");
        {
            std::unique_lock<std::mutex> lk(mu);
            cv.wait(lk, [&] { return delivered >= 1; });
        }
        writer.submit_one("char-ok");
        writer.stop();

        const auto stats = writer.stats();
        assert(stats.failures == 1);
        assert(stats.batches_written == 1);
        assert(stats.characters_touched == 1);
        std::printf("  [ok] worker survives exceptions and continues serving subsequent heartbeats\n");
    }

    return 0;
}
