// Included in GameServer::gm_commands: same GM authorization as other commands -- run_gm_line refuses a character that is no
// game master before any table is built, and every verb of `!freehold` stays behind it. The freehold estates and who owns them
// (docs/freeholds.md); FreeholdService (features/freeholds/net/freehold_service.h) runs it and answers through the invocation.
table.add({"!freehold", "list [text] | here | mine | buy [estate] | grant <player> <estate> | remove <estate> | tp <estate> | grow <seconds> | upkeep [status [text] | tick | set <estate> <hours> [grace_hours]]",
    "shows the freehold estates and who owns them, buys one at the design data's price, gives one to a player or takes it back, teleports to one, ages the plants on your own, or inspects and runs weekly freehold upkeep",
    [this, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) { freeholds_.command(client_key, in); }});
