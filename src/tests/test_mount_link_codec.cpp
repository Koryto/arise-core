// Who rides what, and how the rider gets off again (docs/mounts.md).
//
// MountLinkCodec writes actor property blocks by handle, read out of the live
// client's RepLayouts rather than captured from retail -- there is no retail
// bunch of a dismount to diff against. So what this pins is the part a
// review cannot see at a glance and a live session pays for when it is wrong:
// which handle each block writes, in which order, with which value, and that
// every block's length prefix covers exactly its properties.
//
//   PlayerPawn_C       15 Owner, 22 Controller, 9..14 AttachmentReplication,
//                      52..63 FAttachmentState
//   origin/feature/mounts 2167af7, 0151f5b and de5d30b measured each one live.
//
// Some do have a retail block to diff against: the seat's 9 and 14 (pkt
// 1105), and RemoteRole, Owner, PlayerState and Controller as retail hands an
// actor to a controller (pkt 1102), which the pawn's own login block and the
// mount's handover are held to.
//
// And the sequence a mount's actor open starts at, which decides whether the
// client reads it at all once a mount channel has been used and closed. What
// is pinned is the rule (NpcEmitter::first_open_sequence) and the summon's
// layout (kMountSummonBunches), not that GameServer::summon_mount feeds the
// rule the channel's own count: that call site runs inside GameServer, which
// no test here stands up, and a summon_mount passing nothing again would leave this
// suite green. It is covered by review and by the live check docs/mounts.md
// lists (a summon after a dismount on the same channel).
//
// For whoever edits this: the suite builds with -DNDEBUG, so <cassert>
// compiles to nothing. CHECK aborts in every build.
#include "net/npc/mount_channels.h"
#include "net/npc/population_channels.h"
#include "net/npc/npc_emitter.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/mount_link_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <utility>

#define CHECK(condition, message)                                             \
    do {                                                                      \
        if (!(condition)) {                                                   \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, message); \
            std::abort();                                                     \
        }                                                                     \
    } while (0)

