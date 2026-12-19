// Out-of-line GameServer members split from loot_piles.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows

bool GameServer::loot_pile_has_loot_probe() {
    return aoc::config::dev_settings::flag("AOC_LOOTPILE_HAS_LOOT");
}

uint8_t GameServer::pile_top_rarity(LootPileEntry& entry) {
    try {
        return entry.pile.top_rarity(design_catalogs().definitions);
    } catch (const std::exception& ex) {
        if (!entry.rarity_fallback_logged) {
            spdlog::warn("[LootPile] {:#x} top_rarity could not be resolved, falling back to Common: {}",
                        entry.actor.ObjectId, ex.what());
            entry.rarity_fallback_logged = true;
        }
        return 0;
    }
}

uint32_t GameServer::loot_pile_lifetime_seconds(aoc::world::LootPileKind kind) {
    if (kind == aoc::world::LootPileKind::Player) return aoc::config::dev_settings::uint("AOC_PLAYER_PILE_SECONDS");
    return aoc::config::dev_settings::uint("AOC_LOOT_PILE_SECONDS");
}

aoc::protocol::emit::PlayerLootPileFields GameServer::player_pile_fields(LootPileEntry& entry) {
    aoc::protocol::emit::PlayerLootPileFields placed;
    placed.actor = entry.actor;
    placed.x_cm = entry.x_cm; placed.y_cm = entry.y_cm; placed.z_cm = entry.z_cm;
    placed.yaw_deg = entry.yaw_deg;
    placed.loot_pile_guid = entry.loot_pile_guid;
    placed.top_rarity = pile_top_rarity(entry);
    // Whether the owner stands again after the death that made the pile; PlayerPile::type_for decides the pile's LootPileType from it (the open and the reopen alike, #1643).
    // Seated and standing: the owner respawned after the death that made the pile (a new death's pile retires the earlier one, R10). A dead owner has not, and an owner
    // with no seat (offline, or the pile restored at a start) counts as not respawned, so the pile keeps the type the death open has (PlayerPile::type_for) until the
    // owner is seen standing: the only Loot the captures show is the connected owner's own pile after the respawn (docs/player-death-ashes.md, "The glow").
    const auto dead = character_states_.read_id(entry.pile.owner_character_id(), [](const aoc::world::Character& character) { return character.dead(); });
    const bool owner_respawned = dead && !*dead;
    return aoc::net::PlayerPile::fields(entry.pile, std::move(placed), design_catalogs().definitions, owner_respawned);
}

std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> GameServer::register_loot_pile(
        const std::string& id, aoc::world::LootPile pile, double x_cm, double y_cm, double z_cm,
        double remaining_seconds, double yaw_deg, bool stored) {
    namespace emit = aoc::protocol::emit;
    const auto block = allocate_player_block("lootpile:" + std::to_string(loot_pile_next_index_++));
    if (!block.is_valid()) {
        spdlog::error("[LootPile] NetGUID allocation failed for {}", pile.owner_character_id());
        return std::nullopt;
    }
    const auto actor = aoc::net::NpcEmitter::mint(block, /*component_count=*/0, /*has_appearance=*/false).actor;
    LootPileEntry entry{std::move(pile), actor, x_cm, y_cm, z_cm};
    entry.id = id;
    entry.yaw_deg = yaw_deg;
    entry.stored = stored;
    if (const auto guid = emit::CharacterGuidCodec::parse(id)) entry.loot_pile_guid = *guid;
    entry.expires_at = aoc::world::LootPile::expires_at(std::chrono::steady_clock::now(), remaining_seconds);
    loot_piles_.emplace(actor.ObjectId, std::move(entry));
    return actor;
}

std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> GameServer::spawn_loot_pile(
        const std::string& owner_character_id, double x_cm, double y_cm, double z_cm,
        std::map<uint32_t, aoc::world::LootPileItem> items) {
    const auto id = random_item_instance_id();
    aoc::world::LootPile pile(owner_character_id, std::move(items));
    // Emulator policy (no capture shows a pile run out): the configured
    // lifetime, LootPile::kDefaultExpirySeconds unless set otherwise.
    const uint32_t lifetime = loot_pile_lifetime_seconds(pile.kind());
    // A save whose answer was lost may have committed the row (audit ECON-02): memory must then know of it, or a take never shrinks it and a restart brings the
    // pile back whole. PlayerPile::save_new_pile reads the row back behind the save's commit gate, so a COMMIT still in flight cannot land after it; a row it
    // cannot read is deleted best-effort on the loot-pile tick, and the pile stays up either way (Gregory, 2026-12-08). While such a row waits the database
    // has failed a read-back already, so a new pile's read-back is not tried: each try can cost a connect_timeout on the game thread.
    const auto outcome = aoc::net::PlayerPile::save_new_pile({
        [&] { loot_pile_store_.save(id, pile, x_cm, y_cm, z_cm, lifetime); },
        [](const std::exception& ex) { return aoc::net::CharacterPersistence::nothing_committed(ex); },
        [&] {
            if (!loot_pile_rows_left_.empty()) throw std::runtime_error("not read back, a row an earlier save may have left still waits for its delete");
            return loot_pile_store_.row_after_save(id);
        },
    });
    const bool saved = outcome.saved == aoc::net::PlayerPile::PileSaved::Stored;
    if (outcome.saved == aoc::net::PlayerPile::PileSaved::MemoryOnlyRowLeft) {
        spdlog::error("[LootPile] {} for {} stays in memory only and its row may be left in the database; the loot-pile tick deletes it: {}",
                      id, owner_character_id, outcome.failure);
        // Sampled now, after the save and read-back that failed: their connect timeouts must not eat the 5 s.
        if (loot_pile_rows_left_.empty()) loot_pile_rows_left_next_try_ = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        loot_pile_rows_left_.insert(id);
    } else if (!saved)
        spdlog::error("[LootPile] {} could not be saved for {}, staying in memory only: {}", id, owner_character_id, outcome.failure);
    else if (!outcome.failure.empty())
        spdlog::warn("[LootPile] {} for {}: {}", id, owner_character_id, outcome.failure);
    const auto actor = register_loot_pile(id, std::move(pile), x_cm, y_cm, z_cm, lifetime, 0, saved);
    if (actor)
        spdlog::info("[LootPile] {} spawned for {} at ({:.0f},{:.0f},{:.0f}), up for {}s",
                    actor->ObjectId, owner_character_id, x_cm, y_cm, z_cm, lifetime);
    return actor;
}

void GameServer::restore_loot_piles() {
    // Same gate `initialize_monster_population`/`initialize_foliage_cells`
    // use: a native-world default must not change replay/relay startup.
    if (!config_.native_mode || is_relay_mode()) return;
    std::vector<aoc::storage::pg::LootPileRow> rows;
    try {
        rows = loot_pile_store_.load();
    } catch (const std::exception& ex) {
        spdlog::error("[LootPile] could not be restored from the database: {}", ex.what());
        return;
    }
    const auto count = rows.size();
    for (auto& row : rows) {
        const bool corrupted = row.pile.owner_corrupted();
        const std::string owner_id = row.pile.owner_character_id();
        const auto actor = register_loot_pile(row.id, std::move(row.pile), row.x, row.y, row.z, row.remaining_seconds,
                                              row.yaw, true);
        if (actor && corrupted && !owner_id.empty()) {
            // Re-hydrate owner account id so same-account alts stay blocked across server restarts.
            aoc::pvp::CorruptedPileMeta meta;
            if (const auto* og = guild_registry_.guild_of(owner_id)) meta.owner_guild_guid = og->guid;
            try {
                if (config_.database) {
                    auto session = config_.database->session();
                    const auto res = session.exec(
                        "select coalesce(account_id::text, '') from player.characters where id = $1", {owner_id});
                    if (res.rows() > 0 && !res.null(0, 0)) meta.owner_account_id = res.text(0, 0);
                }
            } catch (const std::exception& ex) {
                spdlog::debug("[LootPile] restored corrupted pile {} owner account lookup failed: {}", row.id, ex.what());
            }
            if (auto it = loot_piles_.find(actor->ObjectId); it != loot_piles_.end())
                it->second.corrupted_meta = std::move(meta);
        }
    }
    if (count) spdlog::info("[LootPile] {} pile(s) restored from the database", count);
}

