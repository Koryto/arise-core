#pragma once
// A test bot drawn as another player: a PlayerPawn open instead of a
// creature's (`!bot look player`, net/test_bots.h).
//
// What the client needs before it draws another player is read out of its
// own replication layout and held against 18 retail opens of other players,
// every block to its last bit (docs/game/re/other-player-layout.md on
// feature/game-knowledge, "The shortest body the client has been seen to
// accept"). This builds that shape with the codecs this server already
// uses for its own characters and its mounts:
//
//   exports     the level, then each component by name under the actor. The
//               class is not exported: the player's own pawn already
//               registers `Default__PlayerPawn_C` as 9327572450991073355/0/0,
//               and retail's opens of other players export no class either.
//   actor       ReplicatedMovement (7) and RemoteRole SimulatedProxy (8),
//               the two the mount open carries and the client accepts.
//   components  at retail's offsets from the actor (+4 BaseCharacterInfo,
//               +6 CombatInfo, +16 Character Appearance, +26 AlignmentComponent,
//               +28 InteractInfo, +30 AbilityComponent, +32 StatsComponent,
//               +38 ActorTrackingComponent, +40 GuildComponent, +42
//               MantleComponent), plus the capsule and FloatingText the
//               server's hits name.
//   identity    CharacterGuid (3..6), CharacterName (8), Race/Gender (10, 11)
//               from the borrowed body, ServerId (12), Level (13),
//               bHasBeenPossessed (22) -- the name plate.
//   body        AppearanceIDs, SharedAppearanceInfoId and CharacterCustomization
//               of the character that spawned the bot (the look is borrowed).
//   alignments  retail's four (player_body.cpp), so the nameplate is not the undefined-relationship green.
//   combat      bIsDead (5) and bInCombat (16) false, PrimaryClassId.Guid
//               (23) of the bot's class: the target frame's class. Without
//               it the client showed the Cleric bot as a Mage. bIsUsingRangedWeapon (29) when the look has one:
//               which weapon set the client draws.
//   held items  UPlayerInfo.HeldItems (field 28) after BaseCharacterInfo's property stream, when the look has
//               any: the weapons in the hands (docs/held-items-wire.md).
//   health      MaxHealth and Health as a creature's open writes them, so
//               the creature path's health updates keep working unchanged.
//
//   guild       GuildName (h3) of the GuildComponent when the look has one: the only property of the guild an open of
//               another player carries (docs/game/re/other-player-layout.md:144, docs/guilds.md "Wire").
//
// Not sent (optional in retail, or not written by this server yet):
// PlayerState.
#include "net/npc/npc_emitter.h"
#include "protocol/emit/alignment_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "world/npc.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aoc::net {

class PlayerBody {
public:
    /// `Default__PlayerPawn_C`, as the player's own pawn registers it.
    static constexpr uint64_t kPlayerPawnArchetype = 9327572450991073355ULL;
    static constexpr const char* kPlayerPawnClass = "/Game/ThirdPersonCPP/Blueprints/PlayerPawn.PlayerPawn_C";

    /// Retail's component offsets from the actor's NetGUID
    /// (docs/game/re/other-player-opens.json), and two free even ones for
    /// the capsule and the floating text.
    static constexpr uint64_t kCharacterInfo = 4, kCombatInfo = 6, kAppearance = 16, kAlignment = 26,
                              kInteractInfo = 28, kAbility = 30, kStats = 32, kActorTracking = 38,
                              kGuild = 40, kMantle = 42, kCollisionCylinder = 44, kFloatingText = 46;

    static protocol::emit::FIntrepidNetworkGUID at(const protocol::emit::FIntrepidNetworkGUID& actor,
                                                   uint64_t offset) {
        return {actor.ObjectId + offset, actor.ServerId, actor.Randomizer};
    }

    /// The components, by name, in the order they are exported and bound.
    static std::vector<std::pair<std::string, uint64_t>> components();

    /// BaseCharacterInfo's property stream: who the bot is (`bShowGMTag`, h23, included when `look.gm_tag` is set so
    /// `UNameplateComponent::GetNameplateType` at protocol-ref sees it on initial spawn).
    static protocol::emit::BunchWriter identity(const world::PlayerBodyLook& look, uint32_t server_id);

