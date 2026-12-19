// The bodies of caravan_deploy_codec.h; the header's own comment says what the flow is and which parts are another lane's.
#include "features/caravans/wire/caravan_deploy_codec.h"

#include "features/caravans/wire/caravan_conversion_codec.h"
#include "features/caravans/wire/caravan_open_codec.h"
#include "protocol/emit/boats/deployable_codec.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/rpc_parameters.h"

#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>

namespace aoc::protocol::emit {

namespace {

void check_text(const std::string& text, const char* what) {
    for (const unsigned char c : text)
        if (c >= 0x80) throw std::invalid_argument(std::string(what) + " must be ASCII");
}

void check_place(double value, const char* what) {
    if (!std::isfinite(value) || std::abs(value) > CaravanOpenCodec::kWorldBoundCm) throw std::invalid_argument(std::string(what) + " is outside the world");
}

void validate(const CaravanPile& pile) {
    if (!pile.actor.ObjectId) throw std::invalid_argument("a deployable needs its actor's NetGUID");
    check_place(pile.x_cm, "a deployable's position");
    check_place(pile.y_cm, "a deployable's position");
    check_place(pile.z_cm, "a deployable's position");
    if (!std::isfinite(pile.yaw_deg)) throw std::invalid_argument("a deployable's yaw must be finite");
    if (!std::isfinite(pile.activation_time) || !std::isfinite(pile.lifetime)) throw std::invalid_argument("a deployable's timer must be finite");
    check_text(pile.owner_name, "the owner's name");
    // A zero guid names nobody: the nameplate would read it as an owner that is not there.
    if (pile.owner_guid == std::array<uint32_t, 4>{}) throw std::invalid_argument("a deployable needs its owner's CharacterGuid");
}

}  // namespace

// ---- the 286 and the Caravan Request Beacon RPCs -------------------------------------------------------------------------------

BunchWriter CaravanDeployCodec::preview(const std::array<double, 3>& at, double yaw_deg, const CaravanGuid& item) {
    return preview(kDeployable, at, yaw_deg, item);
}

BunchWriter CaravanDeployCodec::preview(uint64_t deployable_record, const std::array<double, 3>& at, double yaw_deg, const CaravanGuid& item) {
    return DeployableCodec::spawn_deployable(deployable_record, CaravanConversionCodec::rotation_of_yaw(yaw_deg), at, {1.0, 1.0, 1.0}, item, kItemQuantity,
                                             DeployableCodec::kBackpack);
}

BunchWriter CaravanDeployCodec::open_summon_panel(uint8_t type) {
    if (type > StabledVehicleWindowCodec::kBoat) throw std::invalid_argument("EAoCStabledVehicleType is 0..2");
    BunchWriter out;
    if (type == StabledVehicleWindowCodec::kUnknown) {
        out.write_bit(0);
    } else {
        out.write_bit(1);
        out.write_bits(type, StabledVehicleWindowCodec::kTypeBits);
    }
    return out;
}

std::optional<CaravanDeployCodec::FetchByTypeWithRange> CaravanDeployCodec::read_fetch_by_type_with_range(const uint8_t* data, size_t end, size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        FetchByTypeWithRange out;
        if (in.present()) {
            out.type = static_cast<uint8_t>(in.leaf(StabledVehicleWindowCodec::kTypeBits));
            if (out.type > StabledVehicleWindowCodec::kBoat) return std::nullopt;
        }
        out.only_empty = in.boolean();
        out.fetch_range = in.int32().value_or(0);
        if (in.position() != end) return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::optional<CaravanGuid> CaravanDeployCodec::read_summon_empty(const uint8_t* data, size_t end, size_t pos) {
    try {
        RpcParameterReader in(data, end, pos);
        if (!in.present()) return std::nullopt;
        CaravanGuid guid{};
        for (auto& word : guid) word = static_cast<uint32_t>(in.leaf(32));
        if (in.position() != end || guid == CaravanGuid{}) return std::nullopt;
        return guid;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// ---- the pawn's InteractInfo ---------------------------------------------------------------------------------------------------

namespace {

// SpawnedVehicle's block: the property naming `wagon` -- the NetGUID of nothing clears it.
BunchWriter spawned_vehicle_block(const FIntrepidNetworkGUID& interact_info, const FIntrepidNetworkGUID& wagon) {
    BunchWriter properties;
    properties.write_bit(0);   // no checksum, the property stream's first bit
    properties.write_sip(CaravanDeployCodec::kSpawnedVehicle);
    write_intrepid_guid(properties, wagon);
    properties.write_sip(0);   // end of the changed handles
    return write_subobject_rep_layout_block(interact_info, properties);
}

}  // namespace

BunchWriter CaravanDeployCodec::spawned_vehicle(const FIntrepidNetworkGUID& interact_info, const FIntrepidNetworkGUID& wagon) {
    if (!interact_info.ObjectId) throw std::invalid_argument("InteractInfo's NetGUID must be set");
    if (!wagon.ObjectId) throw std::invalid_argument("the wagon the deployable became needs its NetGUID");
    return spawned_vehicle_block(interact_info, wagon);
}

BunchWriter CaravanDeployCodec::spawned_vehicle_cleared(const FIntrepidNetworkGUID& interact_info) {
    if (!interact_info.ObjectId) throw std::invalid_argument("InteractInfo's NetGUID must be set");
    return spawned_vehicle_block(interact_info, FIntrepidNetworkGUID{});
}

BunchWriter CaravanDeployCodec::deployable_fx(const FIntrepidNetworkGUID& interact_info, const CaravanDeployableFx& fx) {
    if (!interact_info.ObjectId) throw std::invalid_argument("InteractInfo's NetGUID must be set");
    for (const double axis : fx.location)
        if (!std::isfinite(axis)) throw std::invalid_argument("DeployableFX's location must be finite");
    BunchWriter properties;
    properties.write_bit(0);   // no checksum
    properties.write_sip(kFxDeployableGuid);
    properties.write_uint64(fx.deployable);
    for (uint64_t word = 0; word < 4; ++word) {
        properties.write_sip(kFxEffectInstGuid + word);
        properties.write_uint32(fx.effect[word]);
    }
    properties.write_sip(kFxDeployedLocation);
    for (const double axis : fx.location) properties.write_double(axis);
    properties.write_sip(kFxDeployableOwner);
    write_intrepid_guid(properties, fx.owner);
    properties.write_sip(0);   // end of the changed handles
    return write_subobject_rep_layout_block(interact_info, properties);
}

// ---- the deployable's open -----------------------------------------------------------------------------------------------------

std::vector<ExportEntry> CaravanDeployCodec::exports(bool class_known, bool checksum) {
    std::vector<ExportEntry> out;
    if (class_known) return out;
    out.push_back(CaravanOpenCodec::blueprint_class(kClassDefault, kClassName, kClassChecksum,
                                                    CaravanOpenCodec::blueprint_package(kClassPackage, kClassPackagePath, checksum), checksum));
    return out;
}

BunchWriter CaravanDeployCodec::serialize_new_actor(const CaravanPile& pile) {
    BunchWriter out;
    new_actor(out, pile.actor, kClassDefault, pile.x_cm, pile.y_cm, pile.z_cm, std::array<double, 3>{0.0, pile.yaw_deg, 0.0});
    return out;
}

BunchWriter CaravanDeployCodec::actor_block(const CaravanPile& pile) {
    DeployableCodec::ActorState state;
    state.owner_name = pile.owner_name;
    state.owner = pile.owner_guid;
    state.activation_time = pile.activation_time;
    state.lifetime = pile.lifetime;
    return CaravanOpenCodec::actor_state(DeployableCodec::actor_state(state));
}

size_t CaravanDeployCodec::build_payload(const CaravanPile& pile, bool class_known, bool checksum, BunchWriter& out, size_t* exports_end_bit) {
    validate(pile);
    const size_t start = out.bit_pos();
    // No export section at all when the connection holds the class: Lance's open is one non-partial bunch with no PackageMapExports. (An empty section would be 33 bits of
    // nothing: [0][u32 0].)
    if (!class_known) PackageMapExporter::write_export_section(out, exports(class_known, checksum));
    if (exports_end_bit) *exports_end_bit = out.bit_pos() - start;
    const auto append = [&out](const BunchWriter& block) { out.write_bit_range(block.data(), 0, block.bit_pos()); };
    append(serialize_new_actor(pile));
    append(actor_block(pile));
    return out.bit_pos() - start;
}

}  // namespace aoc::protocol::emit