namespace {

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::MountLinkCodec;

// Reads a block back the way the client's actor channel does.
struct Reader {
    const BunchWriter& block;
    size_t pos = 0;
    size_t size() const { return (block.bit_pos() + 7) / 8; }
    uint64_t bits(int n) { return ue5::read_bits(block.data(), size(), pos, n); }
    uint64_t sip() { return ue5::read_sip(block.data(), size(), pos); }
    std::string fname() {
        CHECK(bits(1) == 0, "an FName outside the EName table starts with a clear bit");
        const auto length = static_cast<uint32_t>(bits(32));
        std::string name;
        for (uint32_t i = 0; i + 1 < length; ++i) name += static_cast<char>(bits(8));
        CHECK(bits(8) == 0, "the FString is NUL terminated");
        CHECK(bits(32) == 0, "the FName number is zero");
        return name;
    }
    uint64_t handle() { return sip(); }
    void reference(uint64_t object_id, uint32_t server_id, uint32_t randomizer) {
        CHECK(bits(64) == object_id, "object id");
        CHECK(bits(32) == server_id, "server id");
        CHECK(bits(32) == randomizer, "randomizer");
    }
    // FVector_NetQuantize100: seven bits of width (| 0x40), then three
    // components at a hundredth.
    void packed_vector(int64_t x, int64_t y, int64_t z) {
        const auto header = bits(7);
        CHECK((header & 0x40) != 0, "packed vector header flag");
        const int width = static_cast<int>(header & 0x3F);
        for (const auto expected : {x, y, z})
            CHECK(bits(width) == (static_cast<uint64_t>(expected * 100) & ((uint64_t(1) << width) - 1)),
                  "packed vector component");
    }
};

// The two header bits of an actor-level block and its length: afterwards the
// reader stands on the property stream, which must end exactly where the
// block does.
Reader actor_block(const BunchWriter& block) {
    Reader in{block};
    CHECK(in.bits(1) == 1, "a rep layout stream");
    CHECK(in.bits(1) == 1, "addressed to the channel's actor itself");
    const auto length = in.sip();
    CHECK(in.pos + length == block.bit_pos(), "the length prefix covers exactly the properties");
    CHECK(in.bits(1) == 0, "no checksum");
    return in;
}
void ends(Reader& in) {
    CHECK(in.sip() == 0, "the handle list is terminated");
    CHECK(in.pos == in.block.bit_pos(), "nothing after the terminator");
}

void the_rider_is_released_and_given_back() {
    // Possessing the mount releases the character (handle 22 cleared) ...
    {
        const auto block = MountLinkCodec::unpossessed();
        auto in = actor_block(block);
        CHECK(in.handle() == 22 && MountLinkCodec::kController == 22, "APawn::Controller is handle 22");
        in.reference(0, 0, 0);
        ends(in);
    }
    // ... and the dismount puts the controller back on it.
    {
        const auto block = MountLinkCodec::controlled_by(0x1234567890ULL, 60, 0xCAFEBABE);
        auto in = actor_block(block);
        CHECK(in.handle() == MountLinkCodec::kController, "controlled_by writes the Controller");
        in.reference(0x1234567890ULL, 60, 0xCAFEBABE);
        ends(in);
    }
}

// The owner's side of a combat pet: InteractInfo PetArray (handle 10, one
// FCombatPetInfo: leaf 1 PetPtr, leaf 2 SpawnEffectId) and
// PetSpawnerEffectId (11); an empty array and 0 when it is gone.
void the_owner_names_its_combat_pet() {
    {
        const auto block = MountLinkCodec::combat_pets({0xABCDEF01ULL, 60, 0x0BADF00D}, 0x5429e70560b70009ULL);
        Reader in{block};
        CHECK(in.bits(1) == 0, "no checksum");
        CHECK(in.handle() == 10 && MountLinkCodec::kPetArray == 10, "PetArray is handle 10");
        CHECK(in.bits(16) == 1, "one pet");
        CHECK(in.handle() == 1, "[0].PetPtr");
        in.reference(0xABCDEF01ULL, 60, 0x0BADF00D);
        CHECK(in.handle() == 2 && in.bits(64) == 0x5429e70560b70009ULL, "[0].SpawnEffectId");
        CHECK(in.handle() == 0, "the array's own stream ends");
        CHECK(in.handle() == 11 && in.bits(64) == 0x5429e70560b70009ULL, "PetSpawnerEffectId");
        ends(in);
    }
    {
        const auto block = MountLinkCodec::combat_pets({}, 0x5429e70560b70009ULL);
        Reader in{block};
        CHECK(in.bits(1) == 0, "no checksum");
        CHECK(in.handle() == 10 && in.bits(16) == 0 && in.handle() == 0, "PetArray emptied");
        CHECK(in.handle() == 11 && in.bits(64) == 0, "PetSpawnerEffectId cleared");
        ends(in);
    }
}

// A pet's own targets: NPCCombatInfo ActiveTargets (handle 7), two weak
// character references in EActiveTargetSlot order -- [0] Offensive,
// [1] Defensive -- as retail's other-player opens carry the array
// (docs/game/re/other-player-layout.json:8149: two entries) and as
// design generator `read_array` reads one: u16 count,
// element handle index + 1, 0 ends the array. A null slot is a zero ref.
void the_pet_names_its_active_targets() {
    const auto block = MountLinkCodec::active_targets({0x1153b00ULL, 60, 0x2cdf2c1c}, {});
    Reader in{block};
    CHECK(in.bits(1) == 0, "no checksum");
    CHECK(in.handle() == 7 && MountLinkCodec::kActiveTargets == 7, "ActiveTargets is handle 7");
    CHECK(in.bits(16) == 2, "two slots, Offensive and Defensive");
    CHECK(in.handle() == 1, "[0] Offensive");
    in.reference(0x1153b00ULL, 60, 0x2cdf2c1c);
    CHECK(in.handle() == 2, "[1] Defensive");
    in.reference(0, 0, 0);
    CHECK(in.handle() == 0, "the array's own stream ends");
    ends(in);
}

void the_owner_carries_its_pets_order_and_stance() {
    const auto block = MountLinkCodec::pet_command(0x5429e81b38d10222ULL, 2);
    Reader in{block};
    CHECK(in.bits(1) == 0, "no checksum");
    CHECK(in.handle() == 8 && MountLinkCodec::kPetCommandAbilityId == 8 && in.bits(64) == 0x5429e81b38d10222ULL,
          "PetCommandAbilityId, handle 8");
    CHECK(in.handle() == 9 && MountLinkCodec::kPetStance == 9 && in.bits(3) == 2,
          "PetStance Defensive, handle 9, in 3 bits (EPetCommandStance_MAX 4: CeilLogTwo(5))");
    CHECK(MountLinkCodec::kPetStanceBits == 3, "PetStance width");
    ends(in);
}

void the_mount_is_owned_by_the_controller() {
    const auto block = MountLinkCodec::owned_by(0x55AA55AA11ULL, 60, 0x01020304);
    auto in = actor_block(block);
    CHECK(in.handle() == 15 && MountLinkCodec::kOwner == 15, "AActor::Owner is handle 15");
    in.reference(0x55AA55AA11ULL, 60, 0x01020304);
    ends(in);
    // The overload by Reference is the same block.
    const auto by_reference = MountLinkCodec::owned_by(MountLinkCodec::Reference{0x55AA55AA11ULL, 60, 0x01020304});
    CHECK(by_reference.bit_pos() == block.bit_pos() &&
              std::memcmp(by_reference.data(), block.data(), (block.bit_pos() + 7) / 8) == 0,
          "owned_by(Reference) writes what owned_by(id, server, randomizer) writes");
}

// Retail's possessed mount, the actor block of movement_mounts pkt 1102 (ch
// 39) as `tools/decode_mount_opens.py`'s reader takes it apart: handle 1
// (AuthServerIDReplicated 0) in body bits [1, 41), then RemoteRole 2 [41, 52),
// Owner = the controller (1888664, 36, 1007864092) [52, 188), PlayerState
// (1888662, ...) [188, 324) and Controller [324, 460), and the terminator.
// Each array is the SIP of the handle and its value, LSB first.
constexpr uint8_t kRetail1102Handle8[] = {0x10, 0x02};  // 11 bits
constexpr uint8_t kRetail1102Handle15[] = {0x1e, 0x98, 0xd1, 0x1c, 0x00, 0x00, 0x00, 0x00, 0x00,
                                           0x24, 0x00, 0x00, 0x00, 0x1c, 0xc9, 0x12, 0x3c};
constexpr uint8_t kRetail1102Handle21[] = {0x2a, 0x96, 0xd1, 0x1c, 0x00, 0x00, 0x00, 0x00, 0x00,
                                           0x24, 0x00, 0x00, 0x00, 0x1c, 0xc9, 0x12, 0x3c};
constexpr uint8_t kRetail1102Handle22[] = {0x2c, 0x98, 0xd1, 0x1c, 0x00, 0x00, 0x00, 0x00, 0x00,
                                           0x24, 0x00, 0x00, 0x00, 0x1c, 0xc9, 0x12, 0x3c};

template <size_t N>
void matches_retail(Reader& in, const uint8_t (&retail)[N], size_t bits, const char* what) {
    CHECK(bits <= N * 8, "the retail span fits its array");
    for (size_t i = 0; i < bits; ++i) CHECK(in.bits(1) == ((retail[i >> 3] >> (i & 7)) & 1u), what);
}

std::string read_source(const char* relative) {
    std::ifstream input(std::filesystem::path(AOC_REPO_ROOT) / relative, std::ios::binary);
    CHECK(static_cast<bool>(input), "the source file opens");
    std::ostringstream contents;
    contents << input.rdbuf();
    std::string text = contents.str();
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());  // a Windows checkout has CRLF
    return text;
}

