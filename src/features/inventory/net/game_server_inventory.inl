// Included inside GameServer (net/game_server.h). What a character carries:
// items, the containers they sit in, what is worn, and what is ridden.
//
// The storage side is a conversation rather than a push. The client asks for
// a container it holds a reference to but has no payload for
// (ServerRequestStorageData, after OnRep_ResourceContainers or after a
// mismatch), and every container is re-delivered on the next heartbeat --
// the request only names which one. Using an item, activating one, moving
// one between places and swapping weapon sets all end up here, because all
// of them are the same question: what does this character have, and where.
//
// Mounts are here for the same reason. A mount is an item that is used, and
// what makes it a mount rather than a consumable is that its use stands an
// actor up beside the player, who walks up and gets on it (docs/mounts.md).
// The Summoner's pets sit beside them: a creature opened the same way, with
// its owner on it, though what brings one out is an effect standing on the
// caster rather than an item.
//
// A file split, not a class split -- see game_server_combat.inl.


// ServerRequestStorageData(UItemStorageComponent*): the client asks for a
// container it holds a reference to but no payload for (the resource bag
// after OnRep_ResourceContainers, or any container after a mismatch).
// Parameter: presence bit, then the 128-bit storage GUID. Every container
// is re-delivered on the next heartbeat; the request only names which one.
void handle_storage_data_request(ClientState& cs, const std::string& client_key, const uint8_t* data,
                                 size_t data_len, size_t pos, uint64_t payload_bits);

// ServerSetUseRangedWeapon(bool): the Q weapon swap. A bool RPC parameter
// is one raw bit. The flag is replicated back on PlayerCombatInfo, whose
// OnRep swaps the held weapon set on the client.
//
// A request for the set already held is not a swap, and answering it with
// nothing left a client that had not taken the first answer asking for the
// same set again and again (Bard, 2026-09-29: five requests for the ranged
// set in 103 s, one answered). `WeaponSetPolicy::answer` says what each
// one gets.
void handle_ranged_weapon_toggle(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                 const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);

// The drawn set becomes `ranged`, and the client is told. Three callers: the
// client's own request (`handle_ranged_weapon_toggle`), a swing of the
// other set's weapon that the client made while the server held this one
// (`use_ability`, `WeaponSetPolicy::set_to_adopt`), and `!equip` wearing a
// weapon into the other set (`by_q_key` false, which only words the log).
void apply_weapon_set(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, bool ranged,
                      bool by_q_key = true);

// ServerActivateItem: equip a backpack item (swapping with the worn one)
// or unequip a worn item; the client shows the result from the container
// payloads delivered afterwards.
// ServerItemUsed: the player used an item rather than equipping it. It
// carries the same parameters as the equip request, so the same codec
// reads it; what differs is what the server owes back. A mount item is
// the first case that matters -- the client sends this and waits for the
// server to put the mount into the world (docs/mounts.md).
/// Whether a use's expected item (four FGuid words as 32 hex characters,
/// ItemActivationCodec) is the instance `id` names: the id is those same
/// words (CharacterGuidCodec::parse), so the texts compare case-blind. An
/// id that is no FGuid text cannot be told apart, and is not refused.
static bool same_item_guid(std::string_view wire, std::string_view id);

void handle_item_used(ClientState& cs, const std::string& client_key,
                      const uint8_t* data, size_t bit_count, size_t pos);

/// A mount item's use that neither Summon_Mount nor a dismiss followed,
/// from a client that sends the use alone: the mount it names is summoned,
/// or put away when it is already out.
void settle_pending_mount_use(ClientState& cs, const std::string& client_key);

/// Summon_Mount, the cast a mount item makes: retail's client triggers it
/// with the item in its ItemData, beside the item's own use. The mount is
/// the one whose record the trigger carries, else the one the use named.
void summon_from_trigger(ClientState& cs, const std::string& client_key,
                         const aoc::world::CharacterSnapshot& state,
                         const uint8_t* data, size_t data_len, size_t payload_start, uint64_t payload_bits);

/// What the player wears in the slot this mount is dressed from
/// (ground 70, aquatic 73, flying 72, by the class's MountType), and the
/// class that makes it: `dress_mount` (world/mount_catalog.h). A store
/// that cannot be read costs the cosmetic, not the summon.
aoc::world::MountDress mount_dress(const aoc::world::CharacterSnapshot& state,
                                   const aoc::world::MountClass& mount);

// Puts the mount into the world, standing: an actor of the class the
// item's own record names -- or the one a worn mount cosmetic dresses it
// as (`mount_dress`) -- about six metres ahead of the player and a
// little to its left, facing the way the player faces -- retail's Raptor
// stood 637 cm out at 6.8 degrees left, a Ram 596 cm at 8.8
// (mount_summon_raptor 3.375). Summoning is not riding: retail's summon
// sends no ClientRestart, attachment or MountPtr; the player walks up and
// gets on (ride_mount). With !mountdrive on, it gets on at once, as it
// did before the two were apart.
//
// One summon, the playtest line's: the lifecycle a player was seen to
// summon, walk up to, ride, sprint on, get off and dismiss live. What it
// takes from origin/develop's summon (15c4df26, d0520f01) is the frame it
// runs in: the channel ring and the GUID slot that follows its channel
// (net/npc/mount_channels.h), the randomizer every open derives
// (protocol::randomizer_for), each channel's own reliable count
// (NpcEmitter::first_open_sequence), the parts at retail's offsets
// (MountLayout) and the class's own seat socket and interaction point
// (design/mount-classes.json). develop's open-and-seat summon, which its
// own notes say a mount left standing cannot be driven from, is gone.
// `used_instance` is the id of the copy the player used (ServerItemUsed's slot), empty when the use named none.
void summon_mount(ClientState& cs, const std::string& client_key,
                  const aoc::world::CharacterSnapshot& state, uint64_t item_id, const std::string& name,
                  const std::string& used_instance);

// The mount is out; the effect that brings it in is over. Retail clears
// bIsSummoning 0.47 s after the open (mount_summon_raptor 3.842), and a
// dismissed mount walks away for 3.1 s before its channel is let go
// (mount_dismiss_raptor 2.370 to 5.47).
static constexpr auto kMountSummoningFor = std::chrono::milliseconds(467);
static constexpr auto kMountDissolvesFor = std::chrono::milliseconds(3100);
// And a dismissed mount cannot be called again for a second.
static constexpr double kMountSummonCooldown = 1.0;
// A mount left standing is put away once its owner is this far from it: ABaseCharacter's
// MountDesummonDistanceCentimeters, 10000.0 in its constructor (protocol notes, +0x10D8), which
// no mount Blueprint overrides; Mount_Grounded_Base, Mount_Flying_Base and Mount_Aquatic_Base set
// bEnableMountDistanceDesummon (+0x10D5, off natively). That it is measured every heartbeat, in 3D, is INFERRED: the
// check itself (CheckForDismountDesummon) is not protocol-analyzed. docs/mounts.md "Left behind".
static constexpr double kMountDesummonDistanceCm = 10000.0;
// How fast it leaves, and the step the heartbeat moves it in. Retail's
// dismissed Raptor covered 58 cm in the 67 ms between two of its own
// updates; this loop runs at 200 ms, so it takes fewer, longer steps.
static constexpr double kMountLeavesAtCmPerSecond = 870.0;
static constexpr double kHeartbeatSeconds = aoc::net::kMountHeartbeatSeconds;
// MountAbility_Sprint: its record is a five-second buff whose only stat
// modifier is MoveSpeedMult, `0.35 * GetStat(GetSource(), ...)` -- a
// third again as fast (design/effect-records.json 0x5429e70e9a36474f). What
// it adds is the mount's `sprint_bonus` (aoc::world::mount_sprint_bonus,
// world/road_network.h): 1.35 off a road, as retail's; on a road its share of
// the road's speed too (`mount_speed`, docs/mounts.md "Roads").
static constexpr double kMountSprintSeconds = 5.0;
// How long the Dash waits before it can be used again: both Dash records'
// cooldown, "30" with one charge (design/ability-definitions.json), and the
// 30.0 retail's every entry carries (net/npc/mount_sprint.h). Read from the
// record (`mount_sprint_cooldown`); this is only for a record whose cooldown
// is not a plain number.
static constexpr double kMountSprintCooldownSeconds = 30.0;
double mount_sprint_cooldown(uint64_t record);
/// The mount's MoveSpeedMult, as a change onto the sheet the client
/// already holds rather than a fresh one: its row keeps the id the summon
/// gave it, and the delta chains onto the last key.
void set_mount_speed(ClientState& cs, const std::string& client_key,
                     ClientState::ActiveMount& mount, float multiplier);

