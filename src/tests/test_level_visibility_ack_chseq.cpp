// send_client_ack_update_level_visibility (net/game_server/game_server_inbound.cpp) takes the next ch=3 reliable chSeq before it knows the packet fits
// its 256-byte buffer, then refuses the packet (add_termination returns 0) without giving the chSeq back. A client-sent package name long enough
// (a "_Generated_/" name of 163+ characters) spends a chSeq that is never sent, so the client's ch=3 channel waits forever for it
// (Hermes' /review, 2026-10-01). The refusal path must restore whichever tracker supplied the chSeq -- the per-channel map when it had an entry,
// cs.reliable_seq on the fallback path -- before it returns false. GameServer needs a live database, so this reads the function's source, as
// test_class_pass_pins.cpp does.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace {

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    assert(input);
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const std::string source = read_source(root / "src/net/game_server/game_server_inbound.cpp");

    const size_t start = source.find("bool GameServer::send_client_ack_update_level_visibility(");
    assert(start != std::string::npos);
    const size_t next = source.find("\nbool GameServer::send_client_ack_update_level_visibility", start + 1);
    const std::string body = source.substr(start, (next == std::string::npos ? source.size() : next) - start);

    // The chSeq came from one of two places: the per-channel tracker (its iterator still lives at this point) or the
    // cs.reliable_seq fallback. The refusal must put it back whichever one it came from.
    const size_t fit_check = body.find("if (pkt_len == 0)");
    assert(fit_check != std::string::npos);
    const size_t refusal_return = body.find("return false;", fit_check);
    assert(refusal_return != std::string::npos);
    const std::string refusal_block = body.substr(fit_check, refusal_return - fit_check);

    assert(refusal_block.find("trk_it") != std::string::npos);     // rolls back the per-channel tracker...
    assert(refusal_block.find("cs.reliable_seq") != std::string::npos);  // ...or the fallback counter, whichever supplied ch_seq

    std::cout << "level visibility ack chseq checks passed\n";
}