GameServer::LootPileEntry* GameServer::find_loot_pile_by_container(uint64_t container) {
    for (auto& [actor, entry] : loot_piles_) if (actor + 4 == container) return &entry;
    return nullptr;
}

GameServer::LootPileEntry* GameServer::find_loot_pile_by_interactable(uint64_t interactable) {
    for (auto& [actor, entry] : loot_piles_) if (actor + 6 == interactable) return &entry;
    return nullptr;
}

bool GameServer::loot_pile_in_range(const ClientState& cs, const LootPileEntry& entry) {
    if (!cs.position_current) return false;
    const auto& p = *cs.position_current;
    return std::hypot(entry.x_cm - p[0], entry.y_cm - p[1]) <= interact_reach_cm();
}

std::vector<aoc::protocol::emit::BunchWriter> GameServer::build_loot_pile_open(
        LootPileEntry& entry, ClientState& cs, uint32_t channel, uint32_t ch_sequence) {
    namespace emit = aoc::protocol::emit;
    if (entry.pile.kind() == aoc::world::LootPileKind::Player) {
        const auto opening = aoc::net::PlayerPile::open(player_pile_fields(entry), !entry.pile.empty(),
                                                        cs.player_pile_cdo_exported, cs.loot_pile_classes_exported);
        auto& view = cs.loot_pile_views[entry.actor.ObjectId];
        view.top_rarity = pile_top_rarity(entry);
        view.has_equipment = entry.pile.has_equipment(design_catalogs().definitions);
        return aoc::net::NpcEmitter::open_fragments(opening.payload, opening.exports_end_bit, channel, ch_sequence);
    }
    const bool with_class_exports = !cs.loot_pile_classes_exported;
    emit::LootPileOpenFields fields;
    fields.actor = entry.actor;
    fields.x_cm = entry.x_cm; fields.y_cm = entry.y_cm; fields.z_cm = entry.z_cm;
    fields.loot_pile_guid = entry.loot_pile_guid;
    fields.top_rarity = pile_top_rarity(entry);
    fields.has_equipment = entry.pile.has_equipment(design_catalogs().definitions);
    if (const auto guid = emit::CharacterGuidCodec::parse(entry.pile.owner_character_id()))
        fields.owner_character_guid = *guid;
    fields.has_loot = loot_pile_has_loot_probe();
    emit::BunchWriter payload;
    size_t split = 0;
    emit::LootPileCodec::open_payload(fields, payload, &split, with_class_exports);
    auto& view = cs.loot_pile_views[entry.actor.ObjectId];
    view.top_rarity = fields.top_rarity;
    view.has_equipment = fields.has_equipment;
    auto fragments = aoc::net::NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
    if (with_class_exports) cs.loot_pile_classes_exported = true; // the export fragment goes out reliably, with the delivery
    return fragments;
}

std::vector<aoc::protocol::emit::BunchWriter> GameServer::build_loot_pile_reopen(
        LootPileEntry& entry, const std::string& client_key, uint32_t channel, uint32_t ch_sequence) {
    namespace emit = aoc::protocol::emit;
    if (entry.pile.kind() == aoc::world::LootPileKind::Player) {
        const auto pawn = pawn_reference(client_key);
        const auto reopening = aoc::net::PlayerPile::reopen(player_pile_fields(entry), !entry.pile.empty(),
            emit::FIntrepidNetworkGUID{pawn.object_id, pawn.server_id, pawn.randomizer});
        return aoc::net::NpcEmitter::open_fragments(reopening.payload, reopening.exports_end_bit, channel, ch_sequence);
    }
    emit::LootPileOpenFields fields;
    fields.actor = entry.actor;
    fields.x_cm = entry.x_cm; fields.y_cm = entry.y_cm; fields.z_cm = entry.z_cm;
    fields.loot_pile_guid = entry.loot_pile_guid;
    fields.top_rarity = pile_top_rarity(entry);
    fields.has_equipment = entry.pile.has_equipment(design_catalogs().definitions);
    if (const auto guid = emit::CharacterGuidCodec::parse(entry.pile.owner_character_id()))
        fields.owner_character_guid = *guid;
    fields.has_loot = loot_pile_has_loot_probe();
    emit::BunchWriter payload;
    emit::LootPileCodec::reopen_payload(fields, payload);
    return aoc::net::NpcEmitter::open_fragments(payload, /*split=*/0, channel, ch_sequence);
}

void GameServer::send_loot_pile_payload(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const LootPileEntry& entry) {
    namespace emit = aoc::protocol::emit;
    if (entry.pile.empty()) return; // nothing to show; an emptied ordinary pile is destroyed, a Player pile has nothing to open
    auto storage = aoc::net::PlayerPile::storage(entry.pile, fdatetime_now_ticks());
    emit::FLootAllocationMethods methods;
    if (entry.pile.kind() == aoc::world::LootPileKind::Player) {
        // Unrestricted, as the pkt 72 fixture: no permission, Default/Common 0 and NeedGreed above (PlayerPile::storage, ::allocation).
        methods = aoc::net::PlayerPile::allocation();
    } else {
        if (const auto guid = emit::CharacterGuidCodec::parse(entry.pile.owner_character_id()))
            storage.loot_permission = *guid;
        methods.default_method = 1; // FreeForAll (captured_loot_payload_pkt87.meta.txt)
    }
    try {
        const auto parameters = emit::ItemStorageCodec::storage_payload(
            entry.actor, storage, emit::ItemStorageCodec::VectorFormat::Float64, methods);
        if (!send_controller_rpc(cs, addr, client_key, kClientReceiveLootStoragePayload, parameters))
            spdlog::warn("[LootPile] 224 payload could not be sent to {}", client_key);
        else cs.corpse_window.reset();   // the loot panel shows the pile now: a corpse's 241 would close this one
    } catch (const std::exception& ex) {
        spdlog::warn("[LootPile] 224 payload for {:#x} could not be built: {}", entry.actor.ObjectId, ex.what());
    }
}

void GameServer::destroy_loot_pile(uint64_t actor, LootPileEntry& entry) {
    for (auto& [client_key, cs] : clients_) {
        const auto view_it = cs.loot_pile_views.find(actor);
        if (view_it == cs.loot_pile_views.end()) continue;
        const auto channel = channel_for(cs, actor, 0);
        if (!channel) continue;
        if (view_it->second.dormant) {
            const auto ch_sequence = aoc::net::NpcEmitter::first_open_sequence(reliable_sequence_sent(cs, channel));
            view_it->second.delivery.fragments = build_loot_pile_reopen(entry, client_key, channel, ch_sequence);
            view_it->second.dormant = false;
            deliver_population_view(cs, client_key, view_it->second.delivery, channel);
        }
        // Remembered, the same as the Dormancy close: the pile's channel is
        // never released back to the pool (see `tick_loot_piles`'s own
        // comment below), so a lost Destroyed close can safely be resent
        // rather than leaving the client with a channel that never closes.
        send_channel_close(cs, cs.addr, client_key, channel,
                           aoc::net::NpcEmitter::kCloseReasonDestroyed, /*paused=*/false, /*remember=*/true);
    }
    for (auto& [client_key, cs] : clients_) cs.loot_pile_views.erase(actor);
    // Every path that destroys a pile -- an emptying take, or its own
    // expiry -- funnels through here, so the row's removal lives in one
    // place rather than at each call site. A failure is logged, not thrown:
    // the pile is gone from the world either way, and a row that outlives
    // it only risks `restore_loot_piles()` handing back a pile on the next
    // start that this session already destroyed client-side.
    try {
        loot_pile_store_.remove(entry.id);
    } catch (const std::exception& ex) {
        spdlog::error("[LootPile] {} could not be removed from the database: {}", entry.id, ex.what());
    }
    loot_piles_.erase(actor);
}