/// ServerTriggerAbility, arriving on a mount's own ability component
/// rather than the player's. The client sends the mount's Sprint there
/// (live, 2026-09-23: channel 204, field 28, the record in its
/// parameters) and nothing here answered it, so the bar's one button did
/// nothing. Answered as retail answers it (net/npc/mount_sprint.h): the
/// Dash's entry in the mount's own Cooldowns, then the speed; refused while
/// the last Dash's window runs. Returns true when the block was ours to
/// handle.
bool handle_mount_component_rpc(ClientState& cs, const std::string& client_key, uint32_t channel,
                                const uint8_t* data, size_t data_len, size_t pos, size_t end);
/// The rider's last Dash (ClientState::mount_dash), carried onto the mount just summoned while its window runs: the
/// entry goes into the new actor's Cooldowns, so its bar shows the time left and `handle_mount_component_rpc` refuses a
/// Dash until it ends (#1713). Nothing when no window runs.
void carry_mount_dash(ClientState& cs, const std::string& client_key);
// What retail's DissolveTimer carries at each end: the component's own
// tick step, not a duration.
static constexpr float kMountDissolveStep = 0.0668f, kMountDissolveStepOut = 0.0334f;
void settle_mount_effects(ClientState& cs, const std::string& client_key);

// Where a mount's parts sit, from its actor's id: retail's own offsets,
// the same in all six mount opens of pcaps/captures.zip (MountLayout,
// net/npc/npc_emitter.h), every one of them even. NpcEmitter::rider_block
// writes RiderPtr at MountLayout::kInteractInfo, so the summon names the
// same place; the playtest line's own run (InteractInfo +1 ..
// MountComponent +9) had odd ids among it, which the allocator's own note
// warns the client may read as an inline export (protocol/net_guid_allocator.h,
// PM52). The mesh (+16) and the capsule (+30) are this server's own, at
// ids retail's run never names; +22..+28 are a crate mule's saddle bags.
static constexpr uint64_t kMountInteractInfo = aoc::net::MountLayout::kInteractInfo,
                          kMountCharacterInfo = aoc::net::MountLayout::kCharacterInfo,
                          kMountStats = aoc::net::MountLayout::kStats;
static constexpr uint64_t kMountAbilityComponent = aoc::net::MountLayout::kAbility,
                          kMountInteractable = aoc::net::MountLayout::kInteractable,
                          kMountMesh = aoc::net::MountLayout::kMesh,
                          kMountCapsule = aoc::net::MountLayout::kCapsule,
                          kMountCombatInfo = aoc::net::MountLayout::kCombatInfo,
                          kMountComponent = aoc::net::MountLayout::kMountComponent;
static aoc::protocol::emit::MountLinkCodec::Reference mount_component_reference(
        const ClientState::ActiveMount& mount);
// Whether the class the mount was opened as names its UMountComponent
// and its InteractableComponent (design/mount-classes.json
// `mount_component`, `interactable_component`): the summon exports each
// only then, and a block addressed to a component that was never
// exported names nothing the client can find. Three vehicle records name
// neither. Recorded at the summon, because a mount dressed as a
// cosmetic's class was opened with that class's names, not its item's.
struct MountClassNames {
    bool mount_component = false;
    bool interactable = false;
};
static MountClassNames mount_class_names(const ClientState::ActiveMount& mount) {
    return {mount.has_mount_component, mount.has_interactable};
}
bool has_mount_component(const ClientState::ActiveMount& mount) {
    return mount_class_names(mount).mount_component;
}
// The mount's own FGuid, which retail writes into its BaseCharacterInfo:
// a creature that is not a stored character still needs one, and the
// actor's id is what makes this summon this creature.
static std::array<uint32_t, 4> creature_guid(const aoc::protocol::emit::FIntrepidNetworkGUID& actor);
// Which owned copy of the item this mount came out of, for the mount
// component's ItemInstanceGuid. A mount summoned by a GM command has no
// copy, and then there is nothing to name; nor is there when the store
// cannot be read, which must not take the receive thread down with it.
// The copy `used_instance` names when the bag holds it as this item, else
// the first copy in the bag.
std::array<uint32_t, 4> item_instance_guid(const std::string& owner_id, uint64_t item_id,
                                           const std::string& used_instance);
// The rarity of the copy `instance` names in the owner's bag (item_instance_guid's answer), from its own quality;
// the item's default quality when the bag holds no such copy (a GM summon names none); Common (0) when the store
// or the design data cannot be read.
// The mount item's, never a worn cosmetic's: it decides the speed (docs/mounts.md "Speed by rarity").
uint8_t summoned_item_rarity(const std::string& owner_id, uint64_t item_id, const std::array<uint32_t, 4>& instance);
// The nine stats retail's summon open carries on the everyone-proxy field
// (mount_summon_raptor 3.375). Health and MaxHealth are the mount's health
// bar; MoveSpeedMult is what its movement scales by; CharacterType is what
// tells the client this is a mount and not a player.
//
// Nine, not develop's ten. The merge of 2026-09-27 kept develop's
// GravityScale here beside retail's nine, and with the AlignmentComponent
// it put 128 more bits into every mount and pet open: 102 of the 149
// mounts no longer fitted their exports into one piece and were not
// summoned at all ("exports take 8289 bits, more than one piece can
// carry"), and 43 went out in three pieces, where playtest had summoned
// every one in two, with its animation, live.
static constexpr uint32_t kMountStatArrayKey = 19;
static std::vector<aoc::wire::StatArrayItem> mount_stats();
static constexpr size_t kMountOpenPieceBits = aoc::net::kMountOpenPieceBits;
// The input a rider gets on by: InteractionInputData[2], 'Mount_Interaction',
// the ZoneID of every retail ServerInteractWithInteractableComponent.
static constexpr uint16_t kMountRideZone = 2;
// UInteractableComponent::ClientSideHandleInteractionAnimation, the first
// of its four net functions and field 15 of its class cache -- which is
// what retail's mount-up sends on the component, 146 parameter bits
// (mount_mounting_raptor 3.583).
static constexpr uint32_t kInteractionAnimation = 15;
// The mount's Dash is not one record for every mount: it is what the
// opened class's AbilityComponent knows (MountClass::sprint_ability,
// design generator) -- plain MountAbility_Sprint, which the four
// family bases set, or MountAbility_Sprint_AllowSwimming, which the
// Shoalskipper, Tidesnapper, Tidebreaker and Verdant Voyager Blueprints set
// over it (retail's Shoalskipper: movement_mounts pkts 1749-1751 and
// 1857/1858). The summon records it on the mount (ActiveMount::sprint_ability)
// and the bar, the open, KnownAbilities and the trigger all name that one.
static aoc::protocol::emit::FIntrepidNetworkGUID mount_part(const aoc::protocol::emit::FIntrepidNetworkGUID& actor,
                                                            uint64_t part);