std::string between(const std::string& source, const std::string& first, const std::string& last) {
    const auto begin = source.find(first);
    CHECK(begin != std::string::npos, "the start marker is in the source");
    const auto end = source.find(last, begin + first.size());
    CHECK(end != std::string::npos, "the end marker follows it");
    return source.substr(begin, end - begin);
}

// The player's own pawn is its controller's from login, and stays so through
// every ride. The client sends a server RPC only through the actor's owning
// connection -- APawn's Controller, else AActor's Owner -- and the seat clears
// the rider's Controller. With no Owner either, every pawn RPC of a ride was
// dropped on the client ("No owning connection for actor PlayerPawn_C_...
// Function ServerSetActiveTarget", AOC.log 2026-10-10), so a creature
// targeted from the saddle never reached the server, and Judgment and Smite
// cast after getting off landed on the target before it.
void the_pawn_is_its_controllers_from_login() {
    // 8, 15, 21 in ascending order, and nothing else: the Controller is the
    // client's own to set, from the ClientRestart that follows.
    {
        const auto block = MountLinkCodec::possessed_pawn({0x1000000ULL, 60, 0x9abc0001}, {0x1000004ULL, 60, 0x9abc0002});
        auto in = actor_block(block);
        CHECK(in.handle() == MountLinkCodec::kRemoteRole && in.bits(3) == 2, "RemoteRole AutonomousProxy, three bits");
        CHECK(in.handle() == MountLinkCodec::kOwner, "Owner, handle 15");
        in.reference(0x1000000ULL, 60, 0x9abc0001);
        CHECK(in.handle() == MountLinkCodec::kPlayerState, "PlayerState, handle 21");
        in.reference(0x1000004ULL, 60, 0x9abc0002);
        ends(in);
    }
    // Bit for bit what retail writes on the actor it hands a controller:
    // with retail's own references, the pawn's three members are the mount's
    // body [41, 324), and driven_by's four are [41, 460).
    const MountLinkCodec::Reference controller{1888664, 36, 1007864092};
    const MountLinkCodec::Reference player_state{1888662, 36, 1007864092};
    // (Each block is named: a Reader holds a reference, which a temporary
    // would leave dangling.)
    {
        const auto pawn = MountLinkCodec::possessed_pawn(controller, player_state);
        auto in = actor_block(pawn);
        matches_retail(in, kRetail1102Handle8, 11, "RemoteRole 2 as retail's pkt 1102 body [41, 52)");
        matches_retail(in, kRetail1102Handle15, 136, "Owner as retail's pkt 1102 body [52, 188)");
        matches_retail(in, kRetail1102Handle21, 136, "PlayerState as retail's pkt 1102 body [188, 324)");
        ends(in);
    }
    {
        const auto mount = MountLinkCodec::driven_by(2, controller, player_state);
        auto in = actor_block(mount);
        matches_retail(in, kRetail1102Handle8, 11, "driven_by: RemoteRole 2 as retail's pkt 1102");
        matches_retail(in, kRetail1102Handle15, 136, "driven_by: Owner as retail's pkt 1102");
        matches_retail(in, kRetail1102Handle21, 136, "driven_by: PlayerState as retail's pkt 1102");
        matches_retail(in, kRetail1102Handle22, 136, "driven_by: Controller as retail's pkt 1102 body [324, 460)");
        ends(in);
    }
    // And owned_by's Owner is the same 136 bits.
    {
        const auto owner = MountLinkCodec::owned_by(controller);
        auto in = actor_block(owner);
        matches_retail(in, kRetail1102Handle15, 136, "owned_by: Owner as retail's pkt 1102 body [52, 188)");
        ends(in);
    }

    // Where they go out. GameServer needs a live database and no test here
    // stands it up, so the send sites are read instead.
    //
    // The login: the pawn's state block, on its channel with the ClientRestart.
    const auto entry = read_source("src/net/game_server/game_server_world_entry.cpp");
    const auto restart = between(entry, "bool GameServer::send_client_restart_native(", "bool GameServer::send_pawn_property_native(");
    CHECK(restart.find("const auto pawn_owner = actor_reference(allocate_player_block(client_key).player_controller);") !=
              std::string::npos,
          "the login names this connection's own controller as the pawn's Owner");
    CHECK(restart.find("auto pawn_state = emit::MountLinkCodec::possessed_pawn(pawn_owner, {ps_obj, 60, ps_rnd});") !=
              std::string::npos,
          "the pawn's login block is possessed_pawn");
    CHECK(restart.find("pawn_payload.write_bit_range(pawn_state.data(), 0, pawn_state.bit_pos());") != std::string::npos,
          "and it goes into the pawn's bunch");
    CHECK(restart.find("state_link(21)") == std::string::npos, "the old RemoteRole + PlayerState block is gone");

    // The mount's seat, then the Owner again, then MountPtr.
    const auto inventory = read_source("src/features/inventory/net/game_server_inventory.cpp");
    const auto summon = between(inventory, "void GameServer::summon_mount(", "void GameServer::set_mount_speed(");
    CHECK(summon.find("out.rider_scale = opened->rider_scale();") != std::string::npos,
          "summon_mount stores the opened mount class's compensating rider_scale");
    CHECK(summon.find("MountLinkCodec::original_mount_class(") != std::string::npos,
          "summon_mount sends OriginalMountClass in its own reliable bunch after the open");
    const auto ride = between(inventory, "void GameServer::ride_mount(ClientState& cs, const std::string& client_key, uint16_t zone) {",
                              "void GameServer::send_camera_mode(");
    CHECK(ride.find("mount.rider_scale") != std::string::npos,
          "ride_mount passes mount.rider_scale into MountLinkCodec::seated_on");
    const auto seat = ride.find("if (!send_pawn_blocks(cs, cs.addr, client_key, seat))");
    const auto owned = ride.find("send_pawn_blocks(cs, cs.addr, client_key, aoc::protocol::emit::MountLinkCodec::owned_by(controller))");
    const auto mount_ptr = ride.find("aoc::protocol::emit::MountLinkCodec::mounted(interact_info_guid(client_key),");
    CHECK(seat != std::string::npos && owned != std::string::npos && mount_ptr != std::string::npos,
          "ride_mount sends the seat, the Owner and MountPtr");
    CHECK(seat < owned && owned < mount_ptr, "the Owner right after the seat that clears the Controller");
    // Both markers are looked for first: a renamed one would be npos, which
    // is past every position and would pass the order check unseen.
    const auto controller_known = ride.find("const auto controller = actor_reference(player.player_controller);");
    const auto handover = ride.find("if (!cs.mount_handover) {");
    CHECK(controller_known != std::string::npos && handover != std::string::npos,
          "ride_mount names the controller and has the handover branch");
    CHECK(controller_known < handover, "the controller is known whether or not the summon handed the mount over");

    // The boat's helm, the same.
    const auto boats = read_source("src/net/game_server/boats.cpp");
    const auto helm_seat = boats.find("emit::MountLinkCodec::seated_on(ship.ObjectId, ship.ServerId, ship.Randomizer, socket,");
    const auto helm_owned = boats.find("send_pawn_blocks(cs, cs.addr, client_key, emit::MountLinkCodec::owned_by(controller))");
    CHECK(helm_seat != std::string::npos && helm_owned != std::string::npos && helm_seat < helm_owned,
          "the helm's seat is followed by the Owner");
}