void GameServer::tick_loot_piles() {
    const auto now = std::chrono::steady_clock::now();
    if (now < loot_piles_next_tick_) return;
    loot_piles_next_tick_ = now + std::chrono::milliseconds(population_tick_ms_);

    // Ashes: the stores of a death whose outcome is not known are read back here, whether their character is dead, alive or gone from the world (a pile found committed stands
    // below, and their bags are synced if they are on a connection); and the piles that are committed and not in the world yet (a register that failed) are tried again,
    // before the pass below lets them open.
    player_ashes_.read_back_unknown(now);
    player_ashes_.retry_registrations(now);

    // A new pile's row its save may have left (spawn_loot_pile, MemoryOnlyRowLeft) is deleted; the pile stays memory-only, so no take ever shrinks the row.
    // These ids come when the database is down, where each try can cost a connect_timeout on the game thread: the first pass 5 s after the spawn, then one
    // every 30 s, and a pass stops at its first failure (the database is still away for the rest too). A pass retires at most 16 ids, the next pass coming a
    // second later while ids remain, so a backlog from a long outage does not stall one tick when the database comes back.
    if (!loot_pile_rows_left_.empty() && now >= loot_pile_rows_left_next_try_) {
        loot_pile_rows_left_next_try_ = now + std::chrono::seconds(30);
        int budget = 16;
        for (auto it = loot_pile_rows_left_.begin(); it != loot_pile_rows_left_.end();) {
            if (budget-- == 0) {
                loot_pile_rows_left_next_try_ = now + std::chrono::seconds(1);
                break;
            }
            try {
                loot_pile_store_.remove_after_save(*it);
                spdlog::info("[LootPile] the row {} its save may have left is deleted", *it);
                it = loot_pile_rows_left_.erase(it);
            } catch (const std::exception& ex) {
                spdlog::warn("[LootPile] the row {} its save may have left is not deleted yet, next try in 30 s: {}", *it, ex.what());
                break;
            }
        }
    }

    // Expiry: a pile nobody ever took, 300s after it spawned.
    // Both close reasons tried before this one failed to remove the pile
    // client-side because the *reopen* was wrong, not the close -- it
    // omitted SerializeNewActor, so the client read the actor's content
    // block as a GUID and marked the channel Broken; every later bunch on
    // it, close included, then had no actor to act on
    // (docs/gathering-wire.md "Destroying a dormant actor"). With
    // `LootPileCodec::reopen_payload` now carrying SerializeNewActor, the
    // close is retail's own evidenced shape for a Destroyed actor: reason 0
    // (`NpcEmitter::kCloseReasonDestroyed`), paused=false -- the 424 clean
    // Destroyed closes swept from the capture corpus are all bOpen=0,
    // paused=0, no payload. A dormant view is reopened first (the fixed
    // shape, SerializeNewActor included, no exports) so the close lands on
    // a live channel either way; a view that is still open (never went
    // dormant) just gets the close directly. The two sends land as
    // consecutive ChSequences on their own (`deliver_population_view`
    // advances `cs.last_outgoing_reliable_chseq` before `send_channel_close`
    // reads it) -- not combined into one packet, since nothing in the
    // existing senders here builds a multi-bunch packet.
    std::vector<uint64_t> expired;
    for (auto& [actor, entry] : loot_piles_)
        if (aoc::world::LootPile::expired(entry.expires_at, now)) expired.push_back(actor);
    for (const auto actor : expired) {
        const auto it = loot_piles_.find(actor);
        if (it == loot_piles_.end()) continue;
        const bool was_empty = it->second.pile.empty();
        destroy_loot_pile(actor, it->second); // erases the entry and every view
        spdlog::info("[LootPile] {} expired ({}) and is forgotten", actor, was_empty ? "empty" : "unclaimed");
    }
    if (loot_piles_.empty()) return;

    for (auto& [client_key, cs] : clients_) {
        if (cs.phase < ClientState::CONNECTED || !cs.world_bootstrap_complete || !cs.position_current) continue;
        // Held back while this connection's ack-history window is full
        // (world_traffic_window.h): expiry above already sent its own
        // despawn close to every connection watching, in its own loop
        // before this one -- unaffected either way. Resumes next tick once
        // the client catches up on its acks.
        if (!cs.world_traffic_ready(client_key)) continue;
        const double px = (*cs.position_current)[0], py = (*cs.position_current)[1];

        // Pass 1: a delivery still in flight, or a Dormancy close now owed.
        // An interacting view is left alone until its own timeout -- fix 1,
        // review round 2: a pile going dormant mid-interaction closed the
        // channel out from under the 797 take and the pkt 188 update that
        // follow it.
        for (auto& [actor, view] : cs.loot_pile_views) {
            const auto pile = loot_piles_.find(actor);
            if (view.dormant) {
                if (pile != loot_piles_.end()) refresh_loot_pile_rarity(cs, client_key, pile->second, view);
                continue;
            }
            bool just_opened = false;
            if (!view.delivery.opened) {
                const auto channel = channel_for(cs, actor, 0);
                if (channel && deliver_population_view(cs, client_key, view.delivery, channel)) {
                    view.close_at = now;
                    just_opened = true;
                }
                if (!view.delivery.opened) continue;
            }
            // A changed rarity follows the old open's final fragment. A send
            // that was refused stays pending and holds back dormancy.
            if (pile != loot_piles_.end() && !refresh_loot_pile_rarity(cs, client_key, pile->second, view)) continue;
            if (just_opened) continue; // retain the existing one-pass delay before a dormancy close
            if (view.interacting && pile != loot_piles_.end() && !loot_pile_in_range(cs, pile->second)) {
                // The looter walked out of reach with the window up (#1642): nothing it shows can be taken from here
                // (handle_loot_request_element's range gate), so it is shut as the take that empties a pile shuts it --
                // 241 ClientRemoveListenerFromStorage on the pile -- and the channel closes to dormancy below. The
                // window is forgotten whether or not the send went, as a corpse's (close_corpse_window).
                if (!send_controller_rpc(cs, cs.addr, client_key, kClientRemoveListenerFromStorage,
                                         aoc::protocol::emit::ItemStorageEventCodec::encode_remove_listener(pile->second.actor)))
                    spdlog::warn("[LootPile] 241 (walked out of reach) could not be sent to {}", client_key);
                else
                    spdlog::info("[LootPile] {}'s loot window of pile {:#x} is closed (walked out of reach)", client_key, actor);
                view.interacting = false;
            } else if (view.interacting) {
                if (now < view.interaction_expires_at) continue;
                view.interacting = false; // timed out -- fall through and close
            } else if (now < view.close_at) {
                continue;
            }
            const auto channel = channel_for(cs, actor, 0);
            // Dormancy, paused=false (the same evidenced shape a foliage
            // cell's own close uses, pkt 1090) -- remembered, so a lost
            // close is resent rather than stalling the channel.
            if (!channel || !send_channel_close(cs, cs.addr, client_key, channel,
                                                aoc::net::NpcEmitter::kCloseReasonDormancy,
                                                /*paused=*/false, /*remember=*/true))
                continue;
            view.delivery = {};
            view.dormant = true;
        }

        // Pass 2: a pile newly in range opens for the first time. The
        // connection's very first pile ever also carries the three
        // sub-object class exports (docs/gathering-wire.md "Ground
        // LootPile" -- the live "ReadContentBlockHeader" bug).
        int attempted = 0;
        for (auto& [actor, entry] : loot_piles_) {
            if (cs.loot_pile_views.count(actor)) continue;
            if (!aoc::net::PlayerPile::open_to_anyone(entry.pile) && (cs.char_id.empty() || cs.char_id != entry.pile.owner_character_id())) continue;
            if (std::hypot(entry.x_cm - px, entry.y_cm - py) > foliage_cell_catalog().visibility_radius_cm()) continue;
            const auto channel = acquire_channel(cs, actor);
            if (!channel) continue;
            auto& view = cs.loot_pile_views[actor];
            const auto ch_sequence = aoc::net::NpcEmitter::first_open_sequence(reliable_sequence_sent(cs, channel));
            view.delivery.fragments = build_loot_pile_open(entry, cs, channel, ch_sequence); // sets the export flags: they go out below, reliably
            if (deliver_population_view(cs, client_key, view.delivery, channel)) {
                view.close_at = now;
                spdlog::debug("[LootPile] {} opened to {} ch={}", actor, client_key, channel);
            }
            if (++attempted >= population_opens_per_tick_) break;
        }
    }
}

