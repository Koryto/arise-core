// GameServer needs a live database, so pin the sequence commits at its send
// sites. The outgoing scanner has its own packet tests in test_outgoing_chseq_scan.
#undef NDEBUG
#include <algorithm>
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
    std::string text = contents.str();
    // A Windows checkout has CRLF; the markers below are written with LF.
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    return text;
}

std::string_view between(std::string_view source, std::string_view first, std::string_view last) {
    const auto begin = source.find(first);
    assert(begin != std::string_view::npos);
    const auto end = source.find(last, begin);
    assert(end != std::string_view::npos);
    return source.substr(begin, end - begin);
}

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto source = read_source(root / "src/net/game_server/game_server_world_entry.cpp");
    constexpr std::string_view commit =
        "cs.last_outgoing_reliable_chseq[3] = static_cast<uint16_t>(this_chseq_value);";

    const auto restart = between(source, "bool GameServer::send_client_restart_native(",
                                 "bool GameServer::send_pawn_property_native(");
    assert(restart.find("send_kept(cs, addr, client_key, channel,") != std::string_view::npos);
    // send_kept scans each successful packet. A failed Pawn guard, oversized
    // bunch, or failed packet must not reserve a chSeq before that scan.
    assert(restart.find(commit) == std::string_view::npos);

    const auto pawn = between(source, "bool GameServer::send_pawn_property_native(", "\n}\n");
    const auto send = pawn.find("int sent = send_to_client_impl(buf, pkt_len, addr);");
    const auto success = pawn.find("if (sent > 0) {", send);
    const auto advance = pawn.find(commit);
    const auto success_return = pawn.find("return true;", success);
    assert(send != std::string_view::npos);
    assert(success != std::string_view::npos);
    assert(advance != std::string_view::npos);
    assert(success_return != std::string_view::npos);
    assert(send < success && success < advance && advance < success_return);
}
