// GameServer needs a live database, so pin both SULV queue gates at their
// call sites as test_class_pass_pins.cpp does.
#undef NDEBUG
#include <cassert>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

namespace {

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    assert(input);
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

std::string_view between(std::string_view source, std::string_view first, std::string_view last) {
    const auto begin = source.find(first);
    assert(begin != std::string_view::npos);
    const auto end = source.find(last, begin);
    assert(end != std::string_view::npos);
    return source.substr(begin, end - begin);
}

void check_queue_gate(std::string_view path) {
    const auto gate = between(path, "constexpr bool kSendSulvAckStub = true;",
                              "cs.pending_sulv_acks.push_back(");
    const auto lock = gate.find("std::lock_guard<std::mutex> lk(client_mu_);");
    const auto lookup = gate.find("auto it = clients_.find(*client_key);");
    const auto depth = gate.find("it->pending_sulv_acks.size() < kSulvAckMaxQueue");
    assert(lock != std::string_view::npos);
    assert(lookup != std::string_view::npos);
    assert(depth != std::string_view::npos);
    assert(lock < lookup && lookup < depth);
    assert(gate.find("n <= kSulvAckMaxQueue") == std::string_view::npos);
}

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto source = read_source(root / "src/net/game_server/game_server_inbound.cpp");
    const auto structured = between(source, "bool structured_sulv_found = false;",
                                    "// Detect via plain-ASCII signature");
    const auto fallback = between(source, "// Detect via plain-ASCII signature",
                                  "// Fully decode the observed packed-move envelope");

    check_queue_gate(structured);
    check_queue_gate(fallback);
}