bool GameServer::reopen_dormant_loot_view(ClientState& cs, const std::string& client_key, LootPileEntry& entry, ClientState::LootPileView& view) {
    const auto channel = acquire_channel(cs, entry.actor.ObjectId);
    if (!channel) return false;
    const auto ch_sequence = aoc::net::NpcEmitter::first_open_sequence(reliable_sequence_sent(cs, channel));
    view.delivery.fragments = build_loot_pile_reopen(entry, client_key, channel, ch_sequence);
    view.top_rarity = pile_top_rarity(entry);
    view.has_equipment = entry.pile.has_equipment(design_catalogs().definitions);
    view.dormant = false;
    deliver_population_view(cs, client_key, view.delivery, channel);
    return true;
}

bool GameServer::refresh_loot_pile_rarity(ClientState& cs, const std::string& client_key,
                              LootPileEntry& entry, ClientState::LootPileView& view) {
    if (!config_.native_mode || is_relay_mode() || entry.pile.empty()) return true;
    const auto rarity = pile_top_rarity(entry);
    const bool has_gear = entry.pile.has_equipment(design_catalogs().definitions);
    const bool gear_changed = view.has_equipment.has_value() && *view.has_equipment != has_gear;
    if (view.top_rarity == rarity && !gear_changed) return true;
    if (!cs.world_traffic_ready(client_key)) return false;
    if (view.dormant) {
        if (!reopen_dormant_loot_view(cs, client_key, entry, view)) return false;
        return view.delivery.opened;
    }
    if (!view.delivery.opened) return false;
    const auto channel = channel_for(cs, entry.actor.ObjectId, 0);
    const aoc::protocol::emit::FIntrepidNetworkGUID component{
        entry.actor.ObjectId + 2, entry.actor.ServerId, entry.actor.Randomizer};
    if (!channel || !send_reliable_blocks(cs, cs.addr, client_key, channel,
        aoc::protocol::emit::LootPileCodec::rarity_update(
            component, rarity, gear_changed ? std::optional<bool>(has_gear) : std::nullopt))) return false;
    view.top_rarity = rarity;
    view.has_equipment = has_gear;
    return true;
}

void GameServer::refresh_loot_pile_rarity(LootPileEntry& entry) {
    for (auto& [key, cs] : clients_) {
        const auto view = cs.loot_pile_views.find(entry.actor.ObjectId);
        if (view != cs.loot_pile_views.end()) refresh_loot_pile_rarity(cs, key, entry, view->second);
    }
}

bool GameServer::handle_loot_pile_interact(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const size_t end = pos + static_cast<size_t>(payload_bits);
    if (pos >= end || !ue5::read_bits(data, data_len, pos, 1)) return false; // Interactable not sent
    if (pos + 128 > end) return false;
    const auto interactable = emit::read_intrepid_guid(data, data_len, pos);
    auto* entry = find_loot_pile_by_interactable(interactable.ObjectId);
    if (!entry) {
        // Not one of our piles -- a standalone GatherableActor's own IC
        // (actor+2, docs/gathering-wire.md "Actor-Pfad (GatherableActor),
        // stage 1") next, a hunting carcass's own IC (actor+24) after that,
        // or nothing this server knows at all. Both fallbacks no-op
        // silently for an id that is neither of theirs.
        if (gatherable_actors().try_interact(cs, client_key, interactable.ObjectId)) return true;
        return handle_hunting_interaction(cs, addr, client_key, interactable.ObjectId);
    }
    const auto state = character_states_.snapshot(client_key);
    // A killed player's pile is anyone's to open (PlayerPile::open_to_anyone); an ordinary pile is its harvester's alone.
    if (!state || (!aoc::net::PlayerPile::open_to_anyone(entry->pile) && entry->pile.owner_character_id() != state->identity.id)) {
        spdlog::info("[LootPile] {} interacted with a pile that is not theirs -- ignored", client_key);
        return true;
    }
    if (entry->pile.kind() == aoc::world::LootPileKind::Player && entry->pile.owner_corrupted()) {
        const auto verdict = corrupted_pile_verdict(cs, state->identity.id, *entry);
        if (verdict != aoc::pvp::CorruptedPileVerdict::Allowed) {
            send_expiring_callout(cs, addr, client_key,
                                  verdict == aoc::pvp::CorruptedPileVerdict::BlockedOwnerOrAlly
                                      ? "You cannot loot a Corrupted ally's dropped items."
                                      : "This Corrupted loot pile is reserved for the bounty hunter.");
            spdlog::info("[LootPile] {} blocked from opening Corrupted pile {} ({})", client_key, entry->id,
                         verdict == aoc::pvp::CorruptedPileVerdict::BlockedOwnerOrAlly ? "owner/ally" : "killer priority");
            return true;
        }
    }
    // Range gate (review round 2, fix 4): 78 is only answered within the
    // pile's own relevancy radius -- ponytail, see `loot_pile_in_range`.
    if (!loot_pile_in_range(cs, *entry)) {
        spdlog::info("[LootPile] {} interacted with a pile out of range -- ignored", client_key);
        return true;
    }
    if (entry->pile.empty()) return true; // already emptied; nothing to show
    auto& view = cs.loot_pile_views[entry->actor.ObjectId];
    // Reopen if dormant (no exports, but WITH SerializeNewActor --
    // `build_loot_pile_reopen`), or if `tick_loot_piles` simply has not
    // reached this brand new view yet
    // (its own delivery never started -- the fresh-open shape, exports
    // included on this connection's first pile). Neither branch touches a
    // delivery already mid-flight (`fragments` non-empty), which the tick is
    // already driving.
    const bool never_opened = !view.delivery.opened && view.delivery.fragments.empty();
    if (view.dormant) {
        reopen_dormant_loot_view(cs, client_key, *entry, view);
    } else if (never_opened) {
        const auto channel = acquire_channel(cs, entry->actor.ObjectId);
        if (channel) {
            const auto ch_sequence = aoc::net::NpcEmitter::first_open_sequence(reliable_sequence_sent(cs, channel));
            view.delivery.fragments = build_loot_pile_open(*entry, cs, channel, ch_sequence);
            deliver_population_view(cs, client_key, view.delivery, channel);
        }
    }
    // Keep the channel open for the interaction that is about to follow --
    // fix 1, review round 2 -- instead of letting the tick close it ~500ms
    // later out from under the 797 take.
    view.interacting = true;
    view.interaction_expires_at = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    // Someone else's ashes open after the channel (#1641); the owner's own, and an ordinary pile, at once.
    if (entry->pile.kind() == aoc::world::LootPileKind::Player && entry->pile.owner_character_id() != state->identity.id) {
        if (cs.pile_channel) {
            spdlog::info("[LootPile] {} is looting a pile already -- the 78 on {:#x} is ignored", client_key, entry->actor.ObjectId);
            return true;
        }
        start_pile_channel(cs, client_key, *entry, *state);
        return true;
    }
    send_loot_pile_payload(cs, addr, client_key, *entry);
    return true;
}

bool GameServer::send_pile_channeling(ClientState& cs, const std::string& client_key, const LootPileEntry& entry, uint8_t status) {
    namespace emit = aoc::protocol::emit;
    // The looter's InteractInfo: {the pile actor, INTERACTABLE_COMPONENT, status, zone 0, no slot}, as the crate's
    // (captured_playerlootpile_channel_start_pkt125 / _finish_pkt379, bit for bit CargoActorCodec::channeling).
    emit::BunchWriter block;
    emit::append_component_block(block, emit::CargoActorCodec::channeling(entry.actor, status, 0), interact_info_guid(client_key), true);
    return send_pawn_blocks(cs, cs.addr, client_key, block);
}

