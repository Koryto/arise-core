// ============================================================================
//  net/connection/connection_drivers.cpp
//
//  See connection_drivers.h.
// ============================================================================
#include "net/connection/connection_drivers.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <iterator>

#ifdef _WIN32
#  include <winsock2.h>
#  include <ws2tcpip.h>
#else
#  include <sys/socket.h>
#  include <netinet/in.h>
#  include <arpa/inet.h>
#endif

namespace aoc { namespace net {

ConnectionDrivers::Retired ConnectionDrivers::start(const std::string& client_key,
                                                     const sockaddr_in& client_addr) {
    Retired retired;
    size_t running = 0;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto it = drivers_.begin(); it != drivers_.end(); ) {
            const bool is_target = (it->first == client_key);
            const NativeConnectState st = it->second.sequencer->state();
            if (is_target || st == NativeConnectState::Done || st == NativeConnectState::Error) {
                // Only the signal: the join waits for the caller's unlock.
                it->second.sequencer->request_stop();
                retired.push_back(std::move(it->second.sequencer));
                wake_schedule_.remove(it->first);
                it = drivers_.erase(it);
            } else {
                ++it;
            }
        }
        Driver& driver = drivers_[client_key];
        driver.sequencer = std::make_unique<NativeConnectSequencer>(host_, client_key, client_addr);
        driver.map_loaded = false;
        if (ticked_) {
            driver.sequencer->start_ticked();
            wake_schedule_.schedule(client_key, DriverWakeSchedule::TimePoint::min());
        } else {
            driver.sequencer->start();
        }
        running = drivers_.size();
    }
    spdlog::warn("[Drivers] {} started ({} running)", client_key, running);
    return retired; // joins for `retired` happen once the caller's copy of
                     // it goes out of scope -- mu_ is already released here.
}

bool ConnectionDrivers::mark_map_loaded(const std::string& client_key) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = drivers_.find(client_key);
    if (it == drivers_.end() || it->second.map_loaded) return false;
    it->second.map_loaded = true;
    wake_schedule_.wake_now(client_key);
    return true;
}

bool ConnectionDrivers::map_loaded(const std::string& client_key) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = drivers_.find(client_key);
    return it != drivers_.end() && it->second.map_loaded;
}

void ConnectionDrivers::retire(Retired retired) {
    if (retired.empty()) return;
    std::lock_guard<std::mutex> lk(mu_);
    for (auto& sequencer : retired) retiring_.push_back(std::move(sequencer));
}

void ConnectionDrivers::retire_key(const std::string& client_key) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = drivers_.find(client_key);
    if (it == drivers_.end()) return;
    it->second.sequencer->request_stop();
    retiring_.push_back(std::move(it->second.sequencer));
    wake_schedule_.remove(client_key);
    drivers_.erase(it);
}

void ConnectionDrivers::join_finished() {
    Retired done;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto still = std::stable_partition(retiring_.begin(), retiring_.end(),
                                           [](const auto& sequencer) { return !sequencer->finished(); });
        std::move(still, retiring_.end(), std::back_inserter(done));
        retiring_.erase(still, retiring_.end());
    }
    // done's destructor joins threads that have already returned.
}

void ConnectionDrivers::tick_all(std::chrono::steady_clock::time_point now) {
    // Lock-free fast path: skip mutex acquisition and map iteration completely
    // when no driver's deadline has arrived yet.
    if (!wake_schedule_.any_due(now)) return;

    // Raw pointers outlive the lock: in ticked mode only the calling thread
    // starts, retires or stops a driver (see set_ticked). Reuse scratch vectors
    // to avoid heap allocations on every drain_inbound_until round.
    due_keys_scratch_.clear();
    tick_scratch_.clear();
    {
        std::lock_guard<std::mutex> lk(mu_);
        wake_schedule_.collect_due(now, due_keys_scratch_);
        tick_scratch_.reserve(due_keys_scratch_.size());
        for (const auto& key : due_keys_scratch_) {
            const auto it = drivers_.find(key);
            if (it != drivers_.end()) {
                tick_scratch_.emplace_back(key, it->second.sequencer.get());
            }
        }
    }
    for (auto& [key, sequencer] : tick_scratch_) {
        try {
            sequencer->tick(now);
        } catch (const std::exception& ex) {
            spdlog::error("[Drivers] a connect sequencer's tick failed and was skipped: {}", ex.what());
        }
    }
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (const auto& [key, sequencer] : tick_scratch_) {
            const auto it = drivers_.find(key);
            if (it != drivers_.end() && it->second.sequencer.get() == sequencer) {
                wake_schedule_.schedule(key, sequencer->next_tick_due());
            }
        }
    }
    due_keys_scratch_.clear();
    tick_scratch_.clear();
}

size_t ConnectionDrivers::retiring() const {
    std::lock_guard<std::mutex> lk(mu_);
    return retiring_.size();
}

void ConnectionDrivers::stop() {
    std::unordered_map<std::string, Driver> to_join;
    Retired retired;
    {
        std::lock_guard<std::mutex> lk(mu_);
        to_join.swap(drivers_);
        retired.swap(retiring_);
        wake_schedule_.clear();
    }
    // Their destructors stop and join every sequencer, now that mu_ is
    // released.
}

}} // namespace aoc::net
