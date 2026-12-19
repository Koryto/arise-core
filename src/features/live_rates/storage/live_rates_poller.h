#pragma once
// Reads world.live_rates (migration 128) every few seconds and hands the rows to live_rates::load, so an operator's change takes effect
// without a restart. The table is protected (tools/db/roles.sql): a change is world.set_live_rate, which the admin tool runs as arise_admin
// and the console's rates.set (features/live_rates/net/live_rates_api.inl) through the server, so a change always lands here first.
// A failed read keeps the last values and warns at most once a minute; the server never stops over it.
// The same poll reads world.design_overrides (migration 129) and publishes the whole set to the game thread when it differs from the one
// published before (design_overrides.h, publish_design_overrides); GameServer applies it. A failed read there keeps what is applied.
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "features/live_rates/data/balance_settings.h"
#include "features/live_rates/data/design_overrides.h"
#include "features/live_rates/data/dynamic_scaler.h"
#include "features/live_rates/data/live_rates.h"
#include "storage/postgres/connection.h"

namespace aoc::live_rates {

/// Every row of world.live_rates as (key, factor). Throws storage::pg::DatabaseError when the read fails.
std::vector<Row> read_rows(storage::pg::Database& database);

/// Every row of world.design_overrides, ordered by (catalog, record, field). Throws storage::pg::DatabaseError when the read fails.
std::vector<DesignOverride> read_design_overrides(storage::pg::Database& database);

class LiveRatesPoller {
public:
    explicit LiveRatesPoller(storage::pg::Database& database, std::chrono::milliseconds interval = std::chrono::seconds(5))
        : database_(database), interval_(interval) {}
    ~LiveRatesPoller() { stop(); }
    LiveRatesPoller(const LiveRatesPoller&) = delete;
    LiveRatesPoller& operator=(const LiveRatesPoller&) = delete;

    void start();
    void stop();

    /// Reads world.live_rates once, now, on the calling thread, through the poll's own reader and `load`, and says what it did
    /// in the log as the poll does. Call it before `start()` (the poll's thread owns the state afterwards) wherever something
    /// must not begin under the default factors: the spawn worker restores its world at its start, and a spacing that is read
    /// only after it would judge a world placed under 0.5 by 1. True when the table was read; false keeps every factor at 1
    /// (and warns that whatever started under them did so).
    bool read_rates_once();

    /// Enables hot-reloaded `config/balance.json` and automatic dynamic population/economy scaling
    /// (`config/dynamic-tuning.json`), reading any persisted hot-override file (`<data_dir>/tuning-override.json`),
    /// both configs, and initial population once on the calling thread.
    /// Call only in native mode (not replay mode, and omitted by isolated unit tests that want fixed 1.0 factors).
    void enable_dynamic_tuning(std::filesystem::path config_dir,
                               std::filesystem::path override_file = {},
                               std::vector<std::filesystem::path> overlay_dirs = {});

private:
    void run();
    bool poll_rates();
    void poll_configs(bool force);
    void poll_dynamic(bool force_econ);
    void query_n_econ();
    void query_economy_guard();

    storage::pg::Database& database_;
    std::chrono::milliseconds interval_;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_ = false;
    bool first_rates_ = true;                                          // the next read of the rates is the first (it logs what is not 1)
    std::chrono::steady_clock::time_point last_rates_error_log_{};     // only the thread that polls (or read_rates_once) touches it
    std::vector<DesignOverride> published_;   // what the game thread was last handed; only the poller's thread touches it

    bool dynamic_enabled_ = false;
    std::filesystem::path config_dir_;
    std::vector<std::filesystem::path> overlay_dirs_;
    std::filesystem::path balance_loaded_path_;
    std::filesystem::path dynamic_loaded_path_;
    std::optional<std::filesystem::file_time_type> balance_mtime_;
    std::optional<std::filesystem::file_time_type> dynamic_mtime_;
    bool balance_loaded_ = false;
    bool dynamic_loaded_ = false;
    DynamicTuningConfig base_dynamic_cfg_;
    uint64_t seen_override_gen_ = 0;
    bool disabled_cleared_ = false;
    DynamicScaler scaler_;
    int64_t active_accounts_ = 0;
    std::chrono::steady_clock::time_point last_live_sample_{};
    std::chrono::steady_clock::time_point last_econ_poll_{};
    std::chrono::steady_clock::time_point last_econ_guard_{};
    std::chrono::steady_clock::time_point last_dynamic_error_log_{};
    std::optional<double> prev_hub_node_xp_;
    std::chrono::steady_clock::time_point prev_hub_node_xp_at_{};
};

}  // namespace aoc::live_rates
