// A StageSpawn left at its field defaults is a creature, and `!clear`'s one word
// is the radius: `inf` and `nan` are no radius.
#include "net/test_stage.h"

#include <cassert>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#ifdef NDEBUG
#undef NDEBUG
#endif

namespace {

struct Recorder final : aoc::net::ITestStageSink {
    std::optional<aoc::net::ResetDone> done;
    std::vector<aoc::net::StageSpawn> spawns;
    std::vector<std::string> removed, replies, lines;
    std::optional<aoc::net::StagePoint> here;
    std::vector<aoc::net::StagePoint> teleports;
    size_t zones = 0;
    int zone_calls = 0;

    std::optional<aoc::net::ResetDone> reset(const std::string&) override { return done; }
    std::vector<std::string> cooldowns_back(const std::string&) override { return {}; }
    std::vector<aoc::net::StageSpawn> spawned(const std::string&) override { return spawns; }
    bool remove_spawn(const std::string&, const aoc::net::StageSpawn& spawn) override {
        removed.push_back(spawn.id);
        return true;
    }
    size_t end_zones(const std::string&) override {
        ++zone_calls;
        return zones;
    }
    std::optional<aoc::net::StagePoint> position(const std::string&) override { return here; }
    std::optional<std::string> teleport(const std::string&, const aoc::net::StagePoint& to) override {
        teleports.push_back(to);
        return std::nullopt;
    }
    void reply(const std::string&, const std::string& text) override { replies.push_back(text); }
    void log(const std::string& line) override { lines.push_back(line); }
};

}  // namespace

