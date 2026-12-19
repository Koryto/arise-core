#include "features/gm_tools/data/command_catalog.h"

#include <algorithm>
#include <cctype>

namespace aoc::gm_tools {
namespace {

using K = CommandArgKind;
using Words = std::vector<std::string>;
using Powers = std::vector<std::string>;

std::string lower(std::string value) {
    for (auto& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return value;
}
// The word at `i`, lower-cased; empty past the end.
std::string word(const Words& words, size_t i) { return i < words.size() ? lower(words[i]) : std::string(); }
bool any_of(const std::string& value, std::initializer_list<const char*> options) {
    return std::any_of(options.begin(), options.end(), [&](const char* o) { return value == o; });
}

CommandArg text(std::string name, bool required = false, std::string help = {}) {
    return {std::move(name), K::Text, required, {}, std::move(help)};
}
CommandArg integer(std::string name, bool required = false, std::string help = {}) {
    return {std::move(name), K::Integer, required, {}, std::move(help)};
}
CommandArg decimal(std::string name, bool required = false, std::string help = {}) {
    return {std::move(name), K::Decimal, required, {}, std::move(help)};
}
CommandArg toggle(std::string help = {}) { return {"on|off", K::Toggle, false, {"on", "off"}, std::move(help)}; }
CommandArg choice(std::string name, std::vector<std::string> choices, bool required = false, std::string help = {}) {
    return {std::move(name), K::Choice, required, std::move(choices), std::move(help)};
}
CommandArg player(std::string name = "player", bool required = true, std::string help = {}) {
    return {std::move(name), K::Player, required, {}, std::move(help)};
}
CommandArg item(std::string name = "item", bool required = true) {
    return {std::move(name), K::Item, required, {}, "a name, #n from the last list, or 0xid"};
}
CommandArg node(std::string name = "node", bool required = false) {
    return {std::move(name), K::Node, required, {}, "a settlement's name; none: the one you stand in"};
}
CommandArg point(bool required = false) { return {"x y z", K::Point, required, {}, "centimetres"}; }
CommandArg rest(std::string name = "arguments", std::string help = {}) {
    return {std::move(name), K::Rest, false, {}, std::move(help)};
}

// A read with no further words (or only these), else the change power.
using Rule = std::function<Powers(const Words&)>;
Rule read_unless_more(size_t read_words, std::string change) {
    return [read_words, change = std::move(change)](const Words& w) -> Powers {
        return w.size() <= read_words ? Powers{"investigate.records"} : Powers{change};
    };
}
// The first argument chooses: these verbs (or none) read, everything else is `change`.
Rule read_verbs(std::initializer_list<const char*> reads, std::string change, bool none_reads = true) {
    std::vector<std::string> list(reads.begin(), reads.end());
    return [list, change = std::move(change), none_reads](const Words& w) -> Powers {
        const auto verb = word(w, 1);
        if (verb.empty() && none_reads) return {"investigate.records"};
        if (std::find(list.begin(), list.end(), verb) != list.end()) return {"investigate.records"};
        return {change};
    };
}

std::vector<CommandInfo> build() {
    std::vector<CommandInfo> c;
    const auto add = [&](std::string name, std::string category, std::string capability, std::vector<CommandArg> args = {},
                         Rule rule = {}, bool dev = false) {
        c.push_back({std::move(name), std::move(category), std::move(capability), dev, std::move(args), std::move(rule)});
    };
    const auto add_dev = [&](std::string name, std::string category, std::string capability, std::vector<CommandArg> args = {},
                             Rule rule = {}) { add(std::move(name), std::move(category), std::move(capability), std::move(args), std::move(rule), true); };

    // --- Items and money ---
    add("!giveitem", "Items", "items.give", {item(), integer("quality"), text("count", false, "xN, e.g. x5")});
    add("!givecustom", "Items", "items.give", {text("label", false, "none: lists the custom items")});
    add("!equip", "Items", "items.give", {item(), choice("slot", {"primary", "secondary", "ranged", "offhand"})});
    add("!gold", "Items", "items.give", {text("gold", false, "a minus takes it; `copper <n>` sets exact copper")},
        [](const Words& w) -> Powers {
            if (w.size() == 1) return {"investigate.records"};
            if (w.size() > 2 && word(w, 1) == "copper") return {"items.give", "items.remove"};
            return {w[1].starts_with('-') ? "items.remove" : "items.give"};
        });
    add("!givegold", "Items", "items.give", {player(), decimal("gold", true, "a minus takes it")},
        [](const Words& w) -> Powers { return {w.size() > 2 && w[2].starts_with('-') ? "items.remove" : "items.give"}; });
    add("!money", "Items", "items.give", {integer("copper", false, "none: shows it; 10000 is 1 gold")},
        [](const Words& w) -> Powers {
            if (w.size() == 1) return {"investigate.records"};
            return {"items.give", "items.remove"};  // an exact balance can add or remove
        });
    add("!clearinv", "Items", "items.remove", {choice("only", {"mounts"})});
    add("!mounts", "Items", "", {text("filter", false, "ground, flying, aquatic or a name")});
    add("!givemount", "Items", "items.give", {text("mount", true, "#n, a name, 0xid, flying, ground, aquatic, all or set")});
    add("!summonmount", "Items", "items.give", {text("mount", true, "#n, a name or 0xid")});
    add("!rowboat", "Items", "items.give");
    add("!givecert", "Items", "items.give", {text("outpost", true), text("rarity", false, "1-6 or a name")});
    add("!givematerials", "Items", "items.give", {text("outpost", true)});
    add("!giverecipe", "Items", "items.give", {text("recipe", true, "a recipe name or 0xid"), integer("units")});
    add("!givecrate", "Items", "items.give", {text("crate", true, "an outpost, or a construction crate kind"), text("rarity")});
    add("!takecrate", "Items", "items.remove");
    add("!dropcrate", "Items", "items.remove", {choice("list", {"list"})}, read_verbs({"list"}, "items.remove", false));
    add_dev("!deconstruct", "Items", "items.remove", {integer("kit slot", true), integer("gear slot", true)});
    add("!enchant", "Items", "player.edit", {integer("item slot", true), integer("scroll slot", true), integer("charm slot")});
    add("!setenchant", "Items", "player.edit", {integer("backpack slot", true), integer("level", true, "0-20")});
    add("!durability", "Items", "player.edit", {text("slot", true, "a worn slot or all"), integer("value", false, "none: its max")});
    add("!repair", "Items", "player.edit");

    // --- Your character ---
    add("!setlevel", "Character", "player.level", {integer("level", true, "1-50")});
    add("!weaponlevel", "Character", "player.level", {integer("level", true, "1-25")});
    add("!profxp", "Character", "player.level", {text("profession", true, "a profession or all"), integer("xp")},
        read_unless_more(2, "player.level"));
    add("!setgm", "Character", "access.manage", {text("character", true, "a name or all"), toggle()});
    add("!restrictname", "Character", "names.manage",
        {choice("verb", {"list", "check", "add", "remove"}), text("exact|contains or name or id"), rest("name and reason")});
    add("!setspeed", "Character", "player.edit", {decimal("multiplier", true, "0.1-10, 1 = normal")});
    add("!gm", "Character", "player.edit", {toggle("the GM tag and command buttons")});
    add("!dev", "Character", "commands.dev", {toggle("the DEV nameplate tag and command buttons")});
    add("!hide", "Character", "movement.hidden", {toggle("invisible")});
    add("!noclip", "Character", "movement.fly", {toggle("no-clip flight")});
    add("!flyspeed", "Character", "movement.fly", {decimal("multiplier", false, "1-30, 10 = default; none: shows it")});
    add("!god", "Character", "player.god", {toggle("no damage taken")});
    add("!chase", "Character", "player.god", {toggle("creatures chase you")});
    add("!unnoticed", "Character", "player.god", {toggle("creatures do not notice you")});
    add("!hurt", "Character", "player.vitals", {integer("points", true)});
    add("!revive", "Character", "player.vitals");
    add("!skill", "Character", "player.edit",
        {choice("verb", {"list", "buy", "refund", "set", "clear"}, true), text("skill"), integer("rank")},
        read_verbs({"list"}, "player.edit"));
    add("!grant", "Character", "player.edit", {text("ability", true, "a name, part of one or #n"), integer("slot"), integer("bank")});
    add("!fillbar", "Character", "player.edit", {integer("page")});
    add("!abilitysync", "Character", "player.edit", {toggle()});
    add("!buffui", "Character", "player.edit", {toggle(), integer("seconds")});
    add("!mountdrive", "Character", "player.edit", {toggle()});
    add("!nameplate", "Character", "player.edit", {toggle(), choice("whose", {"mount", "npc"})});
    add("!pvp", "Character", "player.edit", {choice("flag", {"combatant", "noncombatant", "corrupted"}, true), player("player", false)});
    add("!corruption", "Character", "player.edit", {integer("amount", true, "0 clears it"), player("player", false)});
    add("!xpdebt", "Character", "player.edit",
        {text("amount", false, "0 or clear removes debt; none shows it"), player("player", false)},
        read_unless_more(1, "player.edit"));

    // --- Movement ---
    add("!goto", "Movement", "movement.teleport", {text("shrine or x y z [yaw]", true, "an Emberspring by part of its name, or a point in cm")});
    add("!tp", "Movement", "movement.teleport", {text("x y z or archetype", true, "a point in cm, or beside the nearest live archetype")});
    add("!send", "Movement", "movement.teleport", {player(), text("where", true, "a shrine, x y z [yaw], or here")});
    add("!attune", "Movement", "movement.teleport", {text("shrine", false, "a shrine, all or none; none given: lists them")},
        read_unless_more(1, "movement.teleport"));
    add("!goboard", "Movement", "movement.teleport", {text("place"), choice("kind", {"board", "artisan", "box", "artisanbox"})});
    add("!gostation", "Movement", "movement.teleport", {text("place"), text("profession", true, "a profession or class")});
    add("!harbours", "Movement", "investigate.records");
    add("!harbour", "Movement", "investigate.records",
        {text("harbour or verb", false, "a harbour, or nodecurrency, glint, cert, materials, crate ..."), rest()},
        [](const Words& w) -> Powers {
            const auto verb = word(w, 1);
            if (any_of(verb, {"nodecurrency", "glint", "cert", "materials", "crate", "crates"})) return {"items.give"};
            return {"investigate.records"};
        });
    add("!harbor", "Movement", "investigate.records", {text("harbour")});

    // --- Creatures ---
    add("!spawn", "Creatures", "world.spawn", {text("archetype", false, "an archetype or dummy"), integer("count"), integer("level"), rest()});
    add("!mob", "Creatures", "world.spawn", {text("type", true), integer("count"), integer("level"), rest()});
    add("!mobs", "Creatures", "", {text("words", true, "archetype, display name or class path")});
    add("!spawnmonster", "Creatures", "world.spawn",
        {text("name or verb", true, "a monster, or list, info, reload"), integer("count"), integer("level")},
        read_verbs({"list", "info"}, "world.spawn", false));
    add("!event", "Creatures", "world.spawn", {text("region", false, "a region, or list")}, read_verbs({"list"}, "world.spawn", false));
    add("!boss", "Creatures", "world.spawn", {text("name")});
    add("!despawn", "Creatures", "world.spawn", {choice("all", {"all"})});
    add_dev("!clear", "Creatures", "world.spawn", {decimal("radius", false, "metres")});
    add("!population", "Creatures", "investigate.records", {choice("live", {"live"}), toggle()},
        [](const Words& w) -> Powers { return {word(w, 1) == "live" ? "investigate.logs" : "investigate.records"}; });
    add("!calm", "Creatures", "world.spawn");
    add("!threat", "Creatures", "investigate.records", {choice("whose", {"all", "me"})});
    add("!aggro", "Creatures", "investigate.records");
    add_dev("!ai", "Creatures", "world.edit", {choice("what", {"index", "thin"}), toggle()},
            [](const Words& w) -> Powers { return {w.size() <= 1 ? "investigate.records" : "world.edit"}; });
    add("!kraken", "Creatures", "world.spawn", {text("scale or clear", false, "0.05-10, or clear")});
    add("!npcs", "Creatures", "investigate.records", {text("name")});

    // --- Resources and world objects ---
    add_dev("!res", "Resources", "world.spawn", {choice("verb", {"kinds", "spawn", "near", "info", "respawn", "despawn", "harvested", "set", "area", "reset", "times", "help"}, true), rest()},
            [](const Words& w) -> Powers {
                const auto verb = word(w, 1);
                if (any_of(verb, {"info", "near", "times"})) return {"investigate.records"};
                if (any_of(verb, {"kinds", "help"})) return {};
                return {"world.spawn"};
            });
    add("!gatherable", "Resources", "world.spawn", {text("kind", true, "a name, 0xdef, or list [text]"), integer("rarity", false, "0-6")},
        read_verbs({"list"}, "world.spawn", false));
    add("!rares", "Resources", "investigate.records", {text("filter or verb", false, "text, tp <n> or reroll"), integer("n")},
        [](const Words& w) -> Powers {
            const auto verb = word(w, 1);
            if (verb == "tp") return {"movement.teleport"};
            if (verb == "reroll") return {"world.spawn"};
            return {"investigate.records"};
        });
    add("!placegiver", "Resources", "world.spawn", {text("label")});
    add("!givers", "Resources", "investigate.records");
    add("!removegiver", "Resources", "world.spawn", {text("id", true, "an id from !givers, or nearest")});
    add("!pickups", "Resources", "investigate.records", {text("kind")});
    add("!qobjects", "Resources", "investigate.records", {text("words")});
    add("!elevators", "Resources", "investigate.records", {choice("verb", {"on", "off", "reopen", "key"})},
        [](const Words& w) -> Powers {
            return {any_of(word(w, 1), {"on", "off", "reopen"}) ? "world.edit" : "investigate.records"};
        });
    add("!caravan", "Resources", "world.spawn",
        {choice("verb", {"clear", "tp", "crates", "unstuck-reset", "reopen", "status"}), point()},
        [](const Words& w) -> Powers {
            const auto verb = word(w, 1);
            if (verb == "status" || verb == "crates") return {"investigate.records"};
            if (verb == "tp") return {"movement.teleport"};
            return {"world.spawn"};
        });
    add("!ship", "Resources", "items.give", {choice("verb", {"give", "list", "reset"}, true), choice("kind", {"corsair", "caravel"}), choice("bare", {"bare"})},
        [](const Words& w) -> Powers {
            const auto verb = word(w, 1);
            if (verb == "list") return {"investigate.records"};
            if (verb == "reset") return {"world.edit"};
            return {"items.give"};
        });

    // --- World ---
    add("!time", "World", "world.edit", {text("when", false, "dawn ... midnight, <h>[:mm], freeze, unfreeze, speed <n>"), rest()},
        read_unless_more(1, "world.edit"));
    add("!worldevent", "World", "investigate.records",
        {choice("verb", {"list", "info", "status", "start", "stop", "skip", "stage", "ff", "despawn", "goto", "schedule", "pause", "unpause"}, true), rest()},
        [](const Words& w) -> Powers {
            const auto verb = word(w, 1);
            if (verb.empty() || any_of(verb, {"list", "info", "status"})) return {"investigate.records"};
            if (any_of(verb, {"start", "stop", "skip", "stage", "ff", "despawn"})) return {"world.spawn"};
            if (verb == "goto") return {"movement.teleport"};
            if (verb == "schedule") {
                return {any_of(word(w, 2), {"retail", "manual", "off", "on"}) ? "world.edit" : "investigate.records"};
            }
            if (verb == "pause" || verb == "unpause") return {"world.edit"};
            return {"commands.raw"};  // a verb this list does not know needs every power
        });
    add("!worldvar", "World", "investigate.records", {choice("verb", {"list", "get", "set"}, true), text("name"), text("value")},
        [](const Words& w) -> Powers {
            const auto verb = word(w, 1);
            if (verb == "set") return {"world.edit"};
            if (verb.empty() || verb == "list" || verb == "get") return {"investigate.records"};
            return {"commands.raw"};
        });

    // --- Settlements ---
    add("!nodelevel", "Nodes", "investigate.records",
        {node("node", true), text("level", false, "0-6 or a name; none: shows it"),
         text("force", false, "the word force: a fall to level 0 although marketplace listings stand there")},
        read_unless_more(2, "world.edit"));
    add("!nodeinfo", "Nodes", "investigate.records", {node()});
    add_dev("!nodexp", "Nodes", "investigate.records", {node("node", true), integer("amount")}, read_unless_more(2, "world.edit"));
    add("!mayor", "Nodes", "investigate.records", {text("node or off")}, read_unless_more(1, "world.edit"));
    add("!plot", "Nodes", "investigate.records", {text("plot", true), rest()}, read_unless_more(2, "world.edit"));
    add("!nodeplot", "Nodes", "world.edit", {node(), text("plot", true, "a plot or #n"), rest()});
    add("!nodebuild", "Nodes", "world.edit", {node(), choice("state", {"operational", "construction", "empty", "stations"})});
    add("!nodeinv", "Nodes", "investigate.records", {text("verb", false, "show, copper <n>, <commodity> <n> or fund"), rest()},
        read_verbs({"show"}, "world.edit"));
    add("!nodegold", "Nodes", "world.edit", {node("node", true), decimal("gold", true, "a minus takes it")});
    add("!setmayor", "Nodes", "world.edit", {player(), text("node or off", true)});
    add("!noderep", "Nodes", "investigate.records", {node(), integer("amount")},
        [](const Words& w) -> Powers {
            // The last word a number: a set (the node is named in the words before it, or is where you stand).
            if (w.size() > 1 && !w.back().empty() &&
                std::all_of(w.back().begin(), w.back().end(), [](unsigned char ch) { return std::isdigit(ch) || ch == '-'; }))
                return {"world.edit"};
            return {"investigate.records"};
        });
    add("!election", "Nodes", "investigate.records",
        {node("node", true), choice("phase", {"awaiting", "registration", "voting", "results", "post"}), integer("seconds")},
        read_unless_more(2, "world.edit"));
    add_dev("!candidate", "Nodes", "world.edit", {player(), node("node", true), choice("off", {"off"})});
    add_dev("!ballot", "Nodes", "world.edit", {player(), text("candidates", true, "one to three, separated by ;")});
    add("!mayorcom", "Nodes", "investigate.records", {node(), text("verb", false, "all, go, done, wartoken or a commission")},
        [](const Words& w) -> Powers {
            for (size_t i = 1; i < w.size(); ++i)
                if (any_of(word(w, i), {"all", "go", "done", "wartoken"})) return {"world.edit"};
            return {w.size() > 2 ? "world.edit" : "investigate.records"};
        });
    add("!relic", "Nodes", "investigate.records",
        {choice("verb", {"list", "where", "rush", "deposit", "give", "spawn", "activate", "deactivate", "slots", "clear"}), rest()},
        [](const Words& w) -> Powers {
            const auto verb = word(w, 1);
            if (verb.empty() || any_of(verb, {"list", "where", "slots"})) return {"investigate.records"};
            if (verb == "give" || verb == "spawn") return {"items.give"};
            return {"world.edit"};
        });
    add("!freehold", "Nodes", "investigate.records",
        {choice("verb", {"list", "here", "mine", "buy", "grant", "remove", "tp", "grow", "upkeep"}, true), rest()},
        [](const Words& w) -> Powers {
            const auto verb = word(w, 1);
            if (verb.empty() || any_of(verb, {"list", "here", "mine"})) return {"investigate.records"};
            if (verb == "upkeep") {
                const auto sub = word(w, 2);
                return {sub.empty() || sub == "status" ? "investigate.records" : "world.edit"};
            }
            if (verb == "tp") return {"movement.teleport"};
            return {"world.edit"};
        });
    add("!nodegen", "Nodes", "investigate.records", {text("node or all"), choice("pay", {"pay"})},
        [](const Words& w) -> Powers { return {w.size() > 1 && lower(w.back()) == "pay" ? "world.edit" : "investigate.records"}; });
    add("!nodesiege", "Nodes", "world.edit", {node("node", true)});
    add("!nodevassals", "Nodes", "investigate.records", {node()});
    add("!nodewar", "Nodes", "investigate.records",
        {choice("verb", {"list", "declare", "advance", "end", "surrender", "score"}), rest()},
        [](const Words& w) -> Powers {
            const auto verb = word(w, 1);
            return {verb.empty() || verb == "list" ? "investigate.records" : "world.edit"};
        });

    // --- Economy ---
    add("!trade", "Economy", "investigate.records", {choice("turnins", {"turnins"}), integer("count")},
        [](const Words& w) -> Powers { return {word(w, 1) == "turnins" ? "world.edit" : "investigate.records"}; });
    add("!tradeic", "Economy", "investigate.records",
        {choice("variant", {"retail", "carcass", "retail_unlisted", "single", "m1_icons", "m1"})}, read_unless_more(1, "world.edit"));
    add("!saddlebags", "Economy", "investigate.records");
    // Their test verbs (a market listing or purchase by hand, a mail sent or expired by hand) are development commands.
    add("!market", "Economy", "investigate.records", {text("node or verb", false, "a node, or expire, open, list, buy"), rest()},
        [](const Words& w) -> Powers {
            if (any_of(word(w, 1), {"expire", "open", "list", "buy"})) return {"world.edit", "commands.dev"};
            return {"investigate.records"};
        });
    add("!mail", "Economy", "investigate.records", {text("name or verb", false, "a name, or send, expire"), rest()},
        [](const Words& w) -> Powers {
            const auto verb = word(w, 1);
            if (verb == "send") return {"items.give", "commands.dev"};
            if (verb == "expire") return {"world.edit", "commands.dev"};
            return {"investigate.records"};
        });
    add("!commission", "Economy", "investigate.records",
        {choice("verb", {"list", "accept", "progress", "complete", "claim", "give", "abandon"}), rest()},
        read_verbs({"list"}, "player.edit"));
    add("!fishing", "Economy", "investigate.records",
        {choice("verb", {"spots", "kit"}), choice("tier", {"novice", "apprentice", "journeyman", "master", "grandmaster"})},
        [](const Words& w) -> Powers { return {word(w, 1) == "kit" ? "items.give" : "investigate.records"}; });
    add("!sf", "Economy", "player.edit", {text("verb", true, "status, ground here, chum, hook, problem, strain ..."), rest()},
        read_verbs({"status"}, "player.edit", false));

    // --- Crafting ---
    add("!recipes", "Crafting", "investigate.records", {text("station"), text("words")});
    add("!stations", "Crafting", "investigate.records", {text("place or reopen")},
        [](const Words& w) -> Powers { return {word(w, 1) == "reopen" ? "world.edit" : "investigate.records"}; });
    add("!jobs", "Crafting", "investigate.records");
    add("!finishjobs", "Crafting", "player.edit");
    add("!clearjobs", "Crafting", "player.edit");
    add_dev("!process", "Crafting", "player.edit", {text("recipe", true, "a recipe name or 0xid"), integer("units")});

    // --- Quests ---
    add("!quest", "Quests", "investigate.records",
        {choice("verb", {"list", "grant", "step", "done", "abandon", "reset", "where"}), rest()},
        read_verbs({"list", "where"}, "player.edit"));

    // --- Server ---
    add("!announce", "Server", "moderate.announce", {rest("text", "the notice")});
    add("!chatban", "Server", "moderate.kick",
        {player(), text("duration", false, "e.g. 30m, 2h, 7d, perm; omitted: shows status"), rest("reason", "one-line reason")},
        read_unless_more(2, "moderate.kick"));
    add("!unchatban", "Server", "moderate.kick", {player(), rest("reason", "one-line reason")});
    add("!chatbans", "Server", "investigate.records");
    add("!restart", "Server", "server.control", {text("minutes or cancel", true, "1-60, or cancel")});
    add("!mark", "Server", "investigate.logs", {text("label")});
    add("!help", "Server", "", {text("command", false, "one command's details")});

    // --- Investigate ---
    add("!where", "Investigate", "investigate.records", {decimal("radius", false, "metres")});
    add("!road", "Investigate", "investigate.records");
    add("!state", "Investigate", "investigate.records");
    add("!events", "Investigate", "investigate.logs", {text("actor", true, "me, or an actor"), integer("seconds")});
    add_dev("!worldfeed", "Investigate", "investigate.logs", {choice("verb", {"on", "off"}, true), integer("hz")});

    // --- Testing ---
    add("!cast", "Testing", "testing.run", {text("ability", true), text("target", false, "self, selected, nearest or a creature"), text("count", false, "xN")});
    add_dev("!reset", "Testing", "testing.run");
    add_dev("!arena", "Testing", "testing.run", {choice("set", {"set"}), point(), decimal("yaw")});
    add("!face", "Testing", "testing.run", {text("target", true, "nearest, 0xactor, a name, or turn on|off")});
    add("!nudge", "Testing", "testing.run", {integer("dx_cm"), rest()});
    add("!walk", "Testing", "testing.run", {decimal("seconds"), decimal("cm_per_s"), rest()});
    add("!hit", "Testing", "testing.run", {text("hit record", true)});
    add("!npchealth", "Testing", "testing.run", {integer("percent", true, "1-100: a share of its maximum health")});
    add("!slay", "Testing", "testing.run");
    add("!hitme", "Testing", "testing.run", {text("hit record", true)});
    add_dev("!bot", "Testing", "world.spawn",
            {choice("verb", {"spawn", "list", "remove", "removeall", "move", "login", "logout"}, true), rest()},
            [](const Words& w) -> Powers {
                const auto verb = word(w, 1);
                if (verb == "login") return {"testing.run"};
                if (verb == "list") return {"investigate.records"};
                return {"world.spawn"};
            });
    add_dev("!party", "Testing", "testing.run", {choice("verb", {"add", "remove", "list", "frame", "probe-invite"}, true), rest()});
    add_dev("!playertrade", "Testing", "testing.run", {rest("verb", "request, accept, offer, money, lock, confirm, cancel, info; bot first for the test bot")});
    add_dev("!campprop", "Testing", "world.spawn", {choice("kind", {"tower", "tent"}, true)});
    add("!guildrespec", "Character", "world.edit", {rest("guild", "the guild's name")});
    add_dev("!guild", "Testing", "world.edit", {choice("verb", {"create", "info", "disband", "xp"}, true), rest()},
            read_verbs({"info"}, "world.edit", false));
    return c;
}

}  // namespace

const std::vector<CommandInfo>& command_catalog() {
    static const std::vector<CommandInfo> all = build();
    return all;
}

const CommandInfo* find_command(std::string_view name) {
    const auto lowered = lower(std::string(name));
    for (const auto& command : command_catalog())
        if (command.name == lowered) return &command;
    return nullptr;
}

const char* to_string(CommandArgKind kind) {
    switch (kind) {
        case K::Text: return "text";
        case K::Integer: return "integer";
        case K::Decimal: return "decimal";
        case K::Toggle: return "toggle";
        case K::Choice: return "choice";
        case K::Player: return "player";
        case K::Item: return "item";
        case K::Node: return "node";
        case K::Point: return "point";
        case K::Rest: return "rest";
    }
    return "text";
}

}  // namespace aoc::gm_tools
