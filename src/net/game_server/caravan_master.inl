// Included inside GameServer (game_server.h), after caravans.inl.
//
// The Caravan Master's window, what is bought at it and what is launched from it (docs/caravans.md, M7.4 slices 1 to 3 "as built"): what the server alone can answer for
// CaravanMaster (src/features/caravans/net/caravan_master.h, reached through CaravanMasterRelay in game_server.h) -- the dialogue's FTE_Caravan_Management (dialogue.inl,
// the `Do::Close` chain after the Storage Clerk's), the controller's 510, 752 and 700 and the pawn's 157, which the window sends, the warehouse's offer for its Storage button, and,
// for a purchase, the character's stored vehicles and wallet, the transaction that takes the copper, the callout and the wallet block, and the sends on the pawn (a vehicle's
// container, OwnerInfo's cache of them, the container's contents) and, for a launch, the backpack's room, the transaction of the fee, the item and the vehicle's state, the 236, the
// OwnerInfo block that carries the wallet, the container's destroy and the controller's CaravanLaunchNode. The 438 that closes the window is dispatched where the wagon's is
// (game_server.h: the wagon's `close_cargo` first, this window's second), the 440 that closes the Storage button's with it is the warehouse's (warehouse.inl), the 177 for a vehicle's
// container where the wagon's is (game_server_inventory.inl). The decisions are the component's; this file is the node, the character, the connection and the dispatch.
//
// Runtime access holds client_mu_: the hook runs inside the dialogue's 834 and the entries inside the RPC dispatch.

/// The window of `node` offered to the connection's warehouse session (WarehouseService::offer): the Storage button's messages are the Storage Clerk's, and its
/// service answers a 1012 only for a node a window was offered for. With the clerk's own rule for a client that starts again (`warehouse_action_response`,
/// warehouse.inl): a connection that holds no component of an older session forgets that session first. False when the node has no warehouse definition, the
/// warehouse service cannot be built or the connection is gone: the window then opens without Storage.
bool caravan_master_offer_storage(const std::string& key, uint64_t node);
bool caravan_master_action_response(ClientState&, const std::string& key, const std::string& who, uint64_t response, uint64_t node);
static bool handles_caravan_master_controller_rpc(uint32_t field);
bool handle_caravan_master_controller_rpc(uint32_t field, const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);
bool handle_caravan_master_inventories_fetch(const std::string& client_key, const uint8_t* data, size_t pos, uint64_t payload_bits);
std::optional<aoc::net::ICaravanMasterSink::Owner> caravan_master_player(const std::string& key);
std::optional<std::vector<aoc::net::StabledVehicle>> caravan_master_vehicles(const std::string& key);
std::optional<uint64_t> caravan_master_copper(const std::string& key);
uint32_t caravan_master_vehicles_per_node();
aoc::net::ICaravanMasterSink::Bought caravan_master_purchase(const std::string& key, const aoc::net::StabledVehicle& vehicle, uint64_t price);
bool caravan_master_send_wallet(const std::string& key);
bool caravan_master_callout(const std::string& key, const std::string& text);
bool caravan_master_owner_info_block(const std::string& key, const aoc::protocol::emit::BunchWriter& properties);
bool caravan_master_pawn_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters);
bool caravan_master_backpack_has_room(const std::string& key);
aoc::items::InventorySnapshot caravan_inventory_after_heal(const std::string& id, const aoc::items::InventorySnapshot& fallback);
aoc::net::ICaravanMasterSink::Launched caravan_master_launch(const std::string& key, const std::string& vehicle_guid, uint64_t price,
                                                             const aoc::net::ICaravanMasterSink::DeployItem& item);
bool caravan_master_item_added(const std::string& key, const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after);
bool caravan_master_owner_info_block_with_wallet(const std::string& key, const aoc::protocol::emit::BunchWriter& properties);
bool caravan_master_destroy_container(const std::string& key, const aoc::protocol::emit::FIntrepidNetworkGUID& container);
bool caravan_master_controller_block(const std::string& key, const aoc::protocol::emit::BunchWriter& block);
bool send_launch_node(ClientState& cs, const std::string& key, uint64_t node);
bool caravan_master_launch_node(const std::string& key, uint64_t node);
aoc::net::ICaravanMasterSink::Reset caravan_master_reset_vehicles(const std::string& key, const std::vector<std::string>& guids);
std::optional<double> caravan_part_stat(uint64_t item_id, uint32_t quality, uint64_t stat_id);
std::optional<aoc::net::ICaravanMasterSink::InstallCandidate> caravan_master_inspect_install_item(const std::string& key, const std::string& item_guid);
aoc::net::ICaravanMasterSink::InstalledPart caravan_master_install_part(const std::string& key, const std::string& vehicle_guid,
                                                                        const std::vector<aoc::net::StabledPart>& parts, uint16_t width, uint16_t height,
                                                                        const std::string& item_guid);
