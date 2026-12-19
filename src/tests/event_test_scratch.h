#pragma once
// The temp folder of one run of a world-event test: <temp>/<test>/<process id>. Copies of a test that run at once --
// ctest -j, another worktree's or another agent's run -- never share a state file: one fixed name in one shared folder
// made test_event_stages, test_event_scheduler and test_event_runtime fail about one run in four with four copies
// running (M3 integration review F1). The folder is emptied when the run starts and removed when it ends normally, so a
// passing run leaves nothing behind; one stopped by a failed assert leaves its files to look at.
#include <filesystem>
#include <string>
#include <system_error>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace aoc::tests {

inline long event_test_process_id() {
#ifdef _WIN32
    return static_cast<long>(_getpid());
#else
    return static_cast<long>(::getpid());
#endif
}

class EventTestScratch {
public:
    explicit EventTestScratch(const char* test)
        : dir_(std::filesystem::temp_directory_path() / test / std::to_string(event_test_process_id())) {
        std::error_code ec;
        std::filesystem::remove_all(dir_, ec);  // an earlier run with this process id that stopped on an assert
        std::filesystem::create_directories(dir_);
    }
    ~EventTestScratch() {
        std::error_code ec;
        std::filesystem::remove_all(dir_, ec);
    }
    EventTestScratch(const EventTestScratch&) = delete;
    EventTestScratch& operator=(const EventTestScratch&) = delete;

    const std::filesystem::path& dir() const { return dir_; }
    std::filesystem::path path(const char* name) const { return dir_ / name; }

private:
    std::filesystem::path dir_;
};

}  // namespace aoc::tests
