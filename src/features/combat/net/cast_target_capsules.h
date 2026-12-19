#pragma once

#include "protocol/emit/active_ability_codec.h"
#include "protocol/emit/bunch_writer.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>

namespace aoc::net {

class ICastTargetCapsuleSink {
public:
    virtual ~ICastTargetCapsuleSink() = default;
    // A dedicated block from the server's existing allocator. Its base is
    // separate from the pawn's bag and warehouse component ranges.
    virtual uint64_t allocate_capsule_block(const std::string& key) = 0;
    virtual void release_capsule_block(const std::string& key) = 0;
    virtual bool send_capsule_export(const std::string& viewer,
                                    const protocol::emit::BunchWriter& exports) = 0;
};

// The owning player's capsule is not part of RemotePlayers' body. A cast
// aimed at that player must name the existing component under the possessed
// pawn before putting it in ActiveAbility::targets.
// Called under the connection lock, like the casts using the returned ref.
class CastTargetCapsules {
public:
    explicit CastTargetCapsules(ICastTargetCapsuleSink& sink);

    std::optional<protocol::emit::ObjectReference> own_capsule(
        const std::string& viewer, const protocol::emit::ObjectReference& pawn);
    // Read-only lookup of a viewer's already-exported capsule without allocating or sending exports.
    std::optional<protocol::emit::ObjectReference> find_own_capsule(const std::string& viewer) const;
    // Real connection retirement releases its allocator mapping. A pawn
    // change also retires the old mapping before it reserves another one.
    void forget(const std::string& viewer);
    void clear();

private:
    struct LocalCapsule {
        protocol::emit::ObjectReference pawn;
        protocol::emit::ObjectReference capsule;
        std::string allocation_key;
        bool exported = false;
    };

    ICastTargetCapsuleSink& sink_;
    std::map<std::string, LocalCapsule> locals_;
};

}  // namespace aoc::net
