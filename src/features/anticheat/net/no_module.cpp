// The public default of the seam (module.h): no detection module, so every hook does nothing. Built into aoc_anticheat_module when AOC_ANTICHEAT_MODULE_DIR is empty.
#include "features/anticheat/net/module.h"

namespace aoc::anticheat {

const std::vector<aoc::storage::pg::Migration>& private_migrations() {
    static const std::vector<aoc::storage::pg::Migration> none;
    return none;
}

void install_dev_api(aoc::devtools::DevApi&, const DevToolsHooks&, std::function<bool(const std::string&, std::string_view)>, std::function<aoc::storage::pg::Database&()>) {}

void start_reports(std::function<void(Kind, std::string_view, std::string_view, std::string_view, bool)>) {}
void stop_reports() {}

void bind_account(std::string_view, std::string_view) {}
void forget_account(std::string_view) {}
std::vector<AccountCount> take_account_counts() { return {}; }

void load_tuning(const std::filesystem::path&) {}

void on_branch(std::string_view, uint64_t, double, double) {}

bool combo_refuses(WatchPtr&, const ComboPress&, std::string_view) { return false; }

void on_move(WatchPtr&, const MoveJudge::Verdict&, const MoveGate::Config&, double, const std::function<std::string()>&, std::string_view) {}

bool on_ride(WatchPtr&, const RideMove&, const MoveGate::Config&, const MoveEnforce&, const std::function<std::string()>&, std::string_view) { return false; }

void reset_position(WatchPtr&, double) {}

std::optional<std::array<double, 3>> check_position(WatchPtr&, const std::array<double, 3>&, uint8_t, double, const PositionWorld&, const std::function<std::string()>&,
                                                    std::string_view) {
    return std::nullopt;
}


std::string kick_notify_channel() { return {}; }

}  // namespace aoc::anticheat
