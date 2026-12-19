// Included inside GameServer (game_server.h), after citizenship.inl.
//
// A node's Storage Clerk (docs/warehouse.md): the server's side of IWarehouseSink (WarehouseRelay, game_server.h) and the
// entrances -- the dialogue's AR_ServiceNPC_WarehouseClerk (dialogue.inl), the client's 1012 / 814 / 754 / 755 / 440 and the
// pawn's 158 / 177 (dispatch_client_rpcs) and the 808 storage events naming a warehouse component
// (game_server_inventory.inl). The decisions are features/warehouse/net/warehouse_service.h; this file is the sends, the
// database and the inventory. Replay mode never builds the service: every entrance checks it exists, or native mode.

/// The service, built on first use; null (and a warning) when design/warehouses.json cannot be read.
aoc::net::world_state::WarehouseService* warehouse() {
    if (warehouse_service_) return &*warehouse_service_;
    const auto path = config_.design_directory / "warehouses.json";
    try {
        warehouse_catalog_.emplace(aoc::world::WarehouseCatalog::load(path.string()));
    } catch (const std::exception& ex) {
        spdlog::warn("[Warehouse] {} could not be read ({}); the Storage Clerk is off", path.string(), ex.what());
        return nullptr;
    }
    warehouse_catalog_->resolve_specialized_tabs(design_catalogs().definitions);  // the grid and stack modifiers of each kind come from its override item
    // Where a town's Cargo tab opens: retail's gates, or every level (AOC_WAREHOUSE_CARGO_LEVEL=any, this server's own choice; docs/dev-settings.md).
    const auto cargo = aoc::net::world_state::cargo_level_of(aoc::config::dev_settings::choice("AOC_WAREHOUSE_CARGO_LEVEL"));
    // The rank a citizen's storage expansions are judged at: its own, as retail's data says, or at least Commoner
    // (AOC_WAREHOUSE_CITIZEN_RANK=commoner, this server's rule before round 10; docs/dev-settings.md).
    const auto citizen_rank = aoc::net::world_state::citizen_rank_of(aoc::config::dev_settings::choice("AOC_WAREHOUSE_CITIZEN_RANK"));
    // Whether a processing station's F lists its node's warehouse, so the claim dialog's Warehouse unlocks (AOC_PROCESSING_WAREHOUSE, processing_warehouse.inl).
    station_warehouse_listing_ = aoc::config::dev_settings::choice("AOC_PROCESSING_WAREHOUSE") != "off";
    warehouse_service_.emplace(*warehouse_catalog_, warehouse_relay_, &design_catalogs().definitions, cargo, citizen_rank);
    // Whether a delete from a tab, a chunk or the crate tab removes the stack (AOC_WAREHOUSE_DELETE, docs/warehouse.md section 4 "Deleting").
    warehouse_service_->set_deletes(aoc::config::dev_settings::choice("AOC_WAREHOUSE_DELETE") != "off");
    spdlog::info("[Warehouse] {} nodes with a warehouse, read from {}; a town's Cargo tab opens {}; a citizen's storage expansions open at {}; a processing station's F {}; {}",
                 warehouse_catalog_->node_count(), path.string(),
                 cargo == aoc::net::world_state::CargoLevel::Any ? "at every node level (AOC_WAREHOUSE_CARGO_LEVEL=any, not retail)"
                                                                  : "where retail's gate opens it (DefaultCargoTab from Village)",
                 citizen_rank == aoc::net::world_state::CitizenRank::Commoner ? "Commoner at least (AOC_WAREHOUSE_CITIZEN_RANK=commoner, not retail)"
                                                                              : "its own reputation rank, as retail's",
                 station_warehouse_listing_ ? "lists its node's warehouse for Claim to Warehouse, as retail's does"
                                            : "lists nothing (AOC_PROCESSING_WAREHOUSE=off): Claim to Warehouse stays locked",
                 warehouse_service_->deletes() ? "a delete from a tab, a chunk or the crate tab removes the stack, as retail's does"
                                               : "deletes are refused (AOC_WAREHOUSE_DELETE=off)");
    // Whether a crate's delete is refused while the Caravan Master's window is open (AOC_WAREHOUSE_CRATE_DELETE, the user's decision of 2026-10-30, not retail's).
    warehouse_service_->set_crate_guard(aoc::config::dev_settings::choice("AOC_WAREHOUSE_CRATE_DELETE") != "retail");
    if (warehouse_service_->deletes())
        spdlog::info("[Warehouse] {}", warehouse_service_->crate_guard() ? "no crate is deleted while the Caravan Master's window is open (AOC_WAREHOUSE_CRATE_DELETE=guarded, not retail's rule)"
                                                                        : "a crate is deleted whatever window is open (AOC_WAREHOUSE_CRATE_DELETE=retail)");
    return &*warehouse_service_;
}

