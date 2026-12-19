// Included inside GameServer (game_server.h), after caravan_master.inl.
//
// Using the deploy item, placing it, and 118 s later the wagon (docs/caravans.md, M7.4 slice 4 "as built"): what the server alone can answer for CaravanDeploy
// (src/features/caravans/net/caravan_deploy.h, reached through CaravanDeployRelay in game_server.h) -- the pawn's 151 that cancels the preview, the node's deploy radius, the transaction
// that takes the item out of the backpack and writes the placement into the vehicle's row, the item's 236, and the restart's restore of the vehicles that stand in the world. The item's
// use is note_item_use's hook (consumables.inl), the 735 is handle_deployable_placement's second branch (caravans.inl) and the combat loop's call is tick_caravans (caravans.inl). The
// decisions are the component's; this file is the node, the character, the database and the connection.
//
// Runtime access holds client_mu_: the hooks run inside the RPC dispatch and the tick inside the combat loop.

/// The pawn's 151 ServerCancelDeployFromItem: the client's cancel of a placement preview (the EItemActivationAction it names is read for the log). Never captured -- the boats lane's
/// inferred rule, docs/caravans-master.md A.7 -- so it is answered as a cancel: the 136's Success, and the connection's preview forgotten -- but only when its parameter reads and needs every bit of the
/// block's payload (`end` is the absolute bit the payload ends at): zero bits, a short value and stray bits are logged and keep the preview (CaravanDeploy::cancel_from_wire, the reviewer review CR4a of the
/// caravans, finding 6). With no preview up it is ignored, with a line.
void handle_deploy_cancel(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t end, size_t pos);
std::optional<aoc::net::ICaravanDeploySink::NodeReach> caravan_deploy_reach(uint64_t node);
aoc::net::ICaravanDeploySink::Placed caravan_deploy_place(const std::string& key, const std::string& vehicle_guid, const std::string& item_id, const aoc::net::DeployedAt& at);
bool caravan_deploy_item_removed(const std::string& key, const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after);
bool caravan_deploy_has_beacon_item(const std::string& key, const std::string& item_id);
aoc::net::ICaravanDeploySink::Placed caravan_deploy_summon_place(const std::string& key, const std::string& vehicle_guid, const std::string& item_id, const aoc::net::DeployedAt& at);
void restore_caravans();