int main() {
    // No file is written by anything below: `!clear` and the two free
    // functions never touch the arena file, so its name only has to exist.
    const std::filesystem::path arena_file{"aoc_test_test_stage_edges_arena.json"};

    // The field default itself: `bot` is a flag about the archetype, not about
    // how the spawn was written down, so an unwritten flag is a false one.
    {
        aoc::net::StageSpawn defaulted;  // every member from its default member initializer
        assert(defaulted.bot == false);
        assert(defaulted.distance_cm == 0);
        defaulted.id = "gm-9";
        defaulted.what = "dummy";

        // A short aggregate initializer leaves the rest at those defaults too.
        const aoc::net::StageSpawn partial{"gm-8", "Goblin_LanguidGoblin"};
        assert(partial.bot == false);
        assert(partial.distance_cm == 0);
        assert(partial.id == "gm-8" && partial.what == "Goblin_LanguidGoblin");

        // Only an explicitly true flag makes a bot.
        const aoc::net::StageSpawn named_bot{"gm-2", "Buddy", true, 300};
        assert(named_bot.bot == true && named_bot.distance_cm == 300);
    }

    // clear_line splits the removed spawns on `bot`: defaulted ones land in the
    // creatures list, in the order given, and leave "0 bots" with no list.
    {
        aoc::net::StageSpawn defaulted;
        defaulted.id = "gm-9";
        defaulted.what = "dummy";
        const aoc::net::StageSpawn partial{"gm-8", "Goblin_LanguidGoblin"};
        const aoc::net::StageSpawn named_bot{"gm-2", "Buddy", true, 300};
        const std::vector<aoc::net::StageSpawn> removed{defaulted, partial, named_bot};

        assert(aoc::net::clear_line("Muffzz", removed, 0, 3, std::nullopt) ==
               "[Console] !clear Muffzz: 2 creatures (gm-9 dummy, gm-8 Goblin_LanguidGoblin), "
               "1 bots (gm-2 Buddy), 3 zones ended");

        // With the two defaulted spawns alone: both creatures, no bot list.
        const std::vector<aoc::net::StageSpawn> only_defaults{defaulted, partial};
        assert(aoc::net::clear_line("Muffzz", only_defaults, 2, 0, std::nullopt) ==
               "[Console] !clear Muffzz: 2 creatures (gm-9 dummy, gm-8 Goblin_LanguidGoblin), "
               "0 bots, 0 zones ended; 2 spawns further out left");

        // The radius reaches clear_line through metres(): %g of 5 is "5".
        const auto five = 5.0;
        assert(aoc::net::clear_line("Muffzz", only_defaults, 0, 0, five) ==
               "[Console] !clear Muffzz within 5 m: 2 creatures (gm-9 dummy, gm-8 Goblin_LanguidGoblin), "
               "0 bots, 0 zones ended");
    }

    // `!clear` counts the same split twice: the [Console] line and the answer.
    // The distance default (0 cm) is inside any radius, and `>` keeps only what
    // is past radius_m * 100, so a spawn at exactly 500 cm is still cleared.
    {
        Recorder sink;
        aoc::net::StageSpawn defaulted;
        defaulted.id = "gm-9";
        defaulted.what = "dummy";
        const aoc::net::StageSpawn partial{"gm-8", "Goblin_LanguidGoblin"};  // distance_cm 0
        const aoc::net::StageSpawn named_bot{"gm-2", "Buddy", true, 300};
        const aoc::net::StageSpawn on_the_edge{"gm-7", "dummy", false, 500};
        const aoc::net::StageSpawn just_outside{"gm-4", "dummy", false, 501};
        sink.spawns = {defaulted, partial, named_bot, on_the_edge, just_outside};
        sink.zones = 3;
        aoc::net::TestStage stage(sink, arena_file);

        stage.clear("k", "Muffzz", {});
        assert((sink.removed == std::vector<std::string>{"gm-9", "gm-8", "gm-2", "gm-7", "gm-4"}));
        assert(sink.lines.back() ==
               "[Console] !clear Muffzz: 4 creatures (gm-9 dummy, gm-8 Goblin_LanguidGoblin, "
               "gm-7 dummy, gm-4 dummy), 1 bots (gm-2 Buddy), 3 zones ended");
        assert(sink.replies.back() == "Cleared 4 creatures, 1 bots and 3 zones");

        sink.removed.clear();
        sink.lines.clear();
        sink.replies.clear();
        stage.clear("k", "Muffzz", {"5"});
        assert((sink.removed == std::vector<std::string>{"gm-9", "gm-8", "gm-2", "gm-7"}));
        assert(sink.lines.back() ==
               "[Console] !clear Muffzz within 5 m: 3 creatures (gm-9 dummy, gm-8 Goblin_LanguidGoblin, "
               "gm-7 dummy), 1 bots (gm-2 Buddy), 3 zones ended; 1 spawns further out left");
        assert(sink.replies.back() == "Cleared 3 creatures, 1 bots and 3 zones; 1 further out than 5 m left");
    }

    // The radius reader: exactly one word, parsed over [data, data + size).
    // Accepted shapes carry their exact value; every other shape is the usage
    // line and no radius at all, so nothing is cleared and no zone is ended.
    {
        // No words at all is not an error: it clears everything, and the error
        // string is left exactly as the caller had it.
        std::string why = "untouched";
        const auto none = aoc::net::clear_radius_m({}, why);
        assert(!none.has_value());
        assert(why == "untouched");

        // Whole words that parse: the value is what `parse_decimal` reads (digits, at most
        // one point, a sign in front; an exponent is not a number anybody types for a place, below).
        // The last word is 18 characters, past the 15 a std::string keeps inline, so its
        // buffer is its own: the whole extent of the word has to be read, not
        // a prefix of it and not one byte past its end.
        for (const auto& good : std::vector<std::pair<const char*, double>>{{"10", 10.0},
                                                                             {"+5", 5.0},
                                                                             {"0.25", 0.25},
                                                                             {"(7,", 7.0},
                                                                             {"1234.5678901234567",
                                                                              1234.5678901234567}}) {
            std::string why;
            const auto radius = aoc::net::clear_radius_m({good.first}, why);
            assert(why.empty());
            assert(radius.has_value());
            assert(*radius == good.second);
        }

        // Refused shapes, in the three ways the code refuses them. In all of
        // them the error line is the one usage line; the radius differs.
        //
        // Not one word: the radius is never read at all.
        const std::vector<std::vector<std::string>> not_one_word{{"5", "6"}, {"1", "2", "3"}};
        for (const auto& words : not_one_word) {
            std::string why = "unset";
            const auto radius = aoc::net::clear_radius_m(words, why);
            assert(!radius.has_value());
            assert(why == "Usage: !clear [radius in metres]");
        }

        // One word that does not parse: the radius is empty.
        for (const auto& word : std::vector<std::string>{"ten", "", " 3", "1e", "5x", "0x10", "1e2", "2.5e-1", "nan", "inf"}) {
            std::string why = "unset";
            const auto radius = aoc::net::clear_radius_m({word}, why);
            assert(!radius.has_value());
            assert(why == "Usage: !clear [radius in metres]");
        }

        // One word that parses but is not greater than zero: the error line is
        // set, and `asked` comes back holding exactly the number that was read,
        // which is what `return asked` gives -- the caller is the one that
        // stops on the error, so the value never reaches `!clear`.
        for (const auto& word : std::vector<std::string>{"0", "-5", "0.0", "-0.25"}) {
            std::string why = "unset";
            const auto radius = aoc::net::clear_radius_m({word}, why);
            assert(why == "Usage: !clear [radius in metres]");
            assert(radius.has_value());
            assert(*radius <= 0);
        }

        // Every refused shape clears nothing and ends no zone.
        std::vector<std::vector<std::string>> bad = not_one_word;
        for (const auto& word :
             std::vector<std::string>{"ten", "", " 3", "1e", "5x", "0x10", "1e2", "nan", "0", "-5", "0.0", "-0.25"}) {
            bad.push_back({word});
        }
        Recorder sink;
        sink.spawns = {{"gm-1", "Goblin_LanguidGoblin", false, 500}};
        sink.zones = 2;
        const auto zone_calls = sink.zone_calls;
        aoc::net::TestStage stage(sink, arena_file);
        for (const auto& words : bad) {
            sink.removed.clear();
            sink.replies.clear();
            stage.clear("k", "Muffzz", words);
            assert(sink.removed.empty() && sink.lines.empty());
            assert(sink.zone_calls == zone_calls);
            assert(sink.replies.back() == "Usage: !clear [radius in metres]");
        }

        // And an accepted one clears: the same sink, radius 5, 500 cm inside.
        stage.clear("k", "Muffzz", {"5"});
        assert((sink.removed == std::vector<std::string>{"gm-1"}));
        assert(sink.replies.back() == "Cleared 1 creatures, 0 bots and 2 zones");
    }

    // The words `from_chars` would read as numbers (strtod's pattern) and nobody means as a radius: `inf`, `-inf`, `nan`. `parse_decimal`
    // takes digits and one point only (net/chat_commands.h), so each is the usage line like any other word, and `!clear inf` takes nothing
    // where a radius of infinity would have taken every spawn.
    {
        Recorder sink;
        sink.spawns = {{"gm-1", "Goblin_LanguidGoblin", false, 500}, {"gm-2", "Buddy", true, 300}};
        sink.zones = 2;
        const auto zone_calls = sink.zone_calls;
        aoc::net::TestStage stage(sink, arena_file);
        for (const auto& word : std::vector<std::string>{"inf", "+inf", "-inf", "nan", "infinity"}) {
            stage.clear("k", "Muffzz", {word});
            assert(sink.removed.empty() && sink.lines.empty());
            assert(sink.zone_calls == zone_calls);
            assert(sink.replies.back() == "Usage: !clear [radius in metres]");
        }
    }

    std::cout << "test_test_stage_edges: all passed\n";
    return 0;
}