aoc::storage::pg::WarehouseStore& warehouse_store() {
    if (!warehouse_store_) warehouse_store_.emplace(config_.require_database());
    return *warehouse_store_;
}

std::string warehouse_character_id(const std::string& key) {
    const auto state = character_states_.snapshot(key);
    return state ? state->identity.id : std::string{};
}

std::array<uint32_t, 4> warehouse_player_guid(const std::string& key) {
    return aoc::protocol::emit::CharacterGuidCodec::parse(warehouse_character_id(key)).value_or(std::array<uint32_t, 4>{});
}

bool warehouse_citizen_of(const std::string& key, uint64_t node) {
    const auto roles = stored_.node_roles(warehouse_character_id(key));
    return roles.citizen == static_cast<int64_t>(node) || roles.mayor == static_cast<int64_t>(node);
}

/// The character's reputation rank at the node (node_reputations_: read at login, never per window).
uint8_t warehouse_reputation_rank(const std::string& key, uint64_t node) {
    const auto id = warehouse_character_id(key);
    return id.empty() ? uint8_t{0} : node_reputations_.rank(id, static_cast<int64_t>(node));
}

/// Whether the connection has a component GUID left in the player block's range past the abilities'.
bool warehouse_can_mint_component(const std::string& key) const {
    const auto* cs = clients_.find(key);
    return cs && cs->warehouse_creations < kWarehouseComponentSlots;
}

/// A component GUID of the player block's range past the abilities' (base + 128..255, even only: dynamic ids). The slot test is
/// warehouse_can_mint_component's alone, the one WarehouseService::on_specialize asks before it touches the store: it is false for
/// a connection that is gone, so the lookup below is never null. test_atomic_call_sites pins that the constant stands in one place.
uint64_t warehouse_mint_component(const std::string& key) {
    if (!warehouse_can_mint_component(key)) return 0;
    auto* cs = clients_.find(key);
    return allocate_player_block(key).base + kWarehouseComponentOffset + 2 * cs->warehouse_creations++;
}
static constexpr uint64_t kWarehouseComponentOffset = 128, kWarehouseComponentSlots = 64;

bool warehouse_send_components(const std::string& key, const aoc::net::world_state::WarehouseComponentDelivery& delivery) {
    namespace emit = aoc::protocol::emit;
    auto* cs = clients_.find(key);
    if (!cs) return false;
    if ((!delivery.tabs.empty() || !delivery.chunks.empty()) && !cs->warehouse_classes_exported) {
        std::vector<emit::ExportEntry> entries;
        entries.push_back(emit::WarehouseComponentCodec::tab_class_export());
        entries.push_back(emit::WarehouseComponentCodec::chunk_class_export());
        emit::BunchWriter exports;
        emit::PackageMapExporter::write_export_section(exports, entries);
        if (!send_export_bunch(*cs, cs->addr, key, kPawnChannel, exports)) {
            spdlog::warn("[Warehouse] The class exports to {} failed; the components are not delivered", key);
            return false;
        }
        cs->warehouse_classes_exported = true;
    }
    const auto send = [&](const emit::BunchWriter& block) { return send_pawn_blocks(*cs, cs->addr, key, block); };
    // A replaced tab's old component goes first, as a swapped bag's does (deliver_resource_bags, live-verified 2026-10-12).
    for (const auto guid : delivery.destroyed)
        if (!send(emit::ResourceStorageReplicationCodec::destroy_block(guid))) return false;
    for (const auto& [guid, tab] : delivery.tabs)
        if (!send(emit::WarehouseComponentCodec::tab_block({guid, 0, 0}, tab))) return false;
    for (const auto& [guid, chunk] : delivery.chunks)
        if (!send(emit::WarehouseComponentCodec::chunk_block({guid, 0, 0}, chunk))) return false;
    for (const auto& [guid, read_only] : delivery.read_only)
        if (!send(emit::WarehouseComponentCodec::read_only_block({guid, 0, 0}, read_only))) return false;
    // A freehold window's tabs are OwnerInfo 67 and 69 (WarehouseComponentCodec::lists_for): a delivery that fills only 67 goes out as well.
    if (delivery.lists.resource || delivery.lists.crates || delivery.lists.items || delivery.lists.freehold_resource)
        return send(emit::OwnerInfoCodec::subobject_block(owner_info_guid(key),
                                                         emit::OwnerInfoCodec::warehouse_properties(delivery.lists)));
    return true;
}

