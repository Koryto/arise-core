// Included inside GameServer (game_server.h), after warehouse.inl.
//
// Claim to Warehouse at a processing station (docs/warehouse.md "Claim to Warehouse"), both pipelines: the starting places' stations
// (processing_jobs.inl) and the town and plot benches (features/crafting/net/processing_jobs.cpp, through StationCraftRelay).
//
// * A processing station's F lists the station's node's warehouse for the connection, as retail's does (ranger pkt110: the node's
//   components created on the pawn and listed in OwnerInfo 69/70/71/74; six captures: bReadOnly 0 on the tabs that exist). The client's
//   claim dialog locks its Warehouse button unless the goods fit the tabs OwnerInfo lists (UpdateButtonLocks protocol-ref, Fit protocol-ref),
//   so without it no Claim to Warehouse is ever sent (none was, in 341 logs). `list_station_warehouse`; off with AOC_PROCESSING_WAREHOUSE=off.
// * The player walks away from that station: bReadOnly 1 on the tabs and the crate tab, the lists kept (tank 175031 pkt690). Retail's
//   distance is UNKNOWN; 1000 cm is the starting places' claim reach. `settle_station_warehouse`.
// * An 842 with bWarehouse 1: the job's ItemRolls into the listed warehouse by the client's own placement (WarehouseService::plan_claim),
//   stored in ONE transaction with the job row's delete, which must find its row. `processing_warehouse_claim`; the pipelines send retail's
//   299, 240s and XP after it.

/// How far from the processing station that listed the warehouse the player may stand before its tabs go read-only again: OURS (retail's is
/// not captured), the starting places' claim reach (processing_jobs.inl, handle_processing_request).
static constexpr double kStationWarehouseReachCm = 1000;

/// "Verra_RVR_Winstead (0x62d024b45678)": a warehouse node as the log names it.
std::string station_warehouse_node_text(uint64_t node) {
    const auto* record = warehouse_catalog_ ? warehouse_catalog_->node(node) : nullptr;
    const auto name = record ? record->name : city_node_catalog().label(static_cast<int64_t>(node));
    return name.empty() ? fmt::format("{:#x}", node) : fmt::format("{} ({:#x})", name, node);
}

/// A processing station's window (192) went out to `key` at `node`, the station standing `at`: the node's warehouse is listed for Claim to
/// Warehouse (WarehouseService::list_at_station). Nothing when the setting is off or the warehouse is not running.
void list_station_warehouse(ClientState& cs, const std::string& key, uint64_t node, const std::array<double, 3>& at) {
    auto* service = warehouse();
    if (!service || !station_warehouse_listing_) return;
    if (cs.warehouse_creations == 0) service->forget(key);  // a new handshake's client holds no component of an older session
    using Listing = aoc::net::world_state::WarehouseService::StationListing;
    const auto where = station_warehouse_node_text(node);
    switch (service->list_at_station(key, static_cast<int64_t>(node), at)) {
        case Listing::Listed:
            spdlog::info("[Warehouse] {} opens a processing station at {}: its warehouse is listed for Claim to Warehouse", key, where);
            return;
        case Listing::Already:
            spdlog::info("[Warehouse] {} opens a processing station at {}: its warehouse is listed already", key, where);
            return;
        case Listing::NoWarehouse:
            spdlog::info("[Warehouse] {} opens a processing station at {}, which has no warehouse definition: nothing listed, Warehouse stays locked",
                         key, where);
            return;
        case Listing::Unread:
            spdlog::warn("[Warehouse] {} opens a processing station at {}: what the character keeps there could not be read, nothing listed", key,
                         where);
            return;
        case Listing::ClerkOpen:
            spdlog::info("[Warehouse] {} opens a processing station at {}: a Storage Clerk's or a chest's window is open and stays the "
                         "warehouse a claim goes to", key, where);
            return;
        case Listing::NotSent:
            spdlog::warn("[Warehouse] {} opens a processing station at {}: its warehouse was not listed (no component GUID left, or the send "
                         "failed); Warehouse stays locked", key, where);
            return;
    }
}

/// Every pass: once the player stands past kStationWarehouseReachCm from the processing station that listed its warehouse (or where it
/// stands is not known), the tabs go read-only again (WarehouseService::leave_station).
void settle_station_warehouse(const ClientState& cs, const std::string& key) {
    if (!warehouse_service_) return;
    const auto at = warehouse_service_->station_of(key);
    if (!at || aoc::anticheat::within_reach(cs.position_current, *at, kStationWarehouseReachCm)) return;
    warehouse_service_->leave_station(key);
    spdlog::info("[Warehouse] {} walks away from the processing station that listed its warehouse: its tabs are read-only again, the lists "
                 "kept", key);
}

