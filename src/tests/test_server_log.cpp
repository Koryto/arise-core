// The server's logger (config/server_log.h): an output that stops taking lines never holds the thread that logs; the
// oldest queued lines are dropped and the newest still arrive once the output moves again.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "config/server_log.h"

#include <spdlog/details/log_msg.h>
#include <spdlog/sinks/base_sink.h>

#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

namespace {

// Stands for the journal on 2026-11-29: every write waits until released.
class StalledSink final : public spdlog::sinks::base_sink<std::mutex> {
public:
    void release() {
        {
            std::lock_guard lock(gate_mu_);
            open_ = true;
        }
        gate_.notify_all();
    }
    std::string last() {
        std::lock_guard lock(gate_mu_);
        return last_;
    }

protected:
    void sink_it_(const spdlog::details::log_msg& msg) override {
        std::unique_lock lock(gate_mu_);
        gate_.wait(lock, [&] { return open_; });
        last_.assign(msg.payload.data(), msg.payload.size());
    }
    void flush_() override {
        std::unique_lock lock(gate_mu_);
        gate_.wait(lock, [&] { return open_; });
    }

private:
    std::mutex gate_mu_;
    std::condition_variable gate_;
    bool open_ = false;
    std::string last_;
};

}  // namespace

int main() {
    auto sink = std::make_shared<StalledSink>();
    auto logger = aoc::config::make_server_logger("test", {sink}, 256);
    logger->flush_on(spdlog::level::warn);

    // 50 000 lines and a flushing warning into an output that takes none: a synchronous logger never returns.
    auto writer = std::async(std::launch::async, [&] {
        for (int i = 0; i < 50000; ++i) logger->info("line {}", i);
        logger->warn("last line");
    });
    if (writer.wait_for(std::chrono::seconds(10)) != std::future_status::ready) {
        std::cerr << "FAIL: logging blocked on a stalled output\n";
        std::_Exit(1);
    }
    assert(spdlog::thread_pool()->overrun_counter() > 0);

    // The output moves again: the newest line is not among the dropped ones.
    sink->release();
    logger->flush();
    for (int i = 0; i < 200 && sink->last() != "last line"; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(sink->last() == "last line");

    std::puts("test_server_log: OK");
    return 0;
}
