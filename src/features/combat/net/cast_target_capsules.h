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
    // The possessed pawn's `FloatingText` (ABaseCharacter::FloatingText), the
    // component `ClientDisplayFloatingTextWidget` names. The pawn's open
    // carries none (PlayerNetGuidBlock is held to the captured bytes), so it
    // is exported here the way the capsule is: once per viewer and pawn, the
    // next even ObjectId of the capsule's block, the pawn's owner salt.
    std::optional<protocol::emit::ObjectReference> own_floating_text(
        const std::string& viewer, const protocol::emit::ObjectReference& pawn);
    // Real connection retirement releases its allocator mapping. A pawn
    // change also retires the old mapping before it reserves another one.
    void forget(const std::string& viewer);
    void clear();

private:
    struct LocalCapsule {
        protocol::emit::ObjectReference pawn;
        protocol::emit::ObjectReference capsule;
        protocol::emit::ObjectReference floating_text;
        std::string allocation_key;
        bool exported = false;
        bool floating_text_exported = false;
    };

    // The viewer's entry for this pawn, reserving its block on first use; a
    // different pawn retires the old entry first. Null when nothing could be
    // reserved.
    LocalCapsule* local_for(const std::string& viewer, const protocol::emit::ObjectReference& pawn);

    ICastTargetCapsuleSink& sink_;
    std::map<std::string, LocalCapsule> locals_;
};

}  // namespace aoc::net
