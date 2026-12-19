// Included inside GameServer (game_server.h), after guild.inl.
//
// The PvP flag (src/features/pvp/net/pvp_flags.h, docs/pvp-flag.md): the server's side of IPvpFlagSink, the own pawn's
// alignment list that the login, the guild and sport fishing send (one list, so none of them sends the tier back to
// NonCombatant), the kill that gives Corruption (`note_player_kill`) and the GM commands `!pvp` and `!corruption`. The
// rule of what the tier puts in the list is PvpFlags'.

/// IPvpFlagSink: the component's edges.
struct PvpRelay final : aoc::pvp::IPvpFlagSink {
    GameServer& server;
    explicit PvpRelay(GameServer& owner) : server(owner) {}
    uint64_t alignment_named(std::string_view name) override;
    std::optional<aoc::pvp::AlignmentRules> rules_of(std::string_view name) override;
    double synchronized_seconds() override;
    bool send_own(const std::string& key) override;
    bool send_controller_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override;
    size_t send_views(const std::string& char_id, const aoc::world::PvpAlignment& pvp) override;
    bool store_corruption(const std::string& char_id, float corruption, float blight) override;
};
PvpRelay pvp_relay_{*this};
aoc::pvp::PvpFlags pvp_flags_{pvp_relay_};
aoc::pvp::PvpHostility pvp_hostility_;
aoc::pvp::RecentAllyTracker recent_allies_;
aoc::pvp::HostileAssistTracker hostile_assists_;
aoc::pvp::CleanseCooldownTracker cleanse_cooldowns_;
std::map<std::string, aoc::pvp::CorruptedKillCredit> last_death_kill_credit_;
struct SettledDeathCredit {
    std::chrono::steady_clock::time_point died_at{};
    std::optional<aoc::pvp::CorruptedKillCredit> credit;
};
std::map<std::string, SettledDeathCredit> settled_death_credit_;
std::map<std::string, double> last_blight_tick_at_;
double next_corruption_guard_prune_s_ = 0.0;

struct LootPileEntry;
void record_pvp_damage_for_assist(const std::string& attacker_key, const std::string& victim_key, double damage);
void latch_death_kill_credit(const ClientState& victim_cs, const std::string& victim_key,
                             const std::string& victim_char_id, std::chrono::steady_clock::time_point died_at,
                             uint32_t victim_level);
std::optional<aoc::pvp::CorruptedKillCredit> resolve_death_kill_credit(const ClientState& victim_cs,
                                                                       const std::string& victim_char_id,
                                                                       double victim_max_health,
                                                                       uint32_t victim_level = 0);
aoc::pvp::CorruptedPileVerdict corrupted_pile_verdict(const ClientState& looter_cs,
                                                      const std::string& looter_char_id,
                                                      const LootPileEntry& entry);
bool should_cleanse_corruption_on_death(const ClientState& victim_cs, const std::string& victim_key,
                                        const std::string& victim_char_id, const std::string& victim_name,
                                        uint32_t victim_level);
void record_cleanse_cooldown_on_death(const std::string& victim_char_id);
void stamp_corrupted_pile_meta(const std::string& pile_id, const std::string& owner_char_id);

bool is_corrupted_for_service_refusal(const std::string& client_key) const;
std::optional<std::string> corrupted_service_refusal(const std::string& client_key, std::string_view activity) const;
std::optional<std::string> corrupted_drop_return_refusal(const std::string& receiver_client_key,
                                                         const aoc::items::ItemInstance& item) const;

/// ICorruptionEffectSink: the debuff a Corrupted player stands under (docs/pvp-corruption.md "The Corruption debuff") is an
/// endless entry in the connection's `shown_buffs`, shown to the owner and to every open view of the player. The bodies are
/// in features/pvp/net/game_server_pair_permissions.cpp, beside `show_pvp_force_effect`: both show and take off an entry
/// through `show_standing_icon` and `take_off_standing_icon`.
struct CorruptionEffectRelay final : aoc::pvp::ICorruptionEffectSink {
    GameServer& server;
    explicit CorruptionEffectRelay(GameServer& owner) : server(owner) {}
    std::optional<uint64_t> shown_corruption_effect(const std::string& client_key) override;
    void show_endless(const std::string& client_key, uint64_t effect_id) override;
    void take_off(const std::string& client_key, uint64_t effect_id) override;
};
CorruptionEffectRelay corruption_effect_relay_{*this};
/// Brings each connection's pawn to the Corruption_1 .. Corruption_5 its character's Corruption says: asked on every
/// `replicate_character_state` pass, after the force flag's icon.
aoc::pvp::CorruptionEffect corruption_effect_{pvp_flags_, corruption_effect_relay_};

void capture_pvp_attack_intent(ClientState& cs, uint64_t ability_id);
void note_personal_pvp_harm(const ClientState::PendingHit& hit, const std::string& victim_character);
std::vector<aoc::protocol::emit::Alignment> pawn_alignments(const std::string& client_key);
std::optional<aoc::world::PlayerBodyGroup> party_alignment_of(const std::string& char_id);

