// Needs net/npc/player_body.h (aoc::net::PlayerBody). Included inside GameServer (game_server.h), after boats.inl.
// ---- Other players' views of a boat that is out (net/boats/ship_view.h) ----
// INFERRED (docs/boats.md section 4.12): every Corsair capture is the owner's,
// so this is built, as Gregory chose on 2026-10-24, from the caravan
// observer path (features/caravans/net/caravan_views.h,
// "L__Wagon_Created_by_Other_Player") on the population channels the
// Cleric's pets use (GameServer::sync_pet_actor_views): the owner's own
// ShipOpen payload as a SimulatedProxy, its other parts, the Corsair's fish
// tanks and radar on channels of their own (`sync_ship_parts`), movement (the
// first placement reliably, as the pets' is, then relayed move by move as a
// driven wagon's is: `tick_ship_relays`), the helm's RiderPtr with the seat the
// remote mount path gives a rider (RemotePlayers::mount_pass), and a kept close.

/// The boat that is out (Afloat) one of whose parts is `object`
/// (aoc::net::ship_part_of), whoever's it is: what a move on a ship's deck
/// names as its base (`deck_move`, boats.inl). Under client_mu_.
const aoc::net::ActiveBoat* deck_ship_of(uint64_t object, uint32_t server, uint32_t randomizer) const;
const aoc::net::ActiveBoat* deck_ship_of(const aoc::wire::PackedCharacterMove& move) const;
bool ship_known_to(const ClientState& client, const aoc::net::ActiveBoat& boat) const;
void close_ship_views(uint64_t actor);
void close_ship_view(ClientState& viewer, const std::string& viewer_key, aoc::net::ShipView& view);
void close_ship_parts(ClientState& viewer, const std::string& viewer_key, aoc::net::ShipView& view);
void sync_ship_parts(ClientState& viewer, const std::string& viewer_key, aoc::net::ShipView& view,
                     const aoc::net::ActiveBoat& boat, uint32_t ship_channel, int limit, int& attempted);
bool show_ship_rider(ClientState& viewer, const std::string& viewer_key, const aoc::net::ShipView& view,
                     uint64_t rider, const aoc::net::ActiveBoat* boat, uint32_t ship_channel_override = 0,
                     bool keep_ship_rider = false);
/// The guest at the helm of the boat THIS connection has out, as its client is shown them (docs/boats.md 4.14).
void sync_own_boat_helm(ClientState& owner, const std::string& owner_key,
                        const aoc::net::CharacterPosition* place = nullptr);
const aoc::protocol::emit::FIntrepidNetworkGUID* find_body_guid(uint64_t object_id) const;
void tick_ship_relays();
std::array<double, 3> deck_place_now(const aoc::net::ActiveBoat& boat, const aoc::players::MoveStream::Deck& deck) const;
std::optional<std::array<double, 3>> caravan_deck_place_now(const ClientState& cs,
                                                            const aoc::players::MoveStream::Deck& deck) const;
std::optional<aoc::players::MoveStream::Deck> summon_deck(const ClientState& cs, double step_x, double step_y) const;
void tell_mount_base(ClientState& cs, const std::string& client_key, ClientState::ActiveMount& mount);
void carry_deck_passengers();
std::optional<aoc::players::MoveStream::Deck> owner_pet_deck(const ClientState& cs, double standing_cm) const;
std::optional<std::array<double, 3>> pet_deck_place_now(const ClientState& cs,
                                                        const aoc::players::MoveStream::Deck& deck) const;
bool pet_deck_known_to(const ClientState& viewer, const aoc::players::MoveStream::Deck& deck) const;
void tell_pet_base(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet);
void carry_deck_mounts();

static_assert(aoc::net::kShipKeepRadiusScale == aoc::world::MonsterPopulation::kCloseRadiusScale,
              "a ship view is kept as far as RemotePlayers keeps its owner's body (RemotePlayers::structure)");
void sync_ship_views(ClientState& viewer, const std::string& viewer_key);
