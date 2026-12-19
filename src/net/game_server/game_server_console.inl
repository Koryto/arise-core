// Included inside GameServer (net/game_server.h). The chat channel and
// everything reached through it: the server console this project debugs
// itself with.
//
// Chat is the only path the shipping client offers for typing something at
// the server, so it carries two things at once. Ordinary text is echoed back
// to the sender as a ClientReceiveChatMessages batch, and a line of a routed channel
// (SAY, SHOUT, GLOBAL, TRADE, LFG, CITIZEN, GUILD, TELL, ...) also goes to the players route_chat picks
// (features/players/net/chat_routing.h). Text starting with '!' is a command, and the
// table of them is what has made most of the findings in docs/ possible --
// standing an actor up, putting a visual on a character, throwing a
// projectile, granting an item, walking a mob.
//
// The GM tag lives here too: the client shows its tag and command buttons
// from OnRep_ShowGMTag, so the property has to *change* while the HUD is
// alive -- a character that spawns already tagged stays untagged until
// someone toggles it (docs/gm-mode.md). Raising it a second after
// MemberStatus goes out is what makes the buttons appear at all.
//
// A file split, not a class split. The commands reach deep into the server
// on purpose -- that is what a console is for -- and each one is the
// shortest path from a question to an answer in a running game.

// SendChatMessage(FChatData), decoded by ChatMessageCodec
// (docs/chat-commands.md). Ordinary text is answered to the sender as
// a ClientReceiveChatMessages batch so it shows in the chat window; a line of
// a routed channel (SAY, SHOUT, GLOBAL, TRADE, LFG, CITIZEN, GUILD, TELL, ...) also goes to the players
// route_chat picks (features/players/net/chat_routing.h, docs/remote-players.md,
// "Chat"). Text
// starting with '!' is a GM command, answered the same way with "Server"
// as the sender and never fanned out.
void handle_chat_message(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                         const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);

// The command half of a chat line, and of a console inbox request for the
// same character (`ConsoleService::run`, devtools/console/console_service.cpp): split on ';'
// (net/console/command_line.h), a fresh `gm_commands` table built for
// every part, because a part can change state the next one reads
// ("!god on; chase off" -- gm_commands's own `tag`/`hidden`/`no_clip`
// and `&state` captures go stale otherwise). One reply refusing it when
// the character has no snapshot (a chat line only: `ConsoleService::run`
// checks first) or is not a game master --
// what this chat handler answered inline before the console inbox needed
// to share it.
std::vector<aoc::net::ConsoleReply> run_gm_line(ClientState& cs, const std::string& client_key,
                                                 const std::string& line, bool trusted_console = false);

// Turns `run_gm_line`'s replies into the batch a chat line and a console
// inbox request both send the same way: STATUS for a plain reply,
// SYSBROADCAST for one it flagged a warning, so a warning does not read
// as just another reply (docs/open-defects.md, "The warning does not
// stand out") -- the same split the hand-built batch this replaces used.
// A no-op, answering true, when there is nothing to send.
bool deliver_gm_replies(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                        const std::vector<aoc::net::ConsoleReply>& replies);

// What a grant into the bags says of a crate it refuses (grant_item_stacks, `!mail send`): a crate goes onto
// the back, never into a bag, and `!givecrate` is the game master's way to put one there.
static std::string crate_grant_refusal(const std::string& name);
// Raises the story-quest recount for an item a GM grant just stored (a pickup raises it itself).
void notify_gm_item_grant(ClientState& cs, uint64_t item);

// `!giveitem`'s grant, and the dev API's player.give_item: `quantity` of the
// item into the character's backpack, as many stacks as its MaxStackSize
// makes it (a TaxVoucher stacks 20), each through the inventory inbox's own
// grant; the containers go out again on the next heartbeat. The last stack's
// grant result (its "slot", and "container" "quest" for a quest item, which
// goes to the Quest Items tab). Throws for an id that names no record (`at`),
// which is the answer an unknown 0x... deserves, and whatever the grant throws.
// A crate (equip slot 53, items::carried_on_back) is refused before anything is
// stored: the grant would put it into the backpack, where the client refuses it
// as an invalid item type (the live log of 2026-10-26), and it would carry no
// CrateGuid or node. `!givecrate` puts one onto the back.
nlohmann::json grant_item_stacks(ClientState& cs, const std::string& character_id, uint64_t item, uint32_t quantity,
                          std::optional<uint32_t> quality);