// FAttachmentState, handles 52..63 in ascending order, and retail's three
// members differing between getting on and getting off (movement_mounts,
// pkts 458.. on and 303.. off): the zone, the lerp and the parent.
void the_attachment_state_travels_whole(bool attached) {
    const auto block = MountLinkCodec::attachment_state(attached);
    auto in = actor_block(block);
    CHECK(in.handle() == 52 && in.bits(16) == (attached ? 2u : 0u), "InteractableZoneID, uint16: retail's 2 on, 0 off");
    CHECK(in.handle() == 53 && in.bits(1) == 0, "bGrabCamera clear");
    CHECK(in.handle() == 54 && in.bits(1) == 0, "bUseCameraLag clear");
    CHECK(in.handle() == 55 && in.bits(32) == 0, "CameraLag 0.0f");
    CHECK(in.handle() == 56 && in.bits(1) == 1, "bAttachmentControlRotation: the mount steers the view");
    CHECK(in.handle() == 57 && in.bits(1) == 1, "bLockRollPitchOnDetach: dismount upright");
    CHECK(in.handle() == 58 && in.bits(1) == 0, "bFaceTowardDetachTarget clear");
    CHECK(in.handle() == 59 && in.fname() == "None", "CameraSocketName None");
    CHECK(in.handle() == 60 && in.bits(32) == 0, "CameraBlendTime 0.0f");
    CHECK(in.handle() == 61 && in.bits(1) == 1, "bInterruptMontages set");
    CHECK(in.handle() == 62 && in.bits(1) == (attached ? 1u : 0u), "bClientLerpToAttachment: retail's, both ways");
    CHECK(in.handle() == 63 && MountLinkCodec::kAttachParentValid == 63, "bAttachParentValid is handle 63");
    CHECK(in.bits(1) == (attached ? 1u : 0u), "bAttachParentValid carries the direction");
    ends(in);
}

void on_and_off_differ_in_retails_three_members() {
    const auto on = MountLinkCodec::attachment_state(true);
    const auto off = MountLinkCodec::attachment_state(false);
    CHECK(on.bit_pos() == off.bit_pos(), "the same length either way");
    size_t differing = 0;
    for (size_t bit = 0; bit < on.bit_pos(); ++bit)
        differing += ((on.data()[bit / 8] >> (bit % 8)) & 1) != ((off.data()[bit / 8] >> (bit % 8)) & 1);
    // Zone 2 against 0 is one bit, and the lerp and the parent one each.
    CHECK(differing == 3, "the zone, the lerp and bAttachParentValid change, and nothing else");
}

// Getting off the engine attachment is the seat with the parent nulled and
// the socket None; the offsets still travel, since the client writes all
// three into the root component and an unsent scale is a zero one.
void detached_mirrors_the_seat() {
    const auto block = MountLinkCodec::detached();
    auto in = actor_block(block);
    CHECK(in.handle() == 9, "AttachParent");
    in.reference(0, 0, 0);
    CHECK(in.handle() == 10, "LocationOffset");
    in.packed_vector(0, 0, 0);
    CHECK(in.handle() == 11, "RelativeScale3D");
    in.packed_vector(1, 1, 1);
    CHECK(in.handle() == 12, "RotationOffset");
    CHECK(in.bits(3) == 0, "three zero rotation axes, a flag bit each");
    CHECK(in.handle() == 13 && in.fname() == "None", "AttachSocket None");
    // 14 AttachComponent, null: retail nulls it on every get-off (pkts 303,
    // 598, 1437, 1981, 2617, 3400). None of those blocks carries a 13; each
    // one goes straight from a null 9 to a null 14.
    CHECK(in.handle() == 14 && MountLinkCodec::kAttachComponent == 14, "AttachComponent");
    in.reference(0, 0, 0);
    ends(in);

    // The seat is the same list with a parent and a socket -- and no longer
    // carries bAttachParentValid, which attachment_state now sends on its own.
    const auto seat = MountLinkCodec::seated_on(0x7777ULL, 60, 0x99, {0x8888ULL, 60, 0x99}, "MountSocket");
    auto s = actor_block(seat);
    CHECK(s.handle() == 9, "AttachParent");
    s.reference(0x7777ULL, 60, 0x99);
    CHECK(s.handle() == 10, "LocationOffset");
    s.packed_vector(0, 0, 0);
    CHECK(s.handle() == 11, "RelativeScale3D");
    s.packed_vector(1, 1, 1);
    CHECK(s.handle() == 12 && s.bits(3) == 0, "RotationOffset");
    CHECK(s.handle() == 13 && s.fname() == "MountSocket", "AttachSocket");
    // 14 AttachComponent: the mesh the rider sits on.
    CHECK(s.handle() == 14, "AttachComponent");
    s.reference(0x8888ULL, 60, 0x99);
    ends(s);
}