bool GameServer::send_pile_ic(ClientState& cs, const std::string& client_key, const LootPileEntry& entry,
                              const aoc::protocol::emit::BunchWriter& block, bool reliable) {
    // Not before the pile's open is wholly out (a later fragment would follow the update) nor onto a dormant view; the
    // ChannelingData and the end's 224 do not wait for it.
    const auto view = cs.loot_pile_views.find(entry.actor.ObjectId);
    if (view == cs.loot_pile_views.end() || !view->second.delivery.opened || view->second.dormant) return false;
    const auto channel = channel_for(cs, entry.actor.ObjectId, 0);
    if (!channel) return false;
    return reliable ? send_reliable_blocks(cs, cs.addr, client_key, channel, block)
                    : send_unreliable_block(cs, cs.addr, client_key, channel, block);
}

void GameServer::start_pile_channel(ClientState& cs, const std::string& client_key, LootPileEntry& entry,
                                    const aoc::world::CharacterSnapshot& state) {
    namespace emit = aoc::protocol::emit;
    using Codec = emit::PlayerLootPileCodec;
    const auto now = std::chrono::steady_clock::now();
    cs.pile_channel = ClientState::PileChannel{
        entry.actor.ObjectId, now, now + std::chrono::milliseconds(static_cast<int64_t>(std::llround(Codec::kChannelSeconds * 1000.0))), 1};
    // Retail's order (no_steal pkt125, +97 ms): ChannelingData, and the IC's h3 {status, bWasInteractedWith, the looter's
    // pawn} with h9 [the looter's CharacterGuid] -- the crate break-open's h9 holds the breaker's (docs/trading.md).
    send_pile_channeling(cs, client_key, entry, emit::CargoActorCodec::kChannelStarted);
    const auto pawn = pawn_reference(client_key);
    if (const auto looter = emit::CharacterGuidCodec::parse(state.identity.id))
        send_pile_ic(cs, client_key, entry,
                     emit::InteractableChannelCodec::ic_channel_start(
                         emit::FIntrepidNetworkGUID{entry.actor.ObjectId + 6, entry.actor.ServerId, entry.actor.Randomizer},
                         emit::FIntrepidNetworkGUID{pawn.object_id, pawn.server_id, pawn.randomizer}, *looter, Codec::channel_status(1)),
                     true);
    spdlog::info("[LootPile] {} starts looting {}'s ashes {:#x}: {:.1f} s", state.identity.name, entry.pile.owner_character_id(),
                 entry.actor.ObjectId, Codec::kChannelSeconds);
}

void GameServer::tick_pile_channels() {
    namespace emit = aoc::protocol::emit;
    using Codec = emit::PlayerLootPileCodec;
    const auto now = std::chrono::steady_clock::now();
    for (auto& [client_key, cs] : clients_) {
        if (!cs.pile_channel) continue;
        auto& channel = *cs.pile_channel;
        const auto found = loot_piles_.find(channel.actor);
        const auto state = character_states_.snapshot(client_key);
        if (found == loot_piles_.end() || found->second.pile.empty() || !state || state->dead || !loot_pile_in_range(cs, found->second)) {
            // As the crate's interrupted pick-up: ChannelingData finished and a callout; the pile stays as it is.
            if (found != loot_piles_.end()) send_pile_channeling(cs, client_key, found->second, emit::CargoActorCodec::kChannelFinished);
            const bool gone = found == loot_piles_.end() || found->second.pile.empty();
            send_trade_callout(cs, client_key, gone ? "There is nothing left to loot." : "The looting was interrupted.");
            spdlog::info("[LootPile] {}'s looting of {:#x} stops: {}", client_key, channel.actor,
                         gone ? "the pile is empty or gone" : !state || state->dead ? "the looter died" : "the looter walked out of reach");
            cs.pile_channel.reset();
            continue;
        }
        auto& entry = found->second;
        const emit::FIntrepidNetworkGUID ic{entry.actor.ObjectId + 6, entry.actor.ServerId, entry.actor.Randomizer};
        // One status update every 67 ms, unreliable, as the crate's (retail's ashes: ~72 ms, pkt143 on).
        const auto due = aoc::world::pickup_ticks_due(now - channel.started, channel.due - channel.started);
        while (channel.updates < due + 1) {
            ++channel.updates;
            send_pile_ic(cs, client_key, entry, emit::InteractableChannelCodec::ic_status(ic, Codec::channel_status(channel.updates)), false);
        }
        if (now < channel.due) continue;
        // Retail's end, one packet (no_steal pkt378-379): the 224, the IC's done word with the looter's pawn and h9
        // emptied, the looter's ChannelingData finished.
        send_loot_pile_payload(cs, cs.addr, client_key, entry);
        const auto pawn = pawn_reference(client_key);
        send_pile_ic(cs, client_key, entry,
                     emit::InteractableChannelCodec::ic_channel_clear(ic, Codec::channel_done_status(channel.updates),
                                                                      emit::FIntrepidNetworkGUID{pawn.object_id, pawn.server_id, pawn.randomizer}),
                     true);
        send_pile_channeling(cs, client_key, entry, emit::CargoActorCodec::kChannelFinished);
        spdlog::info("[LootPile] {} has looted for {:.1f} s: the window of {:#x} opens", client_key, Codec::kChannelSeconds, channel.actor);
        cs.pile_channel.reset();
    }
}

std::vector<aoc::net::PlayerPile::Window> GameServer::player_pile_windows(uint64_t actor) {
    std::vector<aoc::net::PlayerPile::Window> windows;
    for (auto& [key, other] : clients_) {
        const auto view = other.loot_pile_views.find(actor);
        if (view == other.loot_pile_views.end()) continue;
        windows.push_back({key, view->second.delivery.opened, view->second.dormant, view->second.interacting});
    }
    return windows;
}

void GameServer::tell_other_windows_of_take(const std::string& taker_key, const LootPileEntry& entry,
                                const aoc::protocol::emit::ItemStorageEventWire& remove) {
    namespace emit = aoc::protocol::emit;
    const auto parameters = emit::ItemStorageEventCodec::encode(remove);
    for (const auto& key : aoc::net::PlayerPile::remove_recipients(player_pile_windows(entry.actor.ObjectId), taker_key)) {
        auto* other = clients_.find(key);
        if (!other) continue;
        if (!send_controller_rpc(*other, other->addr, key, kClientReceiveStorageEvent, parameters))
            spdlog::warn("[LootPile] 236 Remove could not be sent to {}", key);
    }
}

void GameServer::send_player_pile_emptied(LootPileEntry& entry) {
    namespace emit = aoc::protocol::emit;
    for (const auto& key : aoc::net::PlayerPile::dormant_recipients(player_pile_windows(entry.actor.ObjectId))) {
        auto* other = clients_.find(key);
        if (!other) continue;
        const auto view = other->loot_pile_views.find(entry.actor.ObjectId);
        if (view == other->loot_pile_views.end() || !view->second.dormant) continue;
        if (!reopen_dormant_loot_view(*other, key, entry, view->second))
            spdlog::warn("[LootPile] the dormant view of {} could not be reopened for the emptied pile", key);
    }
    const auto update = emit::PlayerLootPileCodec::emptied_update(entry.actor);
    for (const auto& key : aoc::net::PlayerPile::emptied_recipients(player_pile_windows(entry.actor.ObjectId))) {
        auto* other = clients_.find(key);
        if (!other) continue;
        const auto channel = channel_for(*other, entry.actor.ObjectId, 0);
        if (!channel || !send_reliable_blocks(*other, other->addr, key, channel, update))
            spdlog::warn("[LootPile] the emptied update (188) could not be sent to {}", key);
    }
}

std::optional<bool> GameServer::reread_loot_pile_rows(uint64_t actor, const std::string& id) {
    const auto found = loot_piles_.find(actor);
    if (found == loot_piles_.end() || found->second.id != id || !found->second.stored) return std::nullopt;
    try {
        const auto row = loot_pile_store_.find(id);
        if (row) {
            found->second.pile = row->pile;
            refresh_loot_pile_rarity(found->second);
            return true;
        }
        spdlog::warn("[LootPile] {:#x} has no row any more; it expires", actor);
        found->second.expires_at = std::chrono::steady_clock::now();
        return false;
    } catch (const std::exception& ex) {
        spdlog::warn("[LootPile] {:#x} could not be read again from the database: {}", actor, ex.what());
        return std::nullopt;
    }
}