/// The mount's bar: its Dash (`sprint_ability`, the mount's own record), and
/// nothing else. Retail empties the vehicle bar of mount and vehicle entries
/// first and then sends that one slot, at summon and again at mount-up
/// (mount_summon_raptor 3.347 and mount_mounting_raptor 3.583, both a
/// 513-bit one-slot payload).
///
/// The Dismount button beside it is not part of this: it is bank 18 slot
/// 1 of the player's own saved bar, which retail sends with the rest of
/// the bar (3.670). `mount_bar_default` puts it there.
void send_mount_bar(ClientState& cs, const std::string& client_key, uint64_t sprint_ability);
    void send_pet_bar(ClientState& cs, const std::string& client_key);
    // PetArray + PetSpawnerEffectId on the owner's InteractInfo, naming the pet.
    bool send_pet_array(ClientState& cs, const std::string& client_key);
    void send_pet_stopped(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet);

/// The Dismount button, where retail's player kept it. A character that
/// has never dragged one out has no way off a mount otherwise, so a bar
/// with nothing in that slot is handed one; a player who put something
/// else there keeps it.
static std::vector<aoc::protocol::emit::ActionbarSlot> mount_bar_default(
        std::vector<aoc::protocol::emit::ActionbarSlot> bar);

/// On the mount: the player hands its character over and drives the
/// mount. Retail's answer to ServerInteractWithInteractableComponent on
/// the mount's InteractableComponent (mount_mounting_raptor 3.583):
/// ClientRestart with the mount, the camera mode, the bar again, the
/// rider seated on the mount's mesh at its socket in the zone it came in
/// by -- the client takes the rider's animation from that zone's
/// AttachmentAnimation -- and MountPtr.
///
/// The one way on, whatever asks: a 78 naming the mount
/// (`interact_own_mount`, from `handle_interact` and
/// EmberspringService::handle_shrine_interact) and
/// `!mountdrive`'s summon both end here. It replaced origin/develop's
/// `seat_mount_rider` + `hand_over_mount_control`, which seated the rider
/// and handed control over through ControlledExternalPawn -- an earlier
/// build's idea of riding that retail's own mount-up never sends.
void ride_mount(ClientState& cs, const std::string& client_key, uint16_t zone);

/// ClientSetCameraMode, as retail sends it on getting on and off: one
/// hardcoded name, EName 204 (18 parameter bits, '67 0a 00').
void send_camera_mode(ClientState& cs, const std::string& client_key);

/// ServerInteractWithInteractableComponent(Interactable, Counter, ZoneID):
/// ABaseCharacter's, pawn field 78 -- how retail's client gets on its
/// mount (mount_mounting_raptor 3.501: the mount's InteractableComponent,
/// zone 2). A crate mule is got on by a saddle-bag interactable of its
/// own, so any part of the player's own mount will do: an id in
/// [actor, actor + kMountGuidStride), with the actor's own server id and
/// randomizer (net::part_of_own_mount).
///
/// Not every 78 on a crate mule is a ride, though: one on a saddle bag
/// with no ZoneID is the bag's "Place Crate" (SADDLE1 pkt39, fish
/// pkt304), which puts the crate on the back into the bag or takes the
/// bag's out (trading.inl, `use_saddle_bag`; net/character/
/// mule_interaction.h). ZoneID 2 on a bag rides (fish pkt919), and every
/// other 78 on the player's own mount rides as it always did, in its
/// ZoneID or, with none, the ride input's own zone.
///
/// The 78 is read by `handle_interact` (trading.inl,
/// HomeAttunementCodec::read_interact), which asks this first, then the
/// traders, then EmberspringService::handle_shrine_interact -- which asks
/// this again through IEmberspringSink::ride_own_mount. True when it
/// named the player's own mount, and has been answered; false leaves it
/// to the next lookup, and does nothing else.
bool interact_own_mount(ClientState& cs, const std::string& client_key,
                        const aoc::protocol::emit::FIntrepidNetworkGUID& target, std::optional<uint16_t> zone_id);
// One block on the mount's own channel, at the sequence after the last
// reliable one this connection sent there (NpcEmitter::first_open_sequence,
// the rule every mount and pet channel keeps), kept for resending
// (remember_reliable; docs/mounts.md "Resent"). A pet's channel takes its
// blocks the same way, and a boat's.
bool send_on_mount_channel(ClientState& cs, const std::string& client_key, uint32_t channel,
                           const aoc::protocol::emit::BunchWriter& block);

/// Off the mount, the mount left standing: retail's unmounting capture
/// is General_Dismount_Elevated, and then the client drives its own
/// character again. Control goes back with ClientRestart naming the
/// player's own pawn and the controller attached to that pawn again; the
/// seat, the rider's MountPtr and the mount's RiderPtr are undone, and
/// the ride input is opened for its owner so the Mount prompt is there
/// again (mount_unmounting_raptor 4.644).
///
/// Everything that takes a rider off ends here: the dismount abilities
/// (`is_dismount`), ServerDismountInteraction, a dismiss
/// (`desummon_mount`) and so the rider's death (`settle_player_death`)
/// and a mount the client could not spawn.
void dismount_mount(ClientState& cs, const std::string& client_key, const std::string& why);

/// The mount put away: off it first, then it walks away dissolving.
/// Retail's dismiss sends ServerDismountInteraction and ServerDesummonMount
/// together, makes the mount invulnerable and untargetable, sets
/// bIsDesummoning, and only 3.1 s later clears the player's MountablePet
/// and lets the actor go (mount_dismiss_raptor 2.370 to 5.47).
///
/// The one way a mount goes, whatever asks: the stable panel's
/// ServerDesummonMount, a second use of its item, another mount summoned,
/// the rider's death (`settle_player_death`) and a mount the client could
/// not spawn. It replaced origin/develop's `put_mount_away`, which closed
/// the channel at once.
void desummon_mount(ClientState& cs, const std::string& client_key, const std::string& why);
/// True when `cs` currently has a non-dissolving summoned mount backed by item instance `instance` (#1572).
bool active_mount_uses_item(const ClientState& cs, const std::string& instance) const;
/// Desummons `cs.active_mount` if its backing item instance is no longer in `after` (#1572).
void reconcile_active_mount(ClientState& cs, const std::string& client_key,
                            const aoc::items::InventorySnapshot& after, const char* why);

// Getting off is an ability, not ServerDesummonMount: the design data has
// two, both in the General class every character is given
// (abilities/ability_loadout.h), so they arrive as ordinary triggers.
// `_Elevated` is leaping off in the air. Cooldown 1.0, no cost. Either
// one, with a mount out, is `dismount_mount`.
static constexpr uint64_t kDismountGrounded = 0x5429e8664dcf0000ULL;  // General_Dismount_Grounded
static constexpr uint64_t kDismountElevated = 0x5429e862748a0000ULL;  // General_Dismount_Elevated
static constexpr bool is_dismount(uint64_t ability_id) {
    return ability_id == kDismountGrounded || ability_id == kDismountElevated;
}
// The seat the rider is attached to, as a fallback only. The retail
// capture (pcaps/captures.zip, captures/movement_mounts) carries the
// FName "MountSocket" in a mount packet, and most mount blueprints'
// UMountComponent::MountSocket holds exactly that -- but not all: the
// Wyrmling, DrakeOfTheCanopy and VeteranAuriteDrake blueprints set
// MountComponent.MountSocket and SocketToAttachTo to "MountSocket_01"
// (10 of 149 catalog entries carry that socket name). The seat now
// takes the socket from the catalog's own `rider_attachment_socket`
// (mount_catalog.h) and only falls back to this constant when an entry
// has none. MountingSockets, the array on the character, is where a
// rider walks up to mount, not where it sits (docs/mounts.md).
static constexpr const char* kMountSocket = "MountSocket";
// ClientRestart as the live class cache numbers it, and the bits its
// single parameter occupies: the written bit plus the 128-bit GUID.
static constexpr uint32_t kClientRestartField = 45;
static constexpr size_t kClientRestartParameterBits = 129;
// The PlayerController's own channel, the one its RPCs already use.
static constexpr uint32_t kControllerChannel = 3;
/// mount_catalog, now owned by `DesignLibrary` (src/net/design_library.h).
const aoc::world::MountCatalog& mount_catalog() { return catalogs_.mount_catalog(config_.design_directory); }