// Retail's rider-9 body bits at pkt 1105 (get-on): SIP(handle) + a 128-bit
// reference, byte for byte (tools/decode_mount_opens.py --rider 9 --bytes,
// movement_mounts). Handle 9 is at body bit 177 and handle 14 follows right
// after it at 313 -- 177 + 136, one SIP and one 128-bit reference, with no
// 10-13 between them. The get-off side of the same shape (pkt 303, handles 9
// and 14 both null, same offsets-from-9 pattern) is bit for bit what
// detached_mirrors_the_seat already asserts field by field above, so it is
// not repeated here.
void the_seat_names_the_mesh_as_retail_does() {
    static const uint8_t kRetail1105Handle9[17] = {
        0x12, 0x28, 0xe8, 0x1c, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x24, 0x00, 0x00, 0x00, 0x1c, 0xc9, 0x12, 0x3c};
    static const uint8_t kRetail1105Handle14[17] = {
        0x1c, 0x38, 0x45, 0x38, 0x15, 0x03, 0x4f, 0xf9, 0x72,
        0x24, 0x00, 0x00, 0x00, 0x1c, 0xc9, 0x12, 0x3c};
    const auto raw_matches = [](Reader& in, const uint8_t (&expected)[17], const char* what) {
        for (int i = 0; i < 17; ++i) CHECK(in.bits(8) == expected[i], what);
    };

    const auto seat = MountLinkCodec::seated_on(1894440, 36, 1007864092,
                                                {0x72f94f0315384538ULL, 36, 1007864092}, "MountSocket");
    auto s = actor_block(seat);
    raw_matches(s, kRetail1105Handle9, "handle 9's SIP and reference match retail pkt 1105 body [177,313)");
    CHECK(s.handle() == 10, "LocationOffset");
    s.packed_vector(0, 0, 0);
    CHECK(s.handle() == 11, "RelativeScale3D");
    s.packed_vector(1, 1, 1);
    CHECK(s.handle() == 12 && s.bits(3) == 0, "RotationOffset");
    CHECK(s.handle() == 13 && s.fname() == "MountSocket", "AttachSocket");
    raw_matches(s, kRetail1105Handle14, "handle 14's SIP and reference match retail pkt 1105 body [313,449)");
    ends(s);
}

// Where the rider is put down: RepDetachmentLocation (64) as three raw
// doubles, then RepDetachmentRotation (65) as a compressed rotator with only
// the yaw set. Left unsent, both were zero and the dismount dropped the rider
// at the world origin (live 2026-09-23).
void the_rider_is_put_down_where_they_got_off() {
    const auto double_bits = [](double value) {
        uint64_t raw;
        std::memcpy(&raw, &value, sizeof raw);
        return raw;
    };
    const auto block = MountLinkCodec::detachment(-777947.25, 624987.5, 15914.0, -90.0);
    auto in = actor_block(block);
    CHECK(in.handle() == 64, "RepDetachmentLocation");
    CHECK(in.bits(64) == double_bits(-777947.25), "X, a raw double");
    CHECK(in.bits(64) == double_bits(624987.5), "Y, a raw double");
    CHECK(in.bits(64) == double_bits(15914.0), "Z, a raw double");
    CHECK(in.handle() == 65, "RepDetachmentRotation");
    CHECK(in.bits(1) == 0, "no pitch");
    CHECK(in.bits(1) == 1 && in.bits(16) == 49152, "yaw -90 wraps to 270 degrees, 0xC000");
    CHECK(in.bits(1) == 0, "no roll");
    ends(in);

    // A zero yaw is three clear flags and nothing else.
    const auto origin = MountLinkCodec::detachment(0.0, 0.0, 0.0, 0.0);
    auto o = actor_block(origin);
    CHECK(o.handle() == 64, "RepDetachmentLocation");
    for (int axis = 0; axis < 3; ++axis) CHECK(o.bits(64) == 0, "a zero double is 64 clear bits");
    CHECK(o.handle() == 65 && o.bits(3) == 0, "RepDetachmentRotation, all three axes zero");
    ends(o);
}

// The two FGuid streams of the mount's open: CreatureOwnerGuid on
// InteractInfo (22..25) and ItemInstanceGuid on the mount component (5..8),
// a uint32 command per word, in order (test_mount_open holds them against
// retail's captured blocks).
void the_open_names_its_owner_and_its_item() {
    const std::array<uint32_t, 4> words{0x01020304u, 0xA0B0C0D0u, 0x0000FFFFu, 0x80000001u};
    for (const auto& [block, first] : {std::pair{MountLinkCodec::creature_owner(words), uint64_t{22}},
                                       std::pair{MountLinkCodec::summoned_from(words), uint64_t{5}}}) {
        Reader in{block};
        CHECK(in.bits(1) == 0, "no checksum");
        for (uint32_t word = 0; word < 4; ++word) {
            CHECK(in.handle() == first + word, "one handle per word, ascending");
            CHECK(in.bits(32) == words[word], "the word");
        }
        ends(in);
    }
    static_assert(MountLinkCodec::kCreatureOwnerGuid == 22 && MountLinkCodec::kItemInstanceGuid == 5);
}

