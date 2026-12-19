// ============================================================================
//  features/freeholds/net/freehold_planting.cpp -- see freehold_planting.h and docs/freeholds.md ("Planting").
// ============================================================================
#include "features/freeholds/net/freehold_planting.h"
#include "features/caravans/wire/caravan_conversion_codec.h"
#include "items/item_definition_catalog.h"
#include "net/character/character_position.h"
#include "net/gathering/gatherable_actors.h"
#include "protocol/emit/boats/deployable_codec.h"
#include "protocol/emit/character_guid_codec.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <utility>

namespace aoc::freeholds {

// The state a plant is chopped at is the node component's own constant: one number with two homes, and a drift between them would swap a plant at the wrong stage.
static_assert(FreeholdPlanting::kAdultState == aoc::net::GatherableActors::kAdultFoliageState,
              "the state the plant is swapped at is the state GatherableActors lets it be chopped at");

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::CaravanConversionCodec;
using aoc::protocol::emit::CharacterGuidCodec;
using aoc::protocol::emit::DeployableCodec;
using aoc::protocol::emit::DeployStateChange;

namespace {

constexpr double kInfinity = std::numeric_limits<double>::infinity();

}  // namespace

// ---- what a refusal says ---------------------------------------------------------------------------------------------------------------------

uint8_t FreeholdPlanting::status_of(PlantRefusal why) {
    switch (why) {
        case PlantRefusal::None: return DeployableCodec::kSuccess;
        case PlantRefusal::NoEstate: return kNotInFreeholdEstateBounds;
        case PlantRefusal::SeveralEstates: return DeployableCodec::kFailedToDeploy;
        case PlantRefusal::NotOwner: return kNotFreeholdEstateOwner;
        // The client shows its own text for the status (HandleDeployableErrorCallout protocol notes): 3 is a caravan's "Too far from the
        // deploy zone", 16 "A deployable is already placed here", so the cylinder says 15 ("outside of the radius"), the house and the well 18 ("not enough room"), and only a plant too close 16.
        case PlantRefusal::OutsideCylinderRadius:
        case PlantRefusal::OutsideCylinderHeight: return DeployableCodec::kNotInBoundRadius;
        case PlantRefusal::OnHouse:
        case PlantRefusal::OnWell: return kBlockedByNoOverlapBound;
        case PlantRefusal::TooClose: return kBlockedByFootprint;
        case PlantRefusal::EstateFull: return kAtFreeholdPlaceableLimit;
    }
    return DeployableCodec::kFailedToDeploy;
}

std::string FreeholdPlanting::text_of(PlantRefusal why) {
    switch (why) {
        case PlantRefusal::None: return std::string();
        case PlantRefusal::NoEstate: return "You can only plant inside your own freehold.";
        case PlantRefusal::SeveralEstates: return "This spot lies in more than one freehold: plant somewhere else.";
        case PlantRefusal::NotOwner: return "You can only plant in a freehold you own.";
        case PlantRefusal::OutsideCylinderRadius:
        case PlantRefusal::OutsideCylinderHeight: return "That spot is too far from you.";
        case PlantRefusal::OnHouse: return "You cannot plant in or on a house.";
        case PlantRefusal::OnWell: return "You cannot plant on the well.";
        case PlantRefusal::EstateFull: return fmt::format("Your freehold already holds {} plants, as many as it can.", FreeholdPlantRules::kMaxPlants);
        case PlantRefusal::TooClose: return "Another plant stands too close.";
    }
    return std::string();
}

void FreeholdPlanting::answer(const std::string& client_key, const std::string& who, uint8_t status) {
    if (!sink_.controller_rpc(client_key, DeployableCodec::kClientCleanUpClientDeployPreview, DeployableCodec::cleanup_preview(status)))
        spdlog::warn("[Planting] The preview's clean-up (136, status {}) could not be sent to {}", static_cast<int>(status), who);
}

void FreeholdPlanting::decline(const std::string& client_key, const std::string& who, const std::string& why, const std::string& text) {
    spdlog::info("[Planting] {}'s Rooting Ball is not used: {}", who, why);
    if (!sink_.callout(client_key, text)) spdlog::warn("[Planting] The callout \"{}\" could not be sent to {}", text, who);
}

void FreeholdPlanting::refuse(const std::string& client_key, const std::string& who, uint8_t status, const std::string& why, const std::string& text) {
    spdlog::info("[Planting] {}'s placement of the Rooting Ball is refused: {}; the 136 says {} and the client takes its ghost down", who, why, static_cast<int>(status));
    answer(client_key, who, status);
    if (!sink_.callout(client_key, text)) spdlog::warn("[Planting] The callout \"{}\" could not be sent to {}", text, who);
}

// ---- the use ---------------------------------------------------------------------------------------------------------------------------------

std::optional<uint8_t> FreeholdPlanting::rarity_of(const aoc::items::ItemInstance& used) {
    try {
        const auto& items = sink_.items();
        // The tier of the instance's own quality, else of the definition's default: the same reading the item's tooltip and every harvest's floor take.
        const uint32_t quality = used.creation ? used.creation->quality : items.at(used.variant.item_id).default_quality;
        return items.rarity(used.variant.item_id, quality);
    } catch (const std::exception& error) {
        spdlog::warn("[Planting] The rarity of the item {:#x} cannot be read: {}", used.variant.item_id, error.what());
        return std::nullopt;
    }
}

bool FreeholdPlanting::use(ClientState& cs, const std::string& client_key, const aoc::items::ItemInstance& used) {
    const FreeholdPlantable* kind = sink_.plantables().find_by_rootball(used.variant.item_id);
    if (!kind) return false;
    const auto planter = sink_.planter(client_key);
    if (!planter) {
        spdlog::info("[Planting] {} uses the Rooting Ball {}, and plays no character: nothing happens", client_key, used.id);
        return true;
    }
    const std::string& who = planter->name;
    if (!PlantGrowth::timeline_of(*kind, sink_.gathering())) {
        decline(client_key, who, fmt::format("{} cannot be planted: the gathering records give its growth no timing", kind->name),
                "This Rooting Ball cannot be planted: its growth is not known.");
        return true;
    }
    if (!cs.position_current) {
        decline(client_key, who, "the server does not know where the player stands yet", "The server does not know where you stand yet: move a little and try again.");
        return true;
    }
    const auto rarity = rarity_of(used);
    if (!rarity) {
        decline(client_key, who, fmt::format("the rarity of the item {:#x} cannot be read", used.variant.item_id), "This Rooting Ball cannot be planted: its rarity is not known.");
        return true;
    }
    // A preview still up is a stale one -- the client's 151 may never have come -- and is cleaned up first.
    if (const auto stale = previews_.find(client_key); stale != previews_.end()) {
        spdlog::info("[Planting] {} uses a Rooting Ball while its preview of the deployable {:#x} is up: the stale one is cleaned up (136)", who, stale->second.record);
        answer(client_key, who, DeployableCodec::kSuccess);
        previews_.erase(stale);
    }

    const auto pawn = *cs.position_current;
    const auto item = CharacterGuidCodec::parse(used.id);
    if (!item) {
        spdlog::warn("[Planting] {} uses the Rooting Ball {}, which is no FGuid: nothing is shown", who, used.id);
        return true;
    }
    BunchWriter preview;
    try {
        // Kind 1 is the one the client drew a preview for (docs/freeholds.md:800-804 and :844-849), at the player's own pose, the ball's instance in the FItemInstance.
        // The rotation is the signed half-turn, w never negative: the client rebuilds w as a square root, so a yaw past 180 degrees written with a negative w starts the ghost mirrored.
        // CaravanConversionCodec::rotation_of_yaw folds it (caravan_conversion_codec.cpp:131-139); capture A's 313.26 deg is z -0.39668, w +0.91796 (design generator).
        preview = DeployableCodec::spawn_deployable(kind->preview_record_id, CaravanConversionCodec::rotation_of_yaw(cs.facing_deg), pawn, {1.0, 1.0, 1.0}, *item, 1, DeployableCodec::kBackpack, 1);
    } catch (const std::exception& error) {
        spdlog::warn("[Planting] The placement preview of {} cannot be written: {}", who, error.what());
        return true;
    }
    if (!sink_.controller_rpc(client_key, DeployableCodec::kClientSpawnDeployableActor, preview)) {
        spdlog::warn("[Planting] The placement preview (286) could not be sent to {}", who);
        return true;
    }
    previews_[client_key] = Preview{kind->preview_record_id, kind->record_id, used.id, *rarity};
    const FreeholdPlantable* shown = sink_.plantables().find_by_record(kind->preview_record_id);
    const std::string shown_as = kind->preview_record_id == kind->record_id
                                     ? fmt::format("the deployable {:#x}", kind->preview_record_id)
                                     : fmt::format("the deployable {:#x}, the stand-in for {}", kind->preview_record_id, kind->name);
    spdlog::info("[Planting] {} uses the Rooting Ball {} ({}): rarity {}, the preview (286, kind 1, {}{}, {} bits) stands at the player's own pose ({:.0f}, {:.0f}, {:.0f}) "
                 "facing {:.1f} deg and the client moves it; the 735 will be judged by the freehold rules",
                 who, used.id, kind->name, static_cast<int>(*rarity), shown_as, shown && shown != kind ? fmt::format(" ({})", shown->name) : std::string(), preview.bit_pos(), pawn[0],
                 pawn[1], pawn[2], cs.facing_deg);
    return true;
}

// ---- the placement ---------------------------------------------------------------------------------------------------------------------------

std::vector<PlantStanding> FreeholdPlanting::standing_plants() const {
    std::vector<PlantStanding> standing;
    standing.reserve(plants_.size());
    for (const auto& entry : plants_) {
        PlantStanding other;
        other.estate = entry.second.row.estate;
        other.at = {entry.second.row.x, entry.second.row.y, entry.second.row.z};
        other.kind = entry.second.kind;
        standing.push_back(other);
    }
    return standing;
}

bool FreeholdPlanting::placed(ClientState& cs, const std::string& client_key, const DeployStateChange& placement) {
    const auto found = previews_.find(client_key);
    if (found == previews_.end()) return false;   // not a Rooting Ball's placement this connection asked for
    // "Forget it on refusal" (the user, 2026-10-20): every end below answers one 136, and the client's clean-up of a 136 destroys its ghost whatever the status, a refusal's included
    // (ClientCleanUpClientDeployPreview protocol-ref, through its helper protocol-ref), so the preview ends here and the player uses the ball again. The entry is copied first: the erase ends it.
    const Preview preview = found->second;
    previews_.erase(found);
    const auto planter = sink_.planter(client_key);
    const std::string who = planter ? planter->name : client_key;
    constexpr uint8_t kFailed = DeployableCodec::kFailedToDeploy;
    constexpr const char* kTryAgain = "The plant could not be placed: try again.";
    if (!planter) {
        refuse(client_key, who, kFailed, "its connection plays no character", kTryAgain);
        return true;
    }
    if (placement.record != preview.record) {
        refuse(client_key, who, kFailed, fmt::format("it names the deployable {:#x}, and the preview was shown for {:#x}", placement.record, preview.record), kTryAgain);
        return true;
    }
    const FreeholdPlantable* kind = sink_.plantables().find_by_record(preview.plant_record);
    if (!kind) {
        refuse(client_key, who, kFailed, fmt::format("the plant catalog does not know the deployable {:#x}", preview.plant_record), kTryAgain);
        return true;
    }
    const auto& target = placement.target.translation;
    const double yaw = placement.target.yaw_deg();
    if (!std::isfinite(target[0]) || !std::isfinite(target[1]) || !std::isfinite(target[2]) || !std::isfinite(yaw) || !aoc::net::valid_character_position(target)) {
        refuse(client_key, who, kFailed, "its TargetTransform is no number or lies outside the world", kTryAgain);
        return true;
    }
    if (!cs.position_current) {
        refuse(client_key, who, kFailed, "the server does not know where the player stands", kTryAgain);
        return true;
    }
    plant_at(cs, client_key, *planter, *kind, preview.rarity, preview.item_instance, target, yaw);
    return true;
}

bool FreeholdPlanting::plant_at(ClientState& cs, const std::string& client_key, const IFreeholdPlantingSink::Planter& planter, const FreeholdPlantable& kind, uint8_t rarity,
                                const std::string& item_instance, const std::array<double, 3>& at, double yaw_deg) {
    const std::string& who = planter.name;
    constexpr uint8_t kFailed = DeployableCodec::kFailedToDeploy;
    const auto timeline = PlantGrowth::timeline_of(kind, sink_.gathering());
    if (!timeline) {
        refuse(client_key, who, kFailed, fmt::format("{} cannot grow: the gathering records give its growth no timing", kind.name), "This Rooting Ball cannot be planted: its growth is not known.");
        return false;
    }

    // The rules, asked of the plants held in memory and of the sink's owner: the planter at the pawn, the plant at the spot. The owner is asked once, for the estate that holds the spot.
    PlantRequest request;
    request.planter = *cs.position_current;
    request.at = at;
    request.kind = kind.kind;
    bool owners_unreadable = false;
    const auto verdict = FreeholdPlantRules::judge(
        sink_.estates(), request,
        [&](const FreeholdEstate& estate) {
            const auto owner = sink_.estate_owner(estate.id);
            if (!owner) {
                owners_unreadable = true;
                return false;
            }
            return *owner == planter.id;
        },
        standing_plants());
    if (!verdict.accepted()) {
        // An owner that could not be read is not a planter who does not own: the player is told to try again, not that the estate is somebody else's.
        if (owners_unreadable && verdict.refusal == PlantRefusal::NotOwner)
            refuse(client_key, who, kFailed, "the owners of the freeholds cannot be read", "The freehold owners cannot be read right now: try again in a moment.");
        else
            refuse(client_key, who, status_of(verdict.refusal), describe(verdict.refusal), text_of(verdict.refusal));
        return false;
    }

    // Accepted. The id is made before the transaction so that an outcome the relay cannot tell is read back by it; ONE transaction takes the ball out of the stack and writes the row; and only
    // after it committed does the client hear of it and the plant's node stand.
    const double now = sink_.synchronized_seconds();
    aoc::storage::FreeholdPlant row;
    row.id = sink_.random_instance_id();
    row.estate = verdict.estate->id;
    row.record = kind.record_id;
    row.x = at[0];
    row.y = at[1];
    row.z = at[2];
    row.yaw = yaw_deg;
    row.rarity = rarity;
    row.planted_at = now;
    const auto done = sink_.plant(client_key, item_instance, row, planter.id);
    using Result = IFreeholdPlantingSink::Planted::Result;
    if (done.result == Result::Refused) {
        refuse(client_key, who, status_of(done.refusal), fmt::format("the store's locked re-check refuses it: {}", describe(done.refusal)), text_of(done.refusal));
        return false;
    }
    // Unknown is the relay's "the connection died around the COMMIT": the ball left the stack in the same transaction the row was written in, so the row -- asked for by the id made above --
    // tells whether it landed. A database that cannot be asked is a refusal too -- a doubt is never a Done -- but not the Failed's "nothing changed": the ball may be gone, and the plant, if it
    // stands, comes back at the next start (restore).
    bool planted = done.result == Result::Done;
    bool unreadable = false;   // Unknown, and the row could not be asked for
    if (done.result == Result::Unknown) {
        try {
            planted = store_.exists(row.id);
            spdlog::warn("[Planting] The plant {} of {} was read again: the database says it {}, so the planting {}", row.id, client_key, planted ? "stands" : "is not there",
                         planted ? "happened" : "did not happen");
        } catch (const std::exception& reread) {
            unreadable = true;
            spdlog::error("[Planting] The planting of {} for {}: outcome unknown and the database cannot be read again ({}); it is not shown. If the plant stands, it comes back at the next start",
                          row.id, client_key, reread.what());
        }
    }
    if (unreadable) {
        // The status, the preview and the 136 are the Failed's; the words are not: they do not say that no Rooting Ball was used up, because nobody knows.
        refuse(client_key, who, kFailed, "the transaction's outcome is unknown and the database cannot be read again: if the plant stands, it comes back at the next start",
               "The server could not tell whether the plant went into the ground: if your Rooting Ball is gone, the plant appears after the next server restart.");
        return false;
    }
    if (!planted) {
        refuse(client_key, who, kFailed, "the plant could not be stored (the log says why): nothing changed",
               "The plant could not be put in the ground and no Rooting Ball was used up: try again.");
        return false;
    }

    Plant plant;
    plant.row = row;
    plant.kind = kind.kind;
    plant.actor_def = kind.actor_def_id;
    plant.adult_actor_def = kind.choppable_actor_def_id();
    plant.timeline = *timeline;
    plant.lifespan = PlantGrowth::lifespan_after_harvest(kind);
    plant.owner = planter.id;
    Plant& held = plants_[row.id];
    held = std::move(plant);
    Owners none;
    const bool stands = stand(held, now, none);
    answer(client_key, who, DeployableCodec::kSuccess);
    if (!sink_.item_removed(client_key, done.before, done.after))
        spdlog::warn("[Planting] The removal of the Rooting Ball (236) could not be sent to {}: the containers are sent again with the next heartbeat", who);
    spdlog::info("[Planting] {} plants {} at its ghost on the estate {} at ({:.1f}, {:.1f}, {:.1f}) facing {:.1f} deg, rarity {}: plant {}, one Rooting Ball taken from the stack {} in the same transaction; "
                 "{}",
                 who, kind.name, row.estate, row.x, row.y, row.z, row.yaw, static_cast<int>(row.rarity), row.id, item_instance,
                 stands ? fmt::format("its node stands as actor={:#x}", held.actor) : std::string("its node will stand on a later tick (the log says why)"));
    return true;
}

bool FreeholdPlanting::cancel(ClientState&, const std::string& client_key) {
    const auto found = previews_.find(client_key);
    if (found == previews_.end()) return false;
    const auto planter = sink_.planter(client_key);
    const std::string who = planter ? planter->name : client_key;
    spdlog::info("[Planting] {} cancels the preview of the deployable {:#x} (the pawn's 151, answered as a cancel with the 136's Success, the preview forgotten)", who, found->second.record);
    previews_.erase(found);
    answer(client_key, who, DeployableCodec::kSuccess);
    return true;
}

void FreeholdPlanting::cancel_from_wire(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t end, size_t pos) {
    const auto action = DeployableCodec::read_cancel_exact(data, end, pos);
    if (!action) {
        // What a cancel is -- a parameter that read AND needed every bit of the payload -- is the codec's (read_cancel_exact); the plain reader is asked again only to word the line:
        // a payload that does not read at all, or one that reads with bits to spare.
        spdlog::warn("[Planting] {} sent ServerCancelDeployFromItem (pawn 151) with {} parameter bits that {}: not a cancel, the preview stays", client_key, end > pos ? end - pos : size_t{0},
                     DeployableCodec::read_cancel(data, end, pos) ? "read with bits to spare" : "do not read");
        return;
    }
    if (!cancel(cs, client_key))
        spdlog::info("[Planting] {} sent ServerCancelDeployFromItem (pawn 151, action {}) with no placement preview up: ignored", client_key, static_cast<int>(*action));
}

void FreeholdPlanting::forget(const std::string& client_key) {
    previews_.erase(client_key);
}

// ---- the plants ------------------------------------------------------------------------------------------------------------------------------

const std::optional<std::string>& FreeholdPlanting::owner_of(int64_t estate, Owners& asked) {
    auto found = asked.find(estate);
    if (found == asked.end()) found = asked.emplace(estate, sink_.estate_owner(estate)).first;
    return found->second;
}

std::set<std::string> FreeholdPlanting::plants_without_rows() {
    // A harvested plant is left out: its row is going or gone with the loot (harvest_grant, harvest_done), and finish_harvest is what ends it.
    std::vector<std::string> held;
    held.reserve(plants_.size());
    for (const auto& entry : plants_)
        if (!entry.second.harvested) held.push_back(entry.first);
    std::set<std::string> gone;
    if (held.empty()) return gone;
    try {
        const std::vector<std::string> standing = store_.existing(held);
        const std::set<std::string> rows(standing.begin(), standing.end());
        for (const std::string& id : held)
            if (!rows.count(id)) gone.insert(id);
    } catch (const std::exception& error) {
        spdlog::warn("[Planting] The rows of the {} plant(s) held could not be asked for ({}): none is despawned for its row at this owner check", held.size(), error.what());
        gone.clear();
    }
    return gone;
}

double FreeholdPlanting::next_change_of(const Plant& plant, double now) {
    if (plant.shown >= static_cast<int>(kAdultState)) return kInfinity;   // the choppable node does not grow
    const auto next = PlantGrowth::next_change_at(plant.timeline, plant.row.planted_at, now);
    return next ? *next : kInfinity;
}

bool FreeholdPlanting::stand(Plant& plant, double now, Owners& asked) {
    if (plant.owner.empty()) {
        // The row carries no owner (the estate's owner row does): the harvest belongs to whoever owns the estate now.
        const auto& owner = owner_of(plant.row.estate, asked);
        if (!owner || owner->empty()) {
            plant.retry_at = now + kOwnerSeconds;
            if (!plant.said_waiting) {
                plant.said_waiting = true;
                spdlog::warn("[Planting] The plant {} on the estate {} waits without a node: {}", plant.row.id, plant.row.estate,
                             owner ? "nobody owns the estate" : "the owners of the estates cannot be read");
            }
            return false;
        }
        plant.owner = *owner;
    }
    // The stage it has come to, from its planting time alone: a relog, a logout and a restart change nothing, and the rarity is the row's.
    const uint32_t stage = PlantGrowth::stage_at(plant.timeline, plant.row.planted_at, now);
    const auto& row = plant.row;
    const IFreeholdPlantingSink::Node made = stage >= kAdultState ? sink_.spawn_planted(plant.adult_actor_def, row.rarity, row.x, row.y, row.z, plant.owner, row.yaw)
                                                                  : sink_.spawn_growing(plant.actor_def, row.rarity, row.x, row.y, row.z, plant.owner, row.yaw, stage);
    if (!made.ok) {
        plant.retry_at = now + kRetrySeconds;
        // Said once: a node that cannot stand is tried again every few seconds, and the log is not to say it every time.
        if (!plant.said_failed) {
            plant.said_failed = true;
            spdlog::warn("[Planting] The node of the plant {} (state {}) cannot stand: {}; tried again every {:.0f} s", row.id, stage, made.error, kRetrySeconds);
        } else {
            spdlog::debug("[Planting] The node of the plant {} (state {}) still cannot stand: {}", row.id, stage, made.error);
        }
        return false;
    }
    plant.actor = made.actor;
    plant.shown = static_cast<int>(stage);
    plant.said_waiting = false;
    plant.said_failed = false;
    plant.next_change = next_change_of(plant, now);
    spdlog::debug("[Planting] The plant {} stands as actor={:#x} at state {} ({}, rarity {}, harvest owner {})", row.id, made.actor, stage, stage >= kAdultState ? "choppable" : "growing",
                  static_cast<int>(row.rarity), plant.owner);
    return true;
}

void FreeholdPlanting::advance(Plant& plant, double now) {
    const uint32_t stage = PlantGrowth::stage_at(plant.timeline, plant.row.planted_at, now);
    if (static_cast<int>(stage) <= plant.shown) {   // never back: a stage once shown stays shown
        plant.next_change = next_change_of(plant, now);
        return;
    }
    const auto& row = plant.row;
    if (stage >= kAdultState) {
        // The swap: the choppable node stands first and the growing one goes only once it does, so that a spawn that fails leaves the plant as it was.
        const IFreeholdPlantingSink::Node made = sink_.spawn_planted(plant.adult_actor_def, row.rarity, row.x, row.y, row.z, plant.owner, row.yaw);
        if (!made.ok) {
            plant.retry_at = now + kRetrySeconds;
            if (!plant.said_failed) {
                plant.said_failed = true;
                spdlog::warn("[Planting] The plant {} is full-grown, and its choppable node cannot stand: {}; the growing node stays, tried again every {:.0f} s", row.id, made.error, kRetrySeconds);
            } else {
                spdlog::debug("[Planting] The plant {} is full-grown, and its choppable node still cannot stand: {}", row.id, made.error);
            }
            return;
        }
        const uint64_t growing = plant.actor;
        plant.actor = made.actor;
        plant.shown = static_cast<int>(stage);
        plant.next_change = kInfinity;
        plant.said_failed = false;
        sink_.despawn(growing);
        spdlog::info("[Planting] The plant {} is full-grown: the growing node actor={:#x} gives way to the choppable actor={:#x} (rarity {}, harvest owner {})", row.id, growing, made.actor,
                     static_cast<int>(row.rarity), plant.owner);
        return;
    }
    std::string refusal;
    if (!sink_.grow(plant.actor, stage, refusal)) {
        plant.retry_at = now + kRetrySeconds;
        if (!plant.said_failed) {
            plant.said_failed = true;
            spdlog::warn("[Planting] The plant {} cannot be grown to state {}: {}; tried again every {:.0f} s", row.id, stage, refusal, kRetrySeconds);
        } else {
            spdlog::debug("[Planting] The plant {} still cannot be grown to state {}: {}", row.id, stage, refusal);
        }
        return;
    }
    plant.said_failed = false;
    plant.shown = static_cast<int>(stage);
    plant.next_change = next_change_of(plant, now);
    spdlog::info("[Planting] The plant {} (actor={:#x}) grows to state {}", row.id, plant.actor, stage);
}

bool FreeholdPlanting::finish_harvest(Plant& plant, double now) {
    if (now < plant.retry_at) return false;   // a delete that threw waits
    try {
        // True: the row is deleted. False: it was gone already, the usual answer: the harvest's loot took the row in its own transaction
        // (FreeholdPlanting::harvest_grant). Either way the plant is over.
        store_.remove(plant.row.id);
    } catch (const std::exception& error) {
        plant.retry_at = now + kRetrySeconds;
        spdlog::warn("[Planting] The row of the harvested plant {} could not be deleted ({}): tried again in {:.0f} s; the plant keeps its slot until it is", plant.row.id, error.what(),
                     kRetrySeconds);
        return false;
    }
    // The plant is over: its row is gone and so is its slot. Its node is not despawned with it: it falls for the plant's lifespan, counted from the harvest's mark (docs/freeholds.md, "Planting", "A harvested node
    // falls"), and `tick` despawns it when that is over -- at once if a delete that threw held the plant past it. The list is all that holds the node now: `id_of`, `actor_of` and the rules do not see it.
    const double goes_at = std::max(plant.harvested_at + plant.lifespan, now);
    if (plant.actor) falling_.push_back(Falling{plant.actor, goes_at});
    spdlog::info("[Planting] The plant {} on the estate {} is harvested: its row is deleted and its slot free; {}", plant.row.id, plant.row.estate,
                 plant.actor ? fmt::format("its node actor={:#x} falls on and is despawned in {:.0f} s", plant.actor, goes_at - now) : std::string("its node is gone already"));
    plant.actor = 0;
    return true;
}

bool FreeholdPlanting::settle_unmarked_harvest(Plant& plant, double now, Owners& asked) {
    // The choppable node is gathered and nothing marked the plant (`step` read the mark first). A harvest that paid marks its plant before the gather ends -- `harvest_grant` once the loot's save took the row, `harvest_done` before its
    // own delete --, because GatherableActors::finish grants the loot (gatherable_actors.cpp:237) before it gathers the node (:255, after_gathered :308-321). So this gather paid nothing: the loot's save threw (AR002, a 23505 at the COMMIT, a
    // connection that died: the gathering loop's catch logs "no loot or XP" and never reaches harvest_done, game_server_gathering.inl:987-990) or grant_gathering_reward returned before it granted anything (:632-641), and `finish` gathered
    // the node all the same -- unless the save's COMMIT landed and its answer was lost, which took the row. Only the store tells the two apart: "the loot is in the bags if and only if the plant is gone" (docs/freeholds.md, Decision 4).
    if (now < plant.retry_at) return true;   // a store that could not answer waits, and the ticks in between ask nothing
    bool row_stands = false;
    try {
        row_stands = store_.exists(plant.row.id);
    } catch (const std::exception& error) {
        // A doubt is never a false (IFreeholdPlantRepository::exists): nothing changes, the node stays gathered and the plant is asked about again when the wait is over.
        plant.retry_at = now + kRetrySeconds;
        spdlog::warn("[Planting] The plant {} on the estate {} was chopped (its node actor={:#x} is gathered) and no harvest marked it, so its harvest paid nothing as far as is known, but the store cannot say whether its row stands ({}): the plant is asked about again in {:.0f} s",
                     plant.row.id, plant.row.estate, plant.actor, error.what(), kRetrySeconds);
        return true;
    }
    if (!row_stands) {
        // The loot's save deleted the row and its COMMIT landed, but the answer was lost: the harvest paid. The plant is over as a harvested one, and finish_harvest's delete finds no row.
        plant.harvested = true;
        plant.harvested_at = now;   // no mark was made, so the node's lifespan counts from the tick that found the row gone
        spdlog::info("[Planting] The plant {} on the estate {} was harvested (its node actor={:#x} is gathered, no harvest marked it and its row is gone: the loot's save took it and the answer was lost)", plant.row.id,
                     plant.row.estate, plant.actor);
        return !finish_harvest(plant, now);
    }
    // The row stands: the harvest paid nothing and the plant is still in the ground. The gathered node goes first, and the plant is stood again from its row, as the node-gone branch of `step` does it.
    spdlog::warn("[Planting] The plant {} on the estate {} was chopped and its harvest paid nothing: its gathered node actor={:#x} is despawned and the plant stands again from its row", plant.row.id, plant.row.estate,
                 plant.actor);
    sink_.despawn(plant.actor);
    plant.actor = 0;
    plant.shown = -1;
    plant.retry_at = 0;
    stand(plant, now, asked);
    return true;
}

bool FreeholdPlanting::step(Plant& plant, double now, Owners& asked) {
    if (plant.harvested) return !finish_harvest(plant, now);
    if (!plant.actor) {
        // No node: its owner was not known, its spawn failed, or it was despawned. Tried again when its time comes.
        if (now >= plant.retry_at) stand(plant, now, asked);
        return true;
    }
    const auto node = sink_.node(plant.actor);
    if (!node) {
        // A node that is gone without a harvest -- a game master's despawn: the plant is in the ground and is stood again from its row, at its current stage.
        spdlog::info("[Planting] The node actor={:#x} of the plant {} is gone: it is stood again from its row", plant.actor, plant.row.id);
        plant.actor = 0;
        plant.shown = -1;
        plant.retry_at = 0;
        stand(plant, now, asked);
        return true;
    }
    if (plant.shown >= static_cast<int>(kAdultState)) {
        if (!node->gathered) return true;
        // Gathered, and `harvested` is false (the first line): no harvest marked the plant. What the node cannot tell -- a harvest that paid nothing, or one whose answer was lost -- the store does.
        return settle_unmarked_harvest(plant, now, asked);
    }
    if (now >= plant.next_change && now >= plant.retry_at) advance(plant, now);
    return true;
}

void FreeholdPlanting::tick() {
    const double now = sink_.synchronized_seconds();
    if (now < next_tick_) return;
    next_tick_ = now + kTickSeconds;
    // The nodes of the plants that ended fall on until they are due (finish_harvest). No plant holds them, so this comes before the return below: a tick with no plant held despawns them all the same.
    for (auto fallen = falling_.begin(); fallen != falling_.end();) {
        if (now < fallen->due) {
            ++fallen;
            continue;
        }
        sink_.despawn(fallen->actor);
        fallen = falling_.erase(fallen);
    }
    if (plants_.empty()) return;
    const bool ask_owners = now >= next_owner_check_;
    if (ask_owners) next_owner_check_ = now + kOwnerSeconds;
    Owners asked;
    // The owner check also asks the store, once for all the plants, which of them have lost their rows. The owner comparison below cannot see it when the estate is taken away
    // (`!freehold remove`, whose owner row takes the plants' rows with it) and given to the SAME character again within kOwnerSeconds: such a plant would stay, held and harvestable,
    // with no row for a restart to bring back.
    const std::set<std::string> rowless = ask_owners ? plants_without_rows() : std::set<std::string>();
    for (auto it = plants_.begin(); it != plants_.end();) {
        Plant& plant = it->second;
        if (ask_owners && !plant.owner.empty()) {
            // The estate is not the owner's any more (given up, removed, bought by another): the owner's row took the plant's with it, so the plant goes from the world too.
            const auto& owner = owner_of(plant.row.estate, asked);
            if (owner && *owner != plant.owner) {
                spdlog::info("[Planting] The estate {} is no longer {}'s but {}: the plant {} is despawned (its row went with the owner's)", plant.row.estate, plant.owner,
                             owner->empty() ? std::string("nobody's") : *owner + "'s", plant.row.id);
                if (plant.actor) sink_.despawn(plant.actor);
                it = plants_.erase(it);
                continue;
            }
        }
        if (rowless.count(plant.row.id)) {
            // The owner branch sees a change of owner and no more; nothing but the store says that this plant is gone.
            spdlog::info("[Planting] The row of the plant {} on the estate {} is gone from the store: the plant is despawned", plant.row.id, plant.row.estate);
            if (plant.actor) sink_.despawn(plant.actor);
            it = plants_.erase(it);
            continue;
        }
        if (step(plant, now, asked))
            ++it;
        else
            it = plants_.erase(it);
    }
}

size_t FreeholdPlanting::restore(const std::vector<aoc::storage::FreeholdPlant>& rows, double now) {
    size_t held = 0, with_node = 0, waiting = 0, left_out = 0;
    Owners asked;
    for (const auto& row : rows) {
        if (plants_.count(row.id)) {
            ++held;
            continue;
        }
        const FreeholdPlantable* kind = sink_.plantables().find_by_record(row.record);
        if (!kind) {
            spdlog::warn("[Planting] The plant {} on the estate {} is of the record {:#x}, which the plant catalog does not know: it is left out", row.id, row.estate,
                         row.record);
            ++left_out;
            continue;
        }
        auto timeline = PlantGrowth::timeline_of(*kind, sink_.gathering());
        if (!timeline) {
            spdlog::warn("[Planting] The plant {} on the estate {} ({}) cannot be timed by the gathering records: it is left out", row.id, row.estate, kind->name);
            ++left_out;
            continue;
        }
        Plant plant;
        plant.row = row;
        plant.kind = kind->kind;
        plant.actor_def = kind->actor_def_id;
        plant.adult_actor_def = kind->choppable_actor_def_id();
        plant.timeline = std::move(*timeline);
        plant.lifespan = PlantGrowth::lifespan_after_harvest(*kind);
        Plant& stored = plants_.emplace(row.id, std::move(plant)).first->second;
        ++held;
        if (stand(stored, now, asked))
            ++with_node;
        else
            ++waiting;
    }
    spdlog::info("[Planting] {} plant(s) held after the restore, each at its current stage with its stored rarity: {} given a node now, {} waiting for a node (the log says why), {} rows left out",
                 held, with_node, waiting, left_out);
    return held;
}

size_t FreeholdPlanting::age(int64_t estate, double seconds) {
    if (!std::isfinite(seconds) || seconds <= 0) return 0;
    size_t aged = 0;
    for (auto& entry : plants_) {
        Plant& plant = entry.second;
        if (plant.row.estate != estate) continue;
        plant.row.planted_at -= seconds;
        plant.next_change = 0;   // the next tick looks at the stage it has come to
        ++aged;
    }
    return aged;
}

uint64_t FreeholdPlanting::actor_of(const std::string& id) const {
    const auto found = plants_.find(id);
    return found == plants_.end() ? 0 : found->second.actor;
}

std::string FreeholdPlanting::id_of(uint64_t actor) const {
    if (!actor) return std::string();
    for (const auto& entry : plants_)
        if (entry.second.actor == actor) return entry.first;
    return std::string();
}

// ---- the harvest's row -----------------------------------------------------------------------------------------------------------------------

void FreeholdPlanting::mark_harvested(const std::string& plant_id) {
    // Found, never made: plants_[plant_id] would hold a blank plant for an id nobody holds.
    const auto found = plants_.find(plant_id);
    if (found == plants_.end()) return;
    Plant& plant = found->second;
    // The node's lifespan counts from the FIRST mark: a second report of the harvest (harvest_done after a harvest_grant, a harvest_done repeated) is no new chop. The mark is made before the gather ends
    // (GatherableActors::finish: the loot at gatherable_actors.cpp:237, the node's gathered update at :235), so it is within a moment of the second the client is told the node is gathered.
    if (!plant.harvested) {
        plant.harvested = true;
        plant.harvested_at = sink_.synchronized_seconds();
    }
}

void FreeholdPlanting::harvest_grant(std::string& plant_id, const std::function<void()>& grant) {
    if (plant_id.empty()) {
        grant();
        return;
    }
    bool returned = false, removed = false;
    try {
        sink_.grant_removing(
            plant_id,
            [&] {
                grant();
                returned = true;
            },
            [&] { removed = true; });
    } catch (const std::exception&) {
        // with_companion's "saved nothing" is the one throw that comes after `grant` returned and before the row was deleted: the grant stored nothing for the delete to ride on. It is not a failure of
        // the grant, and `plant_id` stays set for the next grant (or harvest_done) to carry; every other throw is the grant's, the delete's or the save's own.
        if (!returned || removed) throw;
    }
    if (removed) {
        mark_harvested(plant_id);   // before the id is cleared: the mark is what ends the plant at the tick -- a gathered node nothing marked is a harvest that paid nothing (settle_unmarked_harvest) --, even if its node is erased before it looks (a deferred despawn)
        plant_id.clear();
    }
}

void FreeholdPlanting::harvest_done(const std::string& plant_id) {
    if (plant_id.empty()) return;
    mark_harvested(plant_id);   // before the delete: one that throws leaves the plant to finish_harvest, which repeats it; and the mark keeps the tick from reading the gathered node as a harvest that paid nothing (settle_unmarked_harvest)
    try {
        store_.remove(plant_id);
    } catch (const std::exception& error) {
        spdlog::warn("[Planting] The row of the harvested plant {} could not be deleted after the harvest: {}; the planting tick deletes it", plant_id, error.what());
    }
}

}  // namespace aoc::freeholds
