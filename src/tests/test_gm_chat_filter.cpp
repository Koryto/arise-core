#undef NDEBUG
#include "features/gm_tools/data/chat_filter.h"
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace {
using Json = nlohmann::json;
using aoc::gm_tools::ChatFilter;
namespace fs = std::filesystem;
template<class F> void invalid(F&& run) { bool caught = false; try { run(); } catch (const std::exception&) { caught = true; } assert(caught); }
Json rule(std::string id = "word", std::string term = "badword", std::string mode = "word", std::string action = "block") {
    return {{"id", id}, {"term", term}, {"mode", mode}, {"action", action}, {"enabled", true}, {"channels", {"global", "tell"}}};
}
}
int main() {
    const auto dir = fs::temp_directory_path() / ("aoc-chat-filter-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup { fs::path dir; ~Cleanup() { std::error_code ignored; fs::remove_all(dir, ignored); } } cleanup{dir};
    const std::string actor(32, 'a');
    ChatFilter filter(dir);
    assert(filter.view().at("enabled") == false && filter.view().at("healthy") == true && filter.view().at("revision") == "0");
    unsigned bans = 0;
    const auto ban = [&](const std::string& by, const std::string& reason) { ++bans; assert(by == actor && reason.find("badword") == std::string::npos); return std::string("ok"); };
    assert(!filter.apply("badword", "global", "character", ban).blocked);
    assert(filter.save("0", false, Json::array({rule()}), actor));
    const auto disabled_preview = filter.preview("BADWORD", "global");
    assert(disabled_preview.at("matched") == true && disabled_preview.at("blocked") == false && disabled_preview.at("enabled") == false);
    assert(!filter.apply("badword", "global", "character", ban).blocked && bans == 0);
    assert(filter.save("1", true, Json::array({rule(), rule("phrase", "bad phrase"), rule("substring", "restricted", "contains")}), actor));
    for (const auto* text : {"BADWORD!", "a badword?", "bad    PHRASE", "bad\t\r\nphrase", "Unrestricted"}) assert(filter.preview(text, "global").at("blocked") == true);
    for (const auto* text : {"badwords", "prefixbadword", "badword_suffix", "notbad phrase"}) assert(filter.preview(text, "global").at("blocked") == false);
    assert(filter.preview("badword", "party").at("blocked") == false);
    assert(filter.preview("\xc3\xa9" "badword", "tell").at("blocked") == false); // A Unicode letter is not an ASCII word boundary.
    assert(!filter.save("0", false, Json::array(), actor) && filter.view().at("revision") == "2");
    auto forged = rule(); forged["actor_account"] = actor;
    invalid([&] { filter.save("2", true, Json::array({forged}), actor); });
    invalid([&] { filter.save("2", true, Json::array({rule(), rule()}), actor); });
    auto bad = rule(); bad["channels"] = Json::array(); invalid([&] { filter.save("2", true, Json::array({bad}), actor); });
    bad = rule(); bad["channels"] = {"global", "global"}; invalid([&] { filter.save("2", true, Json::array({bad}), actor); });
    bad = rule(); bad["term"] = std::string(81, 'x'); invalid([&] { filter.save("2", true, Json::array({bad}), actor); });
    invalid([&] { filter.preview(std::string(8193, 'x'), "global"); });
    invalid([&] { filter.preview("text", "made-up"); });
    invalid([&] { filter.save("2", true, Json::array({rule("ban", "badword", "word", "ban")}), "local"); });
    assert(filter.save("2", true, Json::array({rule(), rule("ban", "badword", "word", "ban")}), actor));
    assert(filter.preview("badword", "global").at("action") == "ban" && bans == 0); // A dry run never penalizes.
    auto result = filter.apply("this private badword is never retained", "tell", "character", ban);
    assert(result.blocked && result.rule_id == "ban" && result.outcome == "banned" && bans == 1);
    auto state = filter.view();
    assert(state.at("banned") == 1 && state.at("events").size() == 1 && state.dump().find("this private") == std::string::npos);
    assert(state.dump().find(actor) == std::string::npos && state.dump().find("actor_account") == std::string::npos);
    result = filter.apply("badword", "global", "character", [](const auto&, const auto&) { return std::string("forbidden"); });
    assert(result.blocked && result.outcome == "ban_refused:forbidden" && filter.view().at("penalties_healthy") == false);
    result = filter.apply("badword", "global", "character", [](const auto&, const auto&) -> std::string { throw std::runtime_error("private database error"); });
    assert(result.blocked && result.outcome == "ban_unavailable" && filter.view().at("ban_failures") == 2);
    assert(filter.view().dump().find("private database") == std::string::npos);
    ChatFilter restarted(dir);
    assert(restarted.view().at("revision") == "3" && restarted.view().at("enabled") == true);
    assert(restarted.apply("badword", "global", "character", ban).outcome == "banned" && bans == 2);
#ifndef _WIN32
    const auto public_bits = fs::perms::group_all | fs::perms::others_all;
    assert((fs::status(dir).permissions() & public_bits) == fs::perms::none);
    assert((fs::status(dir / "rules.json").permissions() & public_bits) == fs::perms::none);
    fs::permissions(dir / "rules.json", fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read, fs::perm_options::replace);
    ChatFilter public_rules(dir); assert(public_rules.view().at("healthy") == false);
    fs::permissions(dir / "rules.json", fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
    fs::create_directory_symlink(dir, dir / "alias");
    ChatFilter symlinked(dir / "alias"); assert(symlinked.view().at("healthy") == false);
#endif
    // A failed replacement preserves both the active policy and revision; no apparent save exists only in memory.
    fs::rename(dir / "rules.json", dir / "previous.json"); fs::create_directory(dir / "rules.json");
    invalid([&] { restarted.save("3", false, Json::array(), actor); });
    assert(restarted.view().at("revision") == "3" && restarted.view().at("enabled") == true);
    fs::remove(dir / "rules.json"); fs::rename(dir / "previous.json", dir / "rules.json");
    assert(restarted.save("3", true, Json::array({rule()}), actor));
    for (unsigned n = 0; n < 110; ++n) restarted.apply("badword", "global", "character", ban);
    assert(restarted.view().at("events").size() == 100);
    { std::ofstream file(dir / "rules.json", std::ios::trunc); file << "not valid json"; }
    ChatFilter broken(dir);
    assert(broken.view().at("healthy") == false && broken.apply("clean message", "global", "character", ban).blocked);
    assert(broken.save("0", false, Json::array(), actor));
    assert(broken.view().at("healthy") == true && !broken.apply("clean message", "global", "character", ban).blocked);
}
