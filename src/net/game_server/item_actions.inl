// Included inside GameServer (game_server.h), after consumables.inl.
//
// The player's side of an item that runs action responses (features/item_actions/net/item_actions.h; the testing vendors' gear
// sets, kits and scrolls, docs/item-activation-action-responses.md). The component decides what a use does and in which order;
// this is what each step does to the connection, the bags and the character, each reusing the path that already pays it:
//
//   items + currency + the item itself   one stored step, as a loot box opens (consumables.inl `open_loot_box`)
//   Adventuring experience               WorldState::add_experience, as a kill pays it
//   weapon experience                    the weapons in hand of both sets, as a kill pays it (the rule `award_kill` keeps)
//   profession experience                `grant_artisan_xp`, under the certification's cap
//   a promotion                          the trainer's own decision and commit (certifications.inl `apply_certification`), which
//                                        sends the field-5 delta whether or not a dialogue is open (`close_dialogue`'s `then`)

std::once_flag profession_curves_once_;
std::map<uint64_t, aoc::stats::StatCurve> profession_curves_;
const std::map<uint64_t, aoc::stats::StatCurve>& profession_curves();
void use_action_responses(const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                          const aoc::items::ItemInstance& used, const aoc::items::ItemActivation& activation);
aoc::item_actions::PlayerFacts item_action_facts(const std::string& client_key);
std::optional<int32_t> item_action_profession_level(const std::string& client_key, uint64_t profession);
aoc::item_actions::Commit item_action_commit(const std::string& client_key, const aoc::items::ItemInstance& used, bool consume,
                                             const aoc::item_actions::Gifts& gifts);
void item_action_adventuring(const std::string& client_key, int64_t amount);

/// The weapons in hand of both sets and their leveling types, each once: the rule `award_kill` pays a kill by (pinned there by
/// test_kill_credit, so it is read the same way here and not moved out of it).
struct HeldWeaponClock {
    uint64_t leveling_type = 0;
    std::string line;
};
std::vector<HeldWeaponClock> held_weapon_clocks(const ClientState& cs);
void item_action_weapons(const std::string& client_key, int64_t amount);
void item_action_profession(const std::string& client_key, uint64_t profession, int64_t amount);
void item_action_promote(const std::string& client_key, uint64_t profession);
void item_action_tell(const std::string& client_key, const std::string& text);
void item_action_callout(const std::string& client_key, const std::string& text);
