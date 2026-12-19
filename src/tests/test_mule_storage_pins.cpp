// Where a crate mule's MuleStorageState is kept for the players watching it, read out of the source (docs/trading.md
// 4.6 "Load and unload"; docs/remote-players.md, "Mounts"). The crate drawn on a mule is the mount component's
// replicated MuleStorageState (UMountComponent handle 12: Empty 0, Half 1, Full 2). The server tells its owner on the
// mule's own channel (`send_saddle_bag_used`, `drop_despawning_mule_cargo`); a player watching the mule is shown a
// copy of the open the summon made, which carries the state of the summon alone. So the owner's `ActiveMount`
// remembers the state as the server last wrote it for its owner (`mule_storage`, set where the block is built,
// whether or not that send arrives), and RemotePlayers brings each viewer to it.
//
// GameServer needs a live database, so it is the code itself that is pinned, as test_mount_health_pins does:
//   * the summon seeds the record from the open it sends (the open's h12, Empty when the open has none);
//   * both senders of a MuleStorageState record what they send, in the branch that builds the block;
//   * no other sender can forget it: every `SaddleBagCodec::storage_block(` call in the server's sources sits in a
//     function that also records what it said: the mount's `mule_storage` where the owner is told, the view's
//     `storage_sent` where RemotePlayers tells a watcher (what that pass does is test_remote_players' to prove).
// The anchors are text inside the function bodies, not line numbers, and tolerate the way a statement is wrapped.
#include "source_pins.h"

namespace {

using namespace source_pins;
namespace fs = std::filesystem;

/// The function whose body holds `at`, for a file cut the way the server's sources are: a definition begins in column 0
/// (its parameters, when wrapped, are indented) and ends at the next line that is only a closing brace in column 0.
std::string_view enclosing_function(std::string_view text, std::size_t at) {
    constexpr auto npos = std::string_view::npos;
    std::size_t start = 0;
    // The last line before `at` that begins in column 0 with something other than a brace, a directive or a blank.
    for (std::size_t from = text.rfind('\n', at); from != npos && from > 0;) {
        const auto line = from + 1;
        if (line < text.size() && std::string_view(" \t\n}#").find(text[line]) == npos) {
            start = line;
            break;
        }
        from = text.rfind('\n', from - 1);
    }
    const auto end = text.find("\n}\n", at);
    return text.substr(start, end == npos ? npos : end + 2 - start);
}

/// The helper, on a sample of a function that assigns and the next one that does not.
void the_enclosing_function_stops_at_its_own_braces() {
    const std::string sample =
        "void sends(int a,\n"
        "           int b) {\n"
        "    mount.mule_storage = a;\n"
        "    SaddleBagCodec::storage_block(x, a);\n"
        "}\n"
        "bool forgets(int a,\n"
        "             int b) {\n"
        "    if (a) {\n"
        "        SaddleBagCodec::storage_block(x, b);\n"
        "    }\n"
        "}\n";
    const auto first = enclosing_function(sample, sample.find("storage_block"));
    pin(has(first, "void sends(") && has(first, ".mule_storage = a;") && !has(first, "forgets"),
        "a function is cut at its own closing brace", "sends");
    const auto second = enclosing_function(sample, sample.rfind("storage_block"));
    pin(has(second, "bool forgets(") && !has(second, "mule_storage") && !has(second, "void sends("),
        "a second function does not borrow the first's assignment", "forgets");
}

void the_summon_seeds_the_record_from_its_open(const fs::path& root) {
    const auto inventory = without_comments(read_source(root / "src/features/inventory/net/game_server_inventory.cpp"));
    const auto summon = between(inventory, "void GameServer::summon_mount(", "void GameServer::set_mount_speed(", "the summon");
    pin(has(squash(summon), "open.mule_storage = mount->saddle_bags ? summoned_mule_storage(state, item_id) : std::nullopt;"),
        "the open carries the mule's state", "open.mule_storage = ... summoned_mule_storage");
    const auto filled = squash(between(summon, "ClientState::ActiveMount out;", "cs.active_mount = std::move(out);",
                                       "the mount's record at the summon"));
    pin(has(filled, "out.mule_storage = open.mule_storage.value_or(emit::SaddleBagCodec::kEmpty);"),
        "the mount remembers the state its open drew, Empty when the open has none",
        "out.mule_storage = open.mule_storage.value_or(emit::SaddleBagCodec::kEmpty);");
    pin(in_order(summon, "open.mule_storage = ", "out.mule_storage = "),
        "and it is taken from the open once that has its state", "open.mule_storage, then out.mule_storage");
}

void both_senders_record_what_they_send(const fs::path& root) {
    const auto trading = without_comments(read_source(root / "src/net/game_server/trading.cpp"));
    const auto used = between(trading, "bool GameServer::send_saddle_bag_used(", "\n}\n", "the bag's use");
    const auto used_branch =
        squash(between(used, "if (storage && has_mount_component(mount)) {", "\n    }", "the use's state block"));
    pin(has(used_branch, "SaddleBagCodec::storage_block(") && has(used_branch, "mount.mule_storage = *storage;"),
        "a bag's use that changes the state records it where it builds the block", "send_saddle_bag_used");

    const auto drops = without_comments(read_source(root / "src/net/game_server/crate_drop.cpp"));
    const auto dropped = between(drops, "void GameServer::drop_despawning_mule_cargo(", "\n}\n", "the mule's cargo at its leaving");
    const auto dropped_branch = squash(
        between(dropped, "if (mount.saddle_bags && has_mount_component(mount)) {", "\n    }\n", "the leaving's state block"));
    pin(has(dropped_branch, "SaddleBagCodec::storage_block(") && has(dropped_branch, "mount.mule_storage = storage;"),
        "a mule's leaving records the state its bags are left in where it builds the block", "drop_despawning_mule_cargo");
}

/// Every call of the block builder in the server's sources: everything under src/ but the tests, which build blocks to
/// compare them.
void no_other_sender_forgets_the_record(const fs::path& root) {
    constexpr std::string_view call = "SaddleBagCodec::storage_block(";
    std::size_t senders = 0;
    for (const auto& entry : fs::recursive_directory_iterator(root / "src")) {
        if (!entry.is_regular_file()) continue;
        const auto& path = entry.path();
        if (path.extension() != ".cpp" && path.extension() != ".inl") continue;
        const auto relative = fs::relative(path, root / "src");
        if (*relative.begin() == "tests") continue;
        const auto source = read_source(path);
        if (!has(source, call)) continue;
        const auto code = without_comments(source);
        for (auto at = code.find(call); at != std::string::npos; at = code.find(call, at + call.size())) {
            const auto body = enclosing_function(code, at);
            ++senders;
            pin(has(body, ".mule_storage = ") || has(body, ".storage_sent = "),
                "a sender of a MuleStorageState records what it said: on its mount for the owner, on the view for a watcher",
                relative.generic_string() + ": " + std::string(body.substr(0, body.find('\n'))));
        }
    }
    pin(senders >= 3, "the scan found the senders it is written for: the owner's two and the watchers' pass",
        std::to_string(senders));
}

}  // namespace

int main() {
    const fs::path root = AOC_REPO_ROOT;
    the_enclosing_function_stops_at_its_own_braces();
    the_summon_seeds_the_record_from_its_open(root);
    both_senders_record_what_they_send(root);
    no_other_sender_forgets_the_record(root);
    std::puts("test_mule_storage_pins: all passed");
    return 0;
}