bool warehouse_send_payload(const std::string& key, uint64_t component,
                            const aoc::protocol::emit::PlainStorageWireState& state) {
    auto* cs = clients_.find(key);
    return cs && send_storage_payload(*cs, cs->addr, key, component, "Warehouse container", state, "Warehouse");
}

/// What the character keeps at `node`, or nothing when the database could not be read: never an empty holding for a failed read, which the service would write whole containers from
/// (WarehouseService::on_visit refuses the window instead).
std::optional<aoc::storage::pg::WarehouseHolding> warehouse_holding(const std::string& key, uint64_t node) {
    try {
        return warehouse_store().load(warehouse_character_id(key), node);
    } catch (const std::exception& ex) {
        spdlog::warn("[Warehouse] What {} keeps at {:#x} could not be read: {}", key, node, ex.what());
        return std::nullopt;
    }
}

/// The nodes where the character keeps something; nothing when the database could not be read (a remote view is then refused, the local window is not).
std::vector<uint64_t> warehouse_stored_nodes(const std::string& key) {
    try {
        return warehouse_store().nodes_with_holdings(warehouse_character_id(key));
    } catch (const std::exception& ex) {
        spdlog::warn("[Warehouse] The nodes {} keeps something at could not be read: {}", key, ex.what());
        return {};
    }
}

std::optional<aoc::net::world_state::WarehouseLocation> warehouse_carried_location(const std::string& key, uint64_t storage,
                                                                                    uint32_t slot) {
    using Location = aoc::net::world_state::WarehouseLocation;
    auto* cs = clients_.find(key);
    if (!cs) return std::nullopt;
    const auto block = allocate_player_block(key);
    if (storage == block.pawn + kBackpackStorage.index + 1) return Location{Location::Kind::Backpack, {}, slot};
    if (storage == block.pawn + kEquipmentStorage.index + 1)
        return slot == static_cast<uint32_t>(aoc::items::EquipSlot::CargoHold)
                   ? std::optional<Location>(Location{Location::Kind::CargoHold, {}, slot}) : std::nullopt;
    if (const auto bag = resource_bag_of_storage(*cs, storage)) return Location{Location::Kind::ResourceBag, *bag, slot};
    return std::nullopt;
}

std::optional<aoc::items::ItemInstance> warehouse_carried(const std::string& key, const aoc::net::world_state::WarehouseLocation& at) {
    using Location = aoc::net::world_state::WarehouseLocation;
    try {
        const auto inventory = inventory_repository().load(warehouse_character_id(key));
        if (!inventory) return std::nullopt;
        if (at.kind == Location::Kind::CargoHold) {
            const auto it = inventory->equipment.find(aoc::items::EquipSlot::CargoHold);
            return it == inventory->equipment.end() ? std::nullopt : std::optional(it->second);
        }
        const auto& slots = at.kind == Location::Kind::Backpack ? inventory->backpack : inventory->resource_bag(at.bag);
        const auto it = slots.find(at.slot);
        return it == slots.end() ? std::nullopt : std::optional(it->second);
    } catch (const std::exception& ex) {
        spdlog::warn("[Warehouse] The carried items of {} could not be read: {}", key, ex.what());
        return std::nullopt;
    }
}