// A console inbox request with no character behind it
// (devtools/console/console_command_inbox.h, `{"server": true, "line": ...}`):
// `!bot login|logout|list|swarm` only, straight to `TestPlayer::command` --
// there is no connection for `gm_commands` to reach, so this does not
// run through it, `run_command_line` or the ';' split at all. Replies
// are collected the same way `run_gm_line`'s are, a `ReplyRoute::Open`
// for `client_key` "" so `TestPlayerRelay::reply` needs no case of its
// own for a server request.
std::vector<aoc::net::ConsoleReply> run_server_line(const std::string& line);

// `!playertrade` (docs/player-trade.md:3517-3599): the verbs a trade window sends, as the player who typed the line or, after `bot`, as the logged-in test bot
// (net/test_player.h). The words -- the grammar, the refusals, the offer a verb builds, the state told -- are features/player_trade/dev/player_trade_command.h's;
// this is the part that knows connections, inventories and purses. Every verb reaches the trade through the TradeService method the RPC dispatch calls for it
// (request, answer, offer, transaction), with the key of the player it acts as, so the service decides and sends as it does for a client. A send to the bot is
// dropped at the socket, so each verb ends with a line of what the service holds now. Runs under client_mu_, as every chat command does.
void run_player_trade_command(const ChatCommandInvocation& in, const std::string& issuer_key);

// The GM commands of one connection (docs/chat-commands.md). Each action
// runs through the same inbox or world-state setter the JSON edit files
// use, so a chat command and a file edit cannot diverge. The client's own
// GM mode (docs/gm-mode.md) drives the same three flags through its RPCs.
// `!help` is added by the caller, which needs the finished table to list.
ChatCommandTable gm_commands(ClientState& cs, const aoc::world::CharacterSnapshot& state,
                             const std::string& client_key);

// A GM's kill of a creature by its actor, with no player behind it: the dev API's `creature.kill` and the chat command `!slay` run
// this one function (features/gm_tools/net/gm_creature_kill.inl is its body). Nobody is credited. `killed`: the creature was alive
// and is dead now; `dead`: false only for a wagon that stands after the kill (CaravanService's answer).
struct GmKill {
    bool killed = false;
    bool dead = false;
};
GmKill gm_kill_creature(uint64_t actor);

// A GM command the client issued by itself: with MemberStatus = GM its GM
// panels and console commands fire the same Server* RPCs the retail server
// receives (docs/gm-mode.md). The three flags this server replicates are
// applied; anything else is logged and answered, so the player sees in the
// chat window which command is not modeled yet.
void handle_gm_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, uint32_t field,
                   const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);

// ServerGiveItemToPlayer(PlayerName, ItemName, StackCount, DefaultQuality,
// VariationName): what the client's GM item database sends when a game
// master picks an item, a quality and a quantity in its own window. The
// grant goes through the same inventory inbox as !giveitem, so one set of
// rules covers both. Returns the line the player sees; `gate` receives the
// second one a mayor mount earns, as !giveitem gives it.
std::string give_item_to_player(ClientState& cs, const aoc::world::CharacterSnapshot& state,
                                const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits,
                                std::string& gate);

// How long after MemberStatus (sent once the pawn channel is ready,
// `ClientState::member_status_owed`) the GM tag is raised. It has to land
// after the HUD subscribed to OnRep_ShowGMTag and should not be felt as a
// delay; one second was enough in every live login so far, and the
// heartbeat that applies it adds up to another one.
static constexpr std::chrono::seconds kGmTagDelay{1};

// Turns the GM nameplate tag on once, shortly after the character
// reached the world. The client shows tag and GM command buttons from
// OnRep_ShowGMTag, so the property has to *change* while the HUD is alive:
// a character that spawns with the tag already set stays untagged until
// someone toggles it (docs/gm-mode.md).
void raise_gm_tag(ClientState& cs, const std::string& client_key);