    /// AlignmentComponent's property stream, retail's four for another player (Player, NonCombatant,
    /// Instigator with the pawn's own CharacterGuid, PVPSuppressed_Perceiver): without them the client has no
    /// relationship to the pawn and draws its nameplate friendly green (player_body.cpp). `look.pvp` puts the
    /// player's PvP tier in NonCombatant's slot, with Combatant's timer (docs/pvp-flag.md).
    static protocol::emit::BunchWriter alignments(const world::PlayerBodyLook& look);
    /// AlignmentComponent's property stream without PVPSuppressed_Perceiver: paired with `alignments(look)` across two
    /// reliable sends so `FAlignmentContainer::operator==` (protocol-ref) sees a change and fires `OnRep_Alignments`
    /// (protocol-ref -> ABaseCharacter+0x0e30 -> `UNameplateComponent::UpdateNameplateType` protocol-ref) when `bShowGMTag`
    /// toggles on an already-open simulated proxy.
    static protocol::emit::BunchWriter alignments_nudge(const world::PlayerBodyLook& look);
    /// The CharacterInfo component's Level alone (handle 13, the name plate's number), for a view that is open
    /// when the character levels up: the open wrote it once (`character_info`), and nothing else resends it (#91).
    static protocol::emit::BunchWriter level(int32_t level);
    /// The CharacterInfo component's bShowGMTag alone (handle 23, the nameplate's GM tag), true or false: what a complete
    /// view is told before its alignment nudge when the character's tag changes after the open (RemotePlayers::gm_tag_owed).
    static protocol::emit::BunchWriter gm_tag(bool shown);
    /// The CharacterInfo component's bShowGMTag (handle 23) and CharacterTitle (handle 26, e.g. "DEV", a Supporter
    /// badge, or ""): emitted whenever the character's title or DEV tag changes so observers set/clear h26 cleanly.
    static protocol::emit::BunchWriter title_tag(bool shown, std::string_view title);
    /// The CharacterInfo component's bShowGMTag (handle 23) and CharacterTitle (handle 26, "DEV" or ""): emitted when
    /// switching into, out of, or off the <DEV> nameplate tag so observers clear or set the DEV label cleanly.
    static protocol::emit::BunchWriter staff_tag(bool shown, bool dev_tag);
    /// The GuildComponent's property stream for another player's pawn: GuildName (h3) alone, "" for a player who has left
    /// (LEAVE pkt341's cleared name), so a view that is open when the guild changes is resent it (RemotePlayers::guild_changed).
    static protocol::emit::BunchWriter guild(const std::string& name);
    /// Character Appearance's property stream with AppearanceIDs (h3) alone, the whole array: what a view that is open
    /// when the character's worn gear changes is resent (RemotePlayers::appearance_changed). The owner's own pawn is sent
    /// the same array on each change (CharacterReplicationCodec::pawn_components); the base body and the customization
    /// of the open stay as they were.
    static protocol::emit::BunchWriter appearance(const std::vector<world::AppearanceEntry>& worn);

    /// The local player's own AlignmentComponent: its class's starting alignments with no instance, then
    /// `Instigator` naming its own CharacterGuid, as retail gives another player (`alignments`). The client
    /// matches `Instigator` to `Instigator` (Friendly) only on a shared instance, so without this a pet whose
    /// `Instigator` names its owner stays "undefined" to that owner and Ally-only skills find no target.
    static std::vector<protocol::emit::Alignment> own_alignments(const std::vector<uint64_t>& starting,
                                                                 const std::array<uint32_t, 4>& own_guid);

    /// CombatInfo's property stream, retail's shape for another player
    /// (Abnormal's open, 99 bits): alive, out of combat, and the class's
    /// record at PrimaryClassId.Guid. A class this server has no record for
    /// sends no PrimaryClassId rather than a wrong one. `ranged_weapon` adds bIsUsingRangedWeapon (handle 29, after
    /// 23: docs/game/re/other-player-layout.json `detail`, Turtell's block 27 bits). `dead` is bIsDead's bit, the
    /// one every retail open writes (docs/game/re/other-player-layout.md:137): a body that is dead when it opens.
    static protocol::emit::BunchWriter combat_info(const std::string& class_name,
                                                   std::optional<bool> ranged_weapon = std::nullopt, bool dead = false,
                                                   bool in_combat = false, bool in_pvp_combat = false);

    /// CombatInfo's property stream with bIsUsingRangedWeapon alone: what a weapon switch (or the nudge) sends.
    static protocol::emit::BunchWriter weapon_set(bool ranged_weapon);

    /// The actor's own property stream: where it stands, that the client
    /// only shows it (SimulatedProxy), and ReplicatedMovementMode 1 -- retail's
    /// byte for a body on the ground, which the animation's walk flag needs
    /// (player_body.cpp).
    ///
    /// `base`: ReplicatedBasedMovement of the pawn (`PlayerBodyLook::floor`): when set, handles 23 (BaseID) and 28
    /// (MovementBase) follow RemoteRole, before 33.
    // `in_stealth` writes bInStealth (handle 66) before the terminator. Omitted
    // when false: the field is optional and its default is not in stealth.
    static protocol::emit::BunchWriter actor_state(double x_cm, double y_cm, double z_cm, double yaw_deg,
                                                   const NpcEmitter::MovementBase* base = nullptr,
                                                   bool in_stealth = false);

    /// The whole payload (exports, SerializeNewActor, blocks); `split` is
    /// where the export section ends.
    static size_t build_payload(const protocol::emit::FIntrepidNetworkGUID& actor,
                                const world::NpcPlacement& placement,
                                protocol::emit::BunchWriter& out, size_t* split);

    /// The open's reliable partial chain on `channel`.
    static std::vector<protocol::emit::BunchWriter> build_open(const protocol::emit::FIntrepidNetworkGUID& actor,
                                                               const world::NpcPlacement& placement,
                                                               uint32_t channel, uint32_t ch_sequence);
};

}  // namespace aoc::net
