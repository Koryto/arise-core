#include "features/item_givers/net/item_givers.h"

#include "stats/stat_sheet.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include <spdlog/spdlog.h>

namespace aoc::item_givers {

namespace {

double plane_distance(double ax, double ay, double bx, double by) { return std::hypot(ax - bx, ay - by); }

}  // namespace

const GiverKind* ItemGivers::usable_kind(const std::string& label, const aoc::world::StarterNpc*& npc, std::string& why) const {
    const auto* kind = config_.find(label);
    if (!kind) {
        why = "No giver kind '" + label + "' in config/item-givers.json.";
        return nullptr;
    }
    // The testing vendors go away at launch (the user's rule, 2026-10-21): one switch, and no stored Quartermaster stands.
    if (kind->vendor_def && !testing_vendors_) {
        why = kind->label + ": the testing vendors are off (AOC_TESTING_VENDORS=0).";
        return nullptr;
    }
    npc = starters_.by_key(kind->template_key);
    if (!npc) {
        why = kind->label + ": its template " + kind->template_key + " is not in design/starter-npcs.json.";
        return nullptr;
    }
    if (!starters_.dialogue_input(*npc)) {
        why = kind->label + ": its template " + kind->template_key + " has no OpenDialogueV2 input.";
        return nullptr;
    }
    return kind;
}

bool ItemGivers::stand_one(const GiverPlacement& placement, std::string& why) {
    const aoc::world::StarterNpc* npc = nullptr;
    const auto* kind = usable_kind(placement.label, npc, why);
    if (!kind) return false;
    GiverStand giver;
    giver.id = "giver:" + std::to_string(placement.id);
    giver.npc = npc;
    giver.name = kind->npc_name;
    giver.x_cm = placement.x_cm; giver.y_cm = placement.y_cm; giver.z_cm = placement.z_cm; giver.yaw_deg = placement.yaw_deg;
    const auto standing = sink_.stand(giver);
    if (!standing) {
        why = kind->label + ": the world cannot stand it (no Blueprint for the template's class, or no stat design).";
        return false;
    }
    stood_.push_back({placement.id, kind->label, placement.x_cm, placement.y_cm, *standing});
    spdlog::info("[ItemGivers] {} ({}) stands at ({:.0f}, {:.0f}, {:.0f}) actor={:#x} interactable={:#x}", giver.id, kind->label,
                 placement.x_cm, placement.y_cm, placement.z_cm, standing->actor.ObjectId, standing->interactable.ObjectId);
    return true;
}

size_t ItemGivers::stand_stored() {
    std::vector<GiverPlacement> rows;
    try {
        rows = repository_.list();
    } catch (const std::exception& ex) {
        spdlog::warn("[ItemGivers] the placed givers could not be read ({}); none stands", ex.what());
        return 0;
    }
    for (const auto& row : rows) {
        std::string why;
        if (!stand_one(row, why)) {
            spdlog::warn("[ItemGivers] giver {} is not stood: {}", row.id, why);
            unstood_.push_back(row);
        }
    }
    spdlog::info("[ItemGivers] {} of {} placed giver(s) stand", stood_.size(), rows.size());
    return stood_.size();
}

std::string ItemGivers::place(const std::string& label, double x_cm, double y_cm, double z_cm, double yaw_deg, const std::string& by) {
    const aoc::world::StarterNpc* npc = nullptr;
    std::string why;
    const auto* kind = usable_kind(label, npc, why);
    if (!kind) return why;
    GiverPlacement placement{0, kind->label, x_cm, y_cm, z_cm, yaw_deg, by};
    try {
        placement.id = repository_.insert(placement);
    } catch (const std::exception& ex) {
        return std::string("Could not store the giver: ") + ex.what();
    }
    if (!stand_one(placement, why)) {
        // Not left in the table for the next start to fail on again.
        try { repository_.remove(placement.id); } catch (const std::exception&) {}
        return why;
    }
    spdlog::info("[ItemGivers] {} placed giver {} ({})", by, placement.id, kind->label);
    return fmt::format("Giver {} ({}) stands at ({:.0f}, {:.0f}, {:.0f}), facing {:.0f}. !removegiver {} takes it away.", placement.id,
                       kind->label, x_cm, y_cm, z_cm, yaw_deg, placement.id);
}

std::string ItemGivers::list(double x_cm, double y_cm) const {
    if (stood_.empty() && unstood_.empty()) return "No item giver stands. !placegiver places one.";
    std::string out;
    for (const auto& giver : stood_)
        out += fmt::format("{}#{} {} {:.0f} m", out.empty() ? "" : "; ", giver.id, giver.label,
                           plane_distance(giver.x_cm, giver.y_cm, x_cm, y_cm) / 100.0);
    if (!unstood_.empty()) {
        out += fmt::format("{}{} stored, {} stand. Stored but not standing:", out.empty() ? "" : "; ", stood_.size() + unstood_.size(), stood_.size());
        for (const auto& row : unstood_) out += fmt::format(" #{} {}", row.id, row.label);
        out += " (see the log; !removegiver <id> deletes one)";
    }
    return out;
}

std::string ItemGivers::remove(const std::string& which, double x_cm, double y_cm, const std::string& by) {
    const Stood* target = nullptr;
    if (aoc::stats::ci_equals(which, "nearest")) {
        double best = kRemoveReachCm;
        for (const auto& giver : stood_) {
            const double distance = plane_distance(giver.x_cm, giver.y_cm, x_cm, y_cm);
            if (distance <= best) {
                best = distance;
                target = &giver;
            }
        }
        if (!target) return fmt::format("No giver within {:.0f} m of you. !givers lists them.", kRemoveReachCm / 100.0);
    } else {
        int64_t id = 0;
        size_t used = 0;
        try {
            id = std::stoll(which, &used);
        } catch (const std::exception&) {
            used = 0;
        }
        if (!used || used != which.size()) return "Usage: !removegiver <id|nearest>";
        for (const auto& giver : stood_)
            if (giver.id == id) target = &giver;
        if (!target) {
            // A stored row that never stood (see stand_stored): deleted through the repository alone, there is no actor.
            const auto row = std::find_if(unstood_.begin(), unstood_.end(), [&](const GiverPlacement& each) { return each.id == id; });
            if (row == unstood_.end()) return "No giver " + which + ". !givers lists them.";
            const auto label = row->label;
            try {
                repository_.remove(id);
            } catch (const std::exception& ex) {
                return std::string("Could not delete the giver: ") + ex.what();
            }
            unstood_.erase(row);
            spdlog::info("[ItemGivers] {} removed stored giver {} ({}), which did not stand", by, id, label);
            return fmt::format("Stored giver {} ({}) is deleted; it did not stand.", id, label);
        }
    }
    const auto id = target->id;
    const auto actor = target->standing.actor.ObjectId;
    const auto label = target->label;
    try {
        repository_.remove(id);
    } catch (const std::exception& ex) {
        return std::string("Could not delete the giver: ") + ex.what();
    }
    sink_.retire(actor);
    stood_.erase(std::remove_if(stood_.begin(), stood_.end(), [&](const Stood& giver) { return giver.id == id; }), stood_.end());
    spdlog::info("[ItemGivers] {} removed giver {} ({})", by, id, label);
    return fmt::format("Giver {} ({}) is gone.", id, label);
}

const ItemGivers::Stood* ItemGivers::by_interactable(const aoc::protocol::emit::FIntrepidNetworkGUID& interactable) const {
    for (const auto& giver : stood_) {
        const auto& own = giver.standing.interactable;
        if (own.ObjectId == interactable.ObjectId && own.ServerId == interactable.ServerId && own.Randomizer == interactable.Randomizer)
            return &giver;
    }
    return nullptr;
}

const ItemGivers::Stood* ItemGivers::by_actor(uint64_t actor) const {
    for (const auto& giver : stood_)
        if (giver.standing.actor.ObjectId == actor) return &giver;
    return nullptr;
}

bool ItemGivers::owns_interactable(const aoc::protocol::emit::FIntrepidNetworkGUID& interactable) const {
    return by_interactable(interactable) != nullptr;
}

bool ItemGivers::has_claimed(const std::string& character, const std::string& label) {
    auto found = claims_.find(character);
    if (found == claims_.end()) found = claims_.emplace(character, repository_.claimed(character)).first;
    return found->second.count(label) > 0;
}

bool ItemGivers::on_interact(const std::string& client_key, const aoc::protocol::emit::FIntrepidNetworkGUID& interactable, uint16_t zone) {
    const auto* giver = by_interactable(interactable);
    if (!giver) return false;
    const aoc::world::StarterNpc* npc = nullptr;
    std::string why;
    const auto* kind = usable_kind(giver->label, npc, why);
    if (!kind) return true;
    const auto* input = starters_.dialogue_input(*npc);
    if (zone != input->zone) {
        spdlog::info("[ItemGivers] {} asks giver {} for input {}, which is not its dialogue's ({}); ignored", client_key, giver->id, zone, input->zone);
        return true;
    }
    // The reach of the template's ICD, as a starting-area character is talked to from (starter_npcs.inl handle_starter_npc_interact).
    const double reach = npc->icd->reach_cm();
    const auto distance = sink_.distance_to(client_key, giver->standing.actor.ObjectId);
    if (!distance || *distance > reach) {
        spdlog::info("[ItemGivers] {} talks to giver {} from {}; refused", client_key, giver->id,
                     distance ? fmt::format("{:.0f} cm, past its {:.0f}", *distance, reach) : std::string("where it is not open"));
        return true;
    }
    // A store kind opens its store and is done: no claim, so nothing is read from the repository.
    if (kind->vendor_def) {
        sink_.open_store(client_key, giver->standing, kind->vendor_def, kind->npc_name);
        return true;
    }
    const auto character = sink_.character_id(client_key);
    if (character.empty()) return true;
    const std::string item = sink_.item_name(kind->label);
    try {
        if (has_claimed(character, kind->label)) {
            sink_.callout(client_key, already_received_text(item));
            return true;
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[ItemGivers] the claims of {} could not be read: {}", character, ex.what());
        sink_.callout(client_key, not_given_text(item));
        return true;
    }
    sink_.open_dialogue(client_key, giver->standing, kind->npc_name, kind->dialogue_root, kind->dialogue_node, reach);
    return true;
}

bool ItemGivers::on_choice(const std::string& client_key, uint64_t actor, uint64_t node, uint32_t index) {
    const auto* giver = by_actor(actor);
    if (!giver) return false;
    const auto* kind = config_.find(giver->label);
    if (!kind || kind->vendor_def || node != kind->dialogue_node || index != kind->claim_choice) return false;
    const std::string item = sink_.item_name(kind->label);
    const auto finish = [&](const std::string& text, const char* why) {
        sink_.callout(client_key, text);
        sink_.close_dialogue(client_key, why);
        return true;
    };
    const auto character = sink_.character_id(client_key);
    if (character.empty()) return finish(not_given_text(item), "no character is seated");
    const std::string label = kind->label;
    try {
        if (has_claimed(character, label)) return finish(already_received_text(item), "already claimed");
        // The claim rides the inventory save: the scroll and the row commit together, or neither does.
        const auto grant = sink_.give(client_key, label, [&](aoc::storage::pg::Session& session) {
            repository_.claim_in(session, character, label);
        });
        if (grant == Grant::Full) return finish(kBackpackFullText, "the backpack is full");
        if (grant == Grant::Unavailable) {
            spdlog::warn("[ItemGivers] {} cannot be given to {}: no such custom item, or no creation policy", label, character);
            return finish(not_given_text(item), "the item is not available");
        }
    } catch (const AlreadyClaimed&) {
        claims_[character].insert(label);   // the database knows better than the cache
        spdlog::info("[ItemGivers] {} claimed {} in another step meanwhile; nothing given", character, label);
        return finish(already_received_text(item), "already claimed");
    } catch (const std::exception& ex) {
        spdlog::warn("[ItemGivers] {} could not be given to {}: {}", label, character, ex.what());
        // The outcome may be unknown: the failure can have come after the COMMIT (the connection dropped around it, the equipment sync threw), when
        // the scroll and the claim are stored. The inventory is read again (inventory_repository.h "resync") and the claim asked for.
        sink_.resync(client_key);
        try {
            const auto fresh = repository_.claimed(character);
            claims_[character] = fresh;
            if (fresh.count(label)) return finish(received_text(item), "the item was stored");
        } catch (const std::exception& again) {
            spdlog::warn("[ItemGivers] the claims of {} could not be read after the failure: {}", character, again.what());
            return finish(maybe_given_text(item), "the outcome is not known");
        }
        return finish(not_given_text(item), "the item could not be stored");
    }
    claims_[character].insert(label);
    spdlog::info("[ItemGivers] {} takes the {} from giver {}", character, label, giver->id);
    return finish(received_text(item), "the item is given");
}

}  // namespace aoc::item_givers
