// The GM chat command table: word splitting, argument reading and dispatch
// (docs/chat-commands.md), plus the ';' line splitter on top of it
// (net/console/command_line.h): several commands in one line, and !mark's
// reply text.
#include "net/chat_commands.h"
#include "net/console/command_line.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <functional>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using aoc::net::ChatCommandInvocation;
using aoc::net::ChatCommandTable;
using aoc::net::is_command_line;
using aoc::net::mark_reply;
using aoc::net::run_command_line;
using aoc::net::split_command_line;

// A component's reply joins the running line's batch for that connection,
// and only while the line runs: the inbox came back with "replies": [] for
// `!where` (2026-09-27, 01:31), its answer gone to the chat alone.
static void component_replies_join_the_running_line() {
    aoc::net::ReplyRoute route;
    std::vector<std::string> batch;
    assert(!route.take("keith", "before"));                      // nothing running
    {
        const aoc::net::ReplyRoute::Open open(route, "keith", [&](std::string text) { batch.push_back(text); });
        assert(route.take("keith", "You: yaw 90. 2 within 30 m"));
        assert(!route.take("someone-else", "theirs"));           // another connection's own chat
    }
    assert(!route.take("keith", "a !cast press two seconds later"));
    assert((batch == std::vector<std::string>{"You: yaw 90. 2 within 30 m"}));

    // A bot login runs its loadout through a nested GM line. When that line
    // ends, the server inbox still owns the route for the login summary.
    std::vector<std::string> result, loadout, chat;
    const auto deliver = [&](const std::string& key, const std::string& text) {
        if (!route.take(key, text)) chat.push_back(text);
    };
    {
        const aoc::net::ReplyRoute::Open server(route, "", [&](std::string text) { result.push_back(text); });
        {
            const aoc::net::ReplyRoute::Open inner(route, "NightBot", [&](std::string text) {
                loadout.push_back(text);
            });
            deliver("NightBot", "loadout granted");
        }
        deliver("", "Bot NightBot logged in: Mage level 30");
    }
    assert((result == std::vector<std::string>{"Bot NightBot logged in: Mage level 30"}));
    assert((loadout == std::vector<std::string>{"loadout granted"}));
    assert(chat.empty() && !route.take("", "after inbox"));

    // A character inbox line continues after the nested login: both the
    // summary and the following !where answer stay in its result.
    result.clear();
    {
        const aoc::net::ReplyRoute::Open outer(route, "keith", [&](std::string text) { result.push_back(text); });
        run_command_line("!bot login Cleric 10; !where", [&] {
            ChatCommandTable table;
            table.add({"!bot", "login", "", [&](const ChatCommandInvocation&, const ChatCommandTable&) {
                {
                    const aoc::net::ReplyRoute::Open inner(route, "NightBot", [&](std::string text) {
                        loadout.push_back(text);
                    });
                }
                deliver("keith", "Bot NightBot logged in: Cleric level 10");
            }});
            table.add({"!where", "", "", [&](const ChatCommandInvocation&, const ChatCommandTable&) {
                deliver("keith", "You are at (1, 2, 3)");
            }});
            return table;
        }, [&](std::string text) { result.push_back(std::move(text)); },
           [&](std::string text) { result.push_back(std::move(text)); });
    }
    assert((result == std::vector<std::string>{"Bot NightBot logged in: Cleric level 10",
                                                "You are at (1, 2, 3)"}));
    assert(chat.empty() && !route.take("keith", "after inbox"));
}

