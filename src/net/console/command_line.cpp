#include "net/console/command_line.h"
#include "net/test_player_key.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <exception>
#include <utility>

namespace aoc::net {
namespace {
std::string trim(std::string s) {
    const auto not_space = [](char ch) { return std::isspace(static_cast<unsigned char>(ch)) == 0; };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_space));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
    return s;
}
}

std::vector<std::string> split_command_line(const std::string& line) {
    const auto whole = trim(line);
    const bool bang = is_command_line(whole);
    std::vector<std::string> parts;
    std::string part;
    bool quoted = false;
    const auto flush = [&] {
        auto piece = trim(part);
        part.clear();
        if (piece.empty()) return;
        if (bang && piece.front() != '!') piece.insert(piece.begin(), '!');
        parts.push_back(std::move(piece));
    };
    for (const char c : whole) {
        if (c == '"') quoted = !quoted;
        if (c == ';' && !quoted) { flush(); continue; }
        part.push_back(c);
    }
    flush();
    return parts;
}

bool is_command_line(const std::string& line) {
    const auto whole = trim(line);
    return !whole.empty() && whole.front() == '!';
}

void run_command_line(const std::string& line, const std::function<ChatCommandTable()>& make_table,
                       const std::function<void(std::string)>& reply, const std::function<void(std::string)>& warn,
                       const std::function<void(const std::string&, const std::string&)>& failed) {
    for (const auto& part : split_command_line(line)) {
        const auto table = make_table();
        try {
            if (!table.run(part, reply, warn)) {
                // `split` drops quote marks, so a part of only quotes has no first word.
                const auto words = ChatCommandTable::split(part);
                reply("Unknown command " + (words.empty() ? part : words.front()) + " (!help lists the commands you may use)");
            }
        } catch (const std::exception& ex) {
            reply(std::string("Failed: ") + ex.what());
            if (failed) failed(part, ex.what());
        }
    }
}

std::string mark_reply(const std::string& label, int hh, int mm, int ss) {
    char clock[16];
    std::snprintf(clock, sizeof(clock), "%02d:%02d:%02d", hh, mm, ss);
    return "Mark: " + (label.empty() ? std::string("(no label)") : label) + " (" + clock + ")";
}

ReplyRoute::Open::Open(ReplyRoute& route, std::string client_key, std::function<void(std::string)> into)
    : route_(route), previous_client_key_(std::move(route.client_key_)), previous_into_(std::move(route.into_)) {
    route_.client_key_ = std::move(client_key);
    route_.into_ = std::move(into);
}

ReplyRoute::Open::~Open() {
    route_.client_key_ = std::move(previous_client_key_);
    route_.into_ = std::move(previous_into_);
}

bool ReplyRoute::take(const std::string& client_key, const std::string& text) {
    if (!into_ || client_key != client_key_) return false;
    into_(text);
    return true;
}

std::function<void(std::string)> later_reply(std::string client_key, LaterSender send, LaterSender log_bot) {
    const bool bot = log_bot && client_key.rfind(test_player_key(""), 0) == 0;
    return [client_key = std::move(client_key), send = std::move(send), log_bot = std::move(log_bot), bot](std::string text) {
        if (bot) log_bot(client_key, text);
        else send(client_key, text);
    };
}

}