/// Runs `change` (an inventory edit that saves once) with `companion` in the same transaction, then the equipment sync and the
/// carried-side change the 236s are made from. False, nothing changed, when either could not be stored; `in_doubt` (when given) is set when the failure may have landed after the COMMIT
/// (CharacterPersistence::nothing_committed is false). The warehouse's container and a guild's (guild.inl) are two companions of this one path.
bool carried_commit(const std::string& key, const std::function<void(aoc::storage::pg::Session&)>& companion,
                    const std::function<aoc::items::InventorySnapshot()>& change, const char* tag = "Warehouse", bool* in_doubt = nullptr) {
    auto* cs = clients_.find(key);
    const auto state = character_states_.snapshot(key);
    if (!cs || !state) return false;
    const auto& id = state->identity.id;
    try {
        const auto before = inventory_repository().load(id);
        if (!before) return false;
        aoc::items::InventorySnapshot after;
        postgres_inventory().with_companion(companion, [&] { after = change(); });
        aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, after);
        refresh_item_casts(*cs, cs->addr, key);
        reconcile_active_mount(*cs, key, after, "its mount item was stored");
        cs->warehouse_change = std::make_pair(*before, std::move(after));
        return true;
    } catch (const std::exception& ex) {
        spdlog::warn("[{}] The move for {} could not be stored: {}", tag, key, ex.what());
        if (in_doubt) *in_doubt = !aoc::net::CharacterPersistence::nothing_committed(ex);
        return false;
    }
}

/// The item ledger's reason of a carried move: `tag` names the store ("Warehouse", "GuildStorage"), `deposit` the direction.
static aoc::storage::pg::ItemReason carried_reason(const char* tag, bool deposit) {
    const bool guild = std::string_view(tag) == "GuildStorage";
    return deposit ? (guild ? aoc::storage::pg::ItemReason::GuildDeposit : aoc::storage::pg::ItemReason::WarehouseDeposit)
                   : (guild ? aoc::storage::pg::ItemReason::GuildWithdraw : aoc::storage::pg::ItemReason::WarehouseWithdraw);
}

/// The item leaves the backpack (or a bag) with `companion` in the same transaction.
bool carried_deposit(const std::string& key, const std::string& instance_id,
                     const std::function<void(aoc::storage::pg::Session&)>& companion, const char* tag, bool* in_doubt = nullptr) {
    const auto state = character_states_.snapshot(key);
    if (!state) return false;
    return carried_commit(key, companion, [&] {
        return postgres_inventory().with_reason({carried_reason(tag, true)}, [&] {
            return equipment_service().remove_item(state->identity.id, state->identity.class_name, kBackpackStorage.capacity, instance_id);
        });
    }, tag, in_doubt);
}

/// `item` enters the empty place `to` with `companion` in the same transaction.
bool carried_withdraw(const std::string& key, const aoc::net::world_state::WarehouseLocation& to, const aoc::items::ItemInstance& item,
                      const std::function<void(aoc::storage::pg::Session&)>& companion, const char* tag, bool* in_doubt = nullptr) {
    using Location = aoc::net::world_state::WarehouseLocation;
    using Storage = aoc::items::EquipmentService::StorageKind;
    const auto state = character_states_.snapshot(key);
    if (!state) return false;
    const auto kind = to.kind == Location::Kind::Backpack ? Storage::Backpack
                    : to.kind == Location::Kind::ResourceBag ? Storage::ResourceBag : Storage::Equipment;
    const uint32_t slot = to.kind == Location::Kind::CargoHold ? static_cast<uint32_t>(aoc::items::EquipSlot::CargoHold) : to.slot;
    return carried_commit(key, companion, [&] {
        return postgres_inventory().with_reason({carried_reason(tag, false)}, [&] {
            return equipment_service().place_item(state->identity.id, state->identity.class_name, kBackpackStorage.capacity,
                                                  item, kind, slot, to.bag).inventory;
        });
    }, tag, in_doubt);
}

/// The carried side of a warehouse move as the inventory service takes it (EquipmentService::exchange_carried).
static aoc::items::Container warehouse_container(const aoc::net::world_state::WarehouseLocation& at) {
    using Location = aoc::net::world_state::WarehouseLocation;
    return at.kind == Location::Kind::ResourceBag ? aoc::items::Container::resource_bag(at.bag) : aoc::items::Container::backpack();
}

