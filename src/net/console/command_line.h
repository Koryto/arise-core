#pragma once
// The GM command line splitter: one chat line can carry several GM
// commands separated by ';' ("!god on; chase off"), on top of the per-command
// quote rule ChatCommandTable::split already has.
// Each part then runs against a *fresh* table, because a command can change
// state ("!god on") that the next part's table needs to see ("chase off"
// reading the god flag !god just set).
#include "net/chat_commands.h"
#include <functional>
#include <string>
#include <vector>

namespace aoc::net {

// One line a GM command run produced: a status line, or one flagged as a
// warning the same way ChatCommandInvocation::warn is (chat_commands.h) --
// the chat handler sends a warning as SYSBROADCAST, a plain line as STATUS.
// Core, not dev tooling: the chat GM path (`GameServer::run_gm_line`) returns
// these whether or not the command inbox is built in.
struct ConsoleReply {
    std::string text;
    bool warn = false;
};

// Splits `line` on ';' outside double quotes (the same quote rule as
// ChatCommandTable::split: '"' toggles, and the quoted text -- including the
// quote marks themselves -- is kept verbatim in the part; the per-part
// ChatCommandTable::split strips them later). Each part is trimmed of
// surrounding whitespace; an empty part (";;", trailing ";") is dropped.
// When the whole trimmed `line` began with '!', a part that does not itself
// start with '!' gets one prepended -- "!god on; chase off" becomes
// {"!god on", "!chase off"} -- but a line typed without a leading '!' is left
// exactly as split, so it can still be told apart from a command.
std::vector<std::string> split_command_line(const std::string& line);

// Whether a chat line is a GM command: its first non-space character is '!'.
// Leading whitespace does not make it chat -- the game's chat box keeps a
// typed leading space (" !mob ..." arrived as chat in the 2026-09-28
// "Spawn any mob sign-off round 3" run, emu log [Chat] line 11:08:04).
bool is_command_line(const std::string& line);

// Runs every part of `line` (see split_command_line) through a table built
// fresh per part by `make_table`. These are the replies of the chat GM path
// too (`GameServer::run_gm_line` calls this):
//  - a part naming no known command answers, through `reply`,
//    "Unknown command <first word>. Commands: <table.command_list()>";
//  - a part whose command throws answers, through `reply` (not `warn` --
//    the chat handler treats a command's own failure as an ordinary status
//    line; `warn` is reserved for what a command itself flags as a
//    warning, e.g. chat_commands.h's mayor-mount example),
//    "Failed: <ex.what()>", and tells `failed` (part, what) so the caller
//    can log it.
void run_command_line(const std::string& line, const std::function<ChatCommandTable()>& make_table,
                       const std::function<void(std::string)>& reply, const std::function<void(std::string)>& warn,
                       const std::function<void(const std::string&, const std::string&)>& failed = {});

// "Mark: <label> (HH:MM:SS)", zero-padded two digits each; an empty `label`
// reads "(no label)".
std::string mark_reply(const std::string& label, int hh, int mm, int ss);

// Where a component's reply goes while a GM line runs. `!where`, `!bot`,
// `!party`, `!state`, `!face` and `!cast` answer through their own sinks, not
// the command's `reply`, so an inbox run (ConsoleService) came back with
// "replies": [] while the answer went to the player's chat alone. While a
// line runs for a connection, `take` hands that connection's replies to the
// line's batch -- which the caller delivers to the chat afterwards, as every
// other reply -- and answers false for anything else (another connection, or
// a reply after the line has finished: a `!cast` series' later presses),
// which the component then sends itself.
class ReplyRoute {
public:
    // Replies for `client_key` go into `batch` until the returned guard goes.
    // A nested guard restores the destination its caller was using.
    class Open {
    public:
        Open(ReplyRoute& route, std::string client_key, std::function<void(std::string)> into);
        ~Open();
        Open(const Open&) = delete;
        Open& operator=(const Open&) = delete;
    private:
        ReplyRoute& route_;
        std::string previous_client_key_;
        std::function<void(std::string)> previous_into_;
    };
    // True when a line for `client_key` is running and took `text`.
    bool take(const std::string& client_key, const std::string& text);
private:
    std::string client_key_;
    std::function<void(std::string)> into_;
};

// What a command that answers in a LATER tick (a job on the marketplace worker, `!market`) keeps instead of `ChatCommandInvocation::reply`.
// `reply` pushes into the batch of the line that is running (`GameServer::run_gm_line`'s local), which is gone once the line has
// returned; this one holds only the connection's key, and `send` finds the connection again when it is called (and does nothing for a
// connection that left). A player bot (key "bot:<name>", net/test_player.h test_player_key) has no chat: its later text goes to `log_bot`
// instead -- the same place `TestPlayer` logs a line's batch -- so a bot's `!market` answer is readable in the server log.
using LaterSender = std::function<void(const std::string& client_key, const std::string& text)>;
std::function<void(std::string)> later_reply(std::string client_key, LaterSender send, LaterSender log_bot = {});

}