// ── A mount's health (world/mount_sheet.h, world/mount_vitals.h; docs/mounts.md "Health") ──────────────────────────
// Each class's level, lists and death lifespan, and the switches: config/mount-stats.json beside the server, read once.
// Missing, every mount keeps the one 1179 sheet it had before, and says so once.
const aoc::world::MountStatsCatalog& mount_stats_catalog();
// The sheet of `mount`'s class, computed once per class off the design data; the old one (`MountSheet{}`) for a class
// the file does not name or a server without stat design data.
std::shared_ptr<const aoc::world::MountSheet> mount_sheet_of(const aoc::world::MountClass& mount);
// Unix seconds: the clock a mount item's LockExpiration is on (retail's dead Wolf, tank 0203 pkt 219).
static int64_t unix_seconds();
// The key a mount item's health is kept under between summons: its owner and its item instance, or its record id when
// the store names no instance (a GM's summon).
static std::string mount_vitals_key(const std::string& owner_id, const std::array<uint32_t, 4>& instance,
                                    uint64_t item_id);
// Whether a summon of the item under `key` is refused because the mount is dead and its lock runs: said to the
// player as retail's client says it, as a callout (CalloutQueueReplication, like retail's "Cannot summon mount here.").
bool mount_summon_refused(ClientState& cs, const std::string& client_key, const std::string& key,
                          const std::string& label);
// The mount's health kept for its item, for the next summon (and a relog, while this server runs).
void store_mount_vitals(const ClientState::ActiveMount& mount);
// Its Health on the array the open filled, as a change chained onto the last key (as `set_mount_speed`).
void send_mount_vitals(ClientState& cs, const std::string& client_key, ClientState::ActiveMount& mount);
// bInCombat on its CombatInfo (handle 16), when it differs from what was last said.
void show_mount_in_combat(ClientState& cs, const std::string& client_key, ClientState::ActiveMount& mount,
                          bool fighting);
// Whether a blow can land on it: alive, out of its appear effect, not on its way out.
static bool mount_strikable(const ClientState::ActiveMount& mount);
// The mount as a creature's blow reads its target: its level, its sheet's defences and its health.
aoc::world::CharacterSnapshot mount_target(const ClientState::ActiveMount& mount);
// A ridden mount's own landing (`feed_mount_fall`): GameStatProfile's FallDamageFormula on the mount's own sheet, as
// UMountComponent::TickComponent's fall tick prices it (protocol-ref -> protocol-ref -> ApplyFallDamage protocol-ref),
// taken raw off its health; at nothing it dies of the fall. The rider takes nothing (docs/fall-damage.md "Mounts").
void land_mount_fall(ClientState& cs, const std::string& key, const aoc::players::FallLanding& landing);
// What a creature's blow of `dealt` does to the owner's mount, whatever struck it: a swing's landing
// (`land_npc_attack_on_mount`) or the tick of a creature's zone it stands in (`land_creature_zone_tick`).
std::optional<aoc::net::CompanionDamageResult> land_blow_on_mount(ClientState& cs, const std::string& owner_key, const aoc::world::NpcCombatant& npc,
                        double dealt, const std::string& with, const std::string& how,
                        const HitRecords& records, bool magical, bool native_damage = false);
// At nothing: the rider put back on their character, the body dead for its DeathLifespan, out of combat, and the item
// locked for the self-revive cooldown (UMountComponent::OnMountDeath, protocol-ref).
void mount_dies(ClientState& cs, const std::string& client_key, const std::string& by);
// The backpack's payload alone, sent again as it stands (each item through ItemInstanceCodec::from_owned, so a dead
// mount's item carries its lock): what the bag redraws a changed item from. Only once the login's delivery exported
// the backpack (`equipment_restore_sent`); never a re-delivery of everything, which refills the vitals
// (`restore_equipment`). False, and said, when it is not sent.
bool resend_backpack(ClientState& cs, const std::string& client_key, const char* why);
// Once a second beside the character's own: HealthRegeneration, five times as fast out of combat.
void regenerate_mount(ClientState& cs, const std::string& client_key, double seconds);
// The mount under a hate-map key of its own (world/pet_hate.h), for a creature's area blow and its zones.
aoc::world::Contender mount_contender(const ClientState& cs, const std::string& owner_key,
                                      const aoc::world::Contender& owner);
std::optional<aoc::world::MountStatsCatalog> mount_stats_catalog_;
std::map<std::string, std::shared_ptr<const aoc::world::MountSheet>> mount_sheets_;
std::map<std::string, aoc::world::MountVitals> mount_vitals_;

// One chat line at login naming every mount the character carries that
// the client will refuse to use (docs/open-defects.md). A mayor mount's
// requirement is evaluated by the client in ValidateItemUse, and when it
// fails nothing is sent and nothing is shown: the Winter Gryphon
// right-clicked live on 2026-09-22 produced no ServerItemUsed at all. The
// server never hears of the attempt, so this is said up front instead,
// once per login, beside the welcome line. Without --restore-equipment the
// backpack is never sent, and there is nothing on the screen to warn about.
void warn_of_gated_mounts(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                          const aoc::world::CharacterSnapshot& state);

/// pet_catalog, the same way (world/pet_catalog.h).
const aoc::world::PetCatalog& pet_catalog() { return catalogs_.pet_catalog(config_.design_directory); }

// ---- the Summoner's pet ------------------------------------------------
//
// The pet's coming and going is not driven by an RPC. The summon ability
// lands a hit that puts one of three `Pet.Summon` effects on the caster
// and removes the other two; the effect standing is the pet being out, and
// `settle_pets` makes the world match it. A swap therefore costs nothing
// extra -- the data already says the old pet's effect goes as the new one
// arrives -- and so does a dismiss, which is just the effect being taken
// off.
//
// What it does once out is: the pet bar's buttons arrive as
// `ServerSendPetCommand`, field 81 on the pawn or on the pet itself
// (`handle_server_send_pet_command`); a command lands in `handle_pet_command`,
// a kit skill in `handle_pet_ability_use`.
//
// The parts of a pet, from its actor's id, as its open exports them for
// any creature with an owner: InteractInfo +1, BaseCharacterInfo +2,
// StatsComponent +3, its ability component +4, and its AlignmentComponent
// +5 (the Instigator alignment that ties the pet to its owner for MayHelp).
// Its CollisionCylinder +7, the component a hit on the pet names, as a
// summoned mount's open exports its own (net/npc/summoned_mount.h).
static constexpr uint64_t kPetInteractInfo = 1, kPetCharacterInfo = 2, kPetStats = 3,
                          kPetAbilityComponent = 4, kPetAlignment = 5, kPetCombatInfo = 6,
                          kPetCapsule = 7;
// Sixteen GUIDs a pet of its "pet:" block, a slot per pet channel: the
// slot follows its channel round the ring (net/npc/mount_channels.h), so
// a slot is reused only after that channel's close, the mounts' rule.
static constexpr uint64_t kPetGuidStride = 16;
static constexpr size_t kPetOpenPieceBits = 7000;
static constexpr uint32_t kPetStatArrayKey = 19;
// Where it appears: beside the summoner rather than in front, so it does
// not walk through them on its first step.
static constexpr double kPetSummonDistanceCm = 260.0, kPetSummonRightDeg = 55.0;
static aoc::protocol::emit::FIntrepidNetworkGUID pet_part(
        const aoc::protocol::emit::FIntrepidNetworkGUID& actor, uint64_t part);