/// The group alignment as last sent, by character: a party change resends the containers only when it moved it.
std::map<std::string, std::optional<aoc::world::PlayerBodyGroup>> party_alignment_sent_;
void refresh_party_alignment(const std::string& client_key);
std::vector<aoc::world::PlayerBodyGroup> event_alignments_of(const std::string& char_id);
void refresh_event_alignments(const std::string& client_key);
std::vector<aoc::protocol::emit::AlignmentTimer> pawn_alignment_timers(const std::string& client_key);
bool pvp_send_own(const std::string& client_key);
size_t refresh_pet_alignment(const std::string& client_key);
aoc::protocol::emit::BunchWriter ship_alignment_block_of(const std::string& owner_key, const aoc::net::ActiveBoat& boat);
std::optional<aoc::protocol::emit::BunchWriter> ship_part_alignment_block(const aoc::net::ActiveBoat& boat, uint64_t part) const;
size_t refresh_ship_alignment(const std::string& client_key, bool parts);
size_t refresh_mount_alignment(const std::string& client_key);
void note_player_harm(uint64_t striker_actor, const std::string& victim_key);
void note_player_help(uint64_t helper_actor, const std::string& helped_key);
std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> pvp_body_seen_by(const ClientState& watcher, const std::string& char_id);
void note_player_act(uint64_t actor, const std::string& other_key, aoc::pvp::TargetingIntention intention);
void note_pile_take(const std::string& taker_key, const std::string& owner_char_id);
/// An interaction whose input is a flagging action finished (a crate's break-open, crate_drop.cpp): Combatant with no 361
/// (`PvpFlags::flagging_interaction`). Called with client_mu_ held.
void note_flagging_interaction(const std::string& client_key);
/// Whether a kill between the two charges no Corruption: an event's, a node war's or an active duel's two sides.
bool kill_is_sanctioned(const std::string& killer_key, const std::string& victim_key);
void note_player_kill(uint64_t killer_actor, const std::string& victim_key);

/// A player's mount was brought down by a character (`commit_mount_hit`, #1306): the killer takes the owned creature's
/// Corruption when the owner stood NonCombatant (`PvpFlags::killed_mount`, docs/pvp-corruption.md). `killer_actor` as
/// for `note_player_kill`; a creature's blow, a fall and the owner's own blow give nothing. The opposing sides of an
/// event or a node war kill each other's mounts for nothing, and a mount is no point of the war. Called with client_mu_
/// held, before `mount_dies`. Defined in features/combat/net/game_server_mount_effects.cpp.
void note_mount_kill(uint64_t killer_actor, const std::string& owner_key, uint64_t mount_actor);
void expire_pvp_flag(const ClientState& cs, const std::string& client_key);

/// The character a GM's PvP command is about: the caller's, or the online one named by the second argument. A reply
/// says why when there is none.
struct PvpCommandSubject {
    std::string key;
    aoc::world::CharacterSnapshot state;
    const ClientState* cs;
};
std::optional<PvpCommandSubject> pvp_command_subject(const ChatCommandInvocation& in, const std::string& client_key);
void add_pvp_commands(ChatCommandTable& table, const std::string& client_key);

/// Ends Emberspring_PVPOptInProtection on a holder who is flagged now (it requires !IsCombatant && !IsCorrupted): called after
/// every road that flags a player or holds them Combatant. A NonCombatant holder keeps it.
void end_respawn_protection_if_flagged(const std::string& client_key);
/// The owner's PvP tier, as Emberspring_PVPOptInProtection's requirement asks it (`!IsCombatant(GetOwner()) &&
/// !IsCorrupted(GetOwner())`): the IEffectSink's `pvp_combatant_of` and `pvp_corrupted_of`, and the Emberspring service's
/// `respawn_owner_is_combatant`; the service asks the corrupted half by character id, as `respawn_corrupted`. A missing
/// session answers false for both.
bool respawn_owner_is_combatant(const std::string& client_key);
bool respawn_owner_is_corrupted(const std::string& client_key);
/// bUnflagCombatants: a combatant who stands up at a granting spawn is a NonCombatant before the buff is asked for.
void unflag_respawn_combatant(const std::string& client_key);
/// Puts the spawn's Emberspring buff on the owner; the effect engine reads the requirement itself.
bool apply_respawn_protection(const std::string& client_key, uint64_t effect_id);

/// Server policy for combat-logout linger (#1907), read from dev-settings (AOC_COMBAT_LOGOUT_LINGER_OFF,
/// AOC_PVP_LOGOUT_LINGER_SECONDS, AOC_CORRUPTED_LOGOUT_LINGER_SECONDS).
static aoc::pvp::CombatLogoutLingerPolicy combat_logout_linger_policy();
/// Arms `cs.logout_linger` if the departing player is alive, in-world, and Corrupted, Combatant, or in active
/// PvP combat (#1907). Returns true when the character is now held lingering. Caller holds `client_mu_`.
bool arm_combat_logout_linger(ClientState& cs, const std::string& client_key,
                              std::chrono::steady_clock::time_point now);
