#pragma once
// The GM commands a player types into the chat window (docs/chat-commands.md).
//
// The client keeps unknown "/..." commands to itself, so GM commands travel as
// ordinary say text beginning with '!'. This table turns such a line into a
// call: the first word selects the command, the rest are its arguments, and
// every command answers with system lines through the `reply` callback, or
// through `warn` for a line that must stand out. The table knows nothing
// about the wire or the world; GameServer builds one per command with the
// actions bound to the connection that typed it.
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace aoc::net {

class ChatCommandTable;

// Coordinate words may be pasted from a log line, including its punctuation.
inline std::optional<double> parse_decimal(std::string_view word) {
    while (!word.empty() && word.front() == '(') word.remove_prefix(1);
    while (!word.empty() && (word.back() == ',' || word.back() == ')')) word.remove_suffix(1);
    const size_t at = word.empty() || (word.front() != '-' && word.front() != '+') ? 0 : 1;
    size_t digits = 0, points = 0;
    for (size_t i = at; i < word.size(); ++i) {
        if (std::isdigit(static_cast<unsigned char>(word[i]))) ++digits;
        else if (word[i] == '.' && !points) ++points;
        else return std::nullopt;
    }
    if (!digits || word.size() > 32) return std::nullopt;
    const double value = std::stod(std::string(word));
    return std::isfinite(value) ? std::optional<double>(value) : std::nullopt;
}

// One invocation: the words after the command name and where replies go.
struct ChatCommandInvocation {
    std::vector<std::string> arguments;
    std::function<void(std::string)> reply;
    // A reply the player must not read past, such as that the mount just
    // given will not work (docs/open-defects.md). The console sends it as an
    // error line where every other reply is a status line; the table only
    // keeps the two apart.
    std::function<void(std::string)> warn;

    bool empty() const { return arguments.empty(); }
    size_t size() const { return arguments.size(); }
    // The arguments from `from` on, joined with single spaces (an item name).
    std::string join(size_t from = 0, size_t to = std::string::npos) const;
    // A whole decimal number, or nullopt when the argument is missing or is
    // not one (a name that happens to end in digits must not become a count).
    std::optional<uint32_t> number(size_t index) const;
    // A count in front of a name (`!quest step [n] <name>`): number(index) only
    // when a word follows it. A lone number is the name -- `!quest step 0071`
    // names The Glyphs; read as 71 steps of no name, it moved whichever quest
    // came first (#46 round 7).
    std::optional<uint32_t> count_before_name(size_t index) const;
    // A signed decimal -- a coordinate, which in this world is mostly
    // negative -- or nullopt. A coordinate copied out of the server log comes
    // with its brackets and commas, "(-1269199.5,", and they are let go; an
    // exponent, "inf" or "nan" is not a number anybody types for a place.
    std::optional<double> decimal(size_t index) const;
    // "on"/"off" as the client's own GM commands spell them, plus the usual
    // synonyms. Nothing given means nullopt: the caller then toggles.
    std::optional<bool> toggle(size_t index = 0) const;
};

inline bool spawn_has_archetype(const ChatCommandInvocation& in) {
    return !in.empty() && in.arguments[0] != "front" && in.arguments[0] != "at"
        && !in.number(0).has_value();
}

class ChatCommandTable {
public:
    struct Command {
        std::string name;    // with the '!' prefix, e.g. "!giveitem"
        std::string usage;   // the arguments, e.g. "<name> [quality]"
        std::string summary; // one line for !help
        // The table comes along so a command can describe its siblings (!help).
        std::function<void(const ChatCommandInvocation&, const ChatCommandTable&)> run;
    };

    ChatCommandTable& add(Command command) {
        commands_.push_back(std::move(command));
        return *this;
    }
    // Keep the command visible in help, but refuse it before its action can change state.
    ChatCommandTable& add_dev_command(Command command, bool enabled);
    const std::vector<Command>& commands() const { return commands_; }

    // Runs the command the line names. Returns false when no command carries
    // that name (the caller decides what to answer); an empty line is no
    // command either. Exceptions from a command's action reach the caller.
    // A caller that passes no `warn` gets the warnings among the replies.
    bool run(const std::string& line, const std::function<void(std::string)>& reply,
             const std::function<void(std::string)>& warn = {}) const;
    // "!giveitem <name> [quality], !setlevel <n>, ..." — the line the login
    // message and !help show.
    std::string command_list() const;
    // "#3": the third entry of the numbered list the command offered last.
    // The client sends chat only on Enter, so a name cannot be suggested
    // while it is typed (docs/chat-commands.md); a short numbered list and a
    // pick from it is the round trip that replaces that. A word is a pick
    // when it starts with '#' and has more after it, as no item or ability
    // name does.
    static bool is_pick(std::string_view word) { return word.size() > 1 && word.front() == '#'; }
    // The entry a pick names in `choices`, the list as it was offered.
    // Returns why there is none, as a reply that names `command`, or empty
    // with `picked` set.
    static std::string pick(std::string_view word, const std::vector<uint64_t>& choices,
                            std::string_view command, uint64_t& picked);
    // Whitespace-separated words; a quoted run counts as one word so item
    // names with spaces can also be written "like this".
    static std::vector<std::string> split(const std::string& line);

private:
    std::vector<Command> commands_;
};
}
