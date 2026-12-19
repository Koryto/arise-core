// Included in GameServer::gm_commands after node_commands.inl (its one_node and node_here): same GM authorization as the other
// commands. The settlement player marketplace (docs/marketplace.md, marketplace.inl); server choices, not retail's.
//
//   !market [node…]   a node's market: each storefront (name, LISTED and EXPIRED counts, description) and the header version.
//                     With no node, the market the sender opened last, else the node they stand at.
//   !market expire    a dev command: the sender's LISTED listings at that node expire now, as the sweep leaves them after 3 days;
//                     they stay in escrow until Cancel (AOC_MARKETPLACE_EXPIRED=keep, the default); with AOC_MARKETPLACE_EXPIRED=mail (an opt-in)
//                     the sender's expired listings at that node, those just expired and those expired before, come back by mail at once, the
//                     grace not waited for, and no one else's do (docs/mail.md).
//   !market open | list <0xrecord> <quantity> <copper each> | buy <listing id> [quantity] | tax <percent> | response <179|180|181|182> <code 1-19>
//                     dev commands (AOC_DEV_TOOLS) for a client-less bot pass (docs/marketplace.md "The dev verbs"): the same requests the
//                     window sends, built by features/marketplace/dev/marketplace_dev_command.h and handed to the methods the RPC dispatch
//                     calls (Marketplace::open / register_item / purchase, NodeTaxes::set_override), so the command can do nothing a client could not.
//                     `response` makes the connection's next write on that field (179 header, 180 purchase, 181 registration, 182 removal) answer
//                     with the code, once, and move nothing (Marketplace::force_response): the refusal texts a window shows without the state that causes them.
table.add({"!market", "[node…] | expire | open | list <0xrecord> <quantity> <copper each> | buy <listing id> [quantity] | tax <percent> | response <179|180|181|182> <code 1-19>",
           "shows a node's player marketplace (storefronts, listings, header version); dev: expire ends your listings there now; open, list, buy and tax drive the market by hand; response forces the next answer's code",
    [this, &cs, client_key, id, one_node, node_here, dev_tools_enabled](const ChatCommandInvocation& in, const ChatCommandTable&) {
        if (!marketplace_) return in.reply("The marketplace is closed (AOC_MARKETPLACE=off, or not a native server)");
        // The answers that come from the worker's jobs go out in a later tick, after this line's batch is gone: they hold the key and find
        // the connection again (a connection that left gets nothing), never `in.reply`.
        // The line's own batch (what arise-console and the inbox return, ConsoleService::run) carries one line of its own, "...the answer follows":
        // the command was accepted and is running; without it a console caller got "replies": []. The later text goes to the connected character's
        // chat (a console caller has no way to wait for it: the batch is returned once) and, for every connection, to the log.
        const auto reply_later = aoc::net::later_reply(client_key, [this](const std::string& key, const std::string& text) {
            spdlog::info("[Market] answer to {}: {}", key, text);
            if (auto* client = clients_.find(key)) send_chat_line(*client, client->addr, key, text);
        }, [](const std::string& key, const std::string& text) { spdlog::info("[Bot] {}: {}", key, text); });
        std::string verb;
        if (!in.empty())
            for (const char c : in.arguments[0]) verb += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (verb == "open" || verb == "list" || verb == "buy" || verb == "tax" || verb == "response") {
            if (!dev_tools_enabled) return in.reply("!market " + verb + " is a dev command (AOC_DEV_TOOLS)");
            if (cs.char_id.empty()) return in.reply("No character is signed in");
            const auto parsed = aoc::marketplace_dev::parse_market_command(in.arguments);
            if (!parsed.command) return in.reply(parsed.refusal);
            const auto& command = *parsed.command;
            using Verb = aoc::marketplace_dev::MarketCommand::Verb;
            if (command.verb == Verb::Open) {
                if (!plot_actors_ || !cs.position_current) return in.reply("Your position or the plots' NPCs are not known");
                const auto& at = *cs.position_current;
                const auto manager = plot_actors_->nearest_npc({at[0], at[1], at[2]}, [this](const aoc::net::PlotActors::Npc& npc) {
                    return static_cast<bool>(marketplace_manager_of(npc.spawn_record));  // the one Manager test (marketplace.inl)
                });
                if (!manager) return in.reply("No Marketplace Manager stands in any node");
                const auto* entry = marketplace_manager_of(manager->first.spawn_record).entry;
                if (manager->second > entry->icd->reach_cm()) {
                    const auto where = plot_actors_->npc_position(manager->first.actor.ObjectId);
                    return in.reply(fmt::format("The nearest Marketplace Manager (node {:#x}) is {:.0f} cm away, past its {:.0f}: go to {:.0f} {:.0f} {:.0f}",
                                                manager->first.node, manager->second, entry->icd->reach_cm(), where ? (*where)[0] : 0.0,
                                                where ? (*where)[1] : 0.0, where ? (*where)[2] : 0.0));
                }
                marketplace_->open(client_key, cs.char_id, manager->first.node, manager->first.actor.ObjectId);
                return in.reply(fmt::format("Opened the market of {} ({:#x})", city_node_catalog().label(manager->first.node), manager->first.node));
            }
            if (command.verb == Verb::Response) {
                const auto response = static_cast<aoc::protocol::emit::MarketplaceResponse>(command.code);
                marketplace_->force_response(client_key, command.field, response);
                return in.reply(fmt::format("The next answer on {} will be {} ({}), once", command.field,
                                            aoc::protocol::emit::marketplace_response_name(response), command.code));
            }
            if (command.verb == Verb::Tax) {
                const auto mayor = stored_.node_roles(cs.char_id).mayor;
                if (!mayor || !node_taxes_) return in.reply("You are not the mayor of a node (!setmayor)");
                const auto wire = aoc::marketplace_dev::tax_wire(mayor, node_taxes_->rows(mayor), command.percent);
                if (!wire) return in.reply("The node's tax table has no MarketplaceTax row");
                const auto bits = aoc::marketplace_dev::tax_request(*wire);
                node_taxes_->set_override(client_key, mayor, bits.data(), bits.bit_pos(), 0);
                return in.reply(fmt::format("Asked for a Marketplace tax of {}% at {} (the mayor's own 918)", command.percent,
                                            city_node_catalog().label(mayor)));
            }
            const auto opened = marketplace_->last_node(client_key);
            if (!opened) return in.reply("Open a market first: !market open");
            if (command.verb == Verb::List) {
                std::optional<aoc::items::InventorySnapshot> inventory;
                try {
                    inventory = inventory_repository().load(cs.char_id);
                } catch (const std::exception& ex) {
                    return in.reply(std::string("The bags could not be read: ") + ex.what());
                }
                const aoc::items::ItemInstance* stack = nullptr;
                if (inventory)
                    for (const auto& [slot, item] : inventory->backpack)
                        if (item.variant.item_id == command.record) { stack = &item; break; }
                if (!stack) return in.reply(fmt::format("No stack of {:#x} in your backpack", command.record));
                auto wire = aoc::marketplace_dev::registration_wire(stack->id, stack->variant.item_id, stack->creation ? stack->creation->quality : 0u,
                                                                          stack->creation ? stack->creation->creation_time : 0u, command.quantity, command.copper);
                wire.market = marketplace_->last_guid(client_key);  // G2: the access check wants the last-opened guid
                const auto bits = aoc::marketplace_dev::registration_request(wire);
                // The listing is a write the worker prefetches for: the answer comes in a later tick, from the store's rows as they stand
                // after it (the listing that was not there before).
                struct Before {
                    bool read = false;
                    std::set<std::string> ids;
                };
                const auto before = std::make_shared<Before>();
                marketplace_->dev_listings(opened, cs.char_id, [before](aoc::net::Marketplace::DevListings rows) {
                    before->read = rows.read;
                    for (const auto& listing : rows.rows) before->ids.insert(listing.id);
                });
                in.reply("Listing requested; the answer follows");
                marketplace_->register_item(client_key, cs.char_id, bits.data(), bits.bit_pos(), 0);
                marketplace_->dev_listings(opened, cs.char_id, [reply = reply_later, before, command](aoc::net::Marketplace::DevListings after) {
                    if (!before->read || !after.read) return reply("The market's listings could not be read (see the log)");
                    std::string listed;
                    double issued = -1;
                    for (const auto& listing : after.rows)
                        if (!before->ids.contains(listing.id) && listing.issued_at >= issued) { issued = listing.issued_at; listed = listing.id; }
                    if (listed.empty()) return reply("The market refused the listing (see the log)");
                    reply(fmt::format("Listed {} x{} at {} copper each: listing {}", command.record, command.quantity, command.copper, listed));
                });
                return;
            }
            // Buy
            auto wire = aoc::marketplace_dev::purchase_wire(command.listing, static_cast<int32_t>(command.quantity));
            if (!wire) return in.reply("The listing id is not 32 hex digits");
            wire->market = marketplace_->last_guid(client_key);  // G2
            const auto bits = aoc::marketplace_dev::purchase_request(*wire);
            const auto purse_before = stored_.copper(cs.char_id);
            in.reply("Purchase requested; the answer follows");
            marketplace_->purchase(client_key, cs.char_id, bits.data(), bits.bit_pos(), 0);
            // The purchase is a write the worker prefetches for: the purse is read once every job posted so far has been answered.
            marketplace_->dev_after_jobs([this, reply = reply_later, char_id = cs.char_id, purse_before] {
                reply(fmt::format("Purse {} copper before, {} after", purse_before, stored_.copper(char_id)));
            }, cs.char_id);
            return;
        }
        const bool expire = in.size() == 1 && in.arguments[0] == "expire";
        int64_t node = 0;
        std::string label;
        if (!in.empty() && !expire) {
            const auto record = one_node(in, in.join());
            if (!record) return;
            node = record->guid;
            label = record->label();
        } else if (const auto opened = marketplace_->last_node(client_key)) {
            node = opened;
            label = city_node_catalog().label(node);
        } else if (const auto* here = node_here()) {
            node = here->guid;
            label = here->label();
        }
        if (!node) return in.reply("Name a node, or open its market (F on its Marketplace Manager), or stand in a town");
        if (expire) {
            if (!dev_tools_enabled) return in.reply("!market expire is a dev command (AOC_DEV_TOOLS)");
            // The expiry is a job on the worker; the answer comes in a later tick.
            in.reply(fmt::format("Expiring your listings at {}; the answer follows", label));
            marketplace_->dev_expire(id, node, [reply = reply_later, label](aoc::net::Marketplace::DevExpiry expiry) {
                if (!expiry.done) return reply("The store refused it (see the log)");
                if (expiry.by_mail)
                    // AOC_MARKETPLACE_EXPIRED=mail (an opt-in): the sender's expired listings at the node are queued to go back, with no grace.
                    return reply(fmt::format("{} of your listings at {} expired now; {} of your expired listings there come back by mail "
                                             "(\"Marketplace listing expired at {}\") within seconds: open your mailbox",
                                             expiry.count, label, expiry.back, label));
                // The default, AOC_MARKETPLACE_EXPIRED=keep: they stay in escrow, shown Expired to their owner; no mail is promised.
                reply(fmt::format("{} of your listings at {} expired now; they stay in escrow until you Cancel them on the Sell tab", expiry.count, label));
            });
            return;
        }
        // The headers and each storefront's listings are one job on the worker; the lines come in a later tick.
        in.reply(fmt::format("Reading the market of {}; the answer follows", label));
        marketplace_->dev_market(cs.char_id, node, [reply = reply_later, label](aoc::net::Marketplace::DevMarket market) {
            if (!market.read) return reply("The store could not be read (see the log)");
            const auto& fronts = market.storefronts;
            reply(fmt::format("{}: {} storefront{}, header version {}", label, fronts.size(), fronts.size() == 1 ? "" : "s", market.version));
            for (const auto& shown : fronts)
                reply(fmt::format("  {}: {} listed, {} expired; \"{}\"", shown.front.name.empty() ? shown.front.character : shown.front.name,
                                  shown.listed, shown.expired, shown.front.description));
        });
    }});
