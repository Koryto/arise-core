// Holds the bodies moved out of mount_interaction.h.
// The header's own file comment explains the thing.
#include "net/character/mount_interaction.h"

namespace aoc::net {

bool names_mount_interactable(const std::optional<MountRiderQuery>& mount,
                                     const protocol::emit::FIntrepidNetworkGUID& component) {
    if (!mount) return false;
    const protocol::emit::FIntrepidNetworkGUID actor{mount->object_id, mount->server_id, mount->randomizer};
    const auto expected = MountLayout::at(actor, MountLayout::kInteractable);
    return expected.ObjectId == component.ObjectId && expected.ServerId == component.ServerId &&
           expected.Randomizer == component.Randomizer;
}

bool mount_interact_requests_mounting(const std::optional<MountRiderQuery>& mount,
                                             const protocol::emit::FIntrepidNetworkGUID& component,
                                             std::optional<uint16_t> zone_id) {
    if (!mount || mount->seated) return false;
    if (zone_id != protocol::emit::MountLinkCodec::kRiderZone) return false;
    return names_mount_interactable(mount, component);
}

}  // namespace aoc::net