// A dressed mount's BaseCharacterInfo, which names its item's Level (handle 13,
// an int32 after ServerId): retail's
// ASH  CAPS/Archtype/Tank/movement_mounts/aoc_tank_mounts_20260212_142505.pcap,
// pkt 73, ch 15 (Mount_Grounded_TimelessTerrapin_0_C, a level 25 class, opened
// over the level 1 Ram item), the block's 361 bits as tools/decode_mount_opens.py
// --bytes prints them: CharacterGuid (2574684513, 506283115, 2153599236,
// 1458423773), CreatureOwnerName "PineCone", ServerId 51, Level 1.
constexpr size_t kDressedIdentity73Bits = 361;
constexpr uint8_t kDressedIdentity73[] = {
    0x0c, 0xc2, 0x22, 0xed, 0x32, 0x11, 0xd6, 0x88, 0x5a, 0x3c, 0x14, 0x08, 0xa2, 0xba, 0x00, 0x19,
    0xba, 0x8f, 0xdb, 0xad, 0x24, 0x12, 0x00, 0x00, 0x00, 0xa0, 0xd2, 0xdc, 0xca, 0x86, 0xde, 0xdc,
    0xca, 0x00, 0x30, 0x66, 0x00, 0x00, 0x00, 0x34, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00,
};

void a_dressed_mount_names_its_items_level_as_retail_does() {
    const MountLinkCodec::Reference info{0x8ae8eULL, 51, 0x5eed};
    const MountLinkCodec::Guid guid{2574684513u, 506283115u, 2153599236u, 1458423773u};
    const auto subobject_header = [&](Reader& in) {
        CHECK(in.bits(1) == 1, "a rep layout stream");
        CHECK(in.bits(1) == 0, "addressed to a subobject");
        in.reference(info.object_id, info.server_id, info.randomizer);
        CHECK(in.bits(1) == 1, "stably named");
        return in.sip();
    };
    {
        const auto block = MountLinkCodec::creature_identity(info, guid, "PineCone", 51, 1);
        Reader in{block};
        const auto length = subobject_header(in);
        CHECK(length == kDressedIdentity73Bits, "a dressed mount's BaseCharacterInfo is 361 bits, as retail's");
        matches_retail(in, kDressedIdentity73, kDressedIdentity73Bits,
                       "a dressed mount's BaseCharacterInfo equals retail's pkt 73, Level 13 = 1 and all");
        CHECK(in.pos == block.bit_pos(), "nothing after it");
    }
    {
        // A plain mount's open names no Level (mount_summon_raptor pkt 207): the same stream less handle 13 and its
        // int32, 40 bits, the rest bit for bit.
        const auto block = MountLinkCodec::creature_identity(info, guid, "PineCone", 51);
        Reader in{block};
        const auto length = subobject_header(in);
        CHECK(length == kDressedIdentity73Bits - 40, "a plain mount's is 40 bits shorter");
        matches_retail(in, kDressedIdentity73, kDressedIdentity73Bits - 48,
                       "and the same up to ServerId");
        CHECK(in.sip() == 0, "then the handle list ends: no Level");
        CHECK(in.pos == block.bit_pos(), "nothing after it");
    }
}

// A mount's open on a channel this connection has used before continues that
// channel's count; only an untouched one starts at the captured 954.
void a_reused_mount_channel_continues_its_count() {
    using aoc::net::NpcEmitter;
    static_assert(NpcEmitter::first_open_sequence(std::nullopt) == NpcEmitter::kFirstChannelSequence);
    CHECK(NpcEmitter::first_open_sequence(std::nullopt) == 954, "an untouched channel starts at 954");
    CHECK(NpcEmitter::first_open_sequence(500) == 501, "a used one continues");
    CHECK(NpcEmitter::first_open_sequence(1023) == 0, "and wraps at ten bits");
    // A count that wrapped to exactly 0 is a used channel, not an untouched
    // one: its reopen continues at 1, where 954 would be 70 behind the
    // client's InReliable and dropped.
    CHECK(NpcEmitter::first_open_sequence(0) == 1, "a count that wrapped to 0 continues at 1");

    // A summon on channel 200 sends kMountSummonBunches -- the open's two
    // fragments and two property bunches after them, RiderPtr and the owner,
    // the layout summon_mount writes (net/npc/mount_channels.h); the name
    // and the stats travel inside the open now. The dismount closes it at the
    // next sequence (send_channel_close), and the ninth summon -- the ring
    // back on 200 -- opens after the close. Every step has to be ahead of the
    // one before in the client's ten-bit window, or the client drops it as a
    // duplicate.
    static_assert(aoc::net::kMountSummonBunches == 4);
    const auto ahead = [](uint32_t later, uint32_t earlier) {
        const uint32_t diff = (later - earlier) & 1023u;
        return diff > 0 && diff < 512;
    };
    std::optional<uint16_t> last;
    bool landed_on_zero = false;
    for (int summon = 0; summon < 400; ++summon) {
        const uint32_t open = NpcEmitter::first_open_sequence(last);
        if (summon == 0) CHECK(open == 954, "the first summon opens at 954");
        else CHECK(ahead(open, *last), "a reopen is ahead of the close before it");
        const uint32_t final_bunch = (open + aoc::net::kMountSummonBunches - 1) & 1023u;  // owned_by, the last
        const uint32_t close = (final_bunch + 1) & 1023u;       // the tracker plus one
        CHECK(ahead(close, final_bunch), "the close is ahead of the summon");
        last = static_cast<uint16_t>(close);
        // The close after round n is 958 + 5(n - 1), which comes to exactly 0
        // (mod 1024) in round 219. That used to read as "untouched" and restart
        // the next open at 954; the walk goes past it now.
        landed_on_zero = landed_on_zero || *last == 0;
    }
    CHECK(landed_on_zero, "the walk crosses a close sent at sequence 0");

    CHECK(aoc::net::is_mount_channel(200) && aoc::net::is_mount_channel(207), "200..207 are mount channels");
    CHECK(!aoc::net::is_mount_channel(199) && !aoc::net::is_mount_channel(208), "and only those");
    // The allocators that count through this range step over it:
    // NpcSpawnService skips it, and the lingering zones start past it and
    // past the GM spawns' own range.
    static_assert(aoc::net::kMountChannelsEnd == 208);
    static_assert(!aoc::net::is_mount_channel(aoc::net::kMountChannelsEnd));
    static_assert(aoc::net::kMountChannelsEnd < aoc::net::kLingeringFirstChannel);
    static_assert(!aoc::net::is_mount_channel(aoc::net::kLingeringFirstChannel));
}

