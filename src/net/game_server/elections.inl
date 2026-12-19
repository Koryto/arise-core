// Included inside GameServer (game_server.h), after citizenship.inl.
//
// Mayoral elections (features/elections, docs/mayor-elections.md): the server's side of IMayorElectionSink
// (MayorElectionRelay), the start, the client's 397 / 763, and the 209 the 862 answers with the election filled in. The
// decisions are MayorElections'; this file is the stored roles, the levels, the sends and the appointments. Native mode
// only: replay and relay never build the service, and every entrance checks `mayor_elections_`. Off
// (config/elections.json "enabled" false, or no file): no service, 397 and 763 stay unhandled and the 209 is the one
// sent before elections existed.
//
// The elections are stored (migration 130, features/elections/storage/mayor_election_store.h): a restart keeps every
// candidate and ballot. A Village with no stored row yet is rebuilt from the mayors and the level times, as before.

aoc::elections::MayorElectionStore mayor_election_repository_{config_.require_database()};
std::optional<aoc::elections::ElectionRules> mayor_election_rules_;
bool mayor_election_ban_check_failed_ = false;

/// IMayorElectionSink: the service's edges. One-line forwards; the bodies are below.
struct MayorElectionRelay final : aoc::elections::IMayorElectionSink {
    GameServer& server;
    explicit MayorElectionRelay(GameServer& owner) : server(owner) {}
    int64_t now_unix() override;
    bool levels_loaded() override;
    uint8_t node_level(int64_t node) override;
    std::map<int64_t, int64_t> level_since() override;
    uint32_t citizen_count(int64_t node) override;
    std::map<int64_t, aoc::world::NodeMayor> mayors() override;
    std::optional<std::string> seated_mayor(int64_t node) override;
    std::optional<aoc::elections::ElectionCharacter> character(const std::string& key) override;
    std::optional<int64_t> citizen_node(const std::string& id) override;
    std::vector<std::string> online_citizens(int64_t node) override;
    std::optional<std::string> client_of(const std::string& id) override;
    bool send_window(const std::string& key) override;
    bool send_callout(const std::string& key, const std::string& text) override;
    bool appoint(int64_t node, const std::string& id, const std::string& name) override;
    bool vacate(int64_t node, const std::string& why) override;
    std::vector<int64_t> banned_mayor_nodes() override;
    std::string node_name(int64_t node) override;
};
MayorElectionRelay mayor_election_relay_{*this};
std::optional<aoc::elections::MayorElections> mayor_elections_;
void mayor_elections_start();
void wire_mayor_renounce();
std::optional<aoc::elections::ElectionCharacter> election_character(const std::string& key);
std::optional<aoc::elections::ElectionCharacter> election_character_named(const std::string& name,
                                                                          aoc::net::CommandAnswer& out);
std::optional<aoc::protocol::emit::EssentialCitizenshipWindowData> citizenship_window_for(ClientState& cs,
                                                                                         const std::string& key);
bool send_election_window(const std::string& key);
std::vector<int64_t> election_banned_mayor_nodes();
void handle_mayor_election_rpc(ClientState&, const std::string& key, uint32_t field, const uint8_t* data,
                               size_t bit_count, size_t pos);
