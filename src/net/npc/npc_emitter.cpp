// ============================================================================
//  net/npc_emitter.cpp -- see npc_emitter.h for the wire layout.
// ============================================================================
#include "net/npc/npc_emitter.h"
#include <algorithm>
#include <memory>
#include <string_view>
#include "net/character/character_position.h"
#include "net/npc/player_body.h"
#include "net/bootstrap/netguid_allocator.h"
#include "net/connection/native_connect_sequencer.h"   // IGameServerHost
#include "net/connection/outgoing_packet.h"            // kMaxAppendBits, a constant only
#include "protocol/actors/npc_templates.h"
#include "protocol/emit/ability_component_codec.h"
#include "protocol/emit/actor_movement_codec.h"
#include "protocol/emit/package_map_exporter.h"
#include "protocol/emit/alignment_codec.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/loot_pile_codec.h"
#include "protocol/emit/character_info_codec.h"
#include "protocol/emit/node_plot_codec.h"
#include "protocol/emit/npc_appearance_codec.h"
#include "protocol/emit/npc_interactable_probe.h"
#include "protocol/emit/character_replication_codec.h"
#include "protocol/emit/mount_link_codec.h"
#include "protocol/emit/npc_combat_codec.h"
#include "protocol/emit/npc_interact_info_codec.h"
#include "protocol/emit/npc_interactable_codec.h"
#include "world/monster_definition.h"
#include "world/npc_display_name.h"
#include "world/npc_effect_owner.h"

#ifdef _WIN32
#  include <winsock2.h>
#else
#  include <netinet/in.h>
#endif

#include <spdlog/spdlog.h>

#include <cmath>
#include <memory>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>