/// A warehouse move in one transaction: the carried takes and puts (none for a move inside the warehouse) and every container the move changed. The cargo slot's crate keeps its own paths
/// (the whole crate to an empty slot, WarehouseService refuses every other shape of it).
aoc::net::world_state::Commit warehouse_commit(const std::string& key, const std::vector<aoc::net::world_state::CarriedTake>& takes,
                                                const std::vector<aoc::net::world_state::CarriedPut>& puts,
                                                const std::vector<aoc::net::world_state::WarehouseWrite>& writes) {
    using Location = aoc::net::world_state::WarehouseLocation;
    using Commit = aoc::net::world_state::Commit;
    const auto id = warehouse_character_id(key);
    const auto companion = [&](aoc::storage::pg::Session& session) {
        // Every container's old rows go first, then the new ones come in (WarehouseStore::write_containers: the unique instance_id is not deferrable, a swap between two containers needs it).
        // A window's containers are kept under two keys (its tabs under the node or the estate, its item chunks under WarehouseStore::kGlobalItems), so the containers are grouped by key and every key is written in this one transaction.
        std::map<uint64_t, std::map<uint64_t, std::map<uint32_t, aoc::items::ItemInstance>>> by_key;
        for (const auto& write : writes) by_key[write.node][write.container] = write.slots;
        for (const auto& [node, containers] : by_key) aoc::storage::pg::WarehouseStore::write_containers(session, id, node, containers);
    };
    bool in_doubt = false;
    const auto ended = [&](bool done) { return done ? Commit::Done : in_doubt ? Commit::Unknown : Commit::Failed; };
    if (takes.empty() && puts.empty()) {
        try {
            auto session = config_.require_database().session();
            aoc::storage::pg::Transaction transaction(session);
            companion(session);
            transaction.commit();
            return Commit::Done;
        } catch (const std::exception& ex) {
            spdlog::warn("[Warehouse] A move within the warehouse for {} could not be stored: {}", key, ex.what());
            return aoc::net::CharacterPersistence::nothing_committed(ex) ? Commit::Failed : Commit::Unknown;
        }
    }
    const bool cargo = std::any_of(takes.begin(), takes.end(), [](const auto& t) { return t.from.kind == Location::Kind::CargoHold; }) ||
                       std::any_of(puts.begin(), puts.end(), [](const auto& p) { return p.to.kind == Location::Kind::CargoHold; });
    if (cargo) {
        if (takes.size() == 1 && puts.empty()) return ended(carried_deposit(key, takes[0].instance_id, companion, "Warehouse", &in_doubt));
        if (puts.size() == 1 && takes.empty() && puts[0].onto.empty()) return ended(carried_withdraw(key, puts[0].to, puts[0].item, companion, "Warehouse", &in_doubt));
        return Commit::Failed;
    }
    const auto state = character_states_.snapshot(key);
    if (!state) return Commit::Failed;
    return ended(carried_commit(key, companion, [&] {
        std::vector<aoc::items::InventorySession::Take> taken;
        for (const auto& take : takes) taken.push_back({take.instance_id, take.quantity});
        std::vector<aoc::items::EquipmentService::CarriedPut> placed;
        for (const auto& put : puts) placed.push_back({warehouse_container(put.to), put.to.slot, put.item, put.onto});
        return postgres_inventory().with_reason({carried_reason("Warehouse", !takes.empty())}, [&] {
            return equipment_service().exchange_carried(state->identity.id, state->identity.class_name, kBackpackStorage.capacity, taken, placed);
        });
    }, "Warehouse", &in_doubt));
}

/// The stack limit of `variant` inside a warehouse tab: the item's own, or with the tab's modifiers (a specialized tab's) the worn bag's rule (stack_limit, which gives the item's own for none: src/items/stack_size_rule.cpp:43).
uint32_t warehouse_max_stack(const aoc::items::ItemVariant& variant, const std::vector<aoc::items::StackModifier>& modifiers) {
    try {
        return aoc::items::stack_limit(design_catalogs().definitions.at(variant.item_id), modifiers);
    } catch (const std::invalid_argument&) {
        return 1;  // an item the catalog does not know, as EquipmentService::max_stack_of counts it
    }
}

/// A tab specialized: the one upsert, refused when the stored tab holds items (WarehouseStore::specialize).
aoc::net::world_state::IWarehouseSink::Specialize warehouse_specialize(const std::string& key, uint64_t node, uint64_t container, uint64_t record) {
    using Specialize = aoc::net::world_state::IWarehouseSink::Specialize;
    try {
        return warehouse_store().specialize(warehouse_character_id(key), node, container, record) ? Specialize::Done : Specialize::NotEmpty;
    } catch (const std::exception& ex) {
        spdlog::warn("[Warehouse] The specialization of {:#x} for {} was not stored: {}", container, key, ex.what());
        return Specialize::Failed;
    }
}