// The pet's AlignmentComponent, whole: `owner_alignments` (the owner's
// own container, `pawn_alignments`) inherited, and its own Instigator
// naming the pet and then `owner` (AlignmentCodec::owned_creature): what
// the summon opens it with.
static aoc::protocol::emit::BunchWriter pet_alignment_block(
        const aoc::protocol::emit::FIntrepidNetworkGUID& actor, const std::array<uint32_t, 4>& owner,
        const std::vector<aoc::protocol::emit::Alignment>& owner_alignments);
static aoc::net::ClassSpawnOptions pet_open_options(
    const aoc::protocol::emit::FIntrepidNetworkGUID& actor, const std::array<uint32_t, 4>& owner,
    const std::string& owner_name, const std::vector<aoc::protocol::emit::Alignment>& alignments,
    const std::vector<aoc::wire::StatArrayItem>& stats);
// The pet's own swing counters: the animation counter a use carries and
// the fast array item each swing is. The playtest line shared these with
// its own creature swings (net/monster_minds.inl), which are gone for
// npc_attacks.inl's; the pet is their one user now.
int32_t pet_animation_counter_ = 0;
uint32_t pet_swing_serial_ = 0;

/// Which of the three pets this character currently has, if any.
///
/// Asked of the effect ENGINE, by actor, not of `character_states_` by
/// character id. The summon's hit is applied through the engine, so the
/// pet effect lives in the engine's holder; the character's own effect
/// list is the ability path's and never sees it. Asking the character
/// meant the summon landed, was logged -- `Summoner_Pet_Guardian on
/// actor 0x19b7900` -- and then nothing spawned, because the answer was
/// always no (live, 2026-09-23).
const aoc::world::PetClass* standing_pet(const std::string& client_key,
                                         std::chrono::steady_clock::time_point* applied_at = nullptr);

/// The world made to match the effect: summoned when one stands and none
/// is out, taken away when none stands, swapped when a different one is.
void settle_pets(ClientState& cs, const std::string& client_key);

/// A pet put into the world beside its summoner. The open is the one the
/// mounts already build -- a creature of a named class, with its owner on
/// its InteractInfo and a stat sheet so it can move -- without the ride
/// input, because nobody gets on a pet.
void summon_pet(ClientState& cs, const std::string& client_key,
                const aoc::world::CharacterSnapshot& state, const aoc::world::PetClass& pet);

/// A pet's brain: a creature that follows one person and nobody else.
///
/// `NpcBrain` already does all of this for a monster chasing a player --
/// it runs the trail, stops at reach, steps back when the player walks
/// into it and faces them (world/npc_brain.h) -- so a pet is that brain
/// with a different set of distances and no attacking. It notices its
/// owner from any range, never leashes home, and stops a couple of metres
/// off rather than at arm's length. The creatures themselves fight with
/// world/npc_aggro.h and npc_movement.inl now; the pet is NpcBrain's one
/// user.
static aoc::world::NpcBrainConfig pet_brain_config();
// How far off it settles. Close enough to read as "yours", far enough not
// to stand inside you.
static constexpr double kPetHeelCm = 220.0;
// How long the navmesh may have no way to its owner before a following pet
// teleports to them (`step_pet`). Chosen: a jump or a corner of the mesh is
// shorter, a roof is longer.
static constexpr std::chrono::duration<double> kPetLostSeconds{2.0};

// How hard its basic swing hits when it cannot be priced, and how often. A
// swing and a kit hit on a creature are priced off the pet's own stat sheet
// (`pet_blow_on_npc`); this flat number is only for a pet with no sheet (its
// owner's not declared yet, or a kind the data gives no stat list) and for a
// kit hit on a player, scaled by the hit's coefficient (`pet_kit_damage`).
static constexpr int32_t kPetSwingDamage = 12;
// How far a ranged pet (the Mystic; the Hunter in ranged stance) strikes from.
// The export carries no range for these attacks (valid_distance 0), so 15 m.
static constexpr double kPetRangedCm = 1500.0;
static constexpr auto kPetSwingInterval = std::chrono::milliseconds(1800);
// The key the design data gives a pet's basic attack hit (Summoner_Pet_Guardian_Attack).
static constexpr int kPetAttackHitKey = 99;

/// Whatever the pet is heading for: a mob it is fighting, else its owner.
/// A dead or vanished quarry is forgotten and it comes back to heel.
std::optional<aoc::world::NpcPoint> pet_quarry(ClientState& cs, ClientState::ActivePet& pet);

/// One step of the pet's own movement, run from the heartbeat.
void step_pet(ClientState& cs, const std::string& client_key);

// The one key the pet's brain ever chases. See `step_pet`.
static constexpr const char* kPetQuarryKey = "quarry";

/// The pet's swing, shown on its own ability component the way retail
/// shows a monster's (the rogue captures' bear): the ability it used,
/// aimed at what it hit, with the montage the client has to be handed
/// before it can play anything. The previous swing is ended first -- the
/// same item again with a null montage -- or the animation holds.
///
/// ActiveAbilityCodec::monster_ability, the delete-and-change delta the
/// bear's swings are rebuilt from bit for bit, on the component the pet's
/// open minted. A creature's own swing goes through `active_ability_at`
/// and its one item replaced in place (npc_attacks.inl); the two never
/// address the same component.
///
/// `friend_pawn` aims it at a friendly player instead (the Mystic's Heal,
/// thrown at the friend it was set on), at `friend_at`.
void play_pet_swing(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet,
                    const aoc::world::NpcCombatant* mob, uint64_t ability,
                    const aoc::abilities::CastSectionCatalog::Montage& montage,
                    const aoc::protocol::emit::ObjectReference* friend_pawn = nullptr,
                    const std::array<double, 3>* friend_at = nullptr);
aoc::protocol::emit::ActiveAbility pet_swing_use(const ClientState::ActivePet& pet,
                                                 const aoc::world::NpcCombatant* mob, uint64_t ability) const;
/// The pet's swing ended: its item again with a null montage, which stops a
/// held pose (Guard_Toggle's). Nothing when no swing is playing.
void end_pet_swing(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet,
                   const aoc::world::NpcCombatant* mob = nullptr);
/// Whether pressing `ability_name` now takes a toggle's effect back off the pet.
bool pet_toggles_off(const ClientState::ActivePet& pet, uint64_t ability_id, const std::string& ability_name);

/// The pet lands a blow on what it is fighting.
void pet_strikes(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet);
/// The pet's blow killed `victim`: its death, sent as a player's kill sends
/// it, and the owner's experience.
void pet_kills(ClientState& cs, const std::string& client_key, uint64_t victim, const aoc::world::NpcStrike& strike);

/// Something attacked the pet's owner. A pet that is not Passive takes it
/// as its own quarry, unless it already has one.
void pet_defends(const std::string& client_key, uint64_t attacker);

/// Phase Out landed on the pet: a house rule on top of P441 (Keith,
/// 2026-10-29, "it should have returned and followed me"). The pet obeys a
/// Follow press (`handle_pet_command`) and every creature holding the pet
/// drops it until `until` (`phase_out_drops_aggro` on the pet's hate key).
void phase_out_returns_pet(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet,
                           std::chrono::steady_clock::time_point until);

/// `Summoner_PetCommand_*`, triggered as an ability like any other. The
/// generic path has already charged and cooled it down; this is what each
/// one MEANS. Returns true when the ability was a pet command.
bool handle_pet_command(ClientState& cs, const std::string& client_key, uint64_t ability_id,
                        bool spot_in_last_trigger = false);
/// The client's own pet-command RPC (field 81 of ABaseCharacter): a slot
/// dragged out of the spellbook sends it on the pawn, the pet bar on the pet
/// itself. `via` names the pet's channel for a pet bar press, else null.
void handle_server_send_pet_command(ClientState& cs, const std::string& client_key, const uint8_t* data,
                                    size_t pos, size_t payload_bits, const char* via = nullptr);