namespace aoc { namespace net {

using protocol::actors::NpcSpawnTemplate;
using protocol::actors::NpcTemplateBlock;
using protocol::actors::NpcTemplateObject;
using protocol::emit::BunchWriter;
using protocol::emit::ExportEntry;
using protocol::emit::FIntrepidNetworkGUID;
using protocol::emit::PackageMapExporter;
using protocol::emit::write_intrepid_guid;
using protocol::emit::write_subobject_rep_layout_block;

// The widest fragment header an open takes here, under which
// kMaxLoneFragmentBits of data is a whole datagram of the client's MaxPacket:
// bControl, bOpen, bClose, paused, reliable (5) + a three-byte channel index
// (24, any channel up to 32767) + exports, mapped, partial (3) + ChSequence
// (10) + three partial flags (3) + the hardcoded ChName (1 + 8) +
// BunchDataBits (13 at 32 bits and more) = 67. test_npc_emitter writes one
// and counts.
static_assert(NpcEmitter::kMaxLoneFragmentBits + 67 == aoc::net::kMaxAppendBits,
              "an open's fragment must fit the client's datagram with the widest header");

namespace {

// ServerId every dynamic GUID in our session carries (the captured server's
// id, kept because the client has accepted it on the PC and pawn).
constexpr uint32_t kServerId = 60;

// Two's-complement width needed to hold every value, at least the 24 bits
// the capture used.  Only 24 is verified against the client; anything larger
// would be an NPC more than 8.4 km from the world origin.
int component_bits(int64_t x, int64_t y, int64_t z, int minimum = 24) {
    int bits = minimum;
    for (int64_t v : {x, y, z}) {
        // The header's low six bits can describe widths through 63.
        if (v < -(int64_t(1) << 62) || v >= (int64_t(1) << 62))
            throw std::invalid_argument("quantized vector exceeds its 63-bit field");
        while (v < -(int64_t(1) << (bits - 1)) || v >= (int64_t(1) << (bits - 1))) ++bits;
    }
    return bits;
}

// UE5 WriteQuantizedVector as the client reads it: a 7-bit header whose low
// six bits are the component width and whose bit 6 is set (value 88 for 24
// bits), then the three components in two's complement.  Unit is 0.1 cm.
void write_quantized_vector(BunchWriter& out, double x_cm, double y_cm, double z_cm) {
    if (!valid_character_position({x_cm, y_cm, z_cm}))
        throw std::invalid_argument("quantized vector outside the world");
    const int64_t x = std::llround(x_cm * 10.0);
    const int64_t y = std::llround(y_cm * 10.0);
    const int64_t z = std::llround(z_cm * 10.0);
    const int bits = component_bits(x, y, z);
    out.write_bits(static_cast<uint64_t>(bits) | 0x40u, 7);
    const uint64_t mask = (uint64_t(1) << bits) - 1;
    out.write_bits(static_cast<uint64_t>(x) & mask, bits);
    out.write_bits(static_cast<uint64_t>(y) & mask, bits);
    out.write_bits(static_cast<uint64_t>(z) & mask, bits);
}

// FRotator::CompressAxisToShort's own width, shared so a caller deciding
// whether a whole rotation is worth sending checks the exact bits
// write_compressed_rotation below would write, not a re-derived rule.
uint16_t compress_angle(double deg) {
    return static_cast<uint16_t>(
        std::llround(std::fmod(std::fmod(deg, 360.0) + 360.0, 360.0) * 65536.0 / 360.0) & 0xFFFF);
}

// FRotator::SerializeCompressedShort: per axis a flag bit, and the 16-bit
// compressed angle only when the axis is non-zero.
void write_compressed_rotation(BunchWriter& out, double pitch_deg, double yaw_deg, double roll_deg) {
    for (double deg : {pitch_deg, yaw_deg, roll_deg}) {
        const uint16_t compressed = compress_angle(deg);
        if (compressed == 0) {
            out.write_bit(0);
        } else {
            out.write_bit(1);
            out.write_uint16(compressed);
        }
    }
}

// "<package>.<object>" into its package and its object's name.
std::pair<std::string, std::string> split_asset_path(const std::string& path) {
    const auto dot = path.rfind('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 >= path.size())
        throw std::invalid_argument("An asset path is <package>.<object>");
    return {path.substr(0, dot), path.substr(dot + 1)};
}

// Copy a captured payload, replacing the 128-bit GUID at `ref_bit` (when
// ref_bit != kNoRef) with `guid`.
constexpr uint32_t kNoRef = 0xFFFFFFFFu;
void write_patched_payload(BunchWriter& out, const NpcTemplateBlock& block,
                           uint32_t ref_bit, const FIntrepidNetworkGUID& guid) {
    if (ref_bit == kNoRef) {
        out.write_bit_range(block.payload, 0, block.payload_bits);
        return;
    }
    out.write_bit_range(block.payload, 0, ref_bit);
    write_intrepid_guid(out, guid);
    out.write_bit_range(block.payload, ref_bit + 128, block.payload_bits - ref_bit - 128);
}

// These templates carry FRepMovement.Location at actor-payload bit 62:
// header 92 (scaled, 28 bits/axis), then signed components at 0.01 cm.
// Translate its higher-precision captured value by the requested spawn delta.
// This preserves exact capture reproduction and moves both position fields.
void write_actor_payload(BunchWriter& out, const NpcSpawnTemplate& tpl,
                         const FIntrepidNetworkGUID& actor,
                         double x_cm, double y_cm, double z_cm) {
    constexpr size_t position_bit = 62, old_end = 62 + 7 + 3 * 28;
    const auto& b = tpl.actor;
    if (b.payload_bits < tpl.actor_self_ref_bit + 128 || tpl.actor_self_ref_bit < old_end)
        throw std::invalid_argument("unsupported NPC actor payload layout");
    auto read = [&](size_t off, size_t count) {
        uint64_t value = 0;
        for (size_t i = 0; i < count; ++i)
            value |= uint64_t((b.payload[(off+i)/8] >> ((off+i)%8)) & 1) << i;
        return value;
    };
    if (read(position_bit, 7) != 92)
        throw std::invalid_argument("unsupported NPC movement position header");
    const double delta[] = {x_cm - tpl.captured_x_cm, y_cm - tpl.captured_y_cm,
                            z_cm - tpl.captured_z_cm};
    int64_t values[3];
    for (size_t i = 0; i < 3; ++i) {
        int64_t v = static_cast<int64_t>(read(position_bit + 7 + i*28, 28));
        if (v & (int64_t(1) << 27)) v -= int64_t(1) << 28;
        values[i] = v + std::llround(delta[i] * 100.0);
    }
    const int width = component_bits(values[0], values[1], values[2], 28);
    out.write_bit_range(b.payload, 0, position_bit);
    out.write_bits(uint64_t(width) | 0x40u, 7);
    const uint64_t mask = (uint64_t(1) << width) - 1;
    for (const auto v : values) out.write_bits(static_cast<uint64_t>(v) & mask, width);
    out.write_bit_range(b.payload, old_end, tpl.actor_self_ref_bit - old_end);
    write_intrepid_guid(out, actor);
    out.write_bit_range(b.payload, tpl.actor_self_ref_bit + 128,
                        b.payload_bits - tpl.actor_self_ref_bit - 128);
}

} // namespace

NpcEmitter::NpcEmitter(IGameServerHost& host, std::string client_key)
    : host_(host), client_key_(std::move(client_key)) {}

NpcNetGuids NpcEmitter::mint(const protocol::PlayerNetGuidBlock& block,
                             size_t component_count, bool has_appearance) {
    NpcNetGuids g;
    const uint32_t rnd = protocol::randomizer_for(block.base);
    g.actor = {block.base, kServerId, rnd};
    for (size_t i = 0; i < component_count; ++i)
        g.components.push_back({block.base + component_offset(i), kServerId, rnd});
    if (has_appearance) g.appearance = {block.base + 20, kServerId, rnd};
    g.floating_text = {block.base + 4, kServerId, rnd};
    g.collision_cylinder = {block.base + 22, kServerId, rnd};
    g.interactable = {block.base + kInteractableOffset, kServerId, rnd};
    g.node_plot = {block.base + kNodePlotOffset, kServerId, rnd};
    return g;
}

BunchWriter NpcEmitter::rep_movement(double x_cm, double y_cm, double z_cm, double yaw_deg,
                                     double vx_cm_s, double vy_cm_s, double vz_cm_s,
                                     LocationPrecision precision, double pitch_deg, double roll_deg) {
    for (const double value : {x_cm, y_cm, z_cm, yaw_deg, vx_cm_s, vy_cm_s, vz_cm_s, pitch_deg, roll_deg})
        if (!std::isfinite(value) || std::abs(value) > 10000000.0)
            throw std::invalid_argument("replicated movement needs a finite transform inside the world");
    // Written by the codec feature/replicated-movement settled against 10 977
    // retail updates (protocol/emit/actor_movement_codec.h), at the
    // quantisation a Character declares. Until 734ffa9 this was written by
    // hand here and was one bit short -- no trailing bRepAcceleration, so the
    // client read the next handle's first bit in its place and the rest of
    // the actor's stream one bit out, with no complaint. The codec has had
    // that bit since 9123fca; the 117 bits of retail's goblin pin both.
    //
    // What goes out: four clear flags -- a creature on the ground is not a
    // sleeping physics body and carries neither trailing uint32 -- the
    // location at RoundTwoDecimals, hundredths of a centimetre where the
    // spawn header uses tenths, the yaw as a byte, the velocity in whole
    // centimetres a second (one bit a component when it stands still), and
    // the trailing bRepAcceleration, clear.
    protocol::emit::ActorMovement movement;
    movement.x = x_cm;
    movement.y = y_cm;
    movement.z = z_cm;
    movement.pitch = pitch_deg;
    movement.yaw = yaw_deg;
    movement.roll = roll_deg;
    movement.vx = vx_cm_s;
    movement.vy = vy_cm_s;
    movement.vz = vz_cm_s;
    BunchWriter out;
    // The location at the class's own precision: a creature's is
    // RoundTwoDecimals, hundredths of a centimetre (the retail goblin took
    // 28 bits), and an Emberspring's RoundWholeNumber, whole centimetres
    // (capture 238 f571, 22 bits a component; feat/embersprings). The codec
    // rounds the engine's way either way (ActorMovementCodec).
    auto quantization = protocol::emit::MovementQuantization::character();
    if (precision == LocationPrecision::RoundWholeNumber) {
        quantization.location = protocol::emit::VectorQuantization::WholeNumber;
        // And no trailing acceleration bit: that bit is a character's
        // (the retail goblin's 117 bits end in it, fix/rep-movement-
        // trailing-bit), and the retail Emberspring, a plain actor, ends
        // after its velocity (capture 238 f571, rebuilt bit for bit by
        // test_emberspring_emitter). Written anyway, the shrine's block ran
        // one bit long, its next handle read as 32, and the client closed the
        // connection: "Invalid property terminator handle" (live 2026-09-23).
        quantization.acceleration_bit = false;
    }
    protocol::emit::ActorMovementCodec::write(out, movement, quantization);
    return out;
}

void NpcEmitter::write_spawn_transform(BunchWriter& out, double x_cm, double y_cm, double z_cm,
                                       double yaw_deg, double scale, ZeroRotation zero_rotation) {
    write_spawn_transform(out, x_cm, y_cm, z_cm, yaw_deg, scale, 0.0, 0.0, zero_rotation);
}

void NpcEmitter::write_spawn_transform(BunchWriter& out, double x_cm, double y_cm, double z_cm,
                                       double yaw_deg, double scale, double pitch_deg, double roll_deg,
                                       ZeroRotation zero_rotation) {
    if (!valid_character_position({x_cm, y_cm, z_cm}) || !std::isfinite(yaw_deg) || !std::isfinite(scale) ||
        !std::isfinite(pitch_deg) || !std::isfinite(roll_deg))
        throw std::invalid_argument("spawn transform outside the world or non-finite");
    out.write_bit(1);                                       // bSerializeLocation
    out.write_bit(1);                                       // quantized
    write_quantized_vector(out, x_cm, y_cm, z_cm);
    // Pitch and roll are zero but for an actor set on a slope (a crafting
    // station's `send_pitch`, docs/crafting.md C1), so the whole rotation
    // usually compresses to zero exactly when yaw does. `Omitted` matches
    // what docs/node-layout-wire.md finds on ANodeLayoutReplicator's own
    // open: bSerializeRotation clear, no per-axis bits at all, and only when
    // all three axes compress to zero. `Sent` (the default) keeps every
    // existing caller's bits: the bit always set, the three per-axis flags
    // doing the omitting instead.
    const bool omit = zero_rotation == ZeroRotation::Omitted && compress_angle(pitch_deg) == 0 &&
                      compress_angle(yaw_deg) == 0 && compress_angle(roll_deg) == 0;
    out.write_bit(!omit);                                   // bSerializeRotation
    if (!omit) write_compressed_rotation(out, pitch_deg, yaw_deg, roll_deg);
    out.write_bit(scale != 1.0);                            // bSerializeScale
    if (scale != 1.0) {
        out.write_bit(0);                                  // unquantized doubles
        for (int i = 0; i < 3; ++i) out.write_double(scale);
    }
    out.write_bit(0);                                       // bSerializeVelocity
}

void NpcEmitter::write_spawn_transform_scaled(BunchWriter& out, double x_cm, double y_cm, double z_cm,
                                              double yaw_deg, const std::array<double, 3>& scale) {
    if (!valid_character_position({x_cm, y_cm, z_cm}) || !std::isfinite(yaw_deg))
        throw std::invalid_argument("spawn transform outside the world or non-finite");
    for (const double axis : scale)
        if (!std::isfinite(axis) || axis <= 0 || axis > 100) throw std::invalid_argument("invalid spawn scale");
    out.write_bit(1);                                       // bSerializeLocation
    out.write_bit(1);                                       // quantized
    write_quantized_vector(out, x_cm, y_cm, z_cm);
    out.write_bit(1);                                       // bSerializeRotation
    write_compressed_rotation(out, 0.0, yaw_deg, 0.0);
    const bool scaled = scale != std::array<double, 3>{1.0, 1.0, 1.0};
    out.write_bit(scaled);                                  // bSerializeScale
    if (scaled) {
        out.write_bit(0);                                  // unquantized doubles, as retail's 0.49999988...
        for (const double axis : scale) out.write_double(axis);
    }
    out.write_bit(0);                                       // bSerializeVelocity
}

uint64_t NpcEmitter::asset_object_id(const std::string& path) {
    // FNV-1a over the path: stable for a given asset, and far away from the
    // small dynamic ids a player block hands out.
    uint64_t hash = 0xcbf29ce484222325ULL;
    for (const unsigned char byte : path) {
        hash ^= byte;
        hash *= 0x100000001b3ULL;
    }
    return hash | 1ULL; // odd, the way a stably named asset id is
}

uint64_t NpcEmitter::asset_path_object_id(const std::string& path) {
    const auto [package, object] = split_asset_path(path);
    return asset_object_id(object + "@" + package);
}

ExportEntry NpcEmitter::asset_entry(const NpcTemplateObject& o) {
    ExportEntry e;
    e.guid.ObjectId = o.object_id;
    e.has_path      = true;
    e.no_load       = o.no_load;
    e.has_checksum  = o.has_checksum;
    e.path          = o.path;
    e.checksum      = o.checksum;
    return e;
}

ExportEntry NpcEmitter::chain_export(const aoc::world::ObjectChain& chain) {
    if (chain.links.size() < 2 || std::any_of(chain.links.begin(), chain.links.end(), [](const auto& link) { return link.name.empty(); }))
        throw std::invalid_argument("An object chain is Name <- Outer <- ... <- /package");
    // Built outermost first: each link's id is the chain from it outwards, so the innermost's is the whole chain's key.
    std::unique_ptr<ExportEntry> outer;
    std::string suffix;
    for (size_t i = chain.links.size(); i-- > 0;) {
        const auto& link = chain.links[i];
        suffix = suffix.empty() ? link.name : link.name + " <- " + suffix;
        auto entry = std::make_unique<ExportEntry>(
            asset_entry({link.name.c_str(), asset_object_id(suffix), link.checksum, true, true}));
        entry->outer = std::move(outer);
        outer = std::move(entry);
    }
    return std::move(*outer);
}

ExportEntry NpcEmitter::level_export() {
    using bootstrap::NetGUIDAllocator;
    const NpcTemplateObject level{"PersistentLevel", NetGUIDAllocator::kPersistentLevel, 0, true, true};
    const NpcTemplateObject world{"Verra_World_Master", NetGUIDAllocator::kVerraWorldMaster, 0, true, true};
    const NpcTemplateObject package{"/Game/Levels/Verra_World_Master/Verra_World_Master",
                                    NetGUIDAllocator::kVerraWorldMasterAsset, 0, true, true};
    ExportEntry entry = asset_entry(level);
    entry.outer = std::make_unique<ExportEntry>(asset_entry(world));
    entry.outer->outer = std::make_unique<ExportEntry>(asset_entry(package));
    return entry;
}

// A rep-layout stream for the channel's own actor, spliced into the open.
static void write_actor_state(BunchWriter& out, const BunchWriter& properties) {
    out.write_bit(1);             // a rep layout stream
    out.write_bit(1);             // the channel's actor itself
    out.write_sip(properties.bit_pos());
    out.write_bit_range(properties.data(), 0, properties.bit_pos());
}

// The handles a creature's movement touches. 2, 7 and 8 are AActor's own
// (design generator derives them from the client's
// registration); 31 and 67 are ACharacter's and ABaseCharacter's, read off
// the retail guard's updates (captured_actor_movement.h).
namespace {
// BaseCharacterInfo.AssociatedNode (docs/client type layout client type layout), a plain i64
constexpr uint32_t kAssociatedNodeHandle = 21;     // captured_plot_npc_f26718.meta.txt [7638,8119)
constexpr uint32_t kReplicateMovementHandle = 2;    // bReplicateMovement, one bit
constexpr uint32_t kReplicatedMovementHandle = 7;   // FRepMovement
constexpr uint32_t kRemoteRoleHandle = 8;           // three raw bits
constexpr uint32_t kServerTimestampHandle = 31;     // ReplicatedServerLastTransformUpdateTimeStamp
constexpr uint32_t kReplicatedMovementModeHandle = 33;   // ACharacter::ReplicatedMovementMode, a raw byte
constexpr uint32_t kMovementInputHandle = 67;       // CurrentMovementInput, four bits
}

BunchWriter NpcEmitter::movement_update(double x_cm, double y_cm, double z_cm, double yaw_deg,
                                        double vx_cm_s, double vy_cm_s, double vz_cm_s,
                                        bool with_replicate_movement,
                                        std::optional<float> server_time,
                                        std::optional<uint8_t> movement_input,
                                        const MovementBase* base,
                                        std::optional<uint8_t> replicated_mode,
                                        const protocol::emit::RepRootMotion* root_motion) {
    if (server_time && !std::isfinite(*server_time))
        throw std::invalid_argument("a movement timestamp must be finite");
    if (movement_input && *movement_input > 15)
        throw std::invalid_argument("CurrentMovementInput is four bits");
    BunchWriter properties;
    properties.write_bit(0);                                  // no checksum
    if (with_replicate_movement) {
        properties.write_sip(kReplicateMovementHandle);
        properties.write_bit(1);
    }
    properties.write_sip(kReplicatedMovementHandle);
    const auto movement = rep_movement(x_cm, y_cm, z_cm, yaw_deg, vx_cm_s, vy_cm_s, vz_cm_s);
    properties.write_bit_range(movement.data(), 0, movement.bit_pos());
    if (base) {
        // ReplicatedBasedMovement.BaseID and .MovementBase, handles 23 and 28 of APlayerPawn_C (PlayerBody's, with the
        // capture they come from): ascending, after handle 7. On a deck, 24, 25 and 27 between them and 29, 30 after
        // (MovementBase::relative).
        properties.write_sip(23);
        properties.write_bits(base->id, 16);
        properties.write_sip(24);                             // bServerHasBaseComponent
        properties.write_bit(base->object.ObjectId != 0);
        const char* bone = "None";
        if (base->relative) {
            properties.write_sip(25);                         // bRelativeRotation: no, h30 is the world's
            properties.write_bit(0);
            if (base->relative->root_bone || base->relative->hull_bone)
                bone = base->relative->hull_bone ? "Hull" : "Root";
        }
        properties.write_sip(27);                             // BoneName: omitted fields would retain the old bone.
        properties.write_fname_string(bone);
        properties.write_sip(28);
        write_intrepid_guid(properties, base->object);
        if (base->relative) {
            const auto& at = base->relative->location;
            properties.write_sip(29);                         // Location, on the base
            protocol::emit::MountLinkCodec::write_packed_vector(properties, at[0], at[1], at[2], 100.0, 1);
            properties.write_sip(30);                         // Rotation
            write_compressed_rotation(properties, 0, base->relative->yaw_deg, 0);
        }
    }
    if (server_time) {
        // A float, raw: retail's run reads 373438.875 s at packet 153 and
        // steps 62.5 ms from one update to the next (93.75 when a frame
        // was skipped). Which clock it is on is not known.
        properties.write_sip(kServerTimestampHandle);
        properties.write_float(*server_time);
    }
    if (replicated_mode) {
        // ReplicatedMovementMode (ACharacter handle 33, one raw byte: docs/game/re/other-player-layout.md:156-163), between
        // handle 31 and 67 as the handles ascend. Written only when asked; a mount's flight is told with it
        // (RemotePlayers::mount_pass, docs/remote-players.md "Mounts").
        properties.write_sip(kReplicatedMovementModeHandle);
        properties.write_bits(*replicated_mode, 8);
    }
    if (root_motion) {
        // ACharacter::RepRootMotion, handles 40-51, after 33 and before 67 as the handles ascend (the retail frames
        // design generator and rm04: ... 31, [33,] 44, 45, 46, 51, 67).
        protocol::emit::write_rep_root_motion(properties, *root_motion);
    }
    if (movement_input) {
        properties.write_sip(kMovementInputHandle);
        properties.write_bits(*movement_input, 4);
    }
    properties.write_sip(0);
    BunchWriter out;
    write_actor_state(out, properties);
    return out;
}

size_t NpcEmitter::build_class_payload(const std::string& class_path, const FIntrepidNetworkGUID& actor,
                                       double x_cm, double y_cm, double z_cm, double yaw_deg,
                                       BunchWriter& out, size_t* exports_end_bit,
                                       const BunchWriter* state,
                                         const ClassSpawnOptions* options,
                                         std::vector<ExportEntry> extra_exports) {
    for (const double axis : {x_cm, y_cm, z_cm})
        if (!std::isfinite(axis) || std::abs(axis) > 10000000.0)
            throw std::invalid_argument("class spawn position outside supported world bounds");
    if (!std::isfinite(yaw_deg) || (options &&
        (!std::isfinite(options->scale) || options->scale <= 0 || options->scale > 100)))
        throw std::invalid_argument("invalid class spawn rotation or scale");
    const auto dot = class_path.rfind('.');
    if (dot == std::string::npos || dot + 1 >= class_path.size())
        throw std::invalid_argument("A class path is <package>.<class>");
    const std::string package = class_path.substr(0, dot);
    const std::string class_name = class_path.substr(dot + 1);
    const std::string cdo = "Default__" + class_name;
    const uint64_t cdo_id = asset_object_id(cdo + "@" + package);
    const size_t start = out.bit_pos();

    // The class default object with its package, then the level the actor
    // belongs to. These are world asset identities, not NPC packet payloads;
    // the level's are the world bootstrap's own (level_export).
    std::vector<ExportEntry> exports;
    const bool known_class = options && options->archetype.ObjectId;
    if (!known_class) {
        ExportEntry entry;
        entry.guid.ObjectId = cdo_id;
        entry.has_path = true;
        entry.no_load = false;
        entry.has_checksum = false;
        entry.path = cdo;
        auto outer = std::make_unique<ExportEntry>();
        outer->guid.ObjectId = asset_object_id(package);
        outer->has_path = true;
        outer->no_load = false;
        outer->has_checksum = false;
        outer->path = package;
        entry.outer = std::move(outer);
        exports.push_back(std::move(entry));
    }
    exports.push_back(level_export());
    if (options) {
        // What the actor's own properties name (ClassSpawnOptions::assets):
        // the object under its package, the shape the class default takes
        // above, loadable, no checksum.
        for (const auto& path : options->assets) {
            const auto [asset_package, object] = split_asset_path(path);
            ExportEntry asset = ExportEntry::asset(asset_path_object_id(path), object);
            asset.outer = std::make_unique<ExportEntry>(
                ExportEntry::asset(asset_object_id(asset_package), asset_package));
            exports.push_back(std::move(asset));
        }
    }
    if (options)
        for (const auto& chain : options->object_chains) exports.push_back(chain_export(chain));
    if (options && options->appearance_record) {
        // The component's CLASS, so the client can construct a sub-object it
        // was never told the name of. A stably named component resolves by
        // name under the actor; this one does not exist until the client
        // makes it.
        const NpcTemplateObject appearance_class{"NPCAppearanceComponent",
            asset_object_id("NPCAppearanceComponent@/Script/GameSystemsPlugin"), 0, true, false};
        const NpcTemplateObject appearance_package{"/Script/GameSystemsPlugin",
            asset_object_id("/Script/GameSystemsPlugin"), 0, true, false};
        ExportEntry cls = asset_entry(appearance_class);
        cls.outer = std::make_unique<ExportEntry>(asset_entry(appearance_package));
        exports.push_back(std::move(cls));
    }
    if (options && options->interactable.ObjectId) {
        // UInteractableComponent's class, exported like the
        // NPCAppearanceComponent class just above: the client makes the
        // component from it. The same export `LootPileCodec::class_exports()`
        // sends for a ground LootPile, factored out so this caller can send
        // only the one class it needs -- for a trader's, vendor's or starter
        // NPC's IC and a hunting carcass's alike (docs/gathering-wire.md
        // "Hunting carcass"; protocol/emit/interactable_component_class.h
        // carries the same bytes).
        exports.push_back(protocol::emit::LootPileCodec::interactable_component_export());
    }
    if (options) {
        for (const auto& component : options->components) {
            // An asset the client has to resolve before this component can
            // name it: retail exports the rider's own animation class right
            // before its InteractableComponent, the same shape as the class
            // default and its package above (build_mount_payload; pcaps/
            // captures.zip movement_mounts pkts 1724 and 2986).
            if (component.asset_before_object_id) {
                ExportEntry asset = ExportEntry::asset(component.asset_before_object_id, component.asset_before_class);
                asset.outer = std::make_unique<ExportEntry>(
                    ExportEntry::asset(asset_object_id(component.asset_before_package), component.asset_before_package));
                exports.push_back(std::move(asset));
            }
            exports.push_back(ExportEntry::subobject(component.guid, actor, component.name, std::nullopt));
        }
        if (options->node_plot.ObjectId) {
            // AoCNodePlot, stably named under the actor with its class checksum
            // (captured_plot_npc_f26718.meta.txt export 44592 "AoCNodePlot"; PlotActorEmitter's own).
            exports.push_back(
                ExportEntry::subobject(options->node_plot, actor, "AoCNodePlot", protocol::emit::NodePlotCodec::kChecksum));
        }
        for (const auto& path : options->class_exports) {
            // The class and its package, as the class default object goes
            // out: a path the client loads, under a static id the blocks
            // refer to it by (class_reference).
            const auto class_dot = path.rfind('.');
            if (class_dot == std::string::npos || class_dot + 1 >= path.size()) continue;
            ExportEntry entry;
            entry.guid = class_reference(path);
            entry.has_path = true;
            entry.no_load = false;
            entry.has_checksum = false;
            entry.path = path.substr(class_dot + 1);
            auto outer = std::make_unique<ExportEntry>();
            outer->guid.ObjectId = asset_object_id(path.substr(0, class_dot));
            outer->has_path = true;
            outer->no_load = false;
            outer->has_checksum = false;
            outer->path = path.substr(0, class_dot);
            entry.outer = std::move(outer);
            exports.push_back(std::move(entry));
        }
    }
    for (auto& entry : extra_exports) exports.push_back(std::move(entry));
    PackageMapExporter::write_export_section(out, exports);
    if (exports_end_bit) *exports_end_bit = out.bit_pos() - start;

    write_intrepid_guid(out, actor);
    write_intrepid_guid(out, known_class ? options->archetype
                                         : FIntrepidNetworkGUID{cdo_id, 0, 0});   // archetype: the class default
    write_intrepid_guid(out, {bootstrap::NetGUIDAllocator::kPersistentLevel, 0, 0});
    if (options && options->scale3)
        write_spawn_transform_scaled(out, x_cm, y_cm, z_cm, yaw_deg, *options->scale3);
    else
        write_spawn_transform(out, x_cm, y_cm, z_cm, yaw_deg, options ? options->scale : 1.0);
    // A bare class spawn has no content blocks. Explicit actor state or
    // generated component options add only the state they own. An actor
    // whose class alone does not say what it is: the caller wrote the
    // properties that do -- a lingering field's record, a creature's
    // movement and role, a mount's role (build_mount_payload), a summoned
    // mount's or pet's role and summoner (summoned_actor_state).
    if (state && state->bit_pos()) write_actor_state(out, *state);
    if (options) out.write_bit_range(options->blocks.data(), 0, options->blocks.bit_pos());
    if (options && options->interactable.ObjectId && !options->interactable_component_def) {
        // A placement's own interaction (a trader, vendor or starter NPC):
        // after the stably named components and before the appearance
        // block, as the Caravan Master's open had its IC
        // (captured_npc_ic_vendor_lraven_pkt1145.meta.txt: components at
        // actor+6..+16, then the IC, then the dynamic appearance block).
        protocol::emit::NpcInteractableCodec::append_block(out, options->interactable,
                                                           options->interactable_properties);
    } else if (options && options->interactable.ObjectId) {
        // This creature's own hunting-carcass dynamic component, after the
        // stably-named component blocks and before the appearance block --
        // the position the vendor capture's own IC held relative to its
        // other sub-objects (captured_npc_ic_vendor_lraven_pkt1145.meta.txt:
        // components at actor+6..+16, then the IC, then the dynamic
        // appearance block at the very end). The body is the captured
        // payload with the two ids that name the vendor's own identity
        // overwritten by this creature's own (docs/gathering-wire.md
        // "Hunting carcass") -- only the block header (guid, class
        // guid) is otherwise this server's own.
        BunchWriter body;
        body.write_bit_range(protocol::emit::kNpcInteractableProbePayload, 0,
                             protocol::emit::kNpcInteractableProbePayloadBits);
        // h5 ComponentDefId.Guid, payload-relative [226,290), and h14
        // [0].PlayerInteractDefinition.Guid, [322,386): both a plain i64,
        // LSB-first (captured_npc_ic_vendor_lraven_pkt1145.meta.txt "+218"/
        // "+290" -- the handle bits precede each value; the SIP length is
        // unaffected since both replacements are the same 64 bits wide).
        // build_monster_payload only sets these two options fields together
        // with `interactable`, so both are always present here.
        body.overwrite_bits(226, options->interactable_component_def, 64);
        body.overwrite_bits(322, options->interactable_player_def, 64);

        // Overwrite the two custom-delta FastMap FGuids the vendor capture
        // carries, payload-relative [759,887) (field 9) and [1196,1324)
        // (field 10) (captured_npc_ic_vendor_lraven_pkt1145.meta.txt
        // "+482"/"+919": each field is [4-bit field index][16-bit
        // SIP(417)][417-bit FastMap body], and the FGuid sits 257 bits into
        // that body -- legacy(1)+ArrayRepKey(32)+Base(32)+NumDel(32)
        // +NumChg(32)+RepID(32)+64 zero bits+u32(32) = 257, the same FastMap
        // shape loot_pile_codec.h's own `interactable_component()` writes)
        // -- with the opening connection's own character GUID, in place of
        // the vendor's persistent `ae71f475-02bb4a31-871da7f6-c3ddbd26`
        // (docs/gathering-wire.md "Hunting carcass", live-verified
        // 2026-09-24).
        const bool has_viewer_guid = options->interactable_viewer_guid[0] | options->interactable_viewer_guid[1] |
                                     options->interactable_viewer_guid[2] | options->interactable_viewer_guid[3];
        if (has_viewer_guid) {
            for (int i = 0; i < 4; ++i) {
                body.overwrite_bits(759 + i * 32, options->interactable_viewer_guid[i], 32);
                body.overwrite_bits(1196 + i * 32, options->interactable_viewer_guid[i], 32);
            }
        }
        // Drop the captured h3 InputEffectStatuses block, payload-relative
        // [1,218) (meta.txt "+1" through "+218", where h5 begins) -- the
        // property stream is a sequence of handle+value entries, so
        // dropping one whole entry keeps it valid. `append_dynamic_
        // component_block` computes the block's own SIP length from
        // `body.bit_pos()`, so the shorter body needs no separate length
        // fix-up (docs/gathering-wire.md "Hunting carcass", live-verified
        // 2026-09-24).
        BunchWriter trimmed_body;
        trimmed_body.write_bit_range(body.data(), 0, 1);
        trimmed_body.write_bit_range(body.data(), 218, body.bit_pos() - 218);
        const FIntrepidNetworkGUID interactable_class{
            protocol::emit::LootPileCodec::kInteractableComponentClassGuid, 0, 0};
        protocol::emit::append_dynamic_component_block(out, trimmed_body, options->interactable, interactable_class);
    }
    if (options && options->node_plot.ObjectId)
        protocol::emit::append_component_block(out, options->node_plot_properties, options->node_plot.ObjectId,
                                               /*rep_layout=*/true, options->node_plot.ServerId,
                                               options->node_plot.Randomizer);
    if (options && options->appearance_record) {
        // A dynamically created sub-object, the shape the captured-template
        // path already writes:
        //   [bHasRepLayout][bIsActor=0][guid][bStablyNamed=0][bIsDestroy=0]
        //   [class guid][bActorIsOuter=1][SIP bits][payload]
        const auto payload = protocol::emit::NpcAppearanceCodec::properties(
            options->appearance_record, options->definition_guid, options->gear,
            protocol::emit::NpcAppearanceCodec::kAppearanceGuid, options->look ? &*options->look : nullptr);
        out.write_bit(1);
        out.write_bit(0);
        write_intrepid_guid(out, options->appearance);
        out.write_bit(0);
        out.write_bit(0);
        write_intrepid_guid(out, {asset_object_id("NPCAppearanceComponent@/Script/GameSystemsPlugin"), 0, 0});
        out.write_bit(1);
        out.write_sip(payload.bit_pos());
        out.write_bit_range(payload.data(), 0, payload.bit_pos());
    }
    return out.bit_pos() - start;
}

BunchWriter NpcEmitter::summoned_actor_state(uint8_t remote_role, const FIntrepidNetworkGUID& instigator,
                                              const std::optional<FIntrepidNetworkGUID>& owner,
                                              const MovementBase* base) {
    // Beside the role, what retail's summon open says about the actor
    // (mount_summon_raptor 3.375): its authority Role, and the pawn that
    // summoned it -- which is what ties a creature to its summoner for
    // targeting and ownership.
    //
    // Retail's open carries ReplicatedMovementMode too, one raw byte, and
    // this does not.
    //
    // The byte is packed, not a plain EMovementMode: the client's own
    // `UnpackNetworkMovementMode` (UAoCCharacterMovement vtable protocol-ref
    // +0x6e0, protocol-ref, SEEN) is stock UE's -- below the custom
    // threshold the movement mode is the byte's low three bits and the
    // ground mode (`UCharacterMovementComponent::GroundMovementMode`,
    // client type layout) is NavWalking when
    // the bit above them is set, Walking when it is not: `mode | 8 x (ground
    // is NavWalking)`, with stock's CeilLogTwo(MOVE_MAX) = 3 (the shift and
    // mask are computed at start-up, protocol-ref/bfd/c0c; INFERRED). So
    // retail's 1 here is MOVE_Walking over a Walking ground, and the 10 of a
    // retail creature's open is MOVE_NavWalking over a NavWalking ground
    // (docs/replicated-movement.md, "Handle 31 is how the client smooths a
    // creature"). An earlier reading of this byte as ground mode low,
    // movement mode high -- 1 as MOVE_None -- was wrong.
    //
    // We sent retail's byte exactly and the mount stood half in the
    // ground (live, 2026-09-23); retail's does not, and what else differs
    // is not known. Both servers put the mount at the summoning player's
    // own Z -- retail's Raptor opened at 12315.2 with its player at
    // 12316.9 -- so it is not the spawn height on its own. With no
    // movement mode replicated at all it keeps its class default, which
    // is what it had before this field was ever sent. It stays out until
    // the difference is understood rather than guessed around.
    //
    // This was build_class_payload's `rider` branch on the playtest line; the
    // block is the same bit for bit, handed in as the payload's `state` now
    // that the payload takes no rider.
    BunchWriter properties;
    properties.write_bit(0);      // no checksum
    properties.write_sip(8);      // RemoteRole
    properties.write_bits(remote_role, 3);  // three raw bits
    // AActor::Owner, handle 15 (MountLinkCodec::kOwner). A mount's stays
    // null, as measured on retail's; a pet's names its owner's pawn. Every
    // pet command carries `GetEffectCountByTag(GetOwner(),Pet.Summon) >= 1`
    // (ability-definitions.json, Summoner_PetCommand_*), and a pet-bar slot
    // is used with Instigator = the pet, so with no Owner the client reads
    // a null owner, the requirement fails and the whole pet bar stays grey.
    if (owner) {
        properties.write_sip(15);
        write_intrepid_guid(properties, *owner);
    }
    properties.write_sip(16);     // Role: ROLE_Authority on the server's side
    properties.write_bits(4, 3);
    properties.write_sip(18);     // Instigator: the pawn that summoned it
    write_intrepid_guid(properties, instigator);
    if (base) {
        // ReplicatedBasedMovement.BaseID (handle 23) and .MovementBase (handle 28):
        // ascending handle order after Instigator (18), matching PlayerBody::actor_state
        // (inherited ACharacter handles; INFERRED for observer mount opens).
        properties.write_sip(23);
        properties.write_bits(base->id, 16);
        properties.write_sip(28);
        write_intrepid_guid(properties, base->object);
    }
    properties.write_sip(0);
    return properties;
}

BunchWriter NpcEmitter::npc_info_properties(const world::NpcPlacement& placement,
                                            const std::array<uint32_t, 4>& identity, uint32_t server_id) {
    BunchWriter info;
    info.write_bit(0);
    for (size_t i = 0; i < identity.size(); ++i) {
        info.write_sip(3 + i);
        info.write_uint32(identity[i]);
    }
    // The nameplate: the placement's own name, else the class default (world/npc_display_name.h).
    info.write_sip(8);
    info.write_fstring_ansi(world::npc_display_name(placement));
    info.write_sip(12); info.write_uint32(server_id);
    info.write_sip(13); info.write_uint32(static_cast<uint32_t>(placement.level));
    // A dynamically levelled row also sends the offset, when it is not zero.
    // Retail's UCharacterInfo.DynamicLevelAmount is int32 at 0x15C (handle 14);
    // 0 is not written (protocol/emit/character_info_codec.h). Every curve
    // shipped here is non-negative, so the bits match a uint32 write.
    if (placement.dynamic_node != 0 && placement.dynamic_level_amount != 0) {
        info.write_sip(protocol::emit::CharacterInfoCodec::kDynamicLevelAmount);
        info.write_uint32(static_cast<uint32_t>(placement.dynamic_level_amount));
    }
    // The plate a class hides, shown for a character its row names (world::shows_hidden_nameplate). Retail sends no
    // h15 in such an open: the replay opens the Anxious Settler with h8 and no h15 (docs/monster-population.md,
    // "Names"). bHideNameplate is a bool, handle 15 (protocol/emit/character_info_codec.h), Net and RepNotify
    // (docs/mounts.md:1305-1307). The same classes set bHideNameplateWhenTargeted (handle 16, +0x161) too, and while
    // that is true the client hides the plate of the NPC its player has targeted (docs/open-defects.md, "A known name
    // is not drawn over a hidden nameplate"): both go out false.
    if (world::shows_hidden_nameplate(placement)) {
        info.write_sip(protocol::emit::CharacterInfoCodec::kHideNameplate);
        info.write_bit(false);
        info.write_sip(protocol::emit::CharacterInfoCodec::kHideNameplateWhenTargeted);
        info.write_bit(false);
    } else if (placement.monster_definition && placement.monster_definition->hides_nameplate &&
               placement.monster_definition->untouchable) {
        // Carried attached characters (e.g. Tumok's Totem Tree, `AttachedCharacterService::stand`)
        // override a blueprint whose CDO shows a nameplate (`bHideNameplate = false`) to hide it
        // while carried. Blueprints whose CDO already sets `bHideNameplate = true` (Ram_Docile,
        // Raven_Perched1_Passive, Quest_NPC_Master_Nameless, Node_Villager_*) are not untouchable
        // and keep retail's omitted h15/h16 (pinned by test_starter_npcs).
        info.write_sip(protocol::emit::CharacterInfoCodec::kHideNameplate);
        info.write_bit(true);
        info.write_sip(protocol::emit::CharacterInfoCodec::kHideNameplateWhenTargeted);
        info.write_bit(true);
    }
    // AssociatedNode, the node the NPC belongs to: a plain i64 after ServerId and Level in retail's open
    // (captured_plot_npc_f26718.meta.txt BaseCharacterInfo [7638,8119): h3-h6 identity, h8 name, h12, h21
    // 0x5429e82cbafb002b, docs/plot-actors.md "Service NPC"; docs/client type layout client type layout).
    // A plot NPC's is its plot's node; an NPC on no plot sends its own when it has one, as Joeva's Guard Soldier
    // does (captured_town_npc_info_joeva_pkt6.meta.txt: h12, h13 50, h21 0x62d025765679, then 0). The vendor
    // window asks for this node's tax table when it opens, and for none when it is 0 (docs/trading.md).
    if (placement.plot || placement.associated_node) {
        info.write_sip(kAssociatedNodeHandle);
        info.write_uint64(static_cast<uint64_t>(placement.plot ? placement.plot->node : placement.associated_node));
    }
    info.write_sip(0);
    return info;
}

size_t NpcEmitter::build_monster_payload(const world::NpcPlacement& placement,
                                        const NpcNetGuids& guids, BunchWriter& out,
                                        size_t* exports_end_bit, std::optional<int32_t> current_health,
                                        const std::array<uint32_t, 4>* viewer_character_guid,
                                        const std::vector<uint64_t>* held_alignments) {
    if (!placement.monster_definition)
        throw std::invalid_argument("generated monster requires a resolved Blueprint definition");
    const auto& definition = *placement.monster_definition;
    // The rank is any star rating the stat curves know (0..5), not only the
    // Blueprint's own: nothing below writes it (NPCCombatInfo's replicated
    // EliteRank, client type layout, is left at its
    // default), so a `!mob <type> <count> <level> <rank>` asking for another
    // rank changes only the server's stats. World placements are held to the
    // curve where they load (MonsterPopulation::load).
    if (placement.archetype != definition.archetype || placement.role != world::NpcRole::Ambient ||
        placement.health <= 0 || placement.level < 1 || placement.level > 51 ||
        placement.elite_rank < 0 || placement.elite_rank > 5)
        throw std::invalid_argument("generated monster needs computed health, level 1..51 and elite rank 0..5");
    const int32_t health = current_health.value_or(placement.health);
    if (health < 0 || health > placement.health)
        throw std::invalid_argument("generated monster health snapshot outside 0..max_health");
    if (!guids.actor.ObjectId || guids.components.size() != 6 ||
        !guids.floating_text.ObjectId || !guids.collision_cylinder.ObjectId)
        throw std::invalid_argument("generated monster needs all eight component bindings");

    ClassSpawnOptions options;
    options.scale = definition.scale;
    // A modular creature needs the record its body is assembled from, and the
    // GUID `mint` reserves for the component that carries it. Without it a
    // bandit arrives as a nameplate over nothing.
    // Its own look before its class's: a Quest_NPC_Master dressed as the
    // character it is (world/npc.h, NpcPlacement::appearance_record).
    const uint64_t appearance_record =
        placement.appearance_record ? placement.appearance_record : definition.appearance_record;
    if (appearance_record && guids.appearance.ObjectId) {
        options.appearance_record = appearance_record;
        options.definition_guid = placement.definition_guid;
        options.appearance = guids.appearance;
        options.gear = placement.appearance_record ? placement.appearance_gear : definition.gear;
        options.look = placement.appearance_record ? placement.appearance_look : definition.look;
    }
    // What a player can do with it: the trader's store (docs/trading.md
    // 4.1), a vendor's, a starter NPC's talk. The GUID `mint` reserved goes
    // on the wire only for a placement that has an interaction, or for a
    // huntable creature's carcass below; every other creature opens as it
    // always has. A placement's own interaction comes first: the two never
    // share a creature, and one IC slot (actor+24) holds only one.
    if (guids.interactable.ObjectId && placement.interactable) {
        std::optional<std::array<uint32_t, 4>> viewer;
        if (viewer_character_guid) viewer = *viewer_character_guid;
        options.interactable = guids.interactable;
        options.interactable_properties = protocol::emit::NpcInteractableCodec::properties(
            static_cast<const protocol::emit::NpcInteraction&>(*placement.interactable), viewer);
    } else if (guids.interactable.ObjectId && placement.hunting_interactable_component_def &&
               placement.hunting_interactable_player_def && health > 0) {
        // `health > 0`: a dead carcass opens WITHOUT its IC. The harvest's
        // own `ic_lock` (CanInputActivate[0]=false, CurrentInputStates=0,
        // docs/gathering-wire.md "Harvest") reaches only the connections
        // watching at that moment; every later open of the dead actor
        // (walk-in, back into the 250 m radius, relog) would build the IC
        // from its baseline, CurrentInputStates[0..3]=1 (gathering-wire.md
        // "Hunting carcass"): a live "collect" prompt the server then drops
        // ("interacted with ... but it is not alive", issue #198). No IC is
        // the shape every other creature opens in. The respawn brings it
        // back: the respawn path closes every connection's view of a
        // creature that carries hunting ids, untouchable or not
        // (game_server.cpp, `drop_population_views`), so the reopen runs at
        // full health and carries the IC again.
        // Hunting-carcass IC: a reserved IC GUID (monster_population.inl) is
        // only ever WRITTEN when `placement` carries this creature's own
        // carcass-interaction ids (NpcPlacement::
        // hunting_interactable_component_def/_player_def, from
        // design/hunting-interactions.json, looked up by exact archetype at
        // load) -- reservation and emission are separate gates on purpose, so a
        // later catalog change needs no re-reservation (docs/gathering-wire.md
        // "Hunting carcass"). An archetype absent from the catalog (a
        // "Hunting_" one with no entry, or any other) gets no IC at all, never
        // the vendor capture's own ids.
        options.interactable = guids.interactable;
        options.interactable_component_def = placement.hunting_interactable_component_def;
        options.interactable_player_def = placement.hunting_interactable_player_def;
        if (viewer_character_guid) options.interactable_viewer_guid = *viewer_character_guid;
    }
    // A plot NPC: its AoCNodePlot component, and below the node in BaseCharacterInfo.
    if (guids.node_plot.ObjectId && placement.plot) {
        options.node_plot = guids.node_plot;
        options.node_plot_properties = protocol::emit::NodePlotCodec::properties(
            placement.plot->node, placement.plot->plot, placement.plot->building);
    }
    for (size_t i = 0; i < 6; ++i)
        options.components.push_back({definition.components[i], guids.components[i]});
    options.components.push_back({definition.components[6], guids.floating_text});
    options.components.push_back({definition.components[7], guids.collision_cylinder});
    const auto append = [&](const BunchWriter& block) {
        options.blocks.write_bit_range(block.data(), 0, block.bit_pos());
    };
    const auto component = [&](const FIntrepidNetworkGUID& guid, const BunchWriter& properties) {
        options.blocks.write_bit(properties.bit_pos() != 0);
        options.blocks.write_bit(0);
        write_intrepid_guid(options.blocks, guid);
        options.blocks.write_bit(1);
        options.blocks.write_sip(properties.bit_pos());
        options.blocks.write_bit_range(properties.data(), 0, properties.bit_pos());
    };

    // Character identity is minted by this server, never taken from a capture.
    // Use the same FGuid in CharacterInfo and the Instigator alignment.
    const auto identity = world::npc_guid_words(guids.actor.ObjectId, guids.actor.ServerId, guids.actor.Randomizer);
    // Its spawn's and class's alignments (world::spawn_side: the overrides its population record adds, then the class's
    // StartingAlignments, as retail's spawn path adds them, client protocol-ref), or the ones a dialogue left it holding
    // (world::CreatureAlignments, #46 round 5, already the spawn's side); the list is built where the block that
    // tells an open client of a change builds it (AlignmentCodec::creature_alignments).
    std::vector<uint64_t> spawned_alignments;
    if (!held_alignments && !placement.spawn_alignments.empty()) {
        spawned_alignments = placement.spawn_alignments;
        spawned_alignments.insert(spawned_alignments.end(), definition.alignments.begin(), definition.alignments.end());
    }
    component(guids.components[0], protocol::emit::AlignmentCodec::alignments_properties(
        protocol::emit::AlignmentCodec::creature_alignments(
            held_alignments ? *held_alignments
                            : (spawned_alignments.empty() ? definition.alignments : spawned_alignments),
            world::MonsterDefinition::kInstigatorAlignment, identity)));
    // Bind InteractInfo and keep its class defaults -- unless the placement's
    // interact_info fills it as retail does: the appearance component, the
    // population record and asset (npc_interact_info_codec.h), for a vendor at
    // an ExactLocation spawn bExactLocationSpawn, and the voice, emote and
    // idle animation of a character that has them. A creature's is empty.
    if (placement.interact_info.pop_instance && placement.interact_info.pop_asset) {
        std::optional<FIntrepidNetworkGUID> appearance;
        if (options.appearance_record && guids.appearance.ObjectId) appearance = guids.appearance;
        component(guids.components[1],
                  protocol::emit::NpcInteractInfoCodec::properties(appearance, placement.interact_info));
    } else if (placement.interact_info.exact_location_spawn) {
        // (#968) A population creature at an ExactLocation spawn: h27 alone, so the client's own floor snap leaves
        // it where it stands (monster_population.inl, `apply_population_exact_location`).
        component(guids.components[1],
                  protocol::emit::NpcInteractInfoCodec::properties(std::nullopt, placement.interact_info));
    } else {
        component(guids.components[1], BunchWriter{});
    }
    component(guids.components[2], npc_info_properties(placement, identity, guids.actor.ServerId));
    const auto& combat = guids.components[3];
    if (definition.untouchable && definition.not_targetable.value_or(false)) {
        append(protocol::emit::CombatInfoCodec::creature_targetability(
            combat, health == 0, /*invulnerable=*/true, /*not_targetable=*/true));
    } else {
        append(protocol::emit::NpcCombatCodec::is_dead(combat.ObjectId, combat.ServerId, combat.Randomizer,
                                                       health == 0, definition.not_targetable));
    }
    // Replicate the creature's own ability records onto its AbilityComponent so the client's OnRep_RecordsToLoad
    // (protocol-ref) loads soft AbilityFX and projectile assets ahead of combat (#1288, #1284), matching retail's
    // mount open (mount_summon_raptor #207). Empty keeps the legacy empty block for templates without abilities.
    component(guids.components[4], placement.ability_records.empty()
                                       ? BunchWriter{}
                                       : protocol::emit::AbilityComponentCodec::design_records_to_load_properties(
                                             placement.ability_records));
    const auto& stats = guids.components[5];
    append(protocol::emit::CharacterReplicationCodec::stats_component_at({
        {1, 0x631f5d125679ULL, static_cast<float>(placement.health)},
        {2, 0x631f5cd65678ULL, static_cast<float>(health)}},
        stats.ObjectId, stats.ServerId, stats.Randomizer, 1, -1));
    component(guids.floating_text, BunchWriter{});
    component(guids.collision_cylinder, BunchWriter{});

    BunchWriter actor;
    actor.write_bit(0);
    // Where the creature stands, as replicated movement and not only as the
    // spawn header's position. A creature's attack montage carries root
    // motion, and when root motion ends the engine re-applies replicated
    // movement to a simulated proxy (`UCharacterMovementComponent::
    // SimulatedTick` calling `OnRep_ReplicatedMovement`). Without this, what
    // it re-applied was the default: every Sickly Goblin that swung once
    // stood at (0, 0, 0) on the client, hidden and untargetable, and went on
    // hitting from where the server still had it (read out of the running
    // client, 2026-09-22). Retail sends it in the open.
    //
    // bReplicateMovement in front of it, as retail's goblin open has it:
    // `0 | h1 u32 0 | h2 1 | h7 | h8 1 | h15 ...` (npc_templates/
    // goblin_languid_goblin.h, the handle at actor bits 41-49). The first
    // line of `AActor::OnRep_ReplicatedMovement` returns unless the actor
    // replicates movement, and on feature/replicated-movement a projectile
    // opened without it took 42 movement updates and moved for none
    // (docs/replicated-movement.md). Whether a goblin's class default
    // already has it set is not known; written here it does not have to be,
    // and a movement update can then leave it out the way retail's do.
    // Handle 1, AuthServerIDReplicated (the AActor handle table in
    // protocol/emit/lingering_effect_codec.h), whose u32 of zero retail
    // writes before it, stays out: replayout's catalog types it as a 128-bit
    // Object where retail's open carries 32 bits, so its width is in doubt.
    actor.write_sip(kReplicateMovementHandle);
    actor.write_bit(1);
    actor.write_sip(kReplicatedMovementHandle);
    const auto movement = rep_movement(placement.x_cm, placement.y_cm, placement.z_cm, placement.yaw_deg);
    actor.write_bit_range(movement.data(), 0, movement.bit_pos());
    actor.write_sip(kRemoteRoleHandle); actor.write_bits(1, 3); // RemoteRole = SimulatedProxy
    actor.write_sip(0);
    // A named Quest_NPC_Master_Nameless opens as its parent, whose plate draws (world::open_class_path).
    return build_class_payload(std::string(world::open_class_path(placement)), guids.actor,
        placement.x_cm, placement.y_cm, placement.z_cm, placement.yaw_deg,
        out, exports_end_bit, &actor, &options);
}

std::vector<BunchWriter> NpcEmitter::open_fragments(const BunchWriter& payload, size_t split,
                                                     uint32_t channel, uint32_t ch_sequence) {
    const size_t total = payload.bit_pos();
    // The export section (`split`) never shares a fragment with content --
    // the client never appends a PME fragment's data to anything else
    // (client_routine.txt:143-147, docs/gathering-wire.md "N-fragment
    // opens") -- and each fragment goes out alone in a packet, so the
    // section has to fit one fragment that fits a datagram
    // (`kMaxLoneFragmentBits`). One that does not is cut at its entries into
    // self-contained sections of at most that each
    // (PackageMapExporter::split_export_section), one fragment apiece: the
    // Initial carries the first, a Middle with bHasPackageMapExports each
    // further one -- retail's own shape for an actor whose exports outgrow a
    // bunch (S>C 9014-9015 of
    // aoc_rogue_getting_kill_while_c_20260204_083413.pcap, ch 33: 6625 bits
    // of 10 GUIDs, then 1809 bits of 2; docs/gathering-wire.md "Exports past
    // one fragment"). A section that fits goes out whole, bit for bit what
    // it always was.
    //
    // Until 2026-10-01 the whole section went in the Initial, up to 8191
    // bits. Past `kMaxLoneFragmentBits`, with the fragment's header and the
    // packet's prefix, that is a datagram past the client's 1028-byte
    // MaxPacket: it drops it unread ("Received Packet with bytes > max
    // MTU"), never acknowledges it, and the resend sent it again every
    // ~40 ms for the rest of the session -- the two Aven's End certification
    // trainers, whose class paths (146 and 148 characters) pushed their
    // sections there, never appeared.
    //
    // `split == 0` is not an export section that failed to fit -- it means
    // there is none to send at all (a dormancy reopen, the client already
    // knows the class; docs/gathering-wire.md "Depletion on the wire", "No
    // exports"), handled below.
    //
    // Thrown, not warned: every caller builds an open from data it chose --
    // at startup (`build_monster_open`'s validation) or on the tick -- so a
    // split outside the payload, or one export entry too big for a fragment
    // by itself, is a generation bug to fail loud on.
    if (split >= total)
        throw std::invalid_argument("open_fragments: export section does not end inside the payload");
    std::vector<BunchWriter> export_sections;
    if (split > kMaxLoneFragmentBits)
        export_sections = PackageMapExporter::split_export_section(payload.data(), 0, split, kMaxLoneFragmentBits);
    // debug, not warn: this fires on every open past the threshold, not
    // once -- a population tick can rebuild an unopened NPC's payload
    // repeatedly, and a warn-per-attempt would be log noise for something
    // that is not itself an error (docs/gathering-wire.md "N-fragment opens").
    if (total > kLargestEvidencedOpenBits)
        spdlog::debug("[NpcEmitter] ch={} open is {} bits, past the largest reassembly evidenced ({}) -- "
                      "sending anyway (net.MaxConstructedPartialBunchSizeBytes is unevidenced)",
                      channel, total, kLargestEvidencedOpenBits);

    // No export section, and the content fits one bunch: a single
    // non-partial `Whole` open (coconut pkt 1082, 5139 bits,
    // `captured_ifa_coconut_pkt1082.meta.txt:8-9`), not a partial chain.
    if (split == 0 && total <= kFragmentContentBits) {
        std::vector<BunchWriter> fragments;
        BunchWriter bunch;
        write_fragment_header(bunch, channel, ch_sequence & 1023, FragmentPart::Whole,
                              /*has_exports=*/false, static_cast<uint32_t>(total));
        bunch.write_bit_range(payload.data(), 0, total);
        fragments.push_back(std::move(bunch));
        return fragments;
    }

    // The Initial fragment carries the export section (`split` bits) when
    // there is one -- its first part, when it was cut, and each further part
    // follows in a Middle fragment of its own with bHasPackageMapExports;
    // otherwise it carries exactly `kFragmentContentBits` of content
    // instead, with no exports -- the same byte-aligned partial-initial
    // shape `client_routine.txt:376-390` covers for a fragment that does not
    // carry `bHasPackageMapExports`.
    const bool has_exports = split != 0;
    const size_t initial_bits = has_exports ? split : kFragmentContentBits;
    const size_t content_bits = total - initial_bits;
    // Fixed-size middle fragments, evidenced (ch239, ch165); the remainder --
    // always at least one bit, never zero -- is the final fragment. Content
    // that fits in one fragment (<= kFragmentContentBits) produces zero
    // middle fragments: exactly the Initial+Final pair every open produced
    // before large opens did.
    const size_t middle_count = content_bits > kFragmentContentBits
        ? (content_bits - 1) / kFragmentContentBits : 0;
    const size_t final_bits = content_bits - middle_count * kFragmentContentBits;

    std::vector<BunchWriter> fragments;
    fragments.reserve(2 + middle_count + export_sections.size());
    size_t offset = 0;
    uint32_t seq = ch_sequence;
    if (export_sections.empty()) {
        BunchWriter bunch;
        write_fragment_header(bunch, channel, seq & 1023, FragmentPart::Initial, has_exports,
                              static_cast<uint32_t>(initial_bits));
        bunch.write_bit_range(payload.data(), offset, initial_bits);
        fragments.push_back(std::move(bunch));
        ++seq;
    } else {
        for (size_t i = 0; i < export_sections.size(); ++i) {
            const auto& section = export_sections[i];
            BunchWriter bunch;
            write_fragment_header(bunch, channel, seq & 1023, i == 0 ? FragmentPart::Initial : FragmentPart::Middle,
                                  /*has_exports=*/true, static_cast<uint32_t>(section.bit_pos()));
            bunch.write_bit_range(section.data(), 0, section.bit_pos());
            fragments.push_back(std::move(bunch));
            ++seq;
        }
    }
    offset = initial_bits;
    for (size_t i = 0; i < middle_count; ++i) {
        BunchWriter bunch;
        write_fragment_header(bunch, channel, seq & 1023, FragmentPart::Middle, /*has_exports=*/false,
                              static_cast<uint32_t>(kFragmentContentBits));
        bunch.write_bit_range(payload.data(), offset, kFragmentContentBits);
        offset += kFragmentContentBits;
        fragments.push_back(std::move(bunch));
        ++seq;
    }
    {
        BunchWriter bunch;
        write_fragment_header(bunch, channel, seq & 1023, FragmentPart::Final, /*has_exports=*/false,
                              static_cast<uint32_t>(final_bits));
        bunch.write_bit_range(payload.data(), offset, final_bits);
        fragments.push_back(std::move(bunch));
    }
    return fragments;
}

std::vector<BunchWriter> NpcEmitter::build_monster_open(const world::NpcPlacement& placement,
        const NpcNetGuids& guids, uint32_t channel, std::optional<int32_t> current_health,
        uint32_t ch_sequence, const std::array<uint32_t, 4>* viewer_character_guid,
        const std::vector<uint64_t>* held_alignments) {
    if (!channel || channel > 32767) throw std::invalid_argument("invalid monster channel");
    BunchWriter payload;
    size_t split = 0;
    build_monster_payload(placement, guids, payload, &split, current_health, viewer_character_guid, held_alignments);
    // `open_fragments` validates the split, cuts an export section longer
    // than a fragment at its entries (a long class path with an appearance
    // and an IC: the Aven's End TextileMill and Stoneworks trainers;
    // docs/gathering-wire.md "Exports past one fragment") and splits
    // content of any size into as many fragments as it needs
    // (docs/gathering-wire.md "N-fragment opens"), warning rather than
    // rejecting past the largest evidenced reassembly. More than two only
    // for a large open: a trader in a retail IC variant, whose icons and
    // maps take its content past one fragment.
    return open_fragments(payload, split, channel, ch_sequence);
}

bool NpcEmitter::spawn_monster(const sockaddr_in& addr, const world::NpcPlacement& placement,
                              uint32_t channel, NpcSpawnReceipt* receipt, uint32_t ch_sequence) {
    if (!channel || channel > 32767) return false;
    const auto allocation = host_.allocate_player_block("npc:" + placement.id);
    if (!allocation.is_valid()) return false;
    // Same rule the population path and a reroll mint by
    // (`aoc::world::placement_has_appearance`, monster_population.inl): a
    // modular class -- or a placement dressed as a character of its own --
    // gets the appearance GUID minted too, or its NPCAppearanceComponent
    // never exports and the GM spawn opens with no body
    // (docs/open-defects.md).
    const auto guids = mint(allocation, 6, aoc::world::placement_has_appearance(placement));
    std::vector<BunchWriter> fragments;
    try {
        fragments = build_monster_open(placement, guids, channel, /*current_health=*/std::nullopt, ch_sequence);
    } catch (const std::exception& ex) {
        spdlog::error("[MonsterSpawn] '{}': {}", placement.id, ex.what());
        return false;
    }
    for (size_t i = 0; i < fragments.size(); ++i) {
        const auto& bunch = fragments[i];
        if (!host_.send_bunch_packet(client_key_, addr, bunch.data(), bunch.bit_pos())) {
            spdlog::error("[MonsterSpawn] '{}': fragment {} failed", placement.id, i);
            return false;
        }
    }
    if (receipt) {
        receipt->actor_netguid = guids.actor.ObjectId;
        receipt->archetype = placement.archetype;
        receipt->channel = channel;
        receipt->initial_stat_array_key = 1;
        receipt->stats = guids.components[5];
        receipt->combat = guids.components[3];
        receipt->ability = guids.components[4];
        receipt->floating_text = guids.floating_text;
        receipt->collision_cylinder = guids.collision_cylinder;
    }
    spdlog::info("[MonsterSpawn] GENERATED {} id={} actor={:#x} ch={} pos=({:.1f},{:.1f},{:.1f}) "
                 "level={} hp={} fragments={}+{}", placement.monster_definition->class_path, placement.id,
                 guids.actor.ObjectId, channel, placement.x_cm, placement.y_cm, placement.z_cm,
                 placement.level, placement.health, fragments[0].bit_pos(), fragments[1].bit_pos());
    return true;
}

bool NpcEmitter::spawn_player_body(const sockaddr_in& addr, const world::NpcPlacement& placement,
                                   uint32_t channel, NpcSpawnReceipt* receipt, uint32_t ch_sequence) {
    if (!channel || channel > 32767 || !placement.player_look) return false;
    const auto block = host_.allocate_player_block("npc:" + placement.id);
    if (!block.is_valid()) return false;
    const FIntrepidNetworkGUID actor{block.base, kServerId, protocol::randomizer_for(block.base)};
    std::vector<BunchWriter> fragments;
    try {
        fragments = PlayerBody::build_open(actor, placement, channel, ch_sequence);
    } catch (const std::exception& ex) {
        spdlog::error("[Bots] player body '{}': {}", placement.id, ex.what());
        return false;
    }
    for (size_t i = 0; i < fragments.size(); ++i) {
        const auto& bunch = fragments[i];
        if (!host_.send_bunch_packet(client_key_, addr, bunch.data(), bunch.bit_pos())) {
            spdlog::error("[Bots] player body '{}': fragment {} failed", placement.id, i);
            return false;
        }
    }
    if (receipt) {
        receipt->actor_netguid = actor.ObjectId;
        receipt->archetype = placement.archetype;
        receipt->channel = channel;
        receipt->initial_stat_array_key = 1;
        receipt->stats = PlayerBody::at(actor, PlayerBody::kStats);
        receipt->combat = PlayerBody::at(actor, PlayerBody::kCombatInfo);
        receipt->ability = PlayerBody::at(actor, PlayerBody::kAbility);
        receipt->floating_text = PlayerBody::at(actor, PlayerBody::kFloatingText);
        receipt->collision_cylinder = PlayerBody::at(actor, PlayerBody::kCollisionCylinder);
    }
    spdlog::info("[Bots] {} ({}) opened as a player: actor={:#x} ch={} pos=({:.0f},{:.0f},{:.0f}) {} level {}, "
                 "{} worn, customization {}, {} fragments", placement.player_look->name, placement.id, actor.ObjectId,
                 channel, placement.x_cm, placement.y_cm, placement.z_cm, placement.player_look->class_name,
                 placement.player_look->level, placement.player_look->appearance.size(),
                 placement.player_look->customization ? "yes" : "no", fragments.size());
    return true;
}

bool NpcEmitter::spawn_class(const sockaddr_in& addr, const std::string& spawn_id, const std::string& class_path,
                             double x_cm, double y_cm, double z_cm, double yaw_deg,
                             uint32_t channel, NpcSpawnReceipt* receipt,
                               const BunchWriter* state, std::vector<ExportEntry> extra_exports) {
    const auto block = host_.allocate_player_block("class:" + spawn_id);
    if (!block.is_valid()) {
        spdlog::error("[NpcEmitter] '{}': NetGUID allocation failed", spawn_id);
        return false;
    }
    const FIntrepidNetworkGUID actor{block.base, kServerId, protocol::randomizer_for(block.base)};
    BunchWriter payload;
    size_t split = 0;
    size_t payload_bits = 0;
    std::vector<BunchWriter> fragments;
    try {
        payload_bits = build_class_payload(class_path, actor, x_cm, y_cm, z_cm, yaw_deg, payload, &split,
            state, nullptr, std::move(extra_exports));
        fragments = open_fragments(payload, split, channel, kFirstChannelSequence);
    } catch (const std::exception& ex) {
        spdlog::error("[NpcEmitter] '{}': {}", spawn_id, ex.what());
        return false;
    }
    for (size_t i = 0; i < fragments.size(); ++i) {
        const auto& bunch = fragments[i];
        if (!host_.send_bunch_packet(client_key_, addr, bunch.data(), bunch.bit_pos())) {
            spdlog::error("[NpcEmitter] '{}': fragment {} send failed", spawn_id, i);
            return false;
        }
    }
    spdlog::debug("[NpcEmitter] {} opened on ch={} NetGUID={} at ({:.0f}, {:.0f}, {:.0f}) cm yaw={:.0f} deg -- {} bits",
                  class_path, channel, actor.ObjectId, x_cm, y_cm, z_cm, yaw_deg, payload_bits);
    if (receipt) {
        receipt->actor_netguid = actor.ObjectId;
        receipt->channel = channel;
        receipt->archetype = class_path;
    }
    return true;
}

size_t NpcEmitter::build_payload(const NpcSpawnTemplate& tpl, const NpcNetGuids& guids,
                                 double x_cm, double y_cm, double z_cm, double yaw_deg,
                                 BunchWriter& out, size_t* exports_end_bit) {
    for (const double axis : {x_cm, y_cm, z_cm})
        if (!std::isfinite(axis) || std::abs(axis) > 10000000.0)
            throw std::invalid_argument("NPC position outside supported world bounds");
    if (!std::isfinite(yaw_deg) || guids.components.size() != tpl.component_count)
        throw std::invalid_argument("invalid NPC heading or component GUID count");
    const size_t start = out.bit_pos();

    // ── Export section ──────────────────────────────────────────────────
    std::vector<ExportEntry> exports;
    {
        ExportEntry cdo = asset_entry(tpl.class_cdo);
        cdo.outer = std::make_unique<ExportEntry>(asset_entry(tpl.class_package));
        exports.push_back(std::move(cdo));

        ExportEntry level = asset_entry(tpl.level);
        auto world = std::make_unique<ExportEntry>(asset_entry(tpl.level_world));
        world->outer = std::make_unique<ExportEntry>(asset_entry(tpl.level_package));
        level.outer = std::move(world);
        exports.push_back(std::move(level));

        for (size_t i = 0; i < tpl.component_count; ++i)
            exports.push_back(ExportEntry::subobject(guids.components[i], guids.actor, tpl.components[i].name,
                                                    tpl.components[i].export_checksum));

        // `ABaseCharacter::FloatingText`, the scene component a damage number
        // is drawn over.  The protocol observations carried no combat, so it never
        // named this one and the reproduction test mints it as zero; live it
        // is exported like any other stably named sub-object, resolved by the
        // client through its name under the actor.
        // The capsule, under the name the engine gives ACharacter's own:
        // a hit confirmation names the primitive that was hit.
        if (guids.collision_cylinder.ObjectId) {
            exports.push_back(ExportEntry::subobject(guids.collision_cylinder, guids.actor, "CollisionCylinder", std::nullopt));
        }

        if (guids.floating_text.ObjectId) {
            // No checksum: we have none for it to match.
            exports.push_back(ExportEntry::subobject(guids.floating_text, guids.actor, "FloatingText", std::nullopt));
        }

        if (tpl.has_appearance) {
            ExportEntry cls = asset_entry(tpl.appearance_class);
            cls.outer = std::make_unique<ExportEntry>(asset_entry(tpl.appearance_package));
            exports.push_back(std::move(cls));
        }
    }
    PackageMapExporter::write_export_section(out, exports);
    if (exports_end_bit) *exports_end_bit = out.bit_pos() - start;

    // ── SerializeNewActor ───────────────────────────────────────────────
    write_intrepid_guid(out, guids.actor);
    write_intrepid_guid(out, {tpl.class_cdo.object_id, 0, 0});   // archetype = class default
    write_intrepid_guid(out, {tpl.level.object_id, 0, 0});
    out.write_bit(1);                       // bSerializeLocation
    out.write_bit(1);                       // quantized
    write_quantized_vector(out, x_cm, y_cm, z_cm);
    out.write_bit(1);                       // bSerializeRotation
    write_compressed_rotation(out, 0.0, yaw_deg, 0.0);
    if (tpl.scale != 1.0) {
        out.write_bit(1);                   // bSerializeScale
        out.write_bit(0);                   // not quantized: three doubles
        for (int i = 0; i < 3; ++i) out.write_double(tpl.scale);
    } else {
        out.write_bit(0);
    }
    out.write_bit(0);                       // bSerializeVelocity

    // ── Content blocks ──────────────────────────────────────────────────
    // Actor: [bHasRepLayout][bIsActor=1][SIP bits][payload with self-ref].
    out.write_bit(tpl.actor.has_rep_layout ? 1 : 0);
    out.write_bit(1);
    BunchWriter actor_payload;
    write_actor_payload(actor_payload, tpl, guids.actor, x_cm, y_cm, z_cm);
    out.write_sip(static_cast<uint32_t>(actor_payload.bit_pos()));
    out.write_bit_range(actor_payload.data(), 0, actor_payload.bit_pos());

    // Components: [bHasRepLayout][0][guid][bStablyNamed=1][SIP bits][payload].
    for (size_t i = 0; i < tpl.component_count; ++i) {
        const NpcTemplateBlock& c = tpl.components[i];
        out.write_bit(c.has_rep_layout ? 1 : 0);
        out.write_bit(0);
        write_intrepid_guid(out, guids.components[i]);
        out.write_bit(1);
        out.write_sip(c.payload_bits);
        const bool holds_appearance_ref = tpl.has_appearance && i == tpl.appearance_ref_component;
        write_patched_payload(out, c, holds_appearance_ref ? tpl.appearance_ref_bit : kNoRef,
                              guids.appearance);
    }

    // Appearance: dynamically created sub-object --
    // [bHasRepLayout][0][guid][bStablyNamed=0][bIsDestroy=0][class guid][bActorIsOuter=1][SIP bits][payload].
    if (tpl.has_appearance) {
        out.write_bit(tpl.appearance.has_rep_layout ? 1 : 0);
        out.write_bit(0);
        write_intrepid_guid(out, guids.appearance);
        out.write_bit(0);
        out.write_bit(0);
        write_intrepid_guid(out, {tpl.appearance_class.object_id, 0, 0});
        out.write_bit(1);
        out.write_sip(tpl.appearance.payload_bits);
        write_patched_payload(out, tpl.appearance, kNoRef, guids.appearance);
    }

    // FloatingText and CollisionCylinder, which the capture never carried
    // because it had no combat in it.
    //
    // The export section does not bind a GUID to anything. Every captured
    // component appears twice -- once as an export entry and once as a
    // content block -- and the block is the half that binds: the client reads
    // [guid][bStablyNamed=1], finds the component by name under the actor it
    // has just spawned, and records the pair. The export section is read
    // before SerializeNewActor, when that actor does not exist yet, so a path
    // in it resolves to nothing on its own.
    //
    // Neither component replicates anything, so each block is a header and a
    // zero length: enough to name the object, nothing to apply to it.
    for (const auto& guid : {guids.floating_text, guids.collision_cylinder}) {
        if (!guid.ObjectId) continue;
        out.write_bit(0);                 // no rep layout stream
        out.write_bit(0);                 // addressed to a sub-object
        write_intrepid_guid(out, guid);
        out.write_bit(1);                 // stably named: resolve by name under the actor
        out.write_sip(0);                 // no properties follow
    }
    return out.bit_pos() - start;
}

size_t NpcEmitter::build_mount_payload(const std::string& class_path, const FIntrepidNetworkGUID& actor,
                                       double x_cm, double y_cm, double z_cm, double yaw_deg,
                                       const MountOpen& mount, BunchWriter& out, size_t* exports_end_bit) {
    namespace emit = protocol::emit;
    const auto at = [&](uint64_t offset) { return MountLayout::at(actor, offset); };
    // The components retail's mount opens export, in their order
    // (pcaps/captures.zip, captures/movement_mounts: all six opens). Retail
    // also exports the rider's animation class between the last two -- this
    // one does too now, when the catalog names one (below).
    ClassSpawnOptions options;
    options.components = {{"AlignmentComponent", at(MountLayout::kAlignment)},
                          {"InteractInfo", at(MountLayout::kInteractInfo)},
                          {"BaseCharacterInfo", at(MountLayout::kCharacterInfo)},
                          {"CombatInfo", at(MountLayout::kCombatInfo)},
                          {"AbilityComponent", at(MountLayout::kAbility)},
                          {"StatsComponent", at(MountLayout::kStats)}};
    if (!mount.mount_component.empty())
        options.components.push_back({mount.mount_component, at(MountLayout::kMountComponent)});
    // The rider's own animation class: split from the catalog's "<package>.
    // <class>" once, so the export below and the 128-bit reference the
    // component's own block carries (MountLinkCodec::rider_interaction)
    // agree on the same id -- "<class>@<package>" for the object, the bare
    // package for its outer, the same formula build_class_payload uses for
    // the class default above.
    std::string animation_class, animation_package;
    uint64_t animation_class_object_id = 0;
    if (mount.rider_interaction) {
        const auto& path = mount.rider_interaction->animation_class;
        const auto dot = path.rfind('.');
        if (dot != std::string::npos) {
            animation_package = path.substr(0, dot);
            animation_class = path.substr(dot + 1);
            animation_class_object_id = asset_object_id(animation_class + "@" + animation_package);
        }
    }
    if (!mount.interactable_component.empty()) {
        ClassSpawnOptions::Component interactable{mount.interactable_component, at(MountLayout::kInteractable)};
        if (animation_class_object_id) {
            // Exported by itself right before this component, as retail's
            // is (pcaps/captures.zip movement_mounts pkts 1724 and 2986).
            interactable.asset_before_object_id = animation_class_object_id;
            interactable.asset_before_class = animation_class;
            interactable.asset_before_package = animation_package;
        }
        options.components.push_back(std::move(interactable));
    }
    // And one block each, in the same order. The export section only names
    // a component; the block is what binds its GUID to the object the client
    // finds by that name under the actor (build_payload), so every exported
    // component gets one, with nothing in it where retail's holds something
    // this server cannot reproduce.
    const auto bind = [&](const FIntrepidNetworkGUID& guid, const BunchWriter& properties) {
        options.blocks.write_bit(properties.bit_pos() != 0);
        options.blocks.write_bit(0);
        write_intrepid_guid(options.blocks, guid);
        options.blocks.write_bit(1);
        options.blocks.write_sip(properties.bit_pos());
        options.blocks.write_bit_range(properties.data(), 0, properties.bit_pos());
    };
    const auto append = [&](const BunchWriter& block) {
        options.blocks.write_bit_range(block.data(), 0, block.bit_pos());
    };
    // AlignmentComponent: the owner's alignments, inherited, and its own
    // `Instigator` naming the mount and then its owner -- retail's shape to
    // the bit. What the mount inherits here is what this server gives the
    // player; retail's owner carried four more, its own Instigator among
    // them, which this server does not give a player.
    {
        std::vector<emit::Alignment> inherited;
        for (const auto record : mount.inherited_alignments) inherited.push_back({record, {}});
        emit::Alignment instigator{world::MonsterDefinition::kInstigatorAlignment, {mount.character_guid}};
        if (mount.owner_guid) instigator.instances.push_back(*mount.owner_guid);
        bind(at(MountLayout::kAlignment), emit::AlignmentCodec::inherited_and_own_properties(inherited, {instigator}));
    }
    // InteractInfo: CreatureOwnerGuid and nothing else, as in every retail
    // open. RiderPtr comes when the rider gets on (rider_block).
    bind(at(MountLayout::kInteractInfo),
         mount.owner_guid ? emit::MountLinkCodec::creature_owner(*mount.owner_guid) : BunchWriter{});
    // BaseCharacterInfo: the mount's own CharacterGuid, its name, its
    // owner's name, the server id. Retail leaves the name out when it is
    // the class's own; here it always goes, which repeats that default at
    // worst (docs/mounts.md).
    bind(at(MountLayout::kCharacterInfo),
         emit::CharacterInfoCodec::identity({mount.character_guid, mount.name, mount.owner_name, mount.server_id}));
    // CombatInfo: bIsDead false, as retail writes it. Retail's has one
    // more field, a 64-bit record id at a handle its build numbers 19 and
    // this client does not (docs/mounts.md); it is left out.
    {
        const auto combat = at(MountLayout::kCombatInfo);
        append(emit::NpcCombatCodec::is_dead(combat.ObjectId, combat.ServerId, combat.Randomizer, false));
    }
    // AbilityComponent: bound, empty. Retail's 202 bits hold a
    // session-bound value in a field not decoded yet, the same shape a
    // captured goblin's carries (docs/mounts.md).
    bind(at(MountLayout::kAbility), BunchWriter{});
    // StatsComponent: what the movement code scales speed by. Without it
    // `AoCCharacterMovement::GetMaxSpeed` computes zero and the mount takes
    // the input without moving (docs/client-restart-live.md,
    // docs/mounts.md). Retail's stat array travels in its open too.
    if (mount.stats.empty()) {
        bind(at(MountLayout::kStats), BunchWriter{});
    } else {
        const auto stats = at(MountLayout::kStats);
        append(emit::CharacterReplicationCodec::stats_component_at(mount.stats, stats.ObjectId, stats.ServerId,
                                                                   stats.Randomizer, 1, -1));
    }
    // The mount component: the item it was summoned from. Retail also sends
    // bIsSummoning and DissolveTimer here and clears bIsSummoning half a
    // second later; with nothing here to clear it, neither is sent.
    if (!mount.mount_component.empty())
        bind(at(MountLayout::kMountComponent),
             mount.item_instance ? emit::MountLinkCodec::summoned_from(*mount.item_instance) : BunchWriter{});
    // InteractableComponent: the rider's own zone, `InteractionInputData`
    // (handle 14) -- PlayerInteractDefinition, the attachment socket and the
    // rider's animation class, exported just above -- and, with an owner,
    // `CurrentInputStates` and the two fast maps keyed by it -- byte for byte
    // what retail's own six mount opens carry (MountLinkCodec::
    // rider_interaction; docs/mounts.md, "Getting on: CurrentInputStates and
    // the F prompt"). A catalog entry with no rider interaction point
    // (world::MountClass::has_rider_interaction) still binds it empty, the
    // shape every mount had while this was unknown (docs/mounts.md, "The
    // riding pose after this").
    if (!mount.interactable_component.empty()) {
        BunchWriter interaction;
        if (mount.rider_interaction && animation_class_object_id) {
            const auto& point = *mount.rider_interaction;
            interaction = emit::MountLinkCodec::rider_interaction(
                {point.guid, point.name, point.socket, animation_class_object_id,
                 point.held_items_hidden, point.realign_camera},
                mount.owner_guid);
        }
        bind(at(MountLayout::kInteractable), interaction);
    }

    // The actor itself: where it stands, as replicated movement (retail's
    // open carries it, and a creature's shows what the spawn header alone
    // leads to), and RemoteRole. The role belongs in the open: the client
    // decides at creation whether an actor is its own to drive, and a
    // RemoteRole that arrives afterwards leaves it a simulated proxy that
    // never moves (docs/mounts.md).
    BunchWriter state;
    state.write_bit(0);
    state.write_sip(kReplicatedMovementHandle);
    const auto movement = rep_movement(x_cm, y_cm, z_cm, yaw_deg);
    state.write_bit_range(movement.data(), 0, movement.bit_pos());
    state.write_sip(kRemoteRoleHandle);
    state.write_bits(mount.autonomous ? 2 : 1, 3);  // AutonomousProxy or SimulatedProxy
    state.write_sip(0);
    return build_class_payload(class_path, actor, x_cm, y_cm, z_cm, yaw_deg, out, exports_end_bit, &state,
                               &options);
}

std::vector<BunchWriter> NpcEmitter::build_mount_open(const std::string& class_path, const FIntrepidNetworkGUID& actor,
                                                      double x_cm, double y_cm, double z_cm, double yaw_deg,
                                                      const MountOpen& mount, uint32_t channel, uint32_t ch_sequence) {
    if (!channel || channel > 32767) throw std::invalid_argument("invalid mount channel");
    BunchWriter payload;
    size_t split = 0;
    build_mount_payload(class_path, actor, x_cm, y_cm, z_cm, yaw_deg, mount, payload, &split);
    return open_fragments(payload, split, channel, ch_sequence);
}

BunchWriter NpcEmitter::rider_block(const FIntrepidNetworkGUID& actor, const FIntrepidNetworkGUID& rider) {
    BunchWriter properties;
    properties.write_bit(0);          // no checksum
    properties.write_sip(7);          // UCharacterSecondaryInfo::RiderPtr
    write_intrepid_guid(properties, rider);
    properties.write_sip(0);          // end of the changed handles
    return write_subobject_rep_layout_block(MountLayout::at(actor, MountLayout::kInteractInfo), properties);
}

BunchWriter NpcEmitter::mount_mesh_export(const FIntrepidNetworkGUID& mesh, const FIntrepidNetworkGUID& actor) {
    // Retail's shape (pkt 1105 ch-9 export section): CharacterMesh0, no-load,
    // outer the mount actor at flags 6 (no path, checksum only). Flags 3
    // here, not retail's 7 + 0xb876932f: this server's other generated
    // component exports carry no checksum either (build_payload's
    // CollisionCylinder, above), and the client only checks one when it is
    // stored non-zero (client_routine.txt:453).
    std::vector<ExportEntry> entries;
    entries.push_back(ExportEntry::subobject(mesh, actor, "CharacterMesh0", std::nullopt));
    BunchWriter out;
    PackageMapExporter::write_export_section(out, entries);
    return out;
}

void NpcEmitter::write_bunch_header(BunchWriter& out, uint32_t channel, uint32_t ch_sequence,
                                    uint32_t bunch_data_bits) {
    out.write_bit(0);                        // bControl
    out.write_bit(0);                        // bIsReplicationPaused
    out.write_bit(1);                        // bReliable
    out.write_sip(channel);
    out.write_bit(0);                        // bHasPackageMapExports
    out.write_bit(0);                        // bHasMustBeMappedGUIDs
    out.write_bit(0);                        // bPartial
    out.write_serialize_int(ch_sequence, 1024);
    out.write_bit(1);                        // ChName.bIsHardcoded
    out.write_sip(kNameActor);
    // BunchDataBits: SerializeInt(bits, MaxPacket*8). The client's MaxPacket
    // is 1028, not 1024 -- read live off the connection object by
    // ReceivedPacket (protocol-ref) right before this field, not a fixed
    // 8192. 1024*8 here (13 bits always) matched the client for every
    // payload evidenced so far (all >= 32 bits, where 8192 and 8224 write
    // the same 13-bit width) but reads one bit short for anything smaller,
    // same bug write_fragment_header had below. docs/bunch-header-data-bits.md;
    // ue5::kBunchDataBitsMax (protocol/wire/ue5_primitives.h), which
    // read_bunch_data_bits and the outgoing scanner already use.
    out.write_serialize_int(bunch_data_bits, ue5::kBunchDataBitsMax);
}

void NpcEmitter::write_close_header(BunchWriter& out, uint32_t channel,
                                    uint32_t ch_sequence, uint32_t reason, bool paused) {
    // Read off close bunches this exact client sends us, not reconstructed.
    // UChannel::Close writes them on disconnect; game_server.h logs their raw
    // bits under [C2S-CLOSE] and two decoded cleanly -- one unreliable on
    // channel 0, one reliable on channel 76 -- agreeing on every field below.
    //
    // Three of those fields are nothing an open bunch would have suggested,
    // and each was wrong in an earlier attempt here:
    //
    //   bOpen is set on the client's own closes and has to be clear on ours,
    //     because the bit says who opened the channel, not what is happening
    //     to it.
    //   The reason and the name are both adaptive and the client reads either
    //     form -- SerializeInt(max 15) stops after three bits at 7 and takes
    //     four at a smaller value, and the name has an FString branch (a zero
    //     bit, a zero length and FOUR MORE BYTES for the name's number;
    //     leaving that last field out is what logged "Channel name
    //     serialization failed" 114 times in one session).
    //
    // But those two were read off the *client's* closes, and neither is what
    // a server sends. Retail never writes reason 7 and always writes the
    // hardcoded EName, which is the same pair of lines the open path already
    // uses; and it leaves bIsReplicationPaused clear, where the client sets
    // it (2026-09-23 structure audit). So the defaults (npc_emitter.h) are
    // Destroyed and not paused, retail's corpse close bit for bit
    // (test_mob_loot_codec, pkt2192).
    //
    // EChannelCloseReason: 0 Destroyed, 1 Dormancy, 2 LevelUnloaded,
    // 3 Relevancy, 4 TearOff. An actor put away is destroyed; a channel let
    // go because its actor is no longer near enough is relevancy; a foliage
    // cell's post-harvest reopen goes dormant.
    out.write_bit(1);                            // bControl
    // Clear, though the client's own closes set it. It sets bOpen because it
    // opened those channels; these were opened by us, and sending it set made
    // the client read the bunch as an open and log "Received channel open
    // command for channel that was already opened locally" per close. The rest
    // of the header stays exactly as the client writes one -- that part it now
    // parses without complaint.
    out.write_bit(0);                            // bOpen
    out.write_bit(1);                            // bClose
    // close reason, SerializeInt(15): four bits (0 0 0 0) at Destroyed (the
    // default), four (1 0 0 0) at kCloseReasonDormancy -- a foliage cell's
    // post-harvest reopen closes with that value 67-271ms later (pkt 1090
    // header bits "1 0 1 1000 0 1 ...", docs/gathering-wire.md "Depletion on
    // the wire") -- and three at the old kCloseReasonDefault, 7.
    out.write_serialize_int(reason, 15);
    // bIsReplicationPaused: pkt 1090's own next bit is 0, as every retail
    // close's is -- caught live (a paused IFA channel plausibly blocked the
    // client's own "F Interact" prompt, hanging a harvest with no 945 ever
    // sent). Set only for a caller that still asks for the client-derived 1
    // (GameServer::send_channel_close with kCloseReasonDefault).
    out.write_bit(paused ? 1 : 0);
    out.write_bit(1);                            // bReliable
    out.write_sip(channel);                      // ChIndex
    out.write_bit(0);                            // bHasPackageMapExports
    out.write_bit(0);                            // bHasMustBeMappedGUIDs
    out.write_bit(0);                            // bPartial
    out.write_serialize_int(ch_sequence, 1024);  // ChSequence, ten bits
    // ChName: the hardcoded EName branch, Actor -- what retail's own
    // gatherable close carries (reference wire vector,
    // "EName[102]"; test_channel_close pins the whole bunch against it) and
    // what every other bunch this server sends writes. The client can only
    // create a channel from a reliable bunch's name, so a close that outruns
    // its channel's open -- the open's packet lost, the close's delivered --
    // needs a real one. The FString-empty name read as "None", and the
    // client closed the connection with UnknownChannelType right after a
    // 65-packet loss on a teleport (live 2026-09-26, docs/gathering-wire.md
    // "Stage 2: the spawn worker").
    out.write_bit(1);                            // ChName.bIsHardcoded
    out.write_sip(kNameActor);
    out.write_serialize_int(0, 1028 * 8);        // BunchDataBits = 0
}

void NpcEmitter::write_fragment_header(BunchWriter& out, uint32_t channel,
                                       uint32_t ch_sequence, bool initial,
                                       bool has_exports, uint32_t bunch_data_bits, bool final) {
    // A piece of a chain its caller cut itself (open_pieces, which frames
    // the cargo actor and the mount and pet summons): the first, the last,
    // or a middle one between them -- FragmentPart's Initial, Final and
    // Middle below, bit for bit, with the three flags taken as given rather
    // than derived from one another. bHasPackageMapExports was `initial &&
    // has_exports` until an export section could take more than one piece;
    // every caller passed `true` for every piece and relied on that.
    out.write_bit(initial ? 1 : 0);          // bControl
    if (initial) {
        out.write_bit(1);                    // bOpen
        out.write_bit(0);                    // bClose
    }
    out.write_bit(0);                        // bIsReplicationPaused
    out.write_bit(1);                        // bReliable
    out.write_sip(channel);
    out.write_bit(has_exports ? 1 : 0);      // bHasPackageMapExports: an exports-only piece
    out.write_bit(0);                        // bHasMustBeMappedGUIDs
    out.write_bit(1);                        // bPartial
    out.write_serialize_int(ch_sequence, 1024);   // 10-bit ChSequence
    out.write_bit(initial ? 1 : 0);          // bPartialInitial
    out.write_bit(0);                        // bPartialCustomExportsFinal
    out.write_bit(final ? 1 : 0);            // bPartialFinal
    out.write_bit(1);                        // ChName.bIsHardcoded
    out.write_sip(kNameActor);
    out.write_serialize_int(bunch_data_bits, ue5::kBunchDataBitsMax);
}

void NpcEmitter::write_fragment_header(BunchWriter& out, uint32_t channel,
                                       uint32_t ch_sequence, FragmentPart part,
                                       bool has_exports, uint32_t bunch_data_bits) {
    // Mirrors GameServer::send_partial_open_chain and the captured ch=40
    // fragments (pkt#153 / pkt#154) for the two-fragment case; a middle
    // fragment (p000, bControl 0 like the final one, neither Initial nor
    // Final set) is the replay's own shape for a large open
    // (protocol notes, docs/gathering-wire.md
    // "N-fragment opens"). `Whole` (bControl+bOpen, bPartial=0, no partial
    // flags at all) is a non-partial open bunch -- the coconut reopen's own
    // shape (`captured_ifa_coconut_pkt1082.meta.txt:8-9`), for content that
    // needs no fragmenting and carries no exports.
    //
    // A Middle fragment with `has_exports` carries one further part of an
    // export section cut at its entries (open_fragments), and nothing else:
    // retail's ch 33 S>C 9015, header bits
    // `0 0 1 [SIP 33] 1 0 1 [chSeq 1006] 0 0 0 1 [SIP 102] [1809]`
    // (aoc_rogue_getting_kill_while_c_20260204_083413.pcap), pinned by
    // test_npc_emitter.
    const bool initial = part == FragmentPart::Initial;
    const bool middle = part == FragmentPart::Middle;
    const bool final_ = part == FragmentPart::Final;
    const bool whole = part == FragmentPart::Whole;
    out.write_bit(initial || whole ? 1 : 0); // bControl
    if (initial || whole) {
        out.write_bit(1);                    // bOpen
        out.write_bit(0);                    // bClose
    }
    out.write_bit(0);                        // bIsReplicationPaused
    out.write_bit(1);                        // bReliable
    out.write_sip(channel);
    out.write_bit((initial || middle) && has_exports ? 1 : 0); // bHasPackageMapExports
    out.write_bit(0);                        // bHasMustBeMappedGUIDs
    out.write_bit(whole ? 0 : 1);            // bPartial
    out.write_serialize_int(ch_sequence, 1024);   // 10-bit ChSequence
    if (!whole) {
        out.write_bit(initial ? 1 : 0);      // bPartialInitial
        out.write_bit(0);                    // bPartialCustomExportsFinal
        out.write_bit(final_ ? 1 : 0);       // bPartialFinal
    }
    out.write_bit(1);                        // ChName.bIsHardcoded
    out.write_sip(kNameActor);
    // BunchDataBits: see write_bunch_header's comment above -- the client's
    // true max is 1028*8 (ue5::kBunchDataBitsMax), not 1024*8. A fragment
    // under 32 content bits needs the 14th bit this used to drop.
    out.write_serialize_int(bunch_data_bits, ue5::kBunchDataBitsMax);
}

std::vector<BunchWriter> NpcEmitter::open_pieces(const BunchWriter& payload, size_t split, uint32_t channel,
                                                 uint32_t ch_sequence, size_t piece_bits, size_t whole_bits) {
    if (!piece_bits || piece_bits % 8 || piece_bits > whole_bits || whole_bits > kMaxLoneFragmentBits)
        throw std::invalid_argument("actor open's piece sizes do not fit a packet or are not whole bytes");
    if (!split || split >= payload.bit_pos())
        throw std::invalid_argument("actor open has no export section inside its payload");
    const size_t content = payload.bit_pos() - split;
    if (content > kMaxOpenContentBits) throw std::invalid_argument("actor open exceeds its piece budget");
    // The exports first, cut at their entries when they do not fit a piece
    // (open_fragments' own rule, retail's shape): each part alone in a piece
    // with bHasPackageMapExports. Exports that fit go whole, as before.
    std::vector<BunchWriter> sections;
    if (split > kMaxLoneFragmentBits) {
        sections = PackageMapExporter::split_export_section(payload.data(), 0, split, kMaxLoneFragmentBits);
    } else {
        BunchWriter whole;
        whole.write_bit_range(payload.data(), 0, split);
        sections.push_back(std::move(whole));
    }
    // Content of `whole_bits` or fewer is one piece: with the exports, the
    // two pieces every open had before N-fragment opens. It was "under 8192
    // bits", and a piece that long does not fit a packet with its header
    // (open_pieces' own comment in npc_emitter.h).
    std::vector<size_t> lengths;
    for (size_t left = content; left;) {
        const size_t take = left <= whole_bits ? left : piece_bits;
        lengths.push_back(take);
        left -= take;
    }
    std::vector<BunchWriter> pieces;
    const size_t count = sections.size() + lengths.size();
    for (size_t i = 0; i < sections.size(); ++i) {
        BunchWriter bunch;
        write_fragment_header(bunch, channel, static_cast<uint32_t>((ch_sequence + i) & 1023), i == 0,
                              /*has_exports=*/true, static_cast<uint32_t>(sections[i].bit_pos()), false);
        bunch.write_bit_range(sections[i].data(), 0, sections[i].bit_pos());
        pieces.push_back(std::move(bunch));
    }
    size_t offset = split;
    for (size_t j = 0; j < lengths.size(); ++j) {
        const size_t i = sections.size() + j;
        BunchWriter bunch;
        write_fragment_header(bunch, channel, static_cast<uint32_t>((ch_sequence + i) & 1023), false,
                              /*has_exports=*/false, static_cast<uint32_t>(lengths[j]), i + 1 == count);
        bunch.write_bit_range(payload.data(), offset, lengths[j]);
        offset += lengths[j];
        pieces.push_back(std::move(bunch));
    }
    return pieces;
}

bool NpcEmitter::spawn(const sockaddr_in& addr, const world::NpcPlacement& placement,
                       uint32_t channel, NpcSpawnReceipt* receipt, uint32_t ch_sequence) {
    const NpcSpawnTemplate* tpl = protocol::actors::find_npc_template(placement.archetype);
    if (!tpl) {
        spdlog::error("[NpcEmitter] '{}': no template for archetype '{}'",
                      placement.id, placement.archetype);
        return false;
    }
    // A player block is 256 GUIDs; an NPC uses 11 of them.  Keyed by the
    // roster id so a respawn of the same NPC reuses its GUIDs.
    const auto block = host_.allocate_player_block("npc:" + placement.id);
    if (!block.is_valid()) {
        spdlog::error("[NpcEmitter] '{}': NetGUID allocation failed", placement.id);
        return false;
    }
    const NpcNetGuids guids = mint(block, tpl->component_count, tpl->has_appearance);

    BunchWriter payload;
    size_t split = 0;
    const size_t payload_bits = build_payload(*tpl, guids, placement.x_cm, placement.y_cm,
                                              placement.z_cm, placement.yaw_deg, payload, &split);

    // Two fragments, two packets: exports in the first, everything else in the
    // second -- the captured server's split for every NPC open.
    const auto fragments = open_fragments(payload, split, channel, ch_sequence);
    for (size_t i = 0; i < fragments.size(); ++i) {
        const auto& bunch = fragments[i];
        if (!host_.send_bunch_packet(client_key_, addr, bunch.data(), bunch.bit_pos())) {
            spdlog::error("[NpcEmitter] '{}': fragment {} send failed", placement.id, i);
            return false;
        }
    }
    spdlog::warn("[NpcEmitter] ★ NPC '{}' ({}) opened on ch={} NetGUID={} at ({:.0f}, {:.0f}, {:.0f}) cm yaw={:.0f}° "
                 "-- {} payload bits in fragments {}+{}",
                 placement.id, tpl->name, channel, guids.actor.ObjectId,
                 placement.x_cm, placement.y_cm, placement.z_cm, placement.yaw_deg,
                 payload_bits, split, payload_bits - split);
    if (receipt) {
        receipt->actor_netguid = guids.actor.ObjectId;
        receipt->channel = channel;
        receipt->archetype = tpl->name;
        for (size_t i = 0; i < tpl->component_count && i < guids.components.size(); ++i)
            if (std::string_view(tpl->components[i].name) == "StatsComponent")
                receipt->stats = guids.components[i];
            else if (std::string_view(tpl->components[i].name) == "CombatInfo")
                receipt->combat = guids.components[i];
            else if (std::string_view(tpl->components[i].name) == "AbilityComponent")
                receipt->ability = guids.components[i];
        receipt->floating_text = guids.floating_text;   // after the loop: every NPC has one
        receipt->collision_cylinder = guids.collision_cylinder;
    }
    return true;
}

}} // namespace aoc::net