void GameServer::announce_pile_take(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const std::string& taker_id, LootPileEntry& entry, uint32_t slot,
                        const aoc::world::LootPileItem& item, bool now_empty, bool a_take) {
    namespace emit = aoc::protocol::emit;
    const bool player_pile = entry.pile.kind() == aoc::world::LootPileKind::Player;
    // A take that landed is logged where it is told, so the road whose answer was lost (handle_loot_request_element's catch) logs it as the other does.
    if (a_take && drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::PileTake, taker_id, "loot_pile", "", {{item.variant.item_id, item.quantity, item.quality, -1}});
    emit::StorageEventContainerWire target;
    target.storage = {entry.actor.ObjectId + 4, entry.actor.ServerId, entry.actor.Randomizer};
    target.slots.push_back({slot, item.quantity, item.instance_id});
    // The 236 Remove of this take on the pile's container: the taker's own list loses the item with it, and so does any other
    // window of a Player pile (below). It names the pile's slot instance, not the id the bag part carries.
    const auto removal = [&] {
        emit::ItemStorageEventWire remove;
        remove.event_type = static_cast<uint8_t>(emit::ItemStorageEventCodec::EventType::Remove);
        remove.item = aoc::net::PlayerPile::wire_item(item, fdatetime_now_ticks());
        remove.instigating_client = taker_id;
        remove.targets.push_back(target);
        return remove;
    };
    if (player_pile) {
        if (a_take) note_pile_take(client_key, entry.pile.owner_character_id());
        tell_other_windows_of_take(client_key, entry, removal());
        if (now_empty) send_player_pile_emptied(entry);
    }
    // status stays its default (14, ItemStorage_NumErrors = unset), as
    // every captured Remove/listener target shows.
    if (now_empty) {
        if (!send_controller_rpc(cs, addr, client_key, kClientRemoveListenerFromStorage,
                                 emit::ItemStorageEventCodec::encode_remove_listener(entry.actor)))
            spdlog::warn("[LootPile] 241 could not be sent to {}", client_key);
    } else {
        if (!send_controller_rpc(cs, addr, client_key, kClientReceiveStorageEvent,
                                 emit::ItemStorageEventCodec::encode(removal())))
            spdlog::warn("[LootPile] 236 Remove could not be sent to {}", client_key);
    }
    if (!now_empty) refresh_loot_pile_rarity(entry);
}

