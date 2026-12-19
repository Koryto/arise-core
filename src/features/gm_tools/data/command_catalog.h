#pragma once
// Every GM `!` command the server registers, described once (docs/chat-commands.md, docs/gm-tools.md "Commands"):
// its category, the power it needs, whether it is a development command, and its arguments.
//
// The command table (`GameServer::gm_commands`) is built per connection with the game state it acts on, while the
// power a line needs is decided before anything runs, with no connection at hand (the live door's request check,
// `permissions.cpp` `command_capabilities`). This catalog is what both read, so a command has one power wherever it
// comes from: typed in game, sent from the GM console, or listed for either. `test_command_metadata` holds it to the
// registrations: every registered command has exactly one entry here and every entry is registered.
//
// `capability` is the power to see and use the command's plainest form. Commands that read in one form and change
// the world in another (`!nodelevel Winstead` shows, `!nodelevel Winstead 3` sets) carry a `rule` that names the
// power for the words actually given; it never asks less than `capability`. An empty capability is a command
// anyone with the GM flag may use (!help, the read-only finders). `dev` commands also need `commands.dev`.
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::gm_tools {

enum class CommandArgKind {
    Text,     // a word or quoted words
    Integer,  // a whole number
    Decimal,  // a number with a point allowed (coordinates, multipliers)
    Toggle,   // on/off
    Choice,   // one of `choices` (a verb, a slot, a kind)
    Player,   // an online character's name
    Item,     // an item: name, #n from the last list, or 0xid
    Node,     // a settlement by name
    Point,    // x y z in centimetres
    Rest,     // everything after, as typed
};

struct CommandArg {
    std::string name;
    CommandArgKind kind = CommandArgKind::Text;
    bool required = false;
    std::vector<std::string> choices;
    std::string help;
};

struct CommandInfo {
    std::string name;        // with the '!', e.g. "!giveitem"
    std::string category;    // Items, Character, Movement, Creatures, Resources, World, Nodes, Economy, Crafting,
                             // Quests, Server, Investigate, Testing
    std::string capability;  // the power for the plainest form; empty: none beyond the GM flag
    bool dev = false;        // a development command: also needs commands.dev
    std::vector<CommandArg> args;
    // The power for the words given (words[0] is the command), when it depends on them. Empty: `capability`.
    std::function<std::vector<std::string>(const std::vector<std::string>& words)> rule;
};

const std::vector<CommandInfo>& command_catalog();
const CommandInfo* find_command(std::string_view name);
const char* to_string(CommandArgKind kind);

}  // namespace aoc::gm_tools