// An answer that comes in a later tick (`!market`'s worker jobs) must not keep the line's `reply`: that pushes into the batch of the
// line that was running, which is gone (the 2026-10-31 review of feature/market-listings-db). A later_reply holds only the key, finds
// the connection when it is called, and a connection that left gets nothing.
static void a_later_reply_outlives_the_line_and_finds_the_connection_again() {
    std::map<std::string, std::vector<std::string>> chats;  // the connections that are there, and what they were sent
    const auto send = [&](const std::string& key, const std::string& text) {
        if (const auto it = chats.find(key); it != chats.end()) it->second.push_back(text);
    };
    chats["keith"];
    std::function<void(std::string)> later;
    std::vector<std::string> line_batch;
    {
        aoc::net::ReplyRoute route;
        const aoc::net::ReplyRoute::Open open(route, "keith", [&](std::string text) { line_batch.push_back(text); });
        later = aoc::net::later_reply("keith", send);
    }
    line_batch.clear();
    later("Opened the market");  // the line has ended: the answer reaches the player's chat, not the dead batch
    assert((chats["keith"] == std::vector<std::string>{"Opened the market"}));
    assert(line_batch.empty());
    chats.erase("keith");
    later("the player left");  // nothing to find, nothing sent, no throw
    assert(chats.empty());
}

// A bot has no chat (the 2026-10-31 review): its later answer goes to the log sender, a player's to the chat.
static void a_bots_later_reply_is_logged_not_chatted() {
    std::vector<std::string> chat, logged;
    const auto send = [&](const std::string& key, const std::string& text) { chat.push_back(key + "|" + text); };
    const auto log = [&](const std::string& key, const std::string& text) { logged.push_back(key + "|" + text); };
    aoc::net::later_reply("bot:Nightbot", send, log)("Purse 5 before, 4 after");
    aoc::net::later_reply("1.2.3.4:5", send, log)("hello");
    assert((logged == std::vector<std::string>{"bot:Nightbot|Purse 5 before, 4 after"}));
    assert((chat == std::vector<std::string>{"1.2.3.4:5|hello"}));
}