void GameServer::handle_loot_request_element(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                 const aoc::world::CharacterSnapshot& state,
                                 const aoc::protocol::emit::ItemStorageEventWire& request) {
    namespace emit = aoc::protocol::emit;
    auto* entry = find_loot_pile_by_container(request.source.storage.ObjectId);
    // A dead player takes nothing from a killed player's pile (the steal of docs/player-death-ashes.md R2) -- the 797 and the 796 both come here, so both are held back. Only
    // from that pile: an ordinary pile (a harvest's leftover, its harvester's alone) is taken from as it was before the ashes, dead or not.
    if (entry && entry->pile.kind() == aoc::world::LootPileKind::Player && refused_while_dead(cs, client_key, "take from a pile")) return;
    // A killed player's pile is anyone's to take from (PlayerPile::open_to_anyone); an ordinary pile is its harvester's alone.
    if (!entry || (!aoc::net::PlayerPile::open_to_anyone(entry->pile) && entry->pile.owner_character_id() != state.identity.id) ||
        request.source.slots.size() != 1) {
        spdlog::info("[LootPile] {} sent a loot take for a container it does not own -- ignored", client_key);
        return;
    }
    if (entry->pile.kind() == aoc::world::LootPileKind::Player && entry->pile.owner_corrupted()) {
        const auto verdict = corrupted_pile_verdict(cs, state.identity.id, *entry);
        if (verdict != aoc::pvp::CorruptedPileVerdict::Allowed) {
            send_expiring_callout(cs, addr, client_key,
                                  verdict == aoc::pvp::CorruptedPileVerdict::BlockedOwnerOrAlly
                                      ? "You cannot loot a Corrupted ally's dropped items."
                                      : "This Corrupted loot pile is reserved for the bounty hunter.");
            spdlog::info("[LootPile] {} blocked from taking from Corrupted pile {} ({})", client_key, entry->id,
                         verdict == aoc::pvp::CorruptedPileVerdict::BlockedOwnerOrAlly ? "owner/ally" : "killer priority");
            return;
        }
    }
    // Nothing is taken from someone else's ashes while the looter's channel on them still runs (#1641).
    if (cs.pile_channel && cs.pile_channel->actor == entry->actor.ObjectId) {
        spdlog::info("[LootPile] {} sent a loot take for {:#x} before its channel ended -- ignored", client_key, entry->actor.ObjectId);
        return;
    }
    // Range gate (review round 2, fix 4), same radius field 78 uses. A take from out of reach also shuts the window
    // it came from (241 on the pile, #1642): one still up after the interaction's timeout, which the tick's
    // walked-out-of-reach close no longer watches, closes at the latest here.
    if (!loot_pile_in_range(cs, *entry)) {
        spdlog::info("[LootPile] {} sent a loot take for a pile out of range -- refused, its window closed", client_key);
        if (!send_controller_rpc(cs, addr, client_key, kClientRemoveListenerFromStorage,
                                 emit::ItemStorageEventCodec::encode_remove_listener(entry->actor)))
            spdlog::warn("[LootPile] 241 (take out of reach) could not be sent to {}", client_key);
        const auto view = cs.loot_pile_views.find(entry->actor.ObjectId);
        if (view != cs.loot_pile_views.end()) view->second.interacting = false;
        return;
    }
    const auto& reference = request.source.slots[0];
    const auto occupied = entry->pile.items().find(reference.slot);
    if (occupied == entry->pile.items().end() || occupied->second.instance_id != reference.instance_id) {
        spdlog::info("[LootPile] {} named slot {} but it is not what is there -- ignored", client_key, reference.slot);
        return;
    }
    // Grant exactly what the reference asks for, not the whole slot: every
    // captured full take has the ref qty equal the ItemData qty
    // (captured_loot_request_797_pkt169.meta.txt:15,17,29-30;
    // captured_loot_request_796_live_2237a.meta.txt:30,33), and the one
    // partial take asks for less (2237b: ref 3 of 5), so a ref asking
    // for more than the slot holds is a stale client view, rejected rather
    // than clamped -- the client's own targets sum to the ref qty
    // (797_pkt169:25-31), so clamping would grant a quantity it planned no
    // targets for.
    if (reference.quantity == 0 || reference.quantity > occupied->second.quantity) {
        spdlog::info("[LootPile] {} asked for {} of {} -- ignored", client_key, reference.quantity,
                    occupied->second.quantity);
        return;
    }
    auto item = occupied->second; // copy: `take` below may erase or shrink the slot
    item.quantity = reference.quantity;
    const bool player_pile = entry->pile.kind() == aoc::world::LootPileKind::Player;
    if (player_pile && item.instance && aoc::balance::corruption_drop_return_block_enabled() &&
        aoc::pvp::corrupted_drop_return_blocked(item.instance->custom_data, cs.account, true)) {
        send_expiring_callout(cs, addr, client_key, "You cannot reclaim an item dropped while Corrupted.");
        spdlog::info("[LootPile] {} blocked from taking Corrupted-dropped item {} from pile {}", client_key,
                     item.instance_id, entry->id);
        return;
    }
    const uint32_t slot_quantity = occupied->second.quantity;
    const uint64_t pile_actor = entry->actor.ObjectId;
    const std::string pile_row_id = entry->id;
    // What the take is to do to the pile, for judging it from the rows if its answer is lost: it empties the pile when it takes the last slot whole.
    const bool would_empty = entry->pile.items().size() == 1 && reference.quantity == slot_quantity;
    // How far the take got, for a failure to be judged by (audit ECON-02): its save's transaction reached the companion (only then can a COMMIT go out), its
    // grant committed (with_companion returned), the pile in memory took the item and was told of, and the id the taker's bags hold for it once it is through.
    bool companion_ran = false;
    bool grant_committed = false;
    bool pile_took = false;
    bool take_told = false;
    std::string take_planned_id;
    uint64_t held_before = 0;  // how much of the item's variant the taker carried before the take
    try {
        const auto before = inventory_repository().load(state.identity.id);
        if (!before) throw std::invalid_argument("No inventory to grant into");
        // A new stack, not onto one held (`top_up` false): retail's client
        // plans a loot take's cells, and its captured takes went to a new cell
        // beside an equal stack (docs/inventory-domain.md "Grants top up an
        // equal stack"). A resource joins an equal stack only when its bags
        // have no cell free.
        //
        // The pile's rows change in the transaction that grants the item (the inventory save's companion), so the item is granted
        // and gone from the pile, or neither -- a crash between two commits duplicated it. The pile itself is staged on a copy and
        // takes the item for real once the commit is through.
        auto staged_pile = entry->pile;
        const auto taken = staged_pile.take(reference.slot, reference.instance_id, state.identity.id, reference.quantity);
        const bool now_empty = staged_pile.empty();
        const auto left = staged_pile.items().find(reference.slot);
        const uint32_t quantity_left = left == staged_pile.items().end() ? 0 : left->second.quantity;
        std::optional<aoc::items::InventorySnapshot> after;
        // The instance ids (migration 133 registers the pile items): a take that empties the slot hands the bag the pile's own id -- the pile row goes in
        // the same transaction -- and a partial take mints a new id, booked as made from the pile's. grant_item draws its id once (equipment_service.cpp
        // grant_item: `new_id()` for the item, plan_room's single stack uses it), so the first draw is the planned one and any later draw is a plain fresh id.
        const bool slot_emptied = quantity_left == 0;
        const std::string planned_id = slot_emptied ? item.instance_id : random_item_instance_id();
        take_planned_id = planned_id;
        held_before = aoc::net::PlayerPile::carried_of_variant(*before, item.variant);
        bool planned_drawn = false;
        const auto mint = [&]() -> std::string {
            if (planned_drawn) return random_item_instance_id();
            planned_drawn = true;
            return planned_id;
        };
        aoc::storage::pg::ItemTag take_tag{aoc::storage::pg::ItemReason::PileTake};
        if (!slot_emptied) take_tag.from.emplace(planned_id, item.instance_id);
        postgres_inventory().with_companion(
            [&, pile_id = entry->id, slot = reference.slot, stored = entry->stored](aoc::storage::pg::Session& session) {
                // The taker's commit gate, held to the COMMIT: a read of the bags after a lost answer (resync_after_commit) cannot pass a COMMIT still in flight.
                // A failure before it returned never sent a COMMIT (inventory_repository.h), so only then can one have gone out.
                aoc::items::PostgresInventoryRepository::lock_commit(session, state.identity.id);
                companion_ran = true;
                // A pile without rows (its save failed, or an ashes pile of nothing) has none to change.
                if (!stored) return;
                // A slot taken empty is `remove_item`; a partial take is `set_item_quantity` (the same slot and instance with the
                // remainder); a take that empties the pile removes the whole row after it. The slot is checked against the count memory
                // holds (LootPileRowsDiffer otherwise), so a row that is not what memory says fails the transaction, and the grant with it.
                if (quantity_left) aoc::storage::pg::LootPileStore::set_item_quantity(session, pile_id, slot, slot_quantity, quantity_left);
                else aoc::storage::pg::LootPileStore::remove_item(session, pile_id, slot, slot_quantity);
                if (now_empty) aoc::storage::pg::LootPileStore::remove(session, pile_id);
            },
            [&] {
                postgres_inventory().with_reason(take_tag, [&] {
                    if (player_pile) {
                        // A killed player's items keep their GUID and state into the bag (`place_item`, never `grant_item`, which mints
                        // a new item); a part split off a stack is a new instance, so one GUID is never in the pile and a bag at once.
                        // A stackable item with no state of its own (a material, a scroll) first tops up the stacks the taker holds, as a
                        // mob's loot does, and the Add that tells the client carries the stack's new quantity (`PlayerPile::receive`);
                        // gear and anything with durability, enchantment or crate state is placed whole.
                        const auto carried = aoc::net::PlayerPile::carried_item(taken, slot_quantity, mint);
                        after.emplace(aoc::net::PlayerPile::receive(equipment_service(), design_catalogs().definitions, state.identity.id,
                                                                    state.identity.class_name, *before, carried,
                                                                    mint).inventory);
                        return;
                    }
                    after.emplace(equipment_service().grant_item(
                        state.identity.id, state.identity.class_name, before->backpack_capacity, item.variant.item_id,
                        item.quantity, std::nullopt, mint, fdatetime_now_ticks(),
                        item.quality, std::nullopt, /*top_up=*/false).inventory);
                });
            });
        grant_committed = true;
        aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}
            .apply(state.identity.id, *after);
        // `take` happens here, before any of the three reply messages go
        // out -- the pile's own bookkeeping (and `now_empty`, which the
        // reply order below depends on) has to reflect the take before
        // anything is built from it, not after.
        entry->pile.take(reference.slot, reference.instance_id, state.identity.id, reference.quantity);
        pile_took = true;

        // The take is through (committed above, the pile has taken the item), and only now does anyone else hear of it: a take the pile refused or the
        // bags could not hold threw before this point and reaches none of them.
        announce_pile_take(cs, addr, client_key, state.identity.id, *entry, reference.slot, item, now_empty);
        take_told = true;
        send_storage_change(cs, addr, client_key, *before, *after, "", "LootPile", true);
        const auto actor = entry->actor.ObjectId;
        if (now_empty && player_pile) {
            // The pile stays, Empty, until it expires (its row went in the take's transaction); the taker's window is done with it,
            // so the tick closes the channel to dormancy.
            const auto view = cs.loot_pile_views.find(actor);
            if (view != cs.loot_pile_views.end()) {
                view->second.interacting = false;
                view->second.close_at = std::chrono::steady_clock::now();
            }
        } else if (now_empty) {
            // Destroyed right away, not deferred to the next tick -- no
            // evidenced ALootPile emptied update exists to update it in
            // place with (`destroy_loot_pile`'s own comment), and fix 3's
            // "no ghost reopens to newcomers" still applies either way.
            destroy_loot_pile(actor, *entry);
        }
        spdlog::info("[LootPile] {} takes {} x{} from pile {:#x}", state.identity.name,
                    item.variant.item_id, item.quantity, actor);
        // A gathered material taken from its overflow pile counts as gathered
        // for the story quests (story_quests.inl story_items_changed).
        story_items_changed(cs, client_key, "loot pile taken", {item.variant.item_id});
    } catch (const aoc::items::EquipmentService::NoRoom&) {
        // No reply at all -- the ashes capture's own unfit element gets
        // nothing, and the item stays put.
        spdlog::info("[LootPile] {} has no room for {} -- left in the pile", state.identity.name, item.variant.item_id);
    } catch (const aoc::storage::pg::LootPileRowsDiffer& ex) {
        // The pile's rows are not what memory says (a take whose outcome was lost, a row swept at its expiry): the transaction was taken back whole,
        // nothing was granted, and memory is made to agree with the rows.
        spdlog::warn("[LootPile] Grant from pile to {} refused, the pile's rows differ from memory: {}", client_key, ex.what());
        reread_loot_pile_rows(pile_actor, pile_row_id);
    } catch (const std::exception& ex) {
        spdlog::warn("[LootPile] Grant from pile to {} failed: {}", client_key, ex.what());
        // A failure that does not say nothing was committed (a connection that died around the COMMIT) may have stored the grant and the pile's rows both:
        // the taker's bags and the pile are read again, so memory is never left on a guess. A failure after the commit returned is past that question.
        if (grant_committed || !aoc::net::CharacterPersistence::nothing_committed(ex)) {
            // A memory-only pile's untold take reads the bags once, behind the commit gate (settle_memory_only_take); an ungated read first would be thrown away.
            const auto settling = loot_piles_.find(pile_actor);
            const bool gated_read = !take_told && settling != loot_piles_.end() && settling->second.id == pile_row_id && !settling->second.stored;
            if (!gated_read) postgres_inventory().resync(state.identity.id);
            cs.equipment_restore_sent = false;  // the containers go out again on the next heartbeat
            if (take_told) return;  // the take was through and told before the failure: told once, and its rows are not read (an emptied pile's are gone)
            const auto rows = reread_loot_pile_rows(pile_actor, pile_row_id);
            const auto landed = loot_piles_.find(pile_actor);
            if (landed == loot_piles_.end() || landed->second.id != pile_row_id) return;
            // A memory-only pile has no rows to say whether the take landed, and none to refuse a retry (audit ECON-02): it is settled on its own road.
            if (!landed->second.stored) {
                settle_memory_only_take(cs, addr, client_key, state.identity.id, landed->second, reference.slot, item, would_empty, companion_ran, grant_committed,
                                        pile_took, take_planned_id, held_before);
                return;
            }
            // The rows say whether this take is the one that landed: its slot gone, or shrunk by what it asked for. A take that did is a take like any whose answer arrived -- its
            // taker is flagged and the windows told (the bags are on their way by the heartbeat above); left unsaid, a pile's thief would go unflagged and its other windows keep the item.
            if (aoc::net::PlayerPile::take_landed(landed->second.pile, rows, reference.slot, slot_quantity, reference.quantity, would_empty)) {
                announce_pile_take(cs, addr, client_key, state.identity.id, landed->second, reference.slot, item, would_empty);
                // The bags were read again above: a gathered material taken from the pile counts for the story quests as on the other road.
                story_items_changed(cs, client_key, "loot pile taken", {item.variant.item_id});
            }
        }
    }
}