/// The stack limit of `variant` inside the carried container `at`: a worn resource bag has its own modifiers (EquipmentService::max_stack_of).
uint32_t warehouse_carried_max_stack(const std::string& key, const aoc::net::world_state::WarehouseLocation& at, const aoc::items::ItemVariant& variant) {
    using Location = aoc::net::world_state::WarehouseLocation;
    if (at.kind != Location::Kind::ResourceBag) return equipment_service().max_stack_of(variant);
    const auto container = aoc::items::Container::resource_bag(at.bag);
    try {
        if (const auto inventory = inventory_repository().load(warehouse_character_id(key)))
            return equipment_service().max_stack_of(variant, *inventory, container);
    } catch (const std::exception& ex) {
        spdlog::warn("[Warehouse] The bags of {} could not be read for a stack limit: {}", key, ex.what());
    }
    return equipment_service().max_stack_of(variant);
}

bool warehouse_send_inventory_events(const std::string& key) {
    auto* cs = clients_.find(key);
    const auto state = character_states_.snapshot(key);
    if (!cs || !state || !cs->warehouse_change) return false;
    const auto change = std::move(*cs->warehouse_change);
    cs->warehouse_change.reset();
    // The Remove carries "Removed", the Add "Acquired": the toast block of the backpack side in every capture.
    // A crate taken out onto the back sends no Drop Crate 213: KT pkt791 (probe P4, docs/trading.md "The Drop Crate button").
    if (!send_trade_storage_events(*cs, cs->addr, key, *state, change.first, change.second)) {
        cs->equipment_restore_sent = false;  // the containers go out again on the next heartbeat
        return false;
    }
    return true;
}

int64_t warehouse_copper(const std::string& key) {
    const auto id = warehouse_character_id(key);
    const auto state = character_states_.snapshot(key);
    if (!state || !stored_.wallet_restored(id)) return 0;
    const auto held = state->currencies.find(copper_currency());
    return held == state->currencies.end() ? 0 : static_cast<int64_t>(held->second);
}

/// A tab or chunk bought: the unlock row and the copper charge in ONE transaction (WarehouseStore::purchase,
/// docs/persistence.md "Database functions"). The character's purse takes the stored balance, the callout and the
/// wallet go out, only after the commit.
aoc::net::world_state::IWarehouseSink::Purchase warehouse_purchase(const std::string& key, uint64_t node,
                                                                   uint64_t record, int64_t copper, int64_t gold) {
    using Purchase = aoc::net::world_state::IWarehouseSink::Purchase;
    auto* cs = clients_.find(key);
    const auto id = warehouse_character_id(key);
    // A free tab never touches the wallet, so it does not need it read; a priced one does.
    if (!cs || id.empty() || (copper > 0 && !stored_.wallet_restored(id))) return Purchase::Failed;
    std::optional<int64_t> balance;
    try {
        balance = warehouse_store().purchase(id, node, record, copper_currency(), copper);
    } catch (const aoc::storage::pg::DatabaseError& ex) {
        spdlog::warn("[Warehouse] The purchase of {:#x} for {} was not stored: {}", record, key, ex.what());
        return ex.is(aoc::storage::pg::kInsufficientFunds) ? Purchase::NoFunds : Purchase::Failed;
    } catch (const std::exception& ex) {
        spdlog::warn("[Warehouse] The purchase of {:#x} for {} was not stored: {}", record, key, ex.what());
        return Purchase::Failed;
    }
    if (!balance) return Purchase::Failed;  // bought already
    if (copper > 0) {
        stored_.apply_adjusted(id, copper_currency(), *balance);
        // Retail's order (expand_storage_material f133): the cost in the Money tier, then the wallet.
        send_controller_rpc(*cs, cs->addr, key, aoc::protocol::emit::VendorCodec::kClientShowCurrencyCallout,
                            aoc::protocol::emit::VendorCodec::currency_callout_parameters(
                                aoc::net::world_state::WarehouseService::kMoneyTier, -gold));
        if (const auto now = character_states_.snapshot(key)) replicate_wallet(*cs, cs->addr, key, *now);
    }
    return Purchase::Done;
}