/// The owner's PetCommandAbilityId / PetStance (MountLinkCodec::pet_command):
/// the pet's last order and its stance, which the pet bar reads.
void send_pet_command_state(ClientState& cs, const std::string& client_key, uint64_t command_ability);
// The pet's Health and Mana as its pools hold them, and its owner's
// Summoner_Essence, on its own channel.
void send_pet_pools(ClientState& cs, const std::string& client_key);
// The Summoner_Essence a character holds (0 without a session).
float owner_essence(const std::string& client_key);
// Amplify: its buff on the pet (shown on the pet's StatsComponent), and
// taken off again when it runs out. True when the ability was Amplify.
bool handle_pet_buff_use(ClientState& cs, const std::string& client_key, uint64_t ability_id);
// What any other owner ability's data lands on the pet (abilities/pet_landings.h:
// Phase Out's `_Pet` hit, Bond's `Summoner_Bond_Pet`), put on and shown there.
// False when the ability lands nothing on a pet.
bool land_owner_use_on_pet(ClientState& cs, const std::string& client_key, uint64_t ability_id);
void end_pet_amplify(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet);
// One effect record shown on, or taken off, the pet's StatsComponent under
// entry `item` (Amplify's, Reconstruct's). False when nothing was sent.
bool show_pet_effect(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet,
                     const std::string& record_name, uint32_t item, double seconds);
void end_pet_effect(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet,
                    const std::string& record_name, uint32_t& item);
// The pet's own copy of its Pet.Summon effect (endless), at the summon and
// again with the 1.5 s link resend, under entry kPetSummonItem.
static constexpr uint32_t kPetSummonItem = 3;
void show_pet_summon(ClientState& cs, const std::string& client_key);
// Reconstruct (its effect on the pet) and Transpose (owner and pet swap
// places). True when the ability was one of the two (world/pet_vessel.h).
bool handle_pet_aimed_use(ClientState& cs, const std::string& client_key, uint64_t ability_id);
// One of the pet's own abilities pressed by its owner: the pet performs it.
// True when the ability was a Summoner_Pet_* one. `charged`: the press came
// through the owner's ability path, which took a cooldown charge for it that
// a refusal gives back.
bool handle_pet_ability_use(ClientState& cs, const std::string& client_key, uint64_t ability_id,
                            bool charged = false);
// The owner's cooldown charge for a pet ability the pet refused, given back.
void refund_pet_kit_charge(ClientState& cs, const std::string& client_key, uint64_t ability_id,
                           const std::string& name);
// STTeleport: the pet appears beside its owner, where a summon puts it. False
// when the owner's position is not known.
// Summoner_DimensionalBolt pressed again inside its mark (AnimationIndex 1 or
// 2, world/dimensional_bolt.h): the pet goes to the marked mob, or player its
// owner may still harm (`pet_pvp`), the Hunter behind it. True when the press was that, and so no second bolt.
bool dimensional_bolt_recast(ClientState& cs, const std::string& client_key, uint64_t ability_id,
                             int32_t animation_index);
bool teleport_pet_to_owner(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet);
// Where a pet `standing_cm` tall (PetClass::standing_height_cm) appears beside
// its owner standing at `where`: to the owner's right, on the ground there.
aoc::net::CharacterPosition pet_spot_beside_owner(const ClientState& cs, const aoc::net::CharacterPosition& where,
                                                  double standing_cm);
// The pet performs a kit ability it was pressed for, at `target` (0: none):
// the owner's price, its cooldown, its montage, what it puts on the pet and
// its hits at their moments. False (nothing done) when the owner cannot pay.
bool perform_pet_kit(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet,
                     const aoc::abilities::AbilityDefinition& definition, uint64_t target);
// The installed pet AI's priority/condition list, on the existing kit clock.
bool try_pet_automatic_kit(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet);
// Whether a kit ability is aimed at one mob, the owner's selection (Taunt,
// Eviscerate, Essence Eruption), rather than around the pet or at a friend.
bool kit_aims_at_mob(uint64_t ability_id);
// Whether a leap carries the pet to its mob (the Hunter's Lunge).
bool kit_leaps(uint64_t ability_id);
// Whether the pet holds its ground now: Guard, Brace or a Sit's General_Rest
// standing on it (`rest_only`: the Sit alone).
bool pet_holds_ground(const ClientState::ActivePet& pet, bool rest_only = false);
// Guard, Brace or Sit taken off because an order sends the pet somewhere
// (Follow, Go To Location, Sic): its pose ends and the effect comes off.
// `rest_only`: only a Sit, which any order, stance or kit press ends.
void release_pet_hold(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet,
                      const char* order, bool rest_only = false);
// A queued kit press (`ActivePet::queued_kit`) performed once the pet has
// reached its mob, or dropped when the mob dies or the time runs out.
void run_queued_kit(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet);
// How long a pet runs for a queued kit press before it gives it up.
static constexpr auto kPetKitRunLimit = std::chrono::seconds(8);
// Where a pet `standing_cm` tall stands in z at (x, y), walking at a player's
// height `z`: the landscape's ground plus its standing height wherever `z` is
// on the landscape (world/standing_height.h, as a GM spawn and a chase
// stand), else the floor `z` is on (a town's floor, a dungeon).
// Round 32: the Guardian sank under the ground as soon as it was summoned;
// rounds 36-47: the Mystic, 200 cm half-height, stood half under it at 98.
double pet_ground_z(double x, double y, double z, double standing_cm);
// One hit of a kit ability landed from the pet (world/pet_kit.h): its damage
// on every mob it reaches (the targeting record's volume around `origin`, else
// `target`), its heal on the owner, its effects through the effect engine, and
// what it fires in turn. `struck` is every (hit, mob) this press has landed,
// so a hit strikes each mob once.
// The kit hits whose moment in their montage has come (`ActivePet::pending_kit_hits`).
void land_due_kit_hits(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet);
// The Mystic's Heal on the friendly player it was set on (`ActivePet::heal_target`).
// True while it is in range and healing (it stands and turns to them); false
// when they are out of its range (it follows its owner) or gone (it stops).
bool pet_heals(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet);
// The Mystic's Heal on an allied pet (`ActivePet::heal_pet_actor`, own or another summoner's, #1941).
uint64_t selected_friendly_pet(const ClientState& cs);
bool pet_heals_pet(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet);
// The Heal's projectile landing on `friend_key`: its HealingMod at the owner's
// healing power, confirmed to the friend.
void land_pet_heal(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet,
                   const std::string& friend_key);
void land_pet_heal_on_pet(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet,
                          uint64_t target_pet_actor);
// The pet's basic blow on `victim`, now: its damage, its hate on the pet's
// line, the owner's Essence, the number over the mob and a kill.
void land_pet_strike(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet, uint64_t victim,
                     bool amplified);
// What the pet's hit `damage_hit` at `coefficient` (its magnitude's: the
// Guardian's swing is 0.5 x DamageMod, Stomp 1.25) takes off the creature
// `victim`: retail's DamageMod over the pet's own stat sheet
// (`pet_effect_use`: SummonerPet_Base and its kind's list at its owner's
// level, Summoner_Amplify's DamageMult folded in while it stands), priced
// as a creature's blow on a creature (`sheet_blow_on_npc`), with the hit's own authored roll rules.
// Nothing when the pet has no sheet or no power in the hit's school.
std::optional<NpcBlow> pet_blow_on_npc(const ClientState::ActivePet& pet, double coefficient, uint64_t damage_hit,
                                      const aoc::world::NpcCombatant& victim, uint64_t ability);