int main() {
    a_bots_later_reply_is_logged_not_chatted();
    component_replies_join_the_running_line();
    a_later_reply_outlives_the_line_and_finds_the_connection_again();
    // Words, with a quoted run staying one argument.
    assert((ChatCommandTable::split("  !giveitem   Rosethorn Boots 100 ") ==
            std::vector<std::string>{"!giveitem", "Rosethorn", "Boots", "100"}));
    assert((ChatCommandTable::split("!giveitem \"Rosethorn Boots\" 100") ==
            std::vector<std::string>{"!giveitem", "Rosethorn Boots", "100"}));
    assert(ChatCommandTable::split("   ").empty());

    // Arguments: joining, whole numbers only, on/off with a toggle default.
    const ChatCommandInvocation invocation{{"Toren", "Administrator", "Boots", "100"}, [](std::string) {}};
    assert(invocation.join() == "Toren Administrator Boots 100");
    assert(invocation.join(0, 3) == "Toren Administrator Boots");
    assert(invocation.number(3) == 100u);
    assert(!invocation.number(0) && !invocation.number(9));
    // A count in front of a name; a lone number is the name (!quest step 0071, #46 round 7).
    assert((ChatCommandInvocation{{"step", "2", "0071"}, {}}.count_before_name(1) == 2u));
    assert((!ChatCommandInvocation{{"step", "0071"}, {}}.count_before_name(1)));
    assert((!ChatCommandInvocation{{"step", "The", "Glyphs"}, {}}.count_before_name(1)));
    assert((!ChatCommandInvocation{{"step"}, {}}.count_before_name(1)));
    assert(!invocation.toggle(0));
    assert((ChatCommandInvocation{{"on"}, {}}.toggle() == true));
    assert((ChatCommandInvocation{{"AUS"}, {}}.toggle() == false));
    assert((!ChatCommandInvocation{{}, {}}.toggle()));
    assert((ChatCommandInvocation{{"4"}, {}}.decimal(0) == 4.0f));
    assert((ChatCommandInvocation{{"1.5"}, {}}.decimal(0) == 1.5f));
    assert((!ChatCommandInvocation{{}, {}}.decimal(0)));
    for (const auto& [word, value] : std::vector<std::pair<std::string, double>>{
             {"12", 12}, {"-3.5", -3.5}, {"(-1269199.5,", -1269199.5}})
        assert(aoc::net::parse_decimal(word) == value);
    for (const char* word : {"nan", "inf", "-inf", "1e5", ""})
        assert(!aoc::net::parse_decimal(word));
    for (const auto* invalid : {"", "4x", "1,5", "nan", "inf", "-inf", "1e100", "0x4"})
        assert((!ChatCommandInvocation{{invalid}, {}}.decimal(0)));

    // Coordinates for !goto: signed decimals, the log's brackets and commas
    // let go, anything else no number.
    const ChatCommandInvocation point{{"(-1269199.5,", "-449752.4,", "5676.7)", "+90", ".5", "-", "1e5", "nan", "Kal"}, {}};
    assert(point.decimal(0) == -1269199.5 && point.decimal(1) == -449752.4 && point.decimal(2) == 5676.7);
    assert(point.decimal(3) == 90.0 && point.decimal(4) == 0.5);
    assert(!point.decimal(5) && !point.decimal(6) && !point.decimal(7) && !point.decimal(8) && !point.decimal(9));
    assert(!aoc::net::spawn_has_archetype(ChatCommandInvocation{{"front", "10"}, {}}));
    assert(!aoc::net::spawn_has_archetype(ChatCommandInvocation{{"at", "1", "2", "3"}, {}}));
    assert(aoc::net::spawn_has_archetype(ChatCommandInvocation{{"goblin", "front", "10"}, {}}));

    std::vector<std::string> replies;
    const auto reply = [&](std::string line) { replies.push_back(std::move(line)); };
    ChatCommandTable table;
    bool hidden = false;
    table.add({"!giveitem", "<name> [quality]", "grants an item", [&](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const auto quality = in.number(in.size() - 1);
                   in.reply(in.join(0, quality ? in.size() - 1 : in.size()) +
                            (quality ? " q" + std::to_string(*quality) : ""));
               }})
         .add({"!hide", "[on|off]", "hides the character", [&](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   hidden = in.toggle().value_or(!hidden);
                   in.reply(hidden ? "hidden" : "visible");
               }});

    assert(table.run("!giveitem Rosethorn Boots 100", reply));
    assert(replies.back() == "Rosethorn Boots q100");
    assert(table.run("!giveitem Rosethorn Boots", reply));
    assert(replies.back() == "Rosethorn Boots");
    assert(table.run("!hide", reply) && hidden && replies.back() == "hidden");
    assert(table.run("!hide", reply) && !hidden && replies.back() == "visible");
    assert(table.run("!hide on", reply) && hidden);
    // An unknown command and an empty line are not dispatched.
    assert(!table.run("!nosuchcommand x", reply));
    assert(!table.run("", reply));
    assert(replies.size() == 5);
    assert(table.command_list() == "!giveitem <name> [quality], !hide [on|off]");
    // A command can list its siblings: that is how !help works.
    table.add({"!help", "", "lists the commands", [](const ChatCommandInvocation& in, const ChatCommandTable& all) {
                   in.reply("Commands: " + all.command_list());
               }});
    assert(table.run("!help", reply));
    assert(replies.back() == "Commands: !giveitem <name> [quality], !hide [on|off], !help");

    // The GM row's help and two numeric arguments. GameServer's registration
    // and its game-master gate are pinned in test_class_pass_pins.cpp.
    ChatCommandTable enchant_commands;
    std::vector<std::pair<uint32_t, uint32_t>> enchant_requests;
    enchant_commands.add({"!setenchant", "<backpack slot> <0-20>",
                          "sets a backpack item's enchantment level",
                          [&](const ChatCommandInvocation& in, const ChatCommandTable&) {
                              const auto slot = in.number(0);
                              const auto level = in.number(1);
                              if (in.size() != 2 || !slot || !level || *level > 20)
                                  return in.reply("Usage: !setenchant <backpack slot> <0-20>");
                              enchant_requests.emplace_back(*slot, *level);
                          }});
    assert(enchant_commands.command_list() == "!setenchant <backpack slot> <0-20>");
    assert(enchant_commands.run("!setenchant 3 12", reply));
    assert((enchant_requests == std::vector<std::pair<uint32_t, uint32_t>>{{3, 12}}));
    assert(enchant_commands.run("!setenchant 3 0", reply));
    assert((enchant_requests == std::vector<std::pair<uint32_t, uint32_t>>{{3, 12}, {3, 0}}));
    assert(enchant_commands.run("!setenchant 3", reply));
    assert(replies.back() == "Usage: !setenchant <backpack slot> <0-20>");
    assert(enchant_commands.run("!setenchant 3 21", reply));
    assert(replies.back() == "Usage: !setenchant <backpack slot> <0-20>");
    assert(enchant_commands.run("!setenchant 3 12 extra", reply));
    assert(replies.back() == "Usage: !setenchant <backpack slot> <0-20>");
    assert(enchant_requests.size() == 2);

    // The GM row that fires one enchanting attempt: the item's slot, the scroll's and, optionally, the charm's. The
    // model keeps what the argument check decides, the slots the attempt would be handed; the backpack lookup behind
    // it and the attempt itself are GameServer's and EnchantingService's (test_enchanting_service.cpp). GameServer's
    // registration is pinned in test_class_pass_pins.cpp.
    ChatCommandTable attempt_commands;
    std::vector<std::vector<uint32_t>> attempt_slots;
    attempt_commands.add({"!enchant", "<item slot> <scroll slot> [charm slot]",
                          "enchants a backpack item with a scroll, as the enchanting window's button does",
                          [&](const ChatCommandInvocation& in, const ChatCommandTable&) {
                              const auto item_slot = in.number(0);
                              const auto scroll_slot = in.number(1);
                              const auto charm_slot = in.number(2);
                              const bool with_charm = in.size() == 3;
                              if (in.size() < 2 || in.size() > 3 || !item_slot || !scroll_slot ||
                                  (with_charm && !charm_slot))
                                  return in.reply("Usage: !enchant <item slot> <scroll slot> [charm slot]");
                              std::vector<uint32_t> slots{*item_slot, *scroll_slot};
                              if (with_charm) slots.push_back(*charm_slot);
                              attempt_slots.push_back(slots);
                          }});
    assert(attempt_commands.command_list() == "!enchant <item slot> <scroll slot> [charm slot]");
    assert(attempt_commands.run("!enchant 3 5", reply));
    assert((attempt_slots == std::vector<std::vector<uint32_t>>{{3, 5}}));
    assert(attempt_commands.run("!enchant 3 5 7", reply));
    assert((attempt_slots == std::vector<std::vector<uint32_t>>{{3, 5}, {3, 5, 7}}));
    // Nothing, one slot, four slots, or a word that is no number in the item, scroll or charm place: the usage line
    // alone, and nothing recorded.
    const auto usage_only = [&](const char* typed) {
        replies.clear();
        return attempt_commands.run(typed, reply) &&
               replies == std::vector<std::string>{"Usage: !enchant <item slot> <scroll slot> [charm slot]"};
    };
    assert(usage_only("!enchant"));
    assert(usage_only("!enchant 3"));
    assert(usage_only("!enchant 3 5 7 9"));
    assert(usage_only("!enchant x 5"));
    assert(usage_only("!enchant 3 x"));
    assert(usage_only("!enchant 3 5 x"));
    assert((attempt_slots == std::vector<std::vector<uint32_t>>{{3, 5}, {3, 5, 7}}));

    // "#n" picks from the numbered list a command offered last (!giveitem,
    // !grant), and says why when it cannot. The pick is not one of the
    // trailing numbers: "!grant #2 8" is entry 2 on slot 8.
    const ChatCommandInvocation grant{{"#2", "8"}, [](std::string) {}};
    assert(!grant.number(0) && grant.number(1) == 8u && grant.join(0, 1) == "#2");
    assert(ChatCommandTable::is_pick("#2") && ChatCommandTable::is_pick("#x"));
    assert(!ChatCommandTable::is_pick("#") && !ChatCommandTable::is_pick("Meteor") && !ChatCommandTable::is_pick(""));
    const std::vector<uint64_t> offered{0x10, 0x20, 0x30};
    uint64_t picked = 0;
    assert(ChatCommandTable::pick("#2", offered, "!grant", picked).empty() && picked == 0x20);
    assert(ChatCommandTable::pick("#3", offered, "!grant", picked).empty() && picked == 0x30);
    // A refusal leaves `picked` alone.
    assert(ChatCommandTable::pick("#4", offered, "!grant", picked) == "The last list had only 3 entries");
    assert(ChatCommandTable::pick("#1", {}, "!grant", picked) == "Nothing to pick from yet; search for a name first");
    assert(ChatCommandTable::pick("#0", offered, "!grant", picked) == "Pick a number from the last list, e.g. !grant #2");
    assert(ChatCommandTable::pick("#2b", offered, "!giveitem", picked) ==
           "Pick a number from the last list, e.g. !giveitem #2");
    assert(ChatCommandTable::pick("#-1", offered, "!grant", picked) == "Pick a number from the last list, e.g. !grant #2");
    assert(ChatCommandTable::pick("#99999999999", offered, "!grant", picked) ==
           "Pick a number from the last list, e.g. !grant #2");
    assert(picked == 0x30);

    // A warning goes to the caller's `warn`, in order with the replies: the
    // console sends it as a SYSBROADCAST line and the rest as status lines, so
    // the mayor-mount warning after a grant stands out. A caller that passes
    // no `warn` gets it as a reply.
    ChatCommandTable mounts;
    mounts.add({"!giveitem", "<name>", "grants an item", [](const ChatCommandInvocation& in, const ChatCommandTable&) {
        in.reply("Winter Gryphon -> backpack slot 3");
        in.warn("Winter Gryphon is a mayor mount");
    }});
    std::vector<std::pair<std::string, bool>> said; // the line, and whether it was a warning
    assert(mounts.run("!giveitem Winter Gryphon", [&](std::string line) { said.emplace_back(std::move(line), false); },
                      [&](std::string line) { said.emplace_back(std::move(line), true); }));
    assert((said == std::vector<std::pair<std::string, bool>>{{"Winter Gryphon -> backpack slot 3", false},
                                                              {"Winter Gryphon is a mayor mount", true}}));
    replies.clear();
    assert(mounts.run("!giveitem Winter Gryphon", reply));
    assert((replies == std::vector<std::string>{"Winter Gryphon -> backpack slot 3", "Winter Gryphon is a mayor mount"}));

    // split_command_line: ';' separates commands outside quotes, on top of
    // ChatCommandTable::split's own quote rule; each part is trimmed; empty
    // parts (";;", a trailing ';') vanish.
    assert((split_command_line("!god on; chase off") == std::vector<std::string>{"!god on", "!chase off"}));
    // A line typed without a leading '!' is left alone -- no '!' is invented.
    assert((split_command_line("god on; chase off") == std::vector<std::string>{"god on", "chase off"}));
    // A ';' inside a quoted run is not a separator.
    assert((split_command_line(R"(!say "hello; world"; !hide)") ==
            std::vector<std::string>{R"(!say "hello; world")", "!hide"}));
    assert((split_command_line("!god on;;  ;chase off;") == std::vector<std::string>{"!god on", "!chase off"}));
    assert((split_command_line("  !hide   on  ;  chase   off  ") ==
            std::vector<std::string>{"!hide   on", "!chase   off"}));
    // One command, no ';': exactly one part, identical to the trimmed input.
    assert((split_command_line("  !hide on ") == std::vector<std::string>{"!hide on"}));
    assert(split_command_line("").empty());
    assert(split_command_line("   ").empty());
    assert(split_command_line(";;;").empty());
    // is_command_line: the chat box keeps a typed leading space, and
    // " !mob Skeleton 1 10 passive at target" still is a command (round 3 of
    // the Spawn any mob sign-off came in as chat).
    assert(is_command_line("!mob Skeleton 1 10 passive at target"));
    assert(is_command_line(" !mob Skeleton 1 10 passive at target"));
    assert(is_command_line("\t  !where"));
    assert(!is_command_line("hello !where"));
    assert(!is_command_line(""));
    assert(!is_command_line("   "));

    // run_command_line: a fresh table per part, so a part that changes state
    // (!god) is seen by the table the next part (!chase) runs against --
    // proven two ways: the table-building counter runs once per part, and
    // !chase's own reply depends on what !god just set outside any table.
    {
        int table_builds = 0;
        bool god = false;
        const auto make_table = [&] {
            ++table_builds;
            ChatCommandTable table;
            table.add({"!god", "[on|off]", "", [&](const ChatCommandInvocation& in, const ChatCommandTable&) {
                           god = in.toggle().value_or(!god);
                           in.reply(god ? "wow" : "mortal");
                       }});
            table.add({"!chase", "[on|off]", "", [&](const ChatCommandInvocation& in, const ChatCommandTable&) {
                           in.reply(god ? "chasing" : "no god, no chase");
                       }});
            return table;
        };
        std::vector<std::string> out;
        const auto collect = [&](std::string line) { out.push_back(std::move(line)); };
        run_command_line("!god on; chase off", make_table, collect, collect);
        assert(table_builds == 2);
        assert((out == std::vector<std::string>{"wow", "chasing"}));
    }

    // Unknown command: the same text the chat handler gives
    // (game_server_console.inl:82-89), built from the fresh table's own
    // command_list().
    {
        std::vector<std::string> out;
        const auto collect = [&](std::string line) { out.push_back(std::move(line)); };
        ChatCommandTable known;
        known.add({"!hide", "[on|off]", "hides the character",
                   [](const ChatCommandInvocation& in, const ChatCommandTable&) { in.reply("ok"); }});
        run_command_line("!nosuch x", [&] { return known; }, collect, collect);
        assert((out == std::vector<std::string>{"Unknown command !nosuch (!help lists the commands you may use)"}));

        // A part that is nothing but quote marks splits into no words at all
        // (an inbox line without '!' gets none added): answered, not a crash.
        out.clear();
        run_command_line("\"\"", [&] { return known; }, collect, collect);
        assert((out == std::vector<std::string>{"Unknown command \"\" (!help lists the commands you may use)"}));
    }

    // A throwing command gives "Failed: <what>" through `reply` -- exactly
    // where the chat handler puts it (game_server_console.inl:86-88 calls
    // `reply`, not `warn`, for a command's own exception; `warn` is reserved
    // for what a command itself flags as a warning).
    {
        std::vector<std::pair<std::string, bool>> said;
        ChatCommandTable throws;
        throws.add({"!boom", "", "", [](const ChatCommandInvocation&, const ChatCommandTable&) {
                        throw std::runtime_error("kaboom");
                    }});
        run_command_line(
            "!boom", [&] { return throws; }, [&](std::string line) { said.emplace_back(std::move(line), false); },
            [&](std::string line) { said.emplace_back(std::move(line), true); });
        assert((said == std::vector<std::pair<std::string, bool>>{{"Failed: kaboom", false}}));
    }

    // mark_reply: label, no label, zero padding.
    assert(mark_reply("home", 1, 2, 3) == "Mark: home (01:02:03)");
    assert(mark_reply("", 12, 5, 9) == "Mark: (no label) (12:05:09)");
    assert(mark_reply("Spot A", 0, 0, 0) == "Mark: Spot A (00:00:00)");

    std::cout << "test_chat_commands: ok\n";
    return 0;
}