/// The node record whose radius holds where the NPC `actor` stands (CityNodeCatalog::containing), 0 when it stands in none
/// or is not in the combat world: a starting area's clerk, which no plot names a node for.
uint64_t warehouse_node_where_npc_stands(uint64_t actor) {
    const auto* npc = npc_combat_.find(actor);
    if (!npc) return 0;
    return static_cast<uint64_t>(
        city_node_catalog().containing(aoc::net::world_state::NodeLevelService::kMap, npc->x, npc->y));
}

/// The Storage Clerk's AR_ServiceNPC_WarehouseClerk (dialogue.inl): the window opens at the node the NPC belongs to -- its
/// plot's, else the node record it stands in (the artisan POIs' clerks: Briarmoor, Aven's End, the two Anvils outposts).
/// Every pass: a window the clerk (or the Caravan Master) offered is taken back once the player stands past the AOC_ANTICHEAT_TUNING
/// reach.interact_cm from that NPC, or the NPC's place is not known: `offered` was never cleared, so a client could keep asking for the
/// storage of a node it had left (docs/anticheat.md, "Reach"). Off with reach.enabled.
/// A freehold's storage chest offers its window too (`freehold_open_storage`), and no NPC stands there: an anchor `distance_to_trader`
/// does not know is tried as a chest, measured like the well's dialogue (`freehold_furniture_distance`). A chest this connection does
/// not have open, and a player whose place is not known, come back as -1, which is OUT of reach: the window is taken back, and no
/// distance is reported for it. An anchor that is neither an NPC nor a chest -- a bed is not -- is not known, and withdraws as it always
/// did.
void settle_warehouse(const ClientState& cs, const std::string& client_key) {
    if (!anticheat_tuning_.reach.enabled || !warehouse_service_) return;
    const auto clerk = warehouse_service_->clerk_of(client_key);
    if (!clerk) return;
    auto distance = *clerk ? distance_to_trader(cs, *clerk) : std::nullopt;
    if (!distance && *clerk) distance = freehold_furniture_distance(cs, *clerk, aoc::freeholds::FreeholdBuildings::Kind::Chest);
    const bool measured = distance && *distance >= 0;
    if (measured && *distance <= anticheat_tuning_.reach.interact_cm) return;
    warehouse_service_->withdraw(client_key);
    // A player who walks off with the window open is closed here a step past the line (live 2026-11: 130 of 250 accounts a week, p99 1275 cm),
    // which is no finding: only a window held from farther than half again the reach is.
    if (measured && *distance > 1.5 * anticheat_tuning_.reach.interact_cm)
        aoc::anticheat::report(aoc::anticheat::Kind::reach, client_key,
                               fmt::format("keeps the storage window {:.0f} cm from its clerk, past {:.0f}", *distance,
                                           anticheat_tuning_.reach.interact_cm));
    else if (!measured)
        spdlog::info("[Warehouse] {}'s storage window is taken back: where the player, or the clerk or chest it was opened at, stands is "
                     "not known here", client_key);
}

/// False when it is another response, or the clerk stands in no node.
bool warehouse_action_response(ClientState& cs, const std::string& key, const std::string& who, uint64_t response,
                               uint64_t node) {
    if (response != aoc::net::world_state::WarehouseService::kClerkResponse) return false;
    auto* service = warehouse();
    if (!service) return false;
    if (cs.warehouse_creations == 0) service->forget(key);  // a new handshake's client holds no component of an older session
    if (!node && cs.dialogue.active) node = warehouse_node_where_npc_stands(cs.dialogue.active->npc);
    if (!node) {
        spdlog::info("[Warehouse] {} asks the Storage Clerk for the storage; the clerk stands in no node this server knows; "
                     "refused", who);
        return false;
    }
    if (!service->open_window(key, static_cast<int64_t>(node), cs.dialogue.active ? cs.dialogue.active->npc : 0)) {
        spdlog::info("[Warehouse] {} asks the Storage Clerk of {:#x} for the storage; that node has no warehouse definition; "
                     "refused", who, node);
        return false;
    }
    spdlog::info("[Warehouse] {} opens the storage of {:#x} (206)", who, node);
    return true;
}