// The records a confirmation of a pet's hit names, and whether the owner's
// client already ran that hit itself. It ran only a projectile's: the pet is
// a simulated proxy there and plays its shot's landing (AOC.log, every
// `HandleHit_Internal` on the pet is a `_Projectile_Hit`). A hit the client
// believes it predicted gets no impact FX from the confirmation (client
// protocol-ref skips protocol-ref in protocol-ref), which is how Essence
// Eruption's _Explosion never showed.
HitRecords pet_hit_records(uint64_t ability, uint64_t hit, uint64_t damage, bool moves_nothing);
// A ticking effect going on the pet (`ActivePet::effect_clocks`), its clock
// restarted when it is put on again (Reconstruct is STACK_OverrideAlways).
void start_pet_effect_clock(ClientState::ActivePet& pet, uint64_t effect_id, uint64_t ability);
// The ticks of the effects standing on the pet whose moment has come: each
// tick hit's Health heal at the owner's healing power, through `heal_pet`.
void tick_pet_effects(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet,
                      std::chrono::steady_clock::time_point now);
// A heal landing on the pet: its pools up and sent, and the number over it --
// a confirmation on the pet's own CollisionCylinder, the owner its Instigator,
// which is what the client's floating text asks for (protocol-ref).
void heal_pet(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet, const HitRecords& records,
              double amount);
// Off-retail, cosmetic (`CombatSettings::cosmetic_pet_hit_numbers`): a creature's
// blow on the pet, drawn as a number over it on the owner's screen alone. One
// confirmation to the owner, on the pet's CollisionCylinder, the owner its
// Instigator -- the only way past the client's gate (protocol-ref), which skips a
// hit whose Instigator and struck actor are both someone else. It says the owner
// predicted it, so the client applies no stat and plays no impact for it
// (protocol-ref, protocol-ref): the number is all it does. Nothing on the server
// moves: no hate, no combat log, no meter, no flag. `records` name what struck
// it: a swing's landing, or the tick of a creature's zone it stands in.
void confirm_pet_blow(ClientState& cs, const std::string& owner_key, const ClientState::ActivePet& pet,
                      const aoc::world::NpcCombatant& npc, HitRecords records, int32_t amount);
// The thrown attacks and heals whose projectile has arrived (`ActivePet::shots_in_flight`).
void land_pet_shots(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet);
// When an ability that throws lands from `from` to `to`: its montage's launch
// plus the flight at its projectile's speed (TimingCatalog `impacts`).
// Nothing for an ability that throws nothing: it lands at the swing.
std::optional<double> pet_shot_seconds(const std::string& ability, const std::array<double, 3>& from,
                                       const std::array<double, 3>& to);
// The friendly player `cs` has selected, by connection key; empty for none.
std::string selected_friend(const ClientState& cs);
// Turns the pet to face (x, y) where it stands, when it is far enough off.
void face_pet_toward(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet, double x, double y);
// `origin` is x, y and the height of the ground under it (not a body's middle): what the hit's area is measured from.
bool apply_pet_stack_hit(const std::string& client_key, ClientState::ActivePet& pet, uint64_t ability,
                         const aoc::abilities::EffectHit& hit);
void fire_pet_owner_hits(ClientState::ActivePet& pet, uint64_t ability, const aoc::abilities::EffectHit& hit,
                         uint64_t victim, int32_t damage, std::optional<uint8_t> hit_flags);
void land_pet_hit(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet, uint64_t ability,
                  const aoc::abilities::EffectHit& hit, const std::string& targeting, uint64_t target,
                  std::array<double, 3> origin, int depth, bool amplified,
                  std::set<std::pair<uint64_t, uint64_t>>& struck);
// What a kit ability puts on the pet itself (design/ability-effects.json),
// shown on its StatsComponent; a `_Toggle` ability takes it off again.
void put_pet_kit_effects(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet,
                         uint64_t ability_id, const std::string& ability_name);
// One such effect by id, shared with a hit (Guardian_Guard_Hit) whose own
// effect list is not in the ability's EffectsIds and so put_pet_kit_effects
// never sees it (land_pet_hit's KitAim::Pet case).
void put_pet_kit_effect(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet,
                        const std::string& ability_name, uint64_t effect_id, bool toggle);
// The Hunter's stance effect on the pet, the one its StanceSwap hit puts on
// (Summoner_Pet_Hunter_Stance_Melee / _Ranged); nothing for another pet.
void show_pet_stance(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet);
// Its owner's side of the same stance, Summoner_Pet_Hunter_SummonerStanceRef_Melee
// / _Ranged (the summon hit and StanceSwap_OwnerHit put it on the Summoner):
// kept matching the pet's stance and shown on the owner's own bar although
// the record is EFFECT_Hidden, which the effect engine never shows. Nothing
// for another pet.
void show_owner_stance_ref(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet);
static constexpr uint32_t kPetStanceItem = 4;
static constexpr uint32_t kPetKitEffectItem = 5;   // and up, one per kit effect
static constexpr uint32_t kPetMarkerItem = 40;     // its class marker, clear of the kit effects
// The row the pet's basic attack lands by: its own hit (the Guardian's key 99,
// the Hunter's melee key 1) or, for an attack that only throws, its
// projectile's landing (Summoner_Pet_Mystic_Attack, _Hunter_Attack_Ranged).
const aoc::abilities::HitRow* pet_attack_row(uint64_t attack);
// Assist stance: what the owner hits, the pet joins in on.
void pet_assists(const std::string& client_key, uint64_t victim);
// Where a pet command pressed now sits on the owner's stored bar
// ("bank 1 slot 5 type 8"), for the [Pet] line; empty when on no stored slot.
std::string pet_command_slots(const std::string& client_key, uint64_t command, uint64_t ability);
// What a pet hit gives its owner: Summoner_EssenceGen_Pet_1, for its basic
// attack alone (`essence_per_pet_hit`); `with` names the blow in the log.
void pet_hit_essence(const std::string& client_key, const ClientState::ActivePet& pet, bool amplified,
                     bool basic_attack, const std::string& with);
// Whether Amplify stands on the pet at `now`.
static bool pet_amplified(const ClientState::ActivePet& pet, std::chrono::steady_clock::time_point now) {
    return pet.amplify_item && now < pet.amplified_until;
}

/// Siphon / Extract Vessel: drain the pet and hand what it lost to its owner
/// (world/pet_vessel.h). True when the ability was one of the two.
bool handle_vessel_use(ClientState& cs, const std::string& client_key, uint64_t ability_id);
// The Vessel drain `handle_vessel_use` scheduled, once its montage hit is due.
void settle_vessel_drain(ClientState& cs, const std::string& client_key);
void rebase_vessel_drain(ClientState& cs, const std::string& client_key);
// TempHealth is a float array keyed by the effect that still holds it, not a scalar vital.
aoc::protocol::emit::StatFloatArrayEntry pet_shield_entry(const ClientState::ActivePet& pet) const;
void send_pet_shields(ClientState& cs, const std::string& client_key);

/// What the player has selected, as an NPC the pet can be set on.
uint64_t pet_quarry_of(ClientState& cs);

// Pet versus player (docs/summoner.md "Pet versus player"; world.live_rates `pet_pvp`).
/// What the owner has selected that the pet may be set on: the creature (`pet_quarry_of`), else the hostile player
/// (`selected_hostile_player`) when `pet_pvp_on`, by their effect actor. 0 for neither.
uint64_t pet_hostile_selection(ClientState& cs, const std::string& client_key);
/// The player behind `actor` whom `owner`'s pet may fight: `pet_pvp` on, a live connected player other than the
/// owner, whom the owner may harm (`pair_permissions` Harm, and never a party member: `selection_is_hostile`), as
/// the owner's own selection is asked. Nothing for a creature, for anyone else, or with the switch off.
std::optional<ZonePlayer> pet_player_foe(const ClientState& owner, const std::string& owner_key, uint64_t actor);
/// What the pet fights, as a body: the live creature, or a player foe's stand-in (`player_stand_in`).
std::optional<aoc::world::NpcCombatant> pet_foe_body(const ClientState& owner, const std::string& owner_key,
                                                     uint64_t actor);
