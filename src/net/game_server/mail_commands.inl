// Included in GameServer::gm_commands after marketplace_commands.inl: same GM authorization as the other commands. In-game mail
// (docs/mail.md, mail.inl); server choices, not retail's -- retail's client has no way to write a mail (no compose UI, no send RPC,
// SEEN by absence), and its GM tool's ServerSendMailCheat (839) is not decoded, so a game master sends mail from here.
//
//   !mail [name]                               a character's inbox (yours with no name): the counts (unread, holding an
//                                              attachment, deleted) and the newest 10, title / copper / attachments / flags / days
//                                              left.
//   !mail send <name> <copper> [<0xitem> [xN]] a dev command: a System "Test mail" to a character, online or offline, with money
//                                              and/or one freshly minted item.
//   !mail expire                               a dev command: your mails expire now and the sweep runs at once (the claimed and
//                                              deleted ones go; one still holding an attachment stays claimable).
table.add({"!mail", "[name] | send <name> <copper> [0xitem [xN]] | expire",
           "shows a character's mail (counts, the newest 10); send (dev) mails a test mail with money and an item; expire (dev) "
           "ends your mails now and sweeps",
    [this, &cs, client_key, id, dev_tools_enabled](const ChatCommandInvocation& in, const ChatCommandTable&) {
        if (!mail_) return in.reply("Mail is off (AOC_MAIL=off, or not a native server)");
        if (!mail_->available()) return in.reply("The mail store is not available (migration 111?): F on a mailbox answers \"Mail is disabled.\"");
        const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::system_clock::now().time_since_epoch()).count();
        try {
            if (!in.empty() && in.arguments[0] == "send") {
                if (!dev_tools_enabled) return in.reply("!mail send is a dev command (AOC_DEV_TOOLS)");
                if (in.size() < 3) return in.reply("Usage: !mail send <name> <copper> [<0xitem> [xN]]");
                const auto target = mail_store_.character_named(in.arguments[1]);
                if (!target) return in.reply("No one character is named " + in.arguments[1]);
                uint64_t copper = 0;
                const auto& copper_text = in.arguments[2];
                if (std::from_chars(copper_text.data(), copper_text.data() + copper_text.size(), copper).ec != std::errc{})
                    return in.reply("The copper is a whole number: " + copper_text);
                auto mail = system_mail(target->first, aoc::mail::kTestTitle, aoc::mail::kTestBody, now_ms);
                mail.copper = copper;
                std::string what = copper ? money_text(copper) : std::string();
                if (in.size() >= 4) {
                    const auto& item_text = in.arguments[3];
                    uint64_t item = 0;
                    const auto hex = item_text.rfind("0x", 0) == 0 ? item_text.substr(2) : item_text;
                    if (std::from_chars(hex.data(), hex.data() + hex.size(), item, 16).ec != std::errc{} || !item)
                        return in.reply("The item is its record id in hex: " + item_text);
                    uint32_t quantity = 1;
                    if (in.size() >= 5) {
                        const auto& q = in.arguments[4];
                        if (q.size() < 2 || (q[0] != 'x' && q[0] != 'X') ||
                            std::from_chars(q.data() + 1, q.data() + q.size(), quantity).ec != std::errc{} || !quantity)
                            return in.reply("The quantity is xN: " + q);
                    }
                    const auto& definitions = design_catalogs().definitions;
                    if (!definitions.all().contains(item)) return in.reply(fmt::format("No item record {:#x}", item));
                    const auto& definition = definitions.at(item);
                    // A claimed attachment goes into the bags (mail.inl grant_all), where a crate is an invalid item type to the client: none is mailed (grant_item_stacks refuses one the same way).
                    if (aoc::items::carried_on_back(definitions, item)) return in.reply(crate_grant_refusal(definition.display_name));
                    const uint32_t per_stack = std::max<uint32_t>(1, definition.max_stack_size);
                    if (quantity > per_stack) return in.reply(fmt::format("{} stacks to {}: one slot holds no more", definition.display_name, per_stack));
                    const auto creation = aoc::items::ItemCreationRules(definitions).create(item, fdatetime_now_ticks());
                    if (!creation) return in.reply(fmt::format("{:#x} has no creation policy", item));
                    aoc::items::ItemInstance instance{random_item_instance_id(), {item, 0}, *creation, quantity};
                    mail.items.push_back({0, instance});
                    what += (what.empty() ? "" : " and ") + definition.display_name + (quantity > 1 ? " x" + std::to_string(quantity) : "");
                }
                if (!mail_deliver(mail)) return in.reply("The mail was not stored (see the log)");
                return in.reply(fmt::format("\"{}\" mailed to {}{}", mail.title, target->second, what.empty() ? "" : " with " + what));
            }
            if (in.size() == 1 && in.arguments[0] == "expire") {
                if (!dev_tools_enabled) return in.reply("!mail expire is a dev command (AOC_DEV_TOOLS)");
                const auto expired = mail_store_.expire_now(id, now_ms);
                mail_->tick(true);
                return in.reply(fmt::format("{} of your mails expire now and the sweep ran: the claimed and deleted ones are gone, "
                                            "one still holding an attachment stays claimable. Refresh the mailbox.", expired));
            }
            std::string character = id, label = "Your";
            if (!in.empty()) {
                const auto target = mail_store_.character_named(in.join());
                if (!target) return in.reply("No one character is named " + in.join());
                character = target->first;
                label = target->second + "'s";
            }
            const auto rows = mail_store_.recent(character, aoc::mail::kListedMails);
            size_t holding = 0, deleted = 0;
            for (const auto& row : rows) {
                holding += row.holds_unclaimed;
                deleted += (row.flags & aoc::storage::pg::kMailDeleted) != 0;
            }
            in.reply(fmt::format("{} mail: {} mail(s), {} unread, {} holding an attachment, {} deleted (kept until they expire)", label,
                                 rows.size(), mail_store_.unread(character), holding, deleted));
            for (size_t i = rows.size() > 10 ? rows.size() - 10 : 0; i < rows.size(); ++i) {
                const auto& row = rows[i];
                const auto days = static_cast<double>(row.expires_ms - now_ms) / 86'400'000.0;
                in.reply(fmt::format("  \"{}\" from {}: {}{}, {}, flags {}{}{}{}, {}", row.title, row.sender,
                                     row.copper ? money_text(row.copper) : std::string("no money"),
                                     row.copper && row.copper_claimed ? " (claimed)" : "",
                                     row.holds_unclaimed ? "holds an attachment" : row.has_attachments ? "all claimed" : "no attachment",
                                     row.flags, (row.flags & aoc::storage::pg::kMailRead) ? " read" : "",
                                     (row.flags & aoc::storage::pg::kMailClaimed) ? " claimed" : "",
                                     (row.flags & aoc::storage::pg::kMailDeleted) ? " deleted" : "",
                                     days > 0 ? fmt::format("{:.1f} days left", days) : std::string("expired")));
            }
        } catch (const std::exception& ex) {
            in.reply(std::string("The mail store refused it: ") + ex.what());
        }
        (void)cs;
        (void)client_key;
    }});
