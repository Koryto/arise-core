// Included inside GameServer (game_server.h), after crate_drop.inl.
//
// Citizenship through the Citizenship Manager (docs/citizenship.md): the server's side of
// ICitizenshipSink (CitizenshipRelay, game_server.h) and the two entrances -- the dialogue's
// ActionResponses (dialogue.inl) and the client's 836 / 778 / 522 (dispatch_client_rpcs). The rules are
// config/citizenship.json, read once on first use; the service itself is features/citizenship/net.

/// The service, built on first use; null (and a warning, once per call) when the rules cannot be read.
aoc::net::world_state::CitizenshipService* citizenship();
std::string citizenship_character_id(const std::string& key);
aoc::storage::pg::NodeRoles citizenship_roles(const std::string& key);
bool citizenship_save_roles(const std::string& key, const aoc::storage::pg::NodeRoles& roles);
int32_t citizenship_level(const std::string& key);
int32_t citizenship_highest_level(const std::string& key);
std::optional<aoc::net::world_state::CitizenIdentity> citizenship_identity(const std::string& key);
int32_t citizenship_vouchers_held(const std::string& key);
std::optional<std::vector<aoc::net::world_state::AccountCitizenship>> citizenship_account_citizenships(const std::string& key);
std::optional<aoc::storage::pg::NodeRoles> citizenship_store_roles_with_vouchers(
        const std::string& key, int64_t join_node, int32_t count,
        const std::function<aoc::storage::pg::NodeRoles(int64_t)>& build);
bool citizenship_send_rpc(const std::string& key, uint32_t field_index, const aoc::protocol::emit::BunchWriter& parameters);
bool citizenship_send_callout(const std::string& key, const std::string& text);
bool citizenship_send_owner_info(const std::string& key, const aoc::protocol::emit::BunchWriter& properties);
std::optional<aoc::protocol::emit::EssentialCitizenshipWindowData> citizenship_window(const std::string& key);
bool citizenship_action_response(const std::string& key, uint64_t response, int64_t node);
void handle_citizenship_rpc(ClientState&, const std::string& key, uint32_t field, const uint8_t* data,
                            size_t bit_count, size_t pos);
void handle_server_open_vendor(ClientState& cs, const std::string& key, const uint8_t* data, size_t data_len, size_t pos,
                               uint64_t payload_bits);