// What another player's client is sent when a rider gets on and off, built on the owner's blocks (docs/remote-players.md
// "Mounts"): the get-off with the role of a body that is only drawn, and the pointer to the mount by the component's whole NetGUID.
void the_onlookers_blocks() {
    using aoc::protocol::emit::FIntrepidNetworkGUID;
    const auto same = [](const BunchWriter& a, const BunchWriter& b) {
        if (a.bit_pos() != b.bit_pos()) return false;
        for (size_t bit = 0; bit < a.bit_pos(); ++bit)
            if (((a.data()[bit / 8] >> (bit % 8)) & 1) != ((b.data()[bit / 8] >> (bit % 8)) & 1)) return false;
        return true;
    };
    // The get-off: the default is the owner's (AutonomousProxy); role 1 differs from it in the three bits of RemoteRole
    // and nowhere else.
    const MountLinkCodec::Reference controller{0x200000, 60, 1}, state{0x200002, 60, 2};
    const auto own = MountLinkCodec::unseated(1.0, 2.0, 3.0, 90.0, controller, state);
    CHECK(same(own, MountLinkCodec::unseated(1.0, 2.0, 3.0, 90.0, controller, state, 2)), "role 2 is the default");
    const auto drawn = MountLinkCodec::unseated(1.0, 2.0, 3.0, 90.0, {}, {}, 1);
    const auto drawn_own_role = MountLinkCodec::unseated(1.0, 2.0, 3.0, 90.0, {}, {}, 2);
    CHECK(drawn.bit_pos() == drawn_own_role.bit_pos(), "the same length");
    size_t differing = 0, first = 0, last = 0;
    for (size_t bit = 0; bit < drawn.bit_pos(); ++bit)
        if (((drawn.data()[bit / 8] >> (bit % 8)) & 1) != ((drawn_own_role.data()[bit / 8] >> (bit % 8)) & 1)) {
            if (!differing++) first = bit;
            last = bit;
        }
    CHECK(differing == 2 && last == first + 1, "role 1 against role 2: bits 001 against 010 of RemoteRole, nothing else");

    // The pointer to the mount, by the component's whole NetGUID: the same bits as `mounted` where the component's server id
    // and randomizer are zero (which `mounted` writes), and a subobject block of the property stream otherwise.
    const auto by_id = MountLinkCodec::mounted(0x9001, 0x5002, 60, 0xabcd);
    CHECK(same(MountLinkCodec::mounted_at({0x9001, 0, 0}, {0x5002, 60, 0xabcd}), by_id), "mounted_at is mounted, for a bare id");
    BunchWriter properties;
    properties.write_bit(0);
    properties.write_sip(MountLinkCodec::kMountPtr);
    properties.write_uint64(0x5002);
    properties.write_uint32(60);
    properties.write_uint32(0xabcd);
    properties.write_sip(0);
    const auto want = aoc::protocol::emit::write_subobject_rep_layout_block({0x9001, 60, 0x77}, properties);
    CHECK(same(MountLinkCodec::mounted_at({0x9001, 60, 0x77}, {0x5002, 60, 0xabcd}), want),
          "the whole NetGUID of the component, then the property stream");
    const auto cleared = MountLinkCodec::mounted_at({0x9001, 60, 0x77}, {});
    CHECK(cleared.bit_pos() == want.bit_pos(), "a zero mount clears the link in the same shape");

    // Compensating rider scale on a scaled mount (retail pkt 3859: 0.87 for a 1.15x mount; 0.71 for 1.4x).
    const auto scaled_five = MountLinkCodec::seated_on(0x7777ULL, 60, 0x99, {0x8888ULL, 60, 0x99}, "MountSocket", 1.0 / 1.15);
    {
        auto s = actor_block(scaled_five);
        CHECK(s.handle() == 9, "AttachParent"); s.reference(0x7777ULL, 60, 0x99);
        CHECK(s.handle() == 10, "LocationOffset"); s.packed_vector(0, 0, 0);
        CHECK(s.handle() == 11, "RelativeScale3D");
        const auto hdr = s.bits(7);
        CHECK((hdr & 0x40) != 0, "packed vector header");
        const int w = static_cast<int>(hdr & 0x3F);
        for (int axis = 0; axis < 3; ++axis) CHECK(s.bits(w) == 87u, "1 / 1.15 quantizes to 87 (0.87), matching retail pkt 3859");
        CHECK(s.handle() == 12 && s.bits(3) == 0, "RotationOffset");
        CHECK(s.handle() == 13 && s.fname() == "MountSocket", "AttachSocket");
        CHECK(s.handle() == 14, "AttachComponent"); s.reference(0x8888ULL, 60, 0x99);
        ends(s);
    }

    // Post-open OriginalMountClass subobject block: [bit 0][SIP 4][ObjectId, 0, 0][SIP 0].
    const MountLinkCodec::Reference mcomp{0x5c012ULL, 60, 0x42}, orig{0x123456789abcdef1ULL, 0, 0};
    const auto orig_block = MountLinkCodec::original_mount_class(mcomp, orig);
    {
        Reader in{orig_block};
        CHECK(in.bits(1) == 1 && in.bits(1) == 0, "subobject rep-layout block");
        in.reference(mcomp.object_id, mcomp.server_id, mcomp.randomizer);
        CHECK(in.bits(1) == 1, "stably named component");
        const auto len = in.sip();
        CHECK(in.pos + len == orig_block.bit_pos(), "exact property length");
        CHECK(in.bits(1) == 0, "no checksum");
        CHECK(in.handle() == MountLinkCodec::kOriginalMountClass, "handle 4 OriginalMountClass");
        in.reference(orig.object_id, 0, 0);
        ends(in);
    }
}

