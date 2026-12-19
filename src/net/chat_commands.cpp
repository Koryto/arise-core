// Holds the bodies moved out of chat_commands.h.
// The header's own file comment explains the thing.
#include "net/chat_commands.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <system_error>
#include <utility>

namespace aoc::net {

std::string ChatCommandInvocation::join(size_t from, size_t to) const {
        std::string out;
        const size_t last = std::min(to, arguments.size());
        for (size_t i = from; i < last; ++i) out += (out.empty() ? "" : " ") + arguments[i];
        return out;
}

std::optional<uint32_t> ChatCommandInvocation::number(size_t index) const {
        if (index >= arguments.size() || arguments[index].empty()) return std::nullopt;
        const auto& word = arguments[index];
        if (word.size() > 9 || !std::all_of(word.begin(), word.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
            return std::nullopt;
        return static_cast<uint32_t>(std::stoul(word));
}

std::optional<uint32_t> ChatCommandInvocation::count_before_name(size_t index) const {
    if (index + 1 >= arguments.size()) return std::nullopt;
    return number(index);
}

std::optional<double> ChatCommandInvocation::decimal(size_t index) const {
    if (index >= arguments.size()) return std::nullopt;
    return parse_decimal(arguments[index]);
}

std::optional<bool> ChatCommandInvocation::toggle(size_t index) const {
        if (index >= arguments.size()) return std::nullopt;
        auto word = arguments[index];
        std::transform(word.begin(), word.end(), word.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (word == "on" || word == "1" || word == "true" || word == "yes" || word == "an") return true;
        if (word == "off" || word == "0" || word == "false" || word == "no" || word == "aus") return false;
        return std::nullopt;
}

bool ChatCommandTable::run(const std::string& line, const std::function<void(std::string)>& reply,
                           const std::function<void(std::string)>& warn) const {
        const auto words = split(line);
        if (words.empty()) return false;
        const auto command = std::find_if(commands_.begin(), commands_.end(),
                                          [&](const Command& c) { return c.name == words[0]; });
        if (command == commands_.end()) return false;
        ChatCommandInvocation invocation{{words.begin() + 1, words.end()}, reply, warn ? warn : reply};
        command->run(invocation, *this);
        return true;
}

std::string ChatCommandTable::command_list() const {
        std::string out;
        for (const auto& command : commands_)
            out += (out.empty() ? "" : ", ") + command.name + (command.usage.empty() ? "" : " " + command.usage);
        return out;
}

std::string ChatCommandTable::pick(std::string_view word, const std::vector<uint64_t>& choices,
                                   std::string_view command, uint64_t& picked) {
        uint32_t number = 0;
        if (is_pick(word)) {
            const auto* end = word.data() + word.size();
            const auto parsed = std::from_chars(word.data() + 1, end, number);
            if (parsed.ec != std::errc{} || parsed.ptr != end) number = 0;
        }
        if (!number) return "Pick a number from the last list, e.g. " + std::string(command) + " #2";
        if (number > choices.size())
            return choices.empty() ? "Nothing to pick from yet; search for a name first"
                                   : "The last list had only " + std::to_string(choices.size()) + " entries";
        picked = choices[number - 1];
        return {};
}

std::vector<std::string> ChatCommandTable::split(const std::string& line) {
        std::vector<std::string> words;
        std::string word;
        bool quoted = false;
        for (const char c : line) {
            if (c == '"') { quoted = !quoted; continue; }
            if (!quoted && std::isspace(static_cast<unsigned char>(c))) {
                if (!word.empty()) words.push_back(std::exchange(word, {}));
                continue;
            }
            word.push_back(c);
        }
        if (!word.empty()) words.push_back(std::move(word));
        return words;
}

ChatCommandTable& ChatCommandTable::add_dev_command(Command command, bool enabled) {
    command.run = [run = std::move(command.run), enabled](const ChatCommandInvocation& in,
                                                           const ChatCommandTable& table) {
        if (!enabled) return in.reply("Dev tools are off (start the server with AOC_DEV_TOOLS=1).");
        run(in, table);
    };
    return add(std::move(command));
}

}  // namespace aoc::net