void GameServer::handle_loot_request(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                         const uint8_t* data, size_t bit_count, size_t pos) {
    namespace emit = aoc::protocol::emit;
    std::vector<emit::ItemStorageEventWire> events;
    try { events = emit::ItemStorageEventCodec::decode_loot_request(data, bit_count, pos); }
    catch (const std::exception& ex) { spdlog::warn("[LootPile] Undecodable 797 from {}: {}", client_key, ex.what()); return; }
    if (events.empty()) {
        // ItemEvents omitted (Send bit 0) -- a take attempted with full bags
        // sends exactly this (live, 2026-09-23); nothing to grant, nothing
        // to reply with.
        spdlog::debug("[LootPile] {} sends a 797 with no events -- nothing to do", client_key);
        return;
    }
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    for (const auto& request : events) handle_loot_request_element(cs, addr, client_key, *state, request);
}

void GameServer::handle_loot_request_single(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const size_t end = pos + static_cast<size_t>(payload_bits);
    size_t cursor = pos;
    emit::ItemStorageEventWire request;
    try {
        request = emit::ItemStorageEventCodec::decode(data, end, cursor);
    } catch (const std::exception& ex) {
        // Send bit 0, or anything undecodable: nothing to do, same as an
        // empty 797. Mirrors 797's own "Undecodable" wording
        // (`handle_loot_request` above) -- warn, not debug: an RPC this
        // server does not fully understand yet failing to decode is worth
        // seeing, not hiding.
        spdlog::warn("[LootPile] Undecodable 796 from {}: {}", client_key, ex.what());
        return;
    }
    if (cursor != end)
        // `decode` is bounded by `end` (an overrun throws, caught above),
        // so this can only fire when the decoder stopped short of the
        // payload's own declared end, i.e. a 796 shaped unlike both
        // fixtures. Both numbers logged payload-relative (from `pos`), not
        // as raw bit offsets into `data`.
        spdlog::warn("[LootPile] 796 from {} decoded {} of {} payload bits -- a shape the fixtures do not cover",
                    client_key, cursor - pos, payload_bits);
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    handle_loot_request_element(cs, addr, client_key, *state, request);
}

void GameServer::handle_loot_close(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                       size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    const size_t end = pos + static_cast<size_t>(payload_bits);
    if (pos >= end || !ue5::read_bits(data, data_len, pos, 1)) { spdlog::info("[LootPile] {} sends 439 ServerCloseLoot (no target)", client_key); return; }
    if (pos + 128 > end) return;
    const auto loot_actor = emit::read_intrepid_guid(data, data_len, pos);
    spdlog::info("[LootPile] {} sends 439 ServerCloseLoot for {:#x}", client_key, loot_actor.ObjectId);
    const auto view_it = cs.loot_pile_views.find(loot_actor.ObjectId);
    if (view_it != cs.loot_pile_views.end() && view_it->second.interacting) {
        view_it->second.interacting = false;
        view_it->second.close_at = std::chrono::steady_clock::now();
    }
}

void GameServer::settle_memory_only_take(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const std::string& taker_id, LootPileEntry& entry,
                                         uint32_t slot, const aoc::world::LootPileItem& item, bool would_empty, bool companion_ran, bool grant_committed,
                                         bool pile_took, const std::string& planned_id, uint64_t held_before) {
    // The take is known through when its commit returned, or when the taker's bags, read again behind the take's commit gate (the companion's lock_commit, so a
    // COMMIT still in flight cannot land after the read), show the grant; a gated read that does not show it proves the transaction ended without it, and memory
    // keeps the item. A gate still held, or a read that fails, leaves it unread: forfeit, never paid twice.
    using GrantRead = aoc::net::PlayerPile::GrantRead;
    auto grant = grant_committed ? GrantRead::Seen : GrantRead::Unread;
    if (!grant_committed && companion_ran) {
        try {
            if (postgres_inventory().resync_after_commit(taker_id)) {
                const auto bags = postgres_inventory().load(taker_id);
                if (bags) grant = aoc::net::PlayerPile::bags_show_grant(*bags, planned_id, item.variant, held_before, item.quantity) ? GrantRead::Seen : GrantRead::NotSeen;
            } else {
                spdlog::warn("[LootPile] {}'s bags are still being written after a take from {:#x}; the grant is not seen", client_key, entry.actor.ObjectId);
            }
        } catch (const std::exception& read) {
            spdlog::warn("[LootPile] {}'s bags could not be read again after a take from {:#x}: {}", client_key, entry.actor.ObjectId, read.what());
        }
    }
    const auto verdict = aoc::net::PlayerPile::lost_take(companion_ran, grant);
    if (verdict == aoc::net::PlayerPile::LostTake::NotLanded) return;  // no COMMIT landed: memory keeps the item, a retry is a first try
    // Landed or Forfeit: the pile gives the item up, whichever it was -- nothing stored would refuse a retry that paid it twice.
    if (!pile_took) {
        try {
            entry.pile.take(slot, item.instance_id, taker_id, item.quantity);
        } catch (const std::exception& take) {
            spdlog::error("[LootPile] {} ({:#x}) could not give up slot {} after a take of unknown outcome, so it ends: {}", entry.id, entry.actor.ObjectId, slot,
                          take.what());
            entry.expires_at = std::chrono::steady_clock::now();  // a pile memory cannot vouch for is never paid from again
            return;
        }
    }
    // An emptied ordinary pile ends on the next tick; a Player pile stays, Empty, until it expires (as on the road whose answer arrived).
    if (would_empty && entry.pile.kind() != aoc::world::LootPileKind::Player) entry.expires_at = std::chrono::steady_clock::now();
    if (verdict == aoc::net::PlayerPile::LostTake::Landed) {
        // A take like any whose answer arrived: the taker flagged, the windows told, the story quests counted (the bags are on their way by the resync).
        announce_pile_take(cs, addr, client_key, taker_id, entry, slot, item, would_empty);
        story_items_changed(cs, client_key, "loot pile taken", {item.variant.item_id});
        return;
    }
    // Forfeit: the windows lose the item, but it is not logged as taken and no one is flagged a thief on a guess.
    spdlog::warn("[LootPile] {} x{} forfeited from memory-only pile {} ({:#x}): the take by {} had an unknown outcome and its grant was not seen", item.variant.item_id,
                 item.quantity, entry.id, entry.actor.ObjectId, client_key);
    announce_pile_take(cs, addr, client_key, taker_id, entry, slot, item, would_empty, /*a_take=*/false);
}