void npc_detached_clears_attachment_and_preserves_simulated_proxy() {
    const auto double_bits = [](double value) {
        uint64_t raw = 0;
        std::memcpy(&raw, &value, sizeof raw);
        return raw;
    };
    auto verify_detached = [&](double world_time) {
        const auto block = MountLinkCodec::npc_detached(100.0, -250.0, 42.0, 90.0, world_time);
        auto in = actor_block(block);
        CHECK(in.handle() == MountLinkCodec::kReplicatedMovement, "h7 ReplicatedMovement");
        CHECK(in.bits(4) == 0, "not asleep, not physics-replicated");
        in.packed_vector(100, -250, 42);
        CHECK(in.bits(1) == 0, "pitch 0");
        CHECK(in.bits(1) == 1 && in.bits(8) == 64u, "yaw 90 deg -> byte 64");
        CHECK(in.bits(1) == 0, "roll 0");
        in.packed_vector(0, 0, 0);
        CHECK(in.bits(1) == 0, "no acceleration");
        CHECK(in.handle() == MountLinkCodec::kRemoteRole && in.bits(3) == 1u, "h8 RemoteRole SimulatedProxy (1)");
        CHECK(in.handle() == MountLinkCodec::kAttachParent, "h9 AttachParent cleared");
        in.reference(0, 0, 0);
        CHECK(in.handle() == MountLinkCodec::kLocationOffset, "h10 LocationOffset 0");
        in.packed_vector(0, 0, 0);
        CHECK(in.handle() == MountLinkCodec::kRelativeScale, "h11 RelativeScale3D 1,1,1");
        in.packed_vector(1, 1, 1);
        CHECK(in.handle() == MountLinkCodec::kRotationOffset && in.bits(3) == 0, "h12 RotationOffset 0");
        CHECK(in.handle() == MountLinkCodec::kAttachSocket && in.fname() == "None", "h13 AttachSocket None");
        CHECK(in.handle() == MountLinkCodec::kAttachComponent, "h14 AttachComponent cleared");
        in.reference(0, 0, 0);
        if (world_time > 0.0) {
            CHECK(in.handle() == MountLinkCodec::kTransformUpdateTime, "h31 TransformUpdateTime");
            (void)in.bits(32);
        }
        CHECK(in.handle() == MountLinkCodec::kInteractableZoneID && in.bits(16) == 0, "h52 InteractableZoneID 0");
        CHECK(in.handle() == MountLinkCodec::kClientLerpToAttachment && in.bits(1) == 0, "h62 ClientLerpToAttachment 0");
        CHECK(in.handle() == MountLinkCodec::kAttachParentValid && in.bits(1) == 0, "h63 AttachParentValid 0");
        CHECK(in.handle() == MountLinkCodec::kRepDetachmentLocation, "h64 RepDetachmentLocation");
        CHECK(in.bits(64) == double_bits(100.0) && in.bits(64) == double_bits(-250.0) &&
                  in.bits(64) == double_bits(42.0),
              "planted detachment coords");
        CHECK(in.handle() == MountLinkCodec::kRepDetachmentRotation, "h65 RepDetachmentRotation");
        CHECK(in.bits(1) == 0, "detachment pitch 0");
        CHECK(in.bits(1) == 1 && in.bits(16) == 16384u, "detachment yaw 90 deg -> u16 16384");
        CHECK(in.bits(1) == 0, "detachment roll 0");
        if (world_time > 0.0) {
            CHECK(in.handle() == MountLinkCodec::kCurrentMovementInput && in.bits(4) == 0, "h67 CurrentMovementInput 0");
        }
        ends(in);
    };
    verify_detached(0.0);
    verify_detached(123.5);
}

}  // namespace

int main() {
    the_onlookers_blocks();
    the_rider_is_released_and_given_back();
    the_owner_names_its_combat_pet();
    the_owner_carries_its_pets_order_and_stance();
    the_pet_names_its_active_targets();
    the_mount_is_owned_by_the_controller();
    the_pawn_is_its_controllers_from_login();
    the_attachment_state_travels_whole(true);
    the_attachment_state_travels_whole(false);
    on_and_off_differ_in_retails_three_members();
    detached_mirrors_the_seat();
    the_seat_names_the_mesh_as_retail_does();
    the_rider_is_put_down_where_they_got_off();
    the_open_names_its_owner_and_its_item();
    a_dressed_mount_names_its_items_level_as_retail_does();
    a_reused_mount_channel_continues_its_count();
    npc_detached_clears_attachment_and_preserves_simulated_proxy();
    std::puts("test_mount_link_codec: ok");
    return 0;
}