/// The reference `viewer_key`'s client holds for the player a pet swings at: its own capsule when it is the
/// viewer's own character, else the struck primitive (`hit_target_primitive`), as a creature's swing names a player.
std::optional<aoc::protocol::emit::ObjectReference> pet_target_reference(const std::string& viewer_key,
                                                                         uint64_t actor);
/// The pet's swing to every other connection that has the pet open (`pet_actor_views`): the same item and array key
/// as the owner's, the montage, and `named_target` (a player it swings at, a friend its Heal is thrown at) named per
/// connection in the use's Targets. `active_targets` (a throw's Offensive and Defensive actors) go ahead of it on the
/// pet's CombatInfo, each slot named per connection. Only while `pet_pvp_on`.
void show_pet_swing(const ClientState::ActivePet& pet, const std::string& owner_key, uint32_t key, uint32_t replaced,
                    const aoc::protocol::emit::ActiveAbility& use,
                    const aoc::abilities::CastSectionCatalog::Montage* montage, uint64_t named_target,
                    const std::optional<std::array<uint64_t, 2>>& active_targets = std::nullopt);
/// A pet's blow priced over its own sheet (`pet_effect_use`) by `price`, with the hit's authored miss, block and
/// critical rolls against `victim_actor`: the common half of `pet_blow_on_npc` and `pet_blow_on_player`.
std::optional<NpcBlow> pet_blow(const ClientState::ActivePet& pet, uint64_t damage_hit, uint64_t victim_actor,
                                uint64_t ability, const std::string& victim_name,
                                const std::function<NpcBlow(const NpcAttackerSheet&, int32_t)>& price);
/// A creature's sheet blow on a player, as `npc_blow` prices a creature's: DamageMod over `sheet` at `level`
/// against the player's own mitigation, the level penalty of `level` over theirs. No rolls (`pet_blow` rolls).
NpcBlow sheet_blow_on_player(const NpcAttackerSheet& sheet, int32_t level, double coefficient, uint64_t damage_hit,
                             const aoc::world::CharacterSnapshot& target);
/// `pet_blow_on_npc` for a player: the pet's sheet against theirs.
std::optional<NpcBlow> pet_blow_on_player(const ClientState::ActivePet& pet, double coefficient, uint64_t damage_hit,
                                          const ZonePlayer& victim, const aoc::world::CharacterSnapshot& state,
                                          uint64_t ability);
/// `land_pet_strike` on a player foe: the blow through `land_on_player` with the owner as its striker (flagging,
/// Corruption, the victim's own number and reactions), the owner's confirmation and Essence.
void land_pet_strike_on_player(ClientState& cs, const std::string& client_key, ClientState::ActivePet& pet,
                               const ZonePlayer& foe, bool amplified);

/// The pet taken away: its actor closed and its channel given back. Not
/// kept for resending, for the mounts' reason: the index comes round
/// again eight summons later, and a close resent once a later pet holds
/// it would take that pet down.
void dismiss_pet(ClientState& cs, const std::string& client_key, const std::string& why);

/// The pet's Pet.Summon effect taken off its owner, which is what puts the
/// pet away (`settle_pets` closes the actor on its next pass). A general
/// take-off, not `revoke` (granted passives only, which this effect is
/// not), so the effect's own `remove` list fires -- the Mystic's
/// `Summoner_Summon_SpiritMystic_Death` (design/effect-records.json).
/// False when nothing of that effect stood.
bool take_pet_summon_off(const std::string& client_key, uint64_t effect_id);

void handle_item_activation(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const uint8_t* data, size_t bit_count, size_t pos);

/// The mount cosmetics the player wears, on its PlayerInfo: each of the
/// three slots' record id that differs from what the client holds
/// (protocol/emit/mount_cosmetic_codec.h, retail's "equip costume
/// mount"), after the storage events of the move, as retail sends it.
/// The client only loads the cosmetic's class ahead of the summon with
/// it; the summon itself is what dresses the mount (`mount_dress`), and a
/// mount already out stays as it was opened.
void replicate_mount_cosmetics(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               const aoc::items::InventorySnapshot& inventory);

/// Once a connection's player is in the world, what it already wears
/// (a client starts every slot at 0, so a character with none is sent
/// nothing at all).
void tell_mount_cosmetics_at_login(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

// The client's containers as ClientReceiveStorageEvent targets.
aoc::protocol::emit::StorageEventReplies storage_event_replies(const ClientState& cs, const std::string& client_key);
// A harvest that fills a stack and spills into a new cell produces two Add
// events for the same (item_id, quality), each getting its own "Acquired
// ... xN" toast by default. ~40 retail toasts in
// transport_crates/aoc_tank_crates_20260208_212153.pcap carry the
// per-grant delta (docs/gathering-wire.md:2229-2241), but none of those
// captures shows a single grant splitting across a stack and a new cell,
// so whether retail then shows one toast or two is unevidenced either
// way. `AOC_LOOT_TOAST_MERGE=1` lets the user pick the merged behaviour;
// default is off, matching the one-toast-per-Add shape every capture
// does show. Read once, cached, via dev_settings (config/dev_settings.h)
// -- same shape as `loot_pile_has_loot_probe()` (loot_piles.inl).
bool loot_toast_merge_enabled() {
    return aoc::config::dev_settings::flag("AOC_LOOT_TOAST_MERGE");
}
// Sends the Remove/Add events that describe an applied change, the way
// retail does; the client applies them without a container re-delivery.
// Returns false when an item cannot be described (the caller re-delivers).
// `grant_toast`: attach retail's "Acquired ..." loot-toast block
// (docs/gathering-wire.md "Loot toast (236 acquired block)") to every Add
// event this call produces -- gathering grants ask for this, ordinary
// moves/equips/inventory edits do not. An item whose definition is not
// resident is still delivered, just without toast text. With
// `loot_toast_merge_enabled()`, Add events for the same (item_id,
// quality) collapse onto one toast (see that function).
bool send_storage_change(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                         const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after,
                         const std::string& instigating_client, const char* tag, bool grant_toast = false,
                         const std::string& transaction = "", bool batch = false);
// The sending half of `send_storage_change`, for events a caller built itself (a craft's Glint Removes, one per take: StationCraft): each encoded as a 236
// -- `batch`: all as one 240 -- and sent to the client. False when one cannot be encoded or a send fails; nothing is sent after that. `owner_id` names the
// character in the log.
bool send_storage_events(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                         const std::vector<aoc::protocol::emit::ItemStorageEventWire>& events, const char* tag,
                         const std::string& owner_id, bool batch = false);

// ServerRequestStorageEvent: apply the move, answer with the derived
// Remove/Add events (or the request with its error status), and re-deliver
// the containers only when the change could not be described.
void handle_storage_event(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                          const uint8_t* data, size_t bit_count, size_t pos);
// The refusal of a storage event, one function for every reason: the request echoed back with `status` on its source and on each of its targets ("Errors are still answered with
// the request carrying the status", docs/storage-events-wire.md:89-90), after a warning that dumps it in full. `payload_start` is the bit where the event's parameters begin in
// `data`, the first byte of that dump. handle_storage_event's refusals of its own come here, and so does the slot lock of a trade (SlotLockedByTransaction), which it answers
// before any container is asked.
void refuse_storage_event(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const uint8_t* data, size_t bit_count, size_t payload_start,
                          const aoc::protocol::emit::ItemStorageEventWire& event, aoc::items::EquipmentService::StorageError status);

// Delivers the persisted backpack and equipment containers once per
// connection after world entry, and again after a local inventory edit.
// Items without a supported creation policy keep their identity but are
// not sent.
void restore_equipment(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

// Opt-in receiver validation: mode 1 tests an empty container; mode 2
// prepares a persisted starting chest through the inventory service. This
// diagnostic sends only that item; normal login wiring is restore_equipment.
void probe_empty_equipment_snapshot(ClientState& cs, const sockaddr_in& addr,
                                    const std::string& client_key);