/// F on a freehold's storage chest (FreeholdRelay::open_storage, FreeholdService::chest_used): the window `id` -- a node's (area 1) or
/// the estate's own (area 2) -- opens over the chest `chest_actor`, with the chest's access config (WarehouseRpcCodec::kFreeholdChestAccess,
/// 9), its gates judged by `gate_node`. The chest is the anchor settle_warehouse measures. False, nothing sent, when the warehouse is not
/// running, the connection is gone, or the service has no definition for `id`.
bool freehold_open_storage(const std::string& client_key, const aoc::protocol::emit::WarehouseId& id, int64_t gate_node,
                           const aoc::protocol::emit::FIntrepidNetworkGUID& chest_actor) {
    auto* service = warehouse();
    const auto* cs = clients_.find(client_key);
    if (!service || !cs) return false;
    if (cs->warehouse_creations == 0) service->forget(client_key);  // a new handshake's client holds no component of an older session
    if (!service->open_window(client_key, id, aoc::protocol::emit::WarehouseRpcCodec::kFreeholdChestAccess, chest_actor.ObjectId, gate_node)) {
        spdlog::info("[Warehouse] {} presses the storage chest; the warehouse has no definition for area {} record {:#x}; refused", client_key,
                     id.area, static_cast<uint64_t>(id.record));
        return false;
    }
    spdlog::info("[Warehouse] {} opens the storage chest's window, area {} record {:#x}, gates judged by node {:#x} (206)", client_key,
                 id.area, static_cast<uint64_t>(id.record), static_cast<uint64_t>(gate_node));
    return true;
}

/// F on a character, vendor or harbour NPC that passed its ICD's reach (the clerks stand in design/starter-npcs.json -- starting
/// areas, settlements, plots -- and design/harbours.json): the Destinies' Interact tasks name the ICD
/// (design/destinies.json: Destiny_Novice_FirstStep_InteractStorageNPC_03 names ICD_Node_Manager_StorageClerk,
/// whose one input is OpenDialogueV2, design/harbours.json). The clerk's window is a 206 followed by an 814 alone,
/// no 1012 (warehouse_service.cpp on_summary_request), so the storage visit is no place to count it.
void count_destiny_interact(const std::string& client_key, uint64_t icd) {
    destinies_.on_event(client_key, aoc::destinies::event::with_id(aoc::destinies::DestinyEvent::Kind::Interact, icd));
}

static bool is_warehouse_rpc(uint32_t field) {
    using Codec = aoc::protocol::emit::WarehouseRpcCodec;
    return field == Codec::kVisit || field == Codec::kRequestSummary || field == Codec::kCloseWarehouse ||
           field == Codec::kPurchaseChunk || field == Codec::kPurchaseTab || field == Codec::kSpecialize;
}

/// 1012 / 814 / 754 / 755 / 440 / 941 from a client in native mode.
void handle_warehouse_rpc(ClientState&, const std::string& key, uint32_t field, const uint8_t* data, size_t bit_count,
                          size_t pos) {
    using Codec = aoc::protocol::emit::WarehouseRpcCodec;
    auto* service = warehouse();
    if (!service) return;
    if (field == Codec::kVisit) {
        const auto visit = Codec::read_visit(data, bit_count, pos);
        if (!visit) return spdlog::warn("[Warehouse] 1012 from {} could not be read", key);
        service->on_visit(key, *visit);
    } else if (field == Codec::kRequestSummary) {
        const auto id = Codec::read_summary_request(data, bit_count, pos);
        if (!id) return spdlog::warn("[Warehouse] 814 from {} could not be read", key);
        service->on_summary_request(key, *id);
    } else if (field == Codec::kCloseWarehouse) {
        service->on_close(key);
    } else if (field == Codec::kSpecialize) {
        const auto request = Codec::read_specialize(data, bit_count, pos);
        if (!request) return spdlog::warn("[Warehouse] 941 from {} could not be read", key);
        service->on_specialize(key, *request);
    } else {
        const auto record = Codec::read_purchase(data, bit_count, pos);
        if (!record) return spdlog::warn("[Warehouse] {} from {} could not be read", field, key);
        service->on_purchase(key, *record, field == Codec::kPurchaseChunk);
    }
}

/// Pawn 158 ServerFetchWarehouse.
void handle_warehouse_fetch(const std::string& key, const uint8_t* data, size_t bit_count, size_t pos) {
    auto* service = warehouse();
    if (!service) return;
    const auto fetch = aoc::protocol::emit::WarehouseRpcCodec::read_fetch(data, bit_count, pos);
    if (!fetch) return spdlog::warn("[Warehouse] 158 from {} could not be read", key);
    service->on_fetch(key, *fetch);
}