/// The door both pipelines claim to the warehouse through: `lines` (the job's ItemRolls, in roll order) planned into the connection's listed
/// warehouse, then stored in ONE transaction -- `delete_job` (the job row's delete, which throws std::logic_error when the row is not there)
/// before every changed container's WarehouseStore::replace_container (which refuses rows that are not the copy planned on) -- so the goods are
/// in the warehouse and the job gone, or neither. `station_node`: the node of the station; the goods go into its warehouse or nowhere (an open
/// Storage Clerk's window aside, WarehouseService::plan_claim). Nothing is sent: the caller sends the 299 first, then `batches`, then the XP
/// (retail's order, red ink pkt694-699).
aoc::world::WarehouseClaimResult processing_warehouse_claim(const std::string& key, const std::vector<aoc::world::WarehouseClaimLine>& lines,
                                                            int64_t station_node,
                                                            const std::function<void(aoc::storage::pg::Session&)>& delete_job) {
    using Outcome = aoc::world::WarehouseClaimResult::Outcome;
    using Status = aoc::net::world_state::WarehouseService::ClaimDeposit::Status;
    aoc::world::WarehouseClaimResult result;
    auto* service = warehouse();
    if (!service) {
        result.why = "the warehouse service is off (design/warehouses.json could not be read)";
        return result;
    }
    const auto id = warehouse_character_id(key);
    if (id.empty()) {
        result.outcome = Outcome::Failed;
        result.why = "the character is not in the world";
        return result;
    }
    std::vector<aoc::items::ItemInstance> stacks;
    std::vector<uint32_t> quantities;
    try {
        for (const auto& line : lines) {
            stacks.push_back(equipment_service().crafted_stack(line.item, line.quantity, line.quality, line.created));
            quantities.push_back(line.quantity);
        }
    } catch (const std::exception& ex) {
        result.outcome = Outcome::Failed;
        result.why = std::string("a roll cannot be made: ") + ex.what();
        return result;
    }
    const auto deposit = service->plan_claim(key, station_node, stacks);
    if (deposit.status != Status::Planned) {
        result.outcome = deposit.status == Status::NoRoom ? Outcome::NoRoom : Outcome::Unavailable;
        result.why = deposit.why;
        return result;
    }
    try {
        auto session = config_.require_database().session();
        aoc::storage::pg::Transaction transaction(session);
        delete_job(session);
        for (const auto& change : deposit.changes)
            aoc::storage::pg::WarehouseStore::replace_container(session, id, change.store, change.record, change.before, change.after);
        transaction.commit();
    } catch (const std::exception& ex) {
        const bool rolled_back = aoc::net::CharacterPersistence::nothing_committed(ex);
        // Rows that were not the copy planned on (another writer) leave that copy stale, and an outcome that cannot be told may have stored
        // the claim: the warehouse session is forgotten either way, as Pack Crates forgets it, and the next listing reads the database.
        if (!rolled_back || dynamic_cast<const aoc::storage::pg::VehicleWriteRefused*>(&ex)) service->forget(key);
        result.outcome = rolled_back ? Outcome::Failed : Outcome::Unknown;
        result.why = std::string(rolled_back ? "the claim was not stored: " : "the claim ENDED IN DOUBT (it may have committed): ") + ex.what();
        return result;
    }
    service->adopt_claim(key, deposit);
    result.outcome = Outcome::Done;
    result.node = deposit.node;
    for (const auto& placed : deposit.placements) {
        result.given.emplace_back(placed.item, placed.count, placed.quality);
        result.where += fmt::format("{}{} x{} {} {} {:#x} slot {}", result.where.empty() ? "" : ", ", item_display_name(placed.item), placed.count,
                                    placed.joined ? "onto the stack in" : "in", placed.chunk ? "chunk" : "tab", placed.record, placed.slot);
    }
    if (deposit.node != station_node)  // only with a Storage Clerk's or a chest's window open over that node (plan_claim)
        result.where += fmt::format(" (the open window's warehouse, not the station's node {:#x})", static_cast<uint64_t>(station_node));
    // The events, built only now: the 240 Adds of each changed container, the instigator the character (as every claim's), batched one a roll a
    // container, the last roll first (pkt695 then pkt698), a roll's containers in the order its stacks went in (R14; plan_claim's `order`).
    std::vector<aoc::world::WarehouseClaimChange> changes;
    for (const auto& change : deposit.changes) changes.push_back({{change.guid, 0, 0}, change.before, change.after});
    const std::string instigator = aoc::protocol::emit::CharacterGuidCodec::parse(id) ? id : "";
    try {
        const auto events = aoc::world::warehouse_claim_events(changes, instigator, [this](const aoc::protocol::emit::PlainItemWireState& item, uint8_t type) {
            return loot_toast(item, type);
        });
        result.batches = aoc::world::processing_claim_batches(events, deposit.made, quantities, deposit.order);
    } catch (const std::exception& ex) {
        // Stored, so the claim stands: the changed containers' payloads go again instead.
        spdlog::warn("[Warehouse] What {}'s claim put into the warehouse cannot be told as storage events ({}); the containers' payloads go again",
                     key, ex.what());
        result.batches.clear();
        service->resend_payloads(key, deposit);
    }
    return result;
}
