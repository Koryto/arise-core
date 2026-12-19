// Out-of-line GameServer members split from crate_drop.inl (#35 phase B).
#include "features/commodity_crates/data/water_crate.h"
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "storage/postgres/connection.h"
#include "storage/postgres/item_reason.h"

#include <stdexcept>

namespace {

/// The status word of the crate IC's next update while input `input` channels: the pick-up's count held at 31,
/// the break-open's wrapping past 31 (CargoActorCodec::wrapping_status_word, L-pkt225 -> L-pkt229).
uint32_t crate_channel_word(aoc::world::DroppedCrate& crate, int64_t input) {
    namespace emit = aoc::protocol::emit;
    return input == emit::CargoActorCodec::kBreakOpenZone
               ? emit::CargoActorCodec::wrapping_status_word(++crate.ic_updates, emit::CargoActorCodec::kChanneling)
               : emit::CargoActorCodec::status_word(++crate.ic_updates, emit::CargoActorCodec::kChanneling);
}

/// The worn crowbar's Crowbar_CrateLootPercent as the character's equipment stats hold it (CharacterEquipmentSync folds
/// the worn items' stats in; a broken crowbar counts for none, EquipmentService::worn_item_counts). That is also the
/// break-open's ActivePredicate, `HasValidEquipment(GetPlayerGuid(), EEquipSlot::Crowbar)` (CacheDB t223
/// CaravanLootPileInteraction): nothing without a crowbar that counts.
std::optional<double> worn_crowbar_percent(const aoc::world::CharacterSnapshot& state) {
    for (const auto& stat : state.equipment_stats)
        if (stat.stat_id == aoc::commodity_crates::kCrowbarCrateLootPercent && stat.value > 0) return stat.value;
    return std::nullopt;
}

/// Why a channel on a crate was refused, for the log.
std::string crate_refusal_why(aoc::world::CratePickupRefusal refusal, const aoc::world::DroppedCrate& crate,
                              std::optional<double> distance, double reach_cm) {
    using R = aoc::world::CratePickupRefusal;
    switch (refusal) {
    case R::TooFar:
        return fmt::format("{} from the crate, past its {:.0f} cm",
                           distance ? fmt::format("{:.0f} cm", *distance) : std::string("nowhere known"), reach_cm);
    case R::BackFull: return "a crate is on the back already";
    case R::Probation: return "the picker's or the dropper's account is on probation";
    case R::Busy: return "another player is channelling on it (" + crate.picker.value_or("?") + ")";
    case R::Cracked: return "it is broken open already";
    case R::NoCrowbar: return "no crowbar is worn";
    case R::Gone: return "the crate is gone";
    case R::Dead: return "the picker is dead";
    case R::None: break;
    }
    return "";
}

}  // namespace

const aoc::world::CrateDropSettings& GameServer::crate_drop_settings() {
    const auto now = std::chrono::steady_clock::now();
    if (crate_drop_settings_ && now < crate_drop_settings_checked_ + std::chrono::seconds(2)) return *crate_drop_settings_;
    crate_drop_settings_checked_ = now;
    const auto path = aoc::util::resolve_runtime_directory("config") / "trade.json";
    std::error_code error;
    const auto written = std::filesystem::last_write_time(path, error);
    const auto stamp = error ? std::nullopt : std::optional<std::filesystem::file_time_type>(written);
    if (crate_drop_settings_ && stamp == crate_drop_settings_written_) return *crate_drop_settings_;
    crate_drop_settings_written_ = stamp;
    try {
        crate_drop_settings_ = aoc::world::CrateDropSettings::load(path);
    } catch (const std::exception& ex) {
        spdlog::warn("[Trade] The crate-drop rules in {} could not be read ({}); {}", path.string(), ex.what(),
                     crate_drop_settings_ ? "the rules read before stay" : "the defaults apply");
        if (!crate_drop_settings_) crate_drop_settings_.emplace();
        return *crate_drop_settings_;
    }
    const auto& s = *crate_drop_settings_;
    spdlog::info("[Trade] A crate on the ground lies {} s from the moment it touches it, whatever put it there; it comes "
                 "off the back {} s after General_DropCrate; a pick-up takes {} s from within {} cm; a despawning crate "
                 "mule {}; a carrier who dies {} ({})",
                 s.dropped_crate_seconds, s.drop_delay_seconds, s.pickup_seconds, s.pickup_reach_cm,
                 s.mule_drops_crates ? "lays its crates on the ground" : "keeps its crates in its bags",
                 s.death_drops_crate ? "leaves the crate on their back on the ground" : "keeps the crate on their back",
                 path.string());
    return *crate_drop_settings_;
}

std::string GameServer::crate_label(const aoc::items::ItemInstance& crate) {
    return fmt::format("{} (quality {}, crate {})", item_display_name(crate.variant.item_id),
                       crate.creation ? crate.creation->quality : 0, crate.crate ? crate.crate->crate_guid : "");
}

std::string GameServer::crate_at(const aoc::world::DroppedCrate& crate) {
    return fmt::format("({:.0f}, {:.0f}, {:.0f})", crate.landing.spawn[0], crate.landing.spawn[1],
                       crate.landing.spawn[2]);
}

std::optional<bool> GameServer::crate_drop_requirement(const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                                           const aoc::abilities::AbilityDefinition& definition) {
    if (definition.id != aoc::world::kDropCrateAbility) return std::nullopt;
    bool carrying = false;
    try {
        const auto inventory = inventory_repository().load(state.identity.id);
        carrying = inventory && inventory->equipment.contains(aoc::items::EquipSlot::CargoHold);
    } catch (const std::exception& ex) {
        spdlog::warn("[Trade] Inventory of {} not read for General_DropCrate: {}", state.identity.name, ex.what());
    }
    if (!carrying)
        spdlog::info("[Trade] {} cannot use General_DropCrate: no crate is on the back ({})", state.identity.name,
                     client_key);
    return carrying;
}

void GameServer::handle_crate_drop_use(ClientState& cs, const std::string& client_key, uint64_t ability_id) {
    if (ability_id != aoc::world::kDropCrateAbility) return;
    const auto delay = crate_drop_settings().drop_delay_seconds;
    // From when the montage starts: a use queued behind another starts late
    // (begin_animation, `ClientState::ability_start`).
    const auto starts = std::max(std::chrono::steady_clock::now(), cs.ability_start);
    cs.crate_drop.drop_due = starts + std::chrono::milliseconds(static_cast<int64_t>(std::llround(delay * 1000.0)));
    const auto state = character_states_.snapshot(client_key);
    spdlog::info("[Trade] {} uses General_DropCrate; the crate comes off the back in {} s",
                 state ? state->identity.name : client_key, delay);
    if (delay <= 0) settle_crate_drop(cs, client_key);
}

void GameServer::settle_crate_drop(ClientState& cs, const std::string& client_key) {
    if (!cs.crate_drop.drop_due || std::chrono::steady_clock::now() < *cs.crate_drop.drop_due) return;
    cs.crate_drop.drop_due.reset();
    std::string why;
    if (!drop_crate(cs, client_key, "General_DropCrate", why)) {
        const auto state = character_states_.snapshot(client_key);
        spdlog::info("[Trade] {}'s General_DropCrate puts nothing down: {}", state ? state->identity.name : client_key,
                     why);
    }
}

// ---- The carried crate's transfer to the ground (features/inventory/net/carried_crate_transfer.h) ----

aoc::net::CarriedCrateRemoval GameServer::CarriedCrateDropRelay::remove_carried(const aoc::net::CarriedCrateDropRequest& request) {
    return server.carried_crate_transfer_.remove(request);
}

aoc::net::CarriedCrateRead GameServer::CarriedCrateDropRelay::reread_carried(const aoc::net::CarriedCrateDropRequest& request) {
    return server.carried_crate_transfer_.reread(request);
}

bool GameServer::CarriedCrateDropRelay::publish_ground(const aoc::net::CarriedCrateDropRequest& request) {
    return server.publish_carried_crate(request);
}

void GameServer::CarriedCrateDropRelay::release_allocation(const aoc::net::CarriedCrateDropRequest& request) {
    server.release_carried_crate_allocation(request);
}

void GameServer::CarriedCrateDropRelay::notify_published(const aoc::net::CarriedCrateDropRequest& request,
                                                         const aoc::items::InventorySnapshot& before,
                                                         const aoc::items::InventorySnapshot& after) {
    server.tell_carried_crate_published(request, before, after);
}

bool GameServer::CarriedCrateTransferRelay::memory_held(const std::string& owner_id) {
    return server.inventory_repository().holds(owner_id);
}

std::optional<aoc::items::InventorySnapshot> GameServer::CarriedCrateTransferRelay::remove_crate(
    const aoc::net::CarriedCrateDropRequest& request, bool commit_gate) {
    return server.remove_carried_crate(request, commit_gate);
}

aoc::net::ICarriedCrateTransferSink::InstanceRead GameServer::CarriedCrateTransferRelay::reread_held(
    const aoc::net::CarriedCrateDropRequest& request) {
    return server.inventory_repository().reread_instance(request.owner_id, request.item.id);
}

aoc::net::ICarriedCrateTransferSink::InstanceRead GameServer::CarriedCrateTransferRelay::reread_durable(
    const aoc::net::CarriedCrateDropRequest& request) {
    return server.postgres_inventory().reread_instance(request.owner_id, request.item.id);
}

bool GameServer::CarriedCrateTransferRelay::registered_as_ground_row(const aoc::net::CarriedCrateDropRequest& request) {
    // The removal's transaction wrote the crate's row (remove_carried_crate), and the row's insert registered the crate: a crate off the
    // owner's bags that is registered by a row of this owner's is the committed removal's own. A row of another dropper's is another writer's.
    const auto row = server.crate_ground_relay_.find_row(request.item.id);
    return row && row->crate.dropped_by_id == request.owner_id;
}

bool GameServer::CarriedCrateTransferRelay::nothing_committed(const std::exception& failure) {
    return aoc::net::CharacterPersistence::nothing_committed(failure);
}

bool GameServer::CarriedCrateTransferRelay::stale_revision(const std::exception& failure) {
    const auto* database = dynamic_cast<const aoc::storage::pg::DatabaseError*>(&failure);
    return database && database->is(aoc::storage::pg::kStaleRevision);
}

std::optional<aoc::items::InventorySnapshot> GameServer::CarriedCrateTransferRelay::inventory(const std::string& owner_id) {
    return server.inventory_repository().load(owner_id);
}

aoc::net::CarriedCrateBlock GameServer::CarriedCrateTransferRelay::allocate_crate_block(const aoc::items::ItemInstance& crate) {
    // The one key rule of every crate's block (GameServer::allocate_crate_block).
    return server.allocate_crate_block(crate.id);
}

bool GameServer::CarriedCrateTransferRelay::in_world(const std::string& character_id) {
    return server.character_states_.find(character_id).has_value();
}

bool GameServer::CarriedCrateTransferRelay::death_drops_crate() {
    return server.crate_drop_settings().death_drops_crate;
}

std::optional<double> GameServer::CarriedCrateTransferRelay::ground(double x_cm, double y_cm) {
    return server.terrain().ground(x_cm, y_cm);
}

std::vector<double> GameServer::CarriedCrateTransferRelay::structure_floors(double x_cm, double y_cm) {
    return server.structure_floors(x_cm, y_cm);
}

std::string GameServer::CarriedCrateTransferRelay::crate_label(const aoc::items::ItemInstance& crate) {
    return server.crate_label(crate);
}

aoc::net::CarriedCrateBlock GameServer::allocate_crate_block(const std::string& instance_id) {
    auto key = fmt::format("dropped-crate:{}:{}", instance_id, ++crate_guid_blocks_);
    const auto allocation = allocate_player_block(key);
    return aoc::net::CarriedCrateBlock{std::move(key), allocation};
}

void GameServer::restore_dropped_crates() {
    // Same gate as restore_loot_piles: a native-world default must not change replay/relay startup.
    if (!config_.native_mode || is_relay_mode()) return;
    crate_ground_.restore(std::chrono::steady_clock::now());
}

std::optional<aoc::items::InventorySnapshot> GameServer::remove_carried_crate(
    const aoc::net::CarriedCrateDropRequest& request, bool commit_gate) {
    std::optional<aoc::items::InventorySnapshot> after;
    // The item ledger books the removal as a crate drop: this is the removal under CarriedCrateTransfer::lay_down
    // (features/inventory/net/carried_crate_transfer.h).
    const auto take_off_back = [&] {
        after = postgres_inventory().with_reason({aoc::storage::pg::ItemReason::CrateDrop}, [&] {
            return equipment_service().remove_item(request.owner_id, request.class_name, kBackpackStorage.capacity,
                                                   request.item.id);
        });
    };
    if (!commit_gate) {
        // The bags are held in memory only (a `!bot login` bot's): there is no stored bags row to write a
        // companion against, which a held transient inventory refuses, so the crate has no row. A restart loses
        // it as it loses those bags (crate_ground.h).
        take_off_back();
        return after;
    }
    // The crate's row of item.ground_crates (#646) is written in the same transaction as its removal from the back,
    // so a restart stands every crate that came off it (CrateGround::restore) and no crate is ever in neither or
    // both. `commit_gate` is `!bags_are_memory_only(owner)`: one predicate, the held transient inventory.
    // The companion takes the commit gate of the owner's bags first, as the ashes' companion does: a COMMIT that is
    // still in flight holds it, so the read-back of CarriedCrateDrop (reread_instance) cannot take it for a rollback.
    auto dropped = build_dropped_crate(request.item, request.owner_id, request.name, request.landing,
                                       request.allocation, request.guid_key, std::string(), request.died, true);
    postgres_inventory().with_companion(
        [&](aoc::storage::pg::Session& session) {
            postgres_inventory().lock_commit(session, request.owner_id);
            crate_ground_relay_.lay_row(session, dropped);
        },
        take_off_back);
    return after;
}

bool GameServer::publish_carried_crate(const aoc::net::CarriedCrateDropRequest& request) {
    // Everything that can throw runs before the crate is added: a throw here means no ground insertion, and
    // CarriedCrateDrop tries the publication again from the same removal (its reread proves it committed).
    // The crate's row, if it has one, was written with the removal; its clock is the crate's: one 12-hour clock
    // from the moment it touched the ground, whatever put it there (a drop, a logout, a death), nothing restarts it.
    // A removal whose COMMIT answer was lost comes here too, once CarriedCrateDrop::retry has proven it: the row it wrote is the proof (the
    // crate is off the back and registered by its own ground row, CarriedCrateTransferRelay::registered_as_ground_row), and it is found here.
    std::optional<aoc::net::GroundRow> row;
    const bool stored_bags = !crate_ground_relay_.bags_are_memory_only(request.owner_id);
    if (stored_bags) row = crate_ground_relay_.find_row(request.item.id);
    auto dropped = build_dropped_crate(request.item, request.owner_id, request.name, request.landing,
                                       request.allocation, request.guid_key, std::string(), request.died,
                                       row.has_value());
    if (row) {
        // The row's drop is what its expiry deletes it by (DroppedCrate::row_dropped_at), and its seconds left are the
        // deadline the crate stands on, as after a restart.
        dropped.row_dropped_at = row->crate.row_dropped_at;
        dropped.expires_at = aoc::net::CrateGround::deadline(std::chrono::steady_clock::now(), row->remaining_seconds);
    } else if (stored_bags) {
        spdlog::warn("[Trade] {}'s crate {} has no row in item.ground_crates: it lies on the ground in memory only, and a restart loses it",
                     request.name, crate_label(request.item));
    }
    dropped_crates_.add(std::move(dropped));
    // No logging or notification may throw after insertion but before true.
    return true;
}

void GameServer::release_carried_crate_allocation(const aoc::net::CarriedCrateDropRequest& request) {
    native_pc_allocator_.release_player_block(request.guid_key);
}

void GameServer::note_departing_carrier(const ClientState& cs, const std::string& client_key) {
    const auto state = character_states_.snapshot(client_key);
    if (!state || !cs.position_current) return;
    // A rider's own location is the seat's, metres over the ground, past the floor's reach (kDeathCrateFloorReachCm):
    // the crate is laid from the mount's own (`ActiveMount::where`), as its saddle bags' crates are (drop_mule_cargo).
    // #1794: Runeflinger left mounted, his crate rested 3.4 m over the ground his mule's crates found the same second.
    const bool riding = cs.active_mount && cs.active_mount->ridden;
    carried_crate_transfer_.depart({state->identity.id, state->identity.name, state->identity.class_name,
                                    riding ? cs.active_mount->where : *cs.position_current, cs.facing_deg});
}

void GameServer::settle_death_crate(ClientState& cs, const std::string& client_key, bool reviving) {
    // The snapshot is read under the guard the transfer's own settle_death keeps (the read takes a lock and copies
    // strings, which may throw): a crate must not keep a death from being settled.
    std::optional<aoc::net::DyingCarrier> dying;
    try {
        const auto state = character_states_.snapshot(client_key);
        if (!state) return;
        dying = aoc::net::DyingCarrier{client_key, state->identity.id, state->identity.name,
                                       state->identity.class_name, state->dead, state->died_at,
                                       cs.position_current ? cs.position_current : cs.position_last_saved,
                                       cs.facing_deg};
    } catch (const std::exception& ex) {
        spdlog::warn("[Trade] The crate drop at {}'s death failed ({}); its transfer remains unresolved", client_key,
                     ex.what());
        return;
    } catch (...) {
        spdlog::warn("[Trade] The crate drop at {}'s death failed; its transfer remains unresolved", client_key);
        return;
    }
    carried_crate_transfer_.settle_death(*dying, cs.crate_drop, reviving);
}

void GameServer::tell_carried_crate_published(const aoc::net::CarriedCrateDropRequest& request,
                                 const aoc::items::InventorySnapshot& before,
                                 const aoc::items::InventorySnapshot& after) {
    for (auto& [client_key, cs] : clients_) {
        const auto state = character_states_.snapshot(client_key);
        if (!state || state->identity.id != request.owner_id) continue;
        try {
            tell_crate_off_back(cs, client_key, request.owner_id, before, after);
        } catch (...) {
            cs.equipment_restore_sent = false;
        }
    }
    spdlog::info("[Trade] {} {} {} on the ground at ({:.0f}, {:.0f}, {:.0f}) ({}; {} crate(s) on the ground)",
                 request.name, request.died ? "dies and leaves" : "drops", crate_label(request.item),
                 request.landing.rest[0], request.landing.rest[1], request.landing.rest[2], request.via,
                 dropped_crates_.size());
}

aoc::world::DroppedCrate GameServer::build_dropped_crate(const aoc::items::ItemInstance& crate, const std::string& id,
                                             const std::string& who, const aoc::world::CrateLanding& landing,
                                             const aoc::protocol::PlayerNetGuidBlock& allocation, const std::string& key,
                                             const std::string& came_from, bool died, bool stored,
                                             bool mule_died) {
    const auto now = std::chrono::steady_clock::now();
    aoc::world::DroppedCrate dropped;
    dropped.item = crate;
    dropped.dropped_by_id = id;
    dropped.dropped_by_name = who;
    dropped.dropped_by_account = account_of_character(id);   // probation looks at it when somebody else picks the crate up (crate_pickup_probation)
    dropped.came_from = came_from;
    dropped.died = died;
    dropped.stored = stored;
    dropped.landing = landing;
    // One clock for every crate, from the moment it touches the ground; nothing restarts it. A killed crate mule's crates
    // wait out the mule's self-revive cooldown too (dropped_crate_lifetime_seconds).
    dropped.mule_died = mule_died;
    const double lies = aoc::world::dropped_crate_lifetime_seconds(crate_drop_settings(), mule_died);
    dropped.expires_at = now + std::chrono::milliseconds(static_cast<int64_t>(std::llround(lies * 1000.0)));
    dropped.actor = aoc::net::CargoActorEmitter::mint(allocation);
    dropped.guid_key = key;
    return dropped;
}

bool GameServer::mule_out_elsewhere(const std::string& id, uint64_t mule, const std::string& except) {
    for (const auto& [key, other] : clients_) {
        if (key == except || !other.active_mount || other.active_mount->item_id != mule ||
            other.active_mount->dissolving_until)
            continue;
        const auto state = character_states_.snapshot(key);
        if ((state ? state->identity.id : other.char_id) == id) return true;
    }
    return false;
}

std::vector<double> GameServer::structure_floors(double x, double y) {
    std::vector<double> found;
    for (const auto& floor : world_ground().floors(x, y))
        if (!floor.terrain && !world_ground().under_landscape(floor, x, y)) found.push_back(floor.z);
    return found;
}

size_t GameServer::drop_mule_cargo(const std::string& id, const std::string& who, uint64_t mule_item,
                       const std::string& mule_name, const aoc::net::CharacterPosition& where, double facing_deg,
                       const std::string& why, const std::string& except,
                       bool mule_died, bool lost) {
    namespace world = aoc::world;
    const auto* mule = mount_catalog().find(mule_item);
    const bool saddle_bags = mule && mule->saddle_bags;
    const bool read = stored_.mule_cargo_restored(id);
    // Nothing to settle against the inventory first: a load and an unload
    // move the crate in one transaction, and item.instances refuses one
    // instance in two tables (migration 48), so a crate in a bag is in no
    // inventory.
    auto* cargo = saddle_bags && read ? &stored_.mule_cargo(id, mule_item) : nullptr;
    const size_t loaded = cargo ? cargo->loaded() : 0;
    const auto decision = world::decide_mule_cargo_drop(crate_drop_settings().mule_drops_crates, saddle_bags, read,
                                                        loaded, loaded && mule_out_elsewhere(id, mule_item, except));
    switch (decision) {
    case world::MuleCargoDrop::Drop: break;
    case world::MuleCargoDrop::NoBags:
    case world::MuleCargoDrop::Empty:
        return 0;
    case world::MuleCargoDrop::NotRead:
        // A bot (net/test_player.h) restores nothing: expected there.
        spdlog::log(character_states_.persistent(id) ? spdlog::level::warn : spdlog::level::debug,
                    "[Trade] {} mule {} despawns ({}): nothing is laid on the ground -- {}", who, mule_name, why,
                    world::mule_cargo_drop_reason(decision));
        return 0;
    case world::MuleCargoDrop::Off:
    case world::MuleCargoDrop::OutElsewhere:
        spdlog::info("[Trade] {} mule {} despawns ({}) with {} crate(s) in its saddle bags: {}", who, mule_name, why,
                     loaded, world::mule_cargo_drop_reason(decision));
        return 0;
    }
    // 1. Each crate onto the ground, beside the mule's flank its bag hangs
    // on, clear of the crates already lying there.
    const auto before = *cargo;
    // Whether these crates get rows: not when their owner's bags are memory only (ICrateGroundSink::bags_are_memory_only), like a drop's.
    const bool rows = !crate_ground_relay_.bags_are_memory_only(id);
    world::MuleBagsLaid laid{};
    std::array<uint64_t, aoc::items::MuleCargo::kBags> serials{};
    std::vector<std::array<double, 3>> occupied;
    // The crates go onto the ground before the bags are stored without them: anything that throws while they are
    // laid (an allocation, a format) takes every crate already laid off the ground again, so none is on the ground
    // and in a bag at once, and the despawn -- a death, a time-out -- still settles (as settle_death_crate does).
    try {
        for (const auto& [serial, lying] : dropped_crates_.all()) occupied.push_back(lying.landing.spawn);
        const double feet = where[2] - aoc::world::TerrainHeights::kCapsuleMiddleAboveGroundCm;
        const auto floor_at = [&](double x, double y) {
            return world::crate_floor_z(feet, world::kMuleCrateSameFloorCm, terrain().ground(x, y),
                                        structure_floors(x, y));
        };
        for (size_t bag = 0; bag < before.bags.size(); ++bag) {
            if (!before.bags[bag]) continue;
            const auto& crate = *before.bags[bag];
            const auto spot = world::mule_crate_spot(where, facing_deg, bag, occupied);
            const auto landing = world::mule_crate_landing(spot, where[2], floor_at(spot.x, spot.y));
            std::string refused;
            if (!crate.creation) refused = "the crate has no creation state";
            aoc::net::CarriedCrateBlock block{};
            if (refused.empty()) {
                block = allocate_crate_block(crate.id);
                if (!block.block.is_valid()) refused = "no NetGUID block for the crate";
            }
            if (!refused.empty()) {
                spdlog::warn("[Trade] {} mule {} despawns ({}): {} stays in saddle bag {} -- {}", who, mule_name, why,
                             crate_label(crate), bag + 1, refused);
                continue;
            }
            // In memory first (`stored` as a drop's); its row is written below, in the mule's own transaction, with the bags stored without it.
            auto& added = dropped_crates_.add(build_dropped_crate(
                crate, id, who, landing, block.block, block.key, fmt::format("saddle bag {} of {}", bag + 1, mule_name), false, rows,
                mule_died));
            added.mule_lost = lost;   // loot: refused to a picker on probation (crate_pickup_probation)
            laid[bag] = true;
            serials[bag] = added.serial;
            occupied.push_back(added.landing.spawn);
        }
    } catch (...) {
        for (size_t bag = 0; bag < before.bags.size(); ++bag)
            if (laid[bag]) remove_dropped_crate(serials[bag], fmt::format("{}'s mule {} could not lay its crates down; "
                                                                          "the crate stays in saddle bag {}", who, mule_name, bag + 1));
        spdlog::error("[Trade] {} mule {} despawns ({}): laying its crates on the ground failed; every crate stays in "
                      "its saddle bag", who, mule_name, why);
        return 0;
    }
    if (!world::mule_drop_stores(before, laid)) return 0;
    // 2. The bags stored without them and each laid crate's row of the ground,
    // in one transaction; refused, the crates come off the ground again --
    // nobody can have seen one yet -- and stay in the bags, no row having
    // been written. The copy in memory takes the emptied bags only once they
    // are stored.
    // Built before the store: nothing in the failure path below may allocate before the crates are settled.
    const auto emptied = world::cargo_after_drop(before, laid);
    const auto with_rows = world::mule_ground_rows(before, laid, rows);
    std::function<void(aoc::storage::pg::Session&)> ground_rows;   // empty for crates with no row: nothing else to write
    if (rows)
        ground_rows = [this, &with_rows, &serials](aoc::storage::pg::Session& session) {
            for (size_t bag = 0; bag < with_rows.size(); ++bag) {
                if (!with_rows[bag]) continue;
                auto* laid_crate = dropped_crates_.find(serials[bag]);
                if (!laid_crate) throw std::logic_error("a crate laid down for a mule's row is not on the ground");
                crate_ground_relay_.lay_row(session, *laid_crate);
            }
        };
    std::string crates;
    for (size_t bag = 0; bag < before.bags.size(); ++bag)
        if (laid[bag]) crates += (crates.empty() ? "" : ", ") + before.bags[bag]->id;
    bool stored = false;
    try {
        stored = stored_.store_mule_cargo_emptied(id, mule_item, emptied, ground_rows);
    } catch (const std::exception& ex) {
        spdlog::error("[Trade] {} mule {}'s emptied saddle bags could not be stored: {}", who, mule_name, ex.what());
        // An unknown outcome: the commit may have landed before the connection dropped, and then the crates are out of
        // the bags and out of item.instances while memory would put them back. The rows, read once more, decide.
        switch (world::emptied_bags_read(stored_.stored_mule_cargo(id, mule_item), before, laid)) {
        case world::EmptiedBagsRead::Stored:
            stored = true;
            spdlog::warn("[Trade] {} mule {}'s emptied saddle bags were stored after all (read again); crate(s) {} "
                         "stay on the ground", who, mule_name, crates);
            break;
        case world::EmptiedBagsRead::NotStored:
            break;
        case world::EmptiedBagsRead::Unknown:
            // The crates go back into the bags in memory and no row is deleted: if the commit landed, the ground rows hold the crates and the start stands them.
            if (rows)
                spdlog::error("[Trade] {} mule {}: whether its emptied bags were stored is unknown (the rows cannot be read "
                              "or say neither); the crates go back into the bags in memory -- crate(s) {} of {} are in their "
                              "bag row or in their ground row, and the next start decides (a crate in memory with no bag row "
                              "cannot be taken: the instance registry refuses it beside its ground row)", who, mule_name, crates, id);
            else
                spdlog::error("[Trade] {} mule {}: whether its emptied bags were stored is unknown (the rows cannot be read "
                              "or say neither); the crates go back into the bags in memory -- if the store did take them, "
                              "crate(s) {} of {} are in no row (their owner's bags are memory only) and must be put back by "
                              "hand", who, mule_name, crates, id);
            break;
        }
    }
    const auto outcome = world::mule_drop_outcome(before, laid, stored);
    *cargo = world::cargo_after_outcome(before, outcome);
    size_t on_ground = 0;
    for (size_t bag = 0; bag < before.bags.size(); ++bag) {
        if (outcome[bag] == world::MuleBagOutcome::PutBack) {
            // Memory only, whatever the row: a store that was refused wrote none (one transaction); one whose outcome is unknown is left to the next start.
            remove_dropped_crate(serials[bag], fmt::format("{}'s mule {} could not be stored with saddle bag {} "
                                                           "empty; the crate stays in the bag", who, mule_name, bag + 1));
            spdlog::error("[Trade] {} mule {} despawns ({}): {} stays in saddle bag {} -- the emptied bags could not "
                          "be stored", who, mule_name, why, crate_label(*before.bags[bag]), bag + 1);
            continue;
        }
        if (outcome[bag] != world::MuleBagOutcome::OnGround) continue;
        ++on_ground;
        const auto* added = dropped_crates_.find(serials[bag]);
        if (!added) continue;
        spdlog::info("[Trade] {} mule {} despawns ({}): {} laid on the ground at {} (from saddle bag {}; actor={:#x}, "
                     "lies {} s, {} crate(s) on the ground)", who, mule_name, why, crate_label(added->item),
                     crate_at(*added), bag + 1, added->actor.ObjectId,
                     world::dropped_crate_lifetime_seconds(crate_drop_settings(), added->mule_died),
                     dropped_crates_.size());
    }
    return on_ground;
}

std::optional<uint64_t> GameServer::lay_wagon_crate(const aoc::net::WagonCargo& wagon, size_t slot, std::string& why) {
    namespace world = aoc::world;
    if (slot >= wagon.aboard.slots.size() || !wagon.aboard.slots[slot]) {
        why = "no crate in that slot";
        return std::nullopt;
    }
    const auto& crate = *wagon.aboard.slots[slot];
    if (!crate.creation) {
        why = "the crate has no creation state";
        return std::nullopt;
    }
    std::vector<std::array<double, 3>> occupied;
    for (const auto& [serial, lying] : dropped_crates_.all()) occupied.push_back(lying.landing.spawn);
    const auto spot = world::wagon_crate_spot(wagon.at, wagon.facing_deg, slot, wagon.aboard.slots.size(), occupied);
    const auto floor = world::crate_floor_z(wagon.at[2], world::kMuleCrateSameFloorCm, terrain().ground(spot.x, spot.y),
                                            structure_floors(spot.x, spot.y));
    const auto landing = world::mule_crate_landing(
        spot, wagon.at[2] + aoc::world::TerrainHeights::kCapsuleMiddleAboveGroundCm, floor);
    const auto block = allocate_crate_block(crate.id);
    const auto& key = block.key;
    const auto& allocation = block.block;
    if (!allocation.is_valid()) {
        why = "no NetGUID block for the crate";
        return std::nullopt;
    }
    uint64_t serial = 0;
    try {
        auto& added = dropped_crates_.add(build_dropped_crate(crate, wagon.character, wagon.owner_name, landing, allocation, key,
                                          fmt::format("slot {} of {}'s wagon", slot + 1, wagon.owner_name), false, false));   // memory only: no row
        added.wagon_wrecked = true;   // loot: refused to a picker on probation (crate_pickup_probation)
        if (relic_world_spawns_.rules().enabled && node_relics_) {
            if (const auto* relic = node_relics_->catalog().by_item_id(crate.variant.item_id)) {
                const auto now = std::chrono::steady_clock::now();
                added.expires_at = now + std::chrono::seconds(
                    std::max<int64_t>(60, relic_world_spawns_.rules().ground_lifetime_seconds));
                const auto resolved = resolve_relic_zone(landing.spawn[0], landing.spawn[1], landing.spawn[2]);
                aoc::net::GroundRelicCrate ground;
                ground.crate_serial = added.serial;
                ground.relic_id = relic->relic_id;
                ground.item_id = relic->item_id;
                ground.relic_name = relic->name;
                ground.display_name = !relic->display_name.empty() ? relic->display_name : item_display_name(relic->item_id);
                ground.x_cm = landing.spawn[0];
                ground.y_cm = landing.spawn[1];
                ground.z_cm = landing.spawn[2];
                ground.zoi_id = resolved.zoi_id;
                ground.poi_id = resolved.poi_id;
                ground.zone_label = resolved.label;
                ground.start_sync_seconds = synchronized_seconds();
                ground.spawned_at = now;
                ground.expires_at = added.expires_at;
                relic_world_spawns_.note_ground_crate(std::move(ground));
                dynamic_event_sync_global();
            }
        }
        serial = added.serial;
    } catch (...) {
        native_pc_allocator_.release_player_block(key);
        throw;
    }
    // A log line is never a reason to lose a crate that is laid: past this point nothing may throw out of here.
    try {
        if (const auto* added = dropped_crates_.find(serial))
            spdlog::info("[Caravan] {}'s wagon {} is destroyed: {} laid on the ground at {} (from slot {}; actor={:#x}, "
                         "lies {} s, {} crate(s) on the ground)", wagon.owner_name, wagon.vehicle_guid,
                         crate_label(added->item), crate_at(*added), slot + 1, added->actor.ObjectId,
                         crate_drop_settings().dropped_crate_seconds, dropped_crates_.size());
    } catch (...) {
    }
    return serial;
}

aoc::net::CommitOutcome GameServer::wagon_cargo_destroy(const aoc::net::WagonCargo& wagon) {
    return stored_.destroy_vehicle(wagon.character, wagon.vehicle_guid);
}

aoc::net::WagonCargoDrop::Result GameServer::drop_wagon_cargo(const std::array<uint32_t, 4>& owner, const std::string& owner_name,
                                                  const std::string& vehicle_guid, const aoc::net::CrateStore& aboard,
                                                  const std::array<double, 3>& at, double facing_deg) {
    using End = aoc::net::WagonCargoDrop::End;
    aoc::net::WagonCargo wagon;
    wagon.character = caravan_turn_in_character(owner);
    wagon.owner_name = owner_name.empty() ? wagon.character : owner_name;
    wagon.vehicle_guid = vehicle_guid;
    wagon.aboard = aboard;
    wagon.at = at;
    wagon.facing_deg = facing_deg;
    const auto result = wagon_cargo_drop_.drop(wagon);
    switch (result.end) {
    case End::Done:
        spdlog::info("[Caravan] {}'s wagon {}: its destruction is stored, {} crate(s) laid on the ground now and {} by an "
                     "earlier try", wagon.owner_name, vehicle_guid, result.laid, result.kept);
        break;
    case End::Retry:
        spdlog::warn("[Caravan] {}'s wagon {}: its destruction is not settled ({}); {} crate(s) stay on the ground, "
                     "the next try lays none again", wagon.owner_name, vehicle_guid, result.why, result.laid + result.kept);
        break;
    case End::Refused:
        spdlog::warn("[Caravan] {}'s wagon {}: nothing destroyed ({}); {} crate(s) taken off the ground, each is in its "
                     "row", wagon.owner_name, vehicle_guid, result.why, result.lifted);
        break;
    case End::RolledBack:
        spdlog::warn("[Caravan] {}'s wagon {}: the destruction was rolled back ({}); {} crate(s) taken off the ground, each is in "
                     "its row, the same call is made again", wagon.owner_name, vehicle_guid, result.why, result.lifted);
        break;
    }
    return result;
}

void GameServer::drop_despawning_mule_cargo(ClientState& cs, const std::string& client_key, const std::string& why,
                                bool mule_died) {
    if (!cs.active_mount) return;
    auto& mount = *cs.active_mount;
    const auto state = character_states_.snapshot(client_key);
    const std::string id = state ? state->identity.id : cs.char_id;
    if (id.empty()) return;
    const std::string who = state ? state->identity.name : client_key;
    // A killed mule's crates, or those of a mule put away while its owner lies dead, are loot (Round 18 #9). A death puts away
    // any mount that is out (settle_player_death's PutMountAway), ridden or not, so that is every crate mule out at the death.
    // `mule_died` (mount_dies, after MountVitals::die) is a killed mule too; it also sets how long the crates lie (#915).
    const bool lost = aoc::world::mule_crates_lost(mule_died || mount.vitals.dead, state && state->dead);
    if (!drop_mule_cargo(id, who, mount.item_id, mount.name, mount.where, mount.facing, why, client_key, mule_died, lost))
        return;
    // Its bags as they are now: Empty, or Half if a crate could not come off.
    if (mount.saddle_bags && has_mount_component(mount)) {
        const auto storage =
            aoc::protocol::emit::SaddleBagCodec::storage_state(stored_.mule_cargo(id, mount.item_id).loaded());
        mount.mule_storage = storage;
        if (!send_on_mount_channel(cs, client_key, mount.channel,
                                   aoc::protocol::emit::SaddleBagCodec::storage_block(
                                       mount_part(mount.actor, kMountComponent), storage)))
            spdlog::warn("[Trade] {}'s MuleStorageState could not be sent as it leaves", mount.name);
        set_mount_speed(cs, client_key, mount, mount_speed(mount));
    }
    tick_crate_views(cs, client_key, true);
}

void GameServer::drop_departing_mule_cargo(ClientState& cs, const std::string& key, const std::string& why) {
    if (!cs.active_mount) return;
    const auto& mount = *cs.active_mount;
    const auto state = character_states_.snapshot(key);
    const std::string id = state ? state->identity.id : cs.char_id;
    if (id.empty()) return;
    std::string who = state ? state->identity.name : std::string();
    if (who.empty())
        if (const auto by_id = character_states_.find(id)) who = by_id->identity.name;
    if (who.empty()) who = id;
    drop_mule_cargo(id, who, mount.item_id, mount.name, mount.where, mount.facing, why, key);
}

bool GameServer::drop_crate(ClientState& cs, const std::string& client_key, const std::string& via, std::string& why) {
    const auto state = character_states_.snapshot(client_key);
    if (!state) { why = "the character is not in the world"; return false; }
    const std::string& id = state->identity.id;
    const std::string who = state->identity.name;
    if (state->dead) { why = "the character is dead"; return false; }
    if (!cs.position_current) { why = "where the character stands is not known"; return false; }
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = inventory_repository().load(id);
    } catch (const std::exception& ex) {
        why = std::string("the inventory could not be read: ") + ex.what();
        return false;
    }
    if (!inventory || !inventory->equipment.contains(aoc::items::EquipSlot::CargoHold)) {
        why = "no crate is on the back";
        return false;
    }
    const auto after = carried_crate_transfer_.lay_down(id, who, state->identity.class_name, *inventory,
                                                        aoc::world::crate_landing(*cs.position_current, cs.facing_deg),
                                                        via, why);
    if (!after) return false;
    return true;
}

void GameServer::tell_crate_off_back(ClientState& cs, const std::string& client_key, const std::string& id,
                         const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after) {
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, after);
    if (!send_storage_change(cs, cs.addr, client_key, before, after, "", "Trade"))
        cs.equipment_restore_sent = false;  // the containers go out again on the next heartbeat
    sync_trader_sell_crate(cs, client_key, trader_back_of(after));
    tick_crate_views(cs, client_key, true);
}

aoc::net::CargoActorPlacement GameServer::crate_placement_for(const aoc::world::DroppedCrate& crate, const std::string& client_key,
                                                 const std::optional<aoc::world::CharacterSnapshot>& viewer) {
    namespace emit = aoc::protocol::emit;
    aoc::net::CargoActorPlacement placement;
    auto& p = placement.properties;
    p.actor = crate.actor;
    if (crate.came_from.empty() && viewer && viewer->identity.id == crate.dropped_by_id) {
        const auto pawn = pawn_reference(client_key);
        p.instigator = emit::FIntrepidNetworkGUID{pawn.object_id, pawn.server_id, pawn.randomizer};
    }
    p.crate = emit::ItemInstanceCodec::from_owned(crate.item);
    if (crate.item.crate)
        if (const auto words = emit::CharacterGuidCodec::parse(crate.item.crate->crate_guid)) p.character_guid = *words;
    placement.x_cm = crate.landing.spawn[0];
    placement.y_cm = crate.landing.spawn[1];
    placement.z_cm = crate.landing.spawn[2];
    placement.yaw_deg = crate.landing.yaw_deg;
    return placement;
}

void GameServer::tick_crate_views(ClientState& cs, const std::string& client_key, bool urgent) {
    namespace emit = aoc::protocol::emit;
    if (!cs.position_current) return;
    const auto& at = *cs.position_current;
    const double close_radius = world_object_radius_cm_ * aoc::world::MonsterPopulation::kCloseRadiusScale;
    std::vector<uint64_t> close, open;
    // No crate opens while this client's world loads: its client would drop the crate through ground that is not there yet (crate_opens_for).
    const bool world_loading = cs.teleport && cs.teleport->world_may_be_loading();
    for (const auto& [serial, crate] : dropped_crates_.all()) {
        const auto& p = crate.landing.spawn;
        const double distance = std::sqrt((at[0] - p[0]) * (at[0] - p[0]) + (at[1] - p[1]) * (at[1] - p[1]) +
                                          (at[2] - p[2]) * (at[2] - p[2]));
        const auto view = cs.crate_drop.views.find(serial);
        if (view != cs.crate_drop.views.end() && view->second.delivery.opened) {
            if (distance > close_radius && !(cs.crate_drop.pickup && cs.crate_drop.pickup->crate == serial))
                close.push_back(serial);
        } else if (view != cs.crate_drop.views.end() ||
                   aoc::world::crate_opens_for(crate, distance, world_object_radius_cm_, world_loading)) {
            // A cracked crate is not opened afresh: no capture shows a cracked crate's open (its IC, its loot), so only
            // the connections that had it open when it was broken see it on.
            open.push_back(serial);
        }
    }
    for (const auto serial : close) close_crate_view(cs, client_key, serial, "out of range");
    // The character only when a crate opens here: this runs on every pass, and nearly always opens nothing.
    const auto state = open.empty() ? std::nullopt : character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    int attempted = 0;
    for (const auto serial : open) {
        if (!urgent && attempted >= world_object_opens_per_tick_) break;
        auto* crate = dropped_crates_.find(serial);
        if (!crate || !cs.population_channels.may_open(crate->actor.ObjectId)) continue;
        const auto channel = acquire_channel(cs, crate->actor.ObjectId);
        if (!channel) break;
        auto& view = cs.crate_drop.views[serial];
        std::string maps_said;
        if (view.delivery.fragments.empty() && !view.delivery.opened) {
            const auto sequence = next_open_sequence(cs, channel, view.delivery.reopen);
            const auto viewer = state ? emit::CharacterGuidCodec::parse(state->identity.id) : std::nullopt;
            emit::CargoInteractableMaps maps;
            if (viewer) {
                // Break open shown to every viewer, as CoA's open (pkt177): the server answers a 78 on it without a
                // crowbar with the input's FailMessage, and a crowbar put on after the open needs no map update.
                // INFERRED: Lance's open (pkt115) hid it from a viewer with no crowbar.
                maps = emit::CargoActorCodec::viewer_maps(*viewer, /*break_open_visible=*/true);
                maps_said = "the viewer in the IC maps";
            } else {
                maps.visible.array_key = maps.gameplay.array_key = emit::CargoActorCodec::kLiveMapKey;
                maps_said = "the IC maps empty";
            }
            view.visible_key = maps.visible.array_key;
            try {
                view.delivery.fragments = aoc::net::CargoActorEmitter::build_open(crate_placement_for(*crate, client_key, state),
                                                                                  maps, channel, sequence);
            } catch (const std::exception& ex) {
                spdlog::error("[Trade] The crate {} could not be opened for {}: {}", crate_label(crate->item), who,
                              ex.what());
                release_channel(cs, crate->actor.ObjectId);
                cs.crate_drop.views.erase(serial);
                continue;
            }
        }
        ++attempted;
        const auto open_now = std::chrono::steady_clock::now();
        if (deliver_open(cs, client_key, channel, view.delivery)) {
            view.opened_at = open_now;
            spdlog::info("[Trade] The crate {} at {} opens for {} ch={} actor={:#x}{}{}", crate_label(crate->item),
                         crate_at(*crate), who, channel, crate->actor.ObjectId,
                         maps_said.empty() ? "" : " (" + maps_said + ")", view.delivery.reopen ? " (reopen)" : "");
        } else {
            spdlog::warn("[Trade] The crate {} to {} paused after {} fragments; retry next tick",
                         crate_label(crate->item), who, view.delivery.next);
        }
    }
    // Where each landed crate lies: CrateMovement's FCrateState, in a bunch
    // of its own after the open (retail's pkt126, pkt184). Water crates wait
    // past the client's OnEnteredWaterVolume overlap pass and confirm once
    // with a 1 cm quantized Z delta so REPNOTIFY_OnChanged disables ticking
    // cleanly (#1972, #1977, #1982).
    const auto state_now = std::chrono::steady_clock::now();
    for (auto& [serial, view] : cs.crate_drop.views) {
        if (!view.delivery.opened || view.state_stage >= aoc::commodity_crates::WaterCratePolicy::kStageComplete)
            continue;
        auto* crate = dropped_crates_.find(serial);
        if (!crate) continue;
        const bool in_water = ensure_crate_water_checked(*crate);
        const auto pending = aoc::commodity_crates::WaterCratePolicy::next_settle_state(
            crate->landing, in_water, view.state_stage, state_now - view.opened_at);
        if (!pending) continue;
        const auto channel = channel_for(cs, crate->actor.ObjectId, 0);
        if (!channel) continue;
        emit::CrateState rest;
        rest.x = pending->location[0];
        rest.y = pending->location[1];
        rest.z = pending->location[2];
        rest.yaw = pending->yaw_deg;
        const auto body = emit::CargoActorCodec::crate_state(rest);
        emit::BunchWriter block;
        emit::CargoActorCodec::append_block(block, emit::CargoActorCodec::crate_movement(crate->actor), &body);
        if (send_reliable_blocks(cs, cs.addr, client_key, channel, block)) view.state_stage = pending->next_stage;
    }
}

bool GameServer::ensure_crate_water_checked(aoc::world::DroppedCrate& crate) {
    if (crate.water_checked) return crate.in_water;
    crate.water_checked = true;
    const auto* water = water_volumes();
    if (!water || water->empty()) return false;
    const auto& p = crate.landing.spawn;
    const auto ground = terrain().ground(p[0], p[1]);
    const auto structures = structure_floors(p[0], p[1]);
    crate.in_water = aoc::commodity_crates::WaterCratePolicy::is_in_water(p, *water, ground, structures);
    if (crate.in_water) crate.seabed_z = ground;
    return crate.in_water;
}

std::optional<double> GameServer::crate_pickup_distance(const ClientState& cs, aoc::world::DroppedCrate& crate) {
    if (!cs.position_current) return std::nullopt;
    const bool in_water = ensure_crate_water_checked(crate);
    return aoc::commodity_crates::WaterCratePolicy::pickup_distance_cm(
        *cs.position_current, crate.landing.spawn, in_water, crate.seabed_z);
}

void GameServer::close_crate_view(ClientState& cs, const std::string& client_key, uint64_t serial, const char* why,
                      bool gone) {
    const auto view = cs.crate_drop.views.find(serial);
    if (view == cs.crate_drop.views.end()) return;
    const auto* crate = dropped_crates_.find(serial);
    if (crate) {
        const auto channel = channel_for(cs, crate->actor.ObjectId, 0);
        const bool sent_any = view->second.delivery.opened || view->second.delivery.next > 0;
        if (channel && sent_any && !send_channel_close(cs, cs.addr, client_key, channel, CloseKept::Kept)) {
            if (!gone) return;
            // The client still holds the channel: never opened again here.
            cs.population_channels.abandon(crate->actor.ObjectId);
        } else if (channel) {
            if (sent_any)
                spdlog::info("[Trade] The crate {} closes for {} ch={} ({})", crate_label(crate->item), client_key,
                             channel, why);
            release_channel(cs, crate->actor.ObjectId);
        }
    }
    cs.crate_drop.views.erase(view);
}

void GameServer::remove_dropped_crate(uint64_t serial, const std::string& why) {
    auto* crate = dropped_crates_.find(serial);
    if (!crate) return;
    for (auto& [client_key, cs] : clients_) {
        if (cs.crate_drop.pickup && cs.crate_drop.pickup->crate == serial) cs.crate_drop.pickup.reset();
        close_crate_view(cs, client_key, serial, why.c_str(), true);
    }
    native_pc_allocator_.release_player_block(crate->guid_key);
    spdlog::info("[Trade] The crate {} at {} dropped by {} is gone: {} ({} crate(s) left on the ground)",
                 crate_label(crate->item), crate_at(*crate), crate->dropped_by_name, why,
                 dropped_crates_.size() - 1);
    dropped_crates_.remove(serial);
    if (const auto relic_ground = relic_world_spawns_.take_ground_by_serial(serial)) {
        dynamic_event_sync_global();
        if (why.rfind("collected by ", 0) == 0 &&
            why.find(" into the store of the caravan ") != std::string::npos) {
            broadcast_relic_picked_up_by_caravan(*relic_ground);
        }
    }
}

void GameServer::tick_relic_world_spawns() {
    const auto now = std::chrono::steady_clock::now();
    auto due_list = relic_world_spawns_.take_due(now);
    if (due_list.empty()) return;
    for (auto& due : due_list) {
        std::optional<aoc::items::ItemCreationState> creation;
        try {
            creation = aoc::items::ItemCreationRules(design_catalogs().definitions).create(
                due.item_id, fdatetime_now_ticks(), due.quality);
        } catch (const std::exception& ex) {
            spdlog::warn("[NodeRelics] Due relic {} ({:#x}) could not create item state: {}",
                         due.relic_name, due.item_id, ex.what());
            continue;
        }
        if (!creation) {
            spdlog::warn("[NodeRelics] Due relic {} ({:#x}) returned no item creation state",
                         due.relic_name, due.item_id);
            continue;
        }
        aoc::items::ItemInstance item{
            random_item_instance_id(), {due.item_id, 0}, creation, 1u, story_crate_origin()};
        aoc::world::MuleCrateSpot spot{due.x_cm, due.y_cm, due.yaw_deg};
        for (const auto& [existing_serial, lying] : dropped_crates_.all()) {
            (void)existing_serial;
            const double dx = spot.x - lying.landing.spawn[0];
            const double dy = spot.y - lying.landing.spawn[1];
            if (dx * dx + dy * dy < 150.0 * 150.0 &&
                std::abs(due.z_cm - lying.landing.spawn[2]) < aoc::world::kMuleCrateSameFloorCm) {
                spot.x += 180.0;
            }
        }
        const auto floor = aoc::world::crate_floor_z(
            due.z_cm, aoc::world::kMuleCrateSameFloorCm, terrain().ground(spot.x, spot.y),
            structure_floors(spot.x, spot.y));
        const auto landing = aoc::world::mule_crate_landing(spot, due.z_cm, floor);
        const auto block = allocate_crate_block(item.id);
        const auto& key = block.key;
        const auto& allocation = block.block;
        if (!allocation.is_valid()) {
            spdlog::warn("[NodeRelics] No NetGUID block for spawned relic {} ({:#x})", due.relic_name, due.item_id);
            continue;
        }
        try {
            const std::string source = due.source_label.empty() ? std::string("World Relic") : due.source_label;
            // A world spawn has no carrier and no bag: memory only (stored = false), as a wagon's crates are.
            auto& added = dropped_crates_.add(
                build_dropped_crate(item, std::string(), source, landing, allocation, key, "relic world spawn", false, false));
            added.expires_at = now + std::chrono::seconds(
                std::max<int64_t>(60, relic_world_spawns_.rules().ground_lifetime_seconds));
            aoc::net::GroundRelicCrate ground;
            ground.crate_serial = added.serial;
            ground.relic_id = due.relic_id;
            ground.item_id = due.item_id;
            ground.relic_name = due.relic_name;
            ground.display_name = due.display_name;
            ground.x_cm = landing.spawn[0];
            ground.y_cm = landing.spawn[1];
            ground.z_cm = landing.spawn[2];
            ground.zoi_id = due.zoi_id;
            ground.poi_id = due.poi_id;
            ground.zone_label = due.zone_label;
            ground.marker_guid = due.marker_guid;
            ground.start_sync_seconds = due.start_sync_seconds;
            ground.spawned_at = now;
            ground.expires_at = added.expires_at;
            const auto ground_copy = ground;
            relic_world_spawns_.note_ground_crate(std::move(ground));
            spdlog::info("[NodeRelics] Relic spawned on ground: {} (serial {}, actor {:#x}) at ({:.1f}, {:.1f}, {:.1f}) in '{}'",
                         ground_copy.display_name, ground_copy.crate_serial, added.actor.ObjectId,
                         ground_copy.x_cm, ground_copy.y_cm, ground_copy.z_cm, ground_copy.zone_label);
            broadcast_relic_spawned(ground_copy);
        } catch (...) {
            native_pc_allocator_.release_player_block(key);
            throw;
        }
    }
    dynamic_event_sync_global();
    // Open newly spawned relic crates immediately to nearby observers without waiting for the next cadence step.
    crate_view_next_tick_ = now;
}

void GameServer::tick_dropped_crates() {
    const auto now = std::chrono::steady_clock::now();
    carried_crate_drop_.tick(now);
    if (transient_inventories_) transient_inventories_->finish_releases();
    carried_crate_transfer_.drop_departed(now);
    for (const auto serial : dropped_crates_.expired(now)) {
        // Memory first, through the one door; then its row, best effort: one that stays is past its time and the next start deletes it.
        // The row of THIS drop only (`row_dropped_at`): a stale crate whose id was laid again since must not take the later row with it.
        const auto* expired = dropped_crates_.find(serial);
        const std::string row = expired && expired->stored ? expired->item.id : std::string();
        const int64_t row_dropped_at = expired && expired->stored ? expired->row_dropped_at : 0;
        const char* why = expired && expired->emptied ? "broken open and emptied" : "its time on the ground is up";
        remove_dropped_crate(serial, why);
        if (!row.empty()) crate_ground_.remove_row(row, row_dropped_at, why);
    }
    // A claim whose picker is gone (a disconnect, the pawn again) lets go.
    for (auto& [serial, crate] : dropped_crates_.all()) {
        if (!crate.picker) continue;
        const auto picker = clients_.find(*crate.picker);
        if (!picker || !picker->crate_drop.pickup || picker->crate_drop.pickup->crate != serial) crate.picker.reset();
    }
    const bool views_due = now >= crate_view_next_tick_;
    if (views_due) crate_view_next_tick_ = now + std::chrono::milliseconds(world_object_tick_ms_);
    for (auto& [client_key, cs] : clients_) {
        if (cs.phase < ClientState::CONNECTED || !cs.world_bootstrap_complete) continue;
        settle_crate_drop(cs, client_key);
        tick_crate_pickup(cs, client_key);
        if (views_due && (!dropped_crates_.empty() || !cs.crate_drop.views.empty())) {
            if (reclaim_channels(cs)) cs.population_channel_exhausted = false;
            tick_crate_views(cs, client_key);
        }
    }
}

void GameServer::refuse_crate_pickup(ClientState& cs, const std::string& client_key, const std::string& who,
                         const std::string& callout, const std::string& why) {
    const bool shown = send_trade_callout(cs, client_key, callout);
    spdlog::info("[Trade] {} is refused a crate: {} -- \"{}\"{}", who, why, callout,
                 shown ? "" : " (the callout could not be sent)");
}

bool GameServer::send_crate_channeling(ClientState& cs, const std::string& client_key, const aoc::world::DroppedCrate& crate,
                           uint8_t status, int64_t zone) {
    namespace emit = aoc::protocol::emit;
    const auto body = emit::CargoActorCodec::channeling(crate.actor, status, zone);
    emit::BunchWriter block;
    emit::append_component_block(block, body, interact_info_guid(client_key), true);
    return send_pawn_blocks(cs, cs.addr, client_key, block);
}

bool GameServer::send_crate_ic(ClientState& cs, const std::string& client_key, const aoc::world::DroppedCrate& crate,
                   const aoc::protocol::emit::BunchWriter& body, bool reliable) {
    namespace emit = aoc::protocol::emit;
    const auto channel = channel_for(cs, crate.actor.ObjectId, 0);
    if (!channel) return false;
    emit::BunchWriter block;
    emit::CargoActorCodec::append_block(block, emit::CargoActorCodec::interactable(crate.actor), &body);
    return reliable ? send_reliable_blocks(cs, cs.addr, client_key, channel, block)
                    : send_unreliable_block(cs, cs.addr, client_key, channel, block);
}

bool GameServer::handle_cargo_interact(ClientState& cs, const std::string& client_key,
                           const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    namespace emit = aoc::protocol::emit;
    auto* crate = dropped_crates_.by_interactable(request.interactable, emit::CargoActorCodec::kInteractableOffset);
    if (!crate) return false;
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const auto zone = request.zone_id.value_or(0);
    spdlog::info("[Trade] {} presses F on the crate {} at {} (ZoneID {})", who, crate_label(crate->item),
                 crate_at(*crate), request.zone_id ? std::to_string(*request.zone_id) : std::string("none sent"));
    const auto view = cs.crate_drop.views.find(crate->serial);
    if (view == cs.crate_drop.views.end() || !view->second.delivery.opened) {
        spdlog::info("[Trade] The crate is not open to {}; ignored", who);
        return true;
    }
    if (zone == emit::CargoActorCodec::kBreakOpenZone) {
        start_crate_break_open(cs, client_key, *crate, state, who);
        return true;
    }
    if (zone != emit::CargoActorCodec::kPickUpZone) {
        spdlog::info("[Trade] {} asks the crate for input {}, which ICD_CargoActor does not have; ignored", who, zone);
        return true;
    }
    // A cracked crate's input 0 is CrateLootPileInteraction ("Loot", L-pkt839): the breaker's loot window again.
    if (crate->cracked) {
        if (state && state->identity.id == crate->cracked_by_id && !crate->emptied) {
            const bool sent = send_crate_loot_window(cs, client_key, *crate, true);
            spdlog::info("[Trade] {} opens the loot of the crate {} they broke open again{}", who, crate_label(crate->item),
                         sent ? "" : " (the window could not be sent)");
        } else {
            refuse_crate_pickup(cs, client_key, who, std::string(aoc::world::crate_pickup_callout(aoc::world::CratePickupRefusal::Cracked)),
                                "it is broken open and its loot is " + crate->cracked_by_name + "'s");
        }
        return true;
    }
    if (cs.crate_drop.pickup) {
        if (cs.crate_drop.pickup->crate != crate->serial)
            refuse_crate_pickup(cs, client_key, who, "You are picking up another crate.", "one pick-up at a time");
        return true;
    }
    if (!state) return true;
    if (relic_world_spawns_.rules().enabled && node_relics_ &&
        node_relics_->catalog().by_item_id(crate->item.variant.item_id)) {
        refuse_crate_pickup(cs, client_key, who, "A caravan is required to collect a relic.",
                            "a relic crate requires a caravan");
        return true;
    }
    bool back_full = false;
    try {
        const auto inventory = inventory_repository().load(state->identity.id);
        back_full = !inventory || inventory->equipment.contains(aoc::items::EquipSlot::CargoHold);
    } catch (const std::exception& ex) {
        spdlog::warn("[Trade] Inventory of {} not read for a pick-up: {}", who, ex.what());
        return true;
    }
    const auto& settings = crate_drop_settings();
    const auto distance = crate_pickup_distance(cs, *crate);
    std::string probation_callout;
    const bool probation_blocked = crate_pickup_probation(client_key, cs, state->identity.id, *crate, probation_callout);
    const auto refusal = aoc::world::decide_crate_pickup(crate, client_key, state->dead, back_full, distance,
                                                         settings.pickup_reach_cm, probation_blocked);
    if (refusal != aoc::world::CratePickupRefusal::None) {
        refuse_crate_pickup(cs, client_key, who,
                            refusal == aoc::world::CratePickupRefusal::Probation ? probation_callout : std::string(aoc::world::crate_pickup_callout(refusal)),
                            crate_refusal_why(refusal, *crate, distance, settings.pickup_reach_cm));
        return true;
    }
    start_crate_channel(cs, client_key, *crate, *state, emit::CargoActorCodec::kPickUpZone, settings.pickup_seconds);
    spdlog::info("[Trade] {} starts picking up {} at {}, {:.0f} cm away (dropped by {}); done in {} s", who,
                 crate_label(crate->item), crate_at(*crate), distance.value_or(0), crate->dropped_by_name,
                 settings.pickup_seconds);
    if (settings.pickup_seconds <= 0) finish_crate_pickup(cs, client_key);
    return true;
}

void GameServer::tick_crate_pickup(ClientState& cs, const std::string& client_key) {
    namespace emit = aoc::protocol::emit;
    if (!cs.crate_drop.pickup) return;
    auto& pickup = *cs.crate_drop.pickup;
    auto* crate = dropped_crates_.find(pickup.crate);
    if (!crate) { cs.crate_drop.pickup.reset(); return; }
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    const auto& settings = crate_drop_settings();
    const auto distance = crate_pickup_distance(cs, *crate);
    const bool breaking = pickup.input == emit::CargoActorCodec::kBreakOpenZone;
    // An account put on probation while the channel runs (a hold, a ban of a device) stops it too, and the crate stays where it lies (crate_pickup_probation).
    std::string probation_callout;
    const bool probation_blocked = state && crate_pickup_probation(client_key, cs, state->identity.id, *crate, probation_callout);
    // A break-open stops the moment the crowbar no longer counts: CaravanLootPileInteraction's
    // CancelChannelIfActivePredicateEverFails (CacheDB t223), its ActivePredicate the worn crowbar.
    const bool crowbar_gone = breaking && state && !worn_crowbar_percent(*state);
    if (!state || state->dead || !distance || *distance > 2 * settings.pickup_reach_cm || probation_blocked || crowbar_gone) {
        send_crate_channeling(cs, client_key, *crate, emit::CargoActorCodec::kChannelFinished, pickup.input);
        crate->picker.reset();
        cs.crate_drop.pickup.reset();
        refuse_crate_pickup(cs, client_key, who,
                            probation_blocked ? probation_callout
                            : crowbar_gone    ? std::string(aoc::world::crate_pickup_callout(aoc::world::CratePickupRefusal::NoCrowbar))
                            : breaking        ? std::string("The break-open was interrupted.")
                                              : std::string("The pick-up was interrupted."),
                            !state || state->dead ? std::string("the picker died")
                            : probation_blocked   ? std::string("the picker's or the dropper's account is on probation")
                            : crowbar_gone        ? std::string("the crowbar came off")
                                                  : fmt::format("the picker walked off ({})",
                                                                distance ? fmt::format("{:.0f} cm", *distance)
                                                                         : std::string("nowhere known")));
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const auto due = aoc::world::pickup_ticks_due(now - pickup.started, pickup.due - pickup.started);
    while (pickup.ticks < due) {
        ++pickup.ticks;
        send_crate_ic(cs, client_key, *crate,
                      emit::CargoActorCodec::ic_status(crate_channel_word(*crate, pickup.input), pickup.input), false);
    }
    if (now < pickup.due) return;
    if (breaking) finish_crate_break_open(cs, client_key);
    else finish_crate_pickup(cs, client_key);
}

void GameServer::start_crate_channel(ClientState& cs, const std::string& client_key, aoc::world::DroppedCrate& crate,
                                     const aoc::world::CharacterSnapshot& state, int64_t input, double seconds) {
    namespace emit = aoc::protocol::emit;
    const auto now = std::chrono::steady_clock::now();
    crate.picker = client_key;
    cs.crate_drop.pickup = aoc::net::CrateDropViews::Pickup{
        crate.serial, now, now + std::chrono::milliseconds(static_cast<int64_t>(std::llround(seconds * 1000.0))), 0,
        input};
    send_crate_channeling(cs, client_key, crate, emit::CargoActorCodec::kChannelStarted, input);
    if (const auto picker = emit::CharacterGuidCodec::parse(state.identity.id))
        send_crate_ic(cs, client_key, crate, emit::CargoActorCodec::ic_channel_start(crate_channel_word(crate, input), *picker, input),
                      true);
}

void GameServer::finish_crate_pickup(ClientState& cs, const std::string& client_key) {
    namespace emit = aoc::protocol::emit;
    if (!cs.crate_drop.pickup) return;
    const auto serial = cs.crate_drop.pickup->crate;
    const auto ticks = cs.crate_drop.pickup->ticks;
    const auto started = cs.crate_drop.pickup->started;
    cs.crate_drop.pickup.reset();
    auto* crate = dropped_crates_.find(serial);
    if (!crate || !aoc::world::crate_pickup_finishes(crate, client_key)) return;
    const auto state = character_states_.snapshot(client_key);
    if (!state) {
        crate->picker.reset();
        return;
    }
    const std::string& id = state->identity.id;
    const std::string who = state->identity.name;
    aoc::items::EquipmentService::SlotGrant grant;
    // The order of the writes (crate_ground.h): the crate's row goes in the transaction that puts it on the back, so it is on the ground or on the back, never both, never neither.
    const auto write = crate_ground_.pickup_write(crate->stored, id);
    const auto place = [&] {
        postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Pickup}, [&] {
            grant = equipment_service().place_equipped(id, state->identity.class_name, kBackpackStorage.capacity,
                                                       crate->item, aoc::items::EquipSlot::CargoHold);
        });
    };
    bool landed = false;   // the write threw but did commit: the crate is on the back and its row is gone
    bool row_kept = false;  // a memory-only picker's row could not be deleted first: the crate stays on the ground with it
    bool row_stale = false;  // a memory-only picker's crate has no row of its drop: memory is stale, as for a picker whose take meets GroundCrateGone
    bool row_taken = false;  // a memory-only picker's row is gone and the crate is not on their back yet
    try {
        if (write == aoc::net::PickupWrite::WithTake)
            postgres_inventory().with_companion(
                [&](aoc::storage::pg::Session& session) {
                    // The gate of the picker's bags (see remove_carried_crate): the read-back of a pick-up that threw waits for a COMMIT in flight instead of finding the row still there.
                    aoc::items::PostgresInventoryRepository::lock_commit(session, id);
                    aoc::storage::pg::GroundCrateStore::take(session, crate->item.id);
                },
                place);
        else {
            // A picker whose bags are memory only has no companion to carry the take: the row goes FIRST, in a statement of its own. A delete that failed with its row still there, or whose
            // outcome is not known, refuses the pick-up and the crate stays on the ground with its row; a crate with no row of its drop is stale and leaves the ground, as for a picker whose
            // take meets GroundCrateGone; once the row is gone the place is the pick-up itself (memory-only bags have no stored back to fail to write).
            if (write == aoc::net::PickupWrite::RowFirst) {
                const auto first = crate_ground_.take_row_first(crate->item.id, crate->row_dropped_at);
                row_kept = first == aoc::net::RowFirstVerdict::Refused;
                row_stale = first == aoc::net::RowFirstVerdict::Gone;
                if (row_kept) throw std::runtime_error("the crate's row could not be deleted, so it stays on the ground");
                if (row_stale) throw std::runtime_error("the crate has no row of its drop any more");
                row_taken = true;
            }
            place();
        }
    } catch (const std::exception& ex) {
        auto verdict = write == aoc::net::PickupWrite::WithTake ? crate_ground_.after_failed_pickup(ex, crate->item.id, id)
                       : row_stale                               ? aoc::net::PickupVerdict::Gone
                                                                 : aoc::net::PickupVerdict::Refused;
        if (row_taken) {
            // Its row is deleted and the back refused it: the crate lies on in memory only, as a crate that never had a row.
            crate->stored = false;
            crate->row_dropped_at = 0;
            spdlog::warn("[Trade] {} could not take the crate {} after its row was deleted ({}); it lies on the ground in memory only, and a restart loses it", who, crate_label(crate->item), ex.what());
        }
        if (verdict == aoc::net::PickupVerdict::Landed) {
            // Read back by CrateGround: the cache holds the stored back again.
            try {
                if (const auto reread = inventory_repository().load(id)) {
                    grant.inventory = *reread;
                    landed = true;
                }
            } catch (const std::exception&) {
            }
            if (!landed) verdict = aoc::net::PickupVerdict::Unknown;
        }
        if (!landed) {
            const bool gone = verdict == aoc::net::PickupVerdict::Gone;
            crate->picker.reset();
            send_crate_channeling(cs, client_key, *crate, emit::CargoActorCodec::kChannelFinished);
            refuse_crate_pickup(cs, client_key, who,
                                gone       ? std::string(aoc::world::crate_pickup_callout(aoc::world::CratePickupRefusal::Gone))
                                : row_kept ? std::string("The pick-up was interrupted.")
                                           : std::string("Cannot pickup crate.  Only one crate may be carried."),
                                gone       ? std::string("its row is gone (another pick-up got there first, or it was removed): ") + ex.what()
                                : row_kept ? std::string("the row could not be deleted first: ") + ex.what()
                                           : std::string("the back refused it: ") + ex.what());
            // Memory was stale: the crate is not on the ground any more.
            if (gone) remove_dropped_crate(serial, "its row is gone; picked up by another or removed");
            return;
        }
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, grant.inventory);
    // Retail's order: the Drop Crate button's 213, the Add, the 213 again (probe P2, the 110858 PICKUP capture, pkt167 and pkt168; docs/trading.md "The Drop Crate button"), the pawn, the IC's lock, the close.
    // The pick-up has no 266. Only a bar that lacks the button gets the pair; it is asked once and stored nowhere, and a 213 the client did not get leaves the pick-up as it is.
    if (landed)
        cs.equipment_restore_sent = false;  // no Add was built for a write that was read back: the containers go out whole on the next heartbeat
    else if (!bracket_crate_add(cs, cs.addr, client_key, id, [&] { return send_trade_storage_events(cs, cs.addr, client_key, *state, grant.before, grant.inventory); }).added)
        cs.equipment_restore_sent = false;  // the containers go out again on the next heartbeat
    send_crate_channeling(cs, client_key, *crate, emit::CargoActorCodec::kChannelFinished);
    const auto view = cs.crate_drop.views.find(serial);
    const auto picker = emit::CharacterGuidCodec::parse(id);
    if (view != cs.crate_drop.views.end() && picker) {
        const auto pawn = pawn_reference(client_key);
        send_crate_ic(cs, client_key, *crate,
                      emit::CargoActorCodec::ic_pickup_lock(
                          emit::CargoActorCodec::status_word(++crate->ic_updates, emit::CargoActorCodec::kDone),
                          emit::FIntrepidNetworkGUID{pawn.object_id, pawn.server_id, pawn.randomizer},
                          view->second.visible_key,
                          emit::StateMapItem{1, emit::CargoActorCodec::kPickUpZone, {{*picker, false}}}),
                      true);
        view->second.visible_key += 1;
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
    spdlog::info("[Trade] {} picks up {} at {} (dropped by {}{}), onto the back after {} ms and {} IC tick(s)", who,
                 crate_label(crate->item), crate_at(*crate), crate->dropped_by_name,
                 crate->dropped_by_id == id ? ", their own" : ", another's", ms.count(), ticks);
    remove_dropped_crate(serial, "picked up by " + who);
    sync_trader_sell_crate(cs, client_key, trader_back_of(grant.inventory));
}

// ---- Breaking it open (docs/trading.md "Breaking a crate open with a crowbar") ----

const aoc::commodity_crates::CrateLootCatalog& GameServer::crate_loot() {
    std::call_once(crate_loot_once_, [this] {
        const auto path = config_.design_directory / "crate-loot.json";
        try {
            std::ifstream in(path);
            if (!in) {
                spdlog::warn("[Trade] {} is missing: no crate can be broken open", path.string());
                return;
            }
            crate_loot_ = aoc::commodity_crates::CrateLootCatalog::from_json(nlohmann::json::parse(in));
            spdlog::info("[Trade] {} crates and {} loot tables read from {}", crate_loot_.crate_count(),
                         crate_loot_.tables().size(), path.string());
        } catch (const std::exception& ex) {
            spdlog::error("[Trade] {} could not be read: {}; no crate can be broken open", path.string(), ex.what());
        }
    });
    return crate_loot_;
}

void GameServer::start_crate_break_open(ClientState& cs, const std::string& client_key, aoc::world::DroppedCrate& crate,
                                        const std::optional<aoc::world::CharacterSnapshot>& state, const std::string& who) {
    namespace emit = aoc::protocol::emit;
    if (cs.crate_drop.pickup) {
        if (cs.crate_drop.pickup->crate != crate.serial)
            refuse_crate_pickup(cs, client_key, who, "You are picking up another crate.", "one channel on a crate at a time");
        return;
    }
    if (!state) return;
    // A crate whose record names no CargoLootTableId (a relic, a quest's) has nothing to break open into.
    if (!crate.cracked && !crate_loot().table_of(crate.item.variant.item_id)) {
        refuse_crate_pickup(cs, client_key, who, "This crate cannot be broken open.",
                            crate_label(crate.item) + " names no CargoLootTableId in design/crate-loot.json");
        return;
    }
    const auto percent = worn_crowbar_percent(*state);
    const auto& settings = crate_drop_settings();
    const auto distance = crate_pickup_distance(cs, crate);
    std::string probation_callout;
    const bool probation_blocked = crate_pickup_probation(client_key, cs, state->identity.id, crate, probation_callout);
    const auto refusal = aoc::world::decide_crate_break_open(&crate, client_key, state->dead, percent.has_value(), distance,
                                                             settings.pickup_reach_cm, probation_blocked);
    if (refusal != aoc::world::CratePickupRefusal::None) {
        refuse_crate_pickup(cs, client_key, who,
                            refusal == aoc::world::CratePickupRefusal::Probation ? probation_callout : std::string(aoc::world::crate_pickup_callout(refusal)),
                            "breaking it open: " + crate_refusal_why(refusal, crate, distance, settings.pickup_reach_cm));
        return;
    }
    start_crate_channel(cs, client_key, crate, *state, emit::CargoActorCodec::kBreakOpenZone,
                        emit::CargoActorCodec::kBreakOpenSeconds);
    spdlog::info("[Trade] {} starts breaking {} open at {}, {:.0f} cm away, with a crowbar of {} (dropped by {}); done in {} s",
                 who, crate_label(crate.item), crate_at(crate), distance.value_or(0), *percent, crate.dropped_by_name,
                 emit::CargoActorCodec::kBreakOpenSeconds);
}

bool GameServer::send_crate_loot_window(ClientState& cs, const std::string& client_key, const aoc::world::DroppedCrate& crate,
                                        bool with_loot) {
    namespace emit = aoc::protocol::emit;
    std::map<uint32_t, emit::PlainItemWireState> items;
    if (with_loot)
        for (const auto& [slot, item] : crate.loot) items.emplace(slot, emit::ItemInstanceCodec::from_owned(item));
    try {
        return send_controller_rpc(cs, cs.addr, client_key, kClientReceiveLootStoragePayload,
                                   emit::CargoActorCodec::loot_window(crate.actor, items))
            .has_value();
    } catch (const std::exception& ex) {
        spdlog::warn("[Trade] The loot window of the crate {} could not be built: {}", crate_label(crate.item), ex.what());
        return false;
    }
}

void GameServer::finish_crate_break_open(ClientState& cs, const std::string& client_key) {
    namespace emit = aoc::protocol::emit;
    using Codec = emit::CargoActorCodec;
    if (!cs.crate_drop.pickup) return;
    const auto serial = cs.crate_drop.pickup->crate;
    const auto ticks = cs.crate_drop.pickup->ticks;
    const auto started = cs.crate_drop.pickup->started;
    cs.crate_drop.pickup.reset();
    auto* crate = dropped_crates_.find(serial);
    if (!crate || !aoc::world::crate_pickup_finishes(crate, client_key)) return;
    crate->picker.reset();
    const auto state = character_states_.snapshot(client_key);
    const auto percent = state ? worn_crowbar_percent(*state) : std::nullopt;
    if (!state || !percent) {
        send_crate_channeling(cs, client_key, *crate, Codec::kChannelFinished, Codec::kBreakOpenZone);
        return;
    }
    const std::string who = state->identity.name;
    // What it holds now: its CargoLootTableId rolled, the crowbar's share of each stack (crate_loot.h), each a new item.
    std::map<uint32_t, aoc::items::ItemInstance> loot;
    std::string held;
    const auto& definitions = design_catalogs().definitions;
    // Scale crowbar yield smoothly by crowbar_loot_mult while keeping exact retail at mult=1.0,
    // strict T1 < T2 < T3 progression, and strictly < 100% of stolen table (preventing self-crowbar print).
    const double mult = trade_settings().crowbar_loot_mult;
    const double base_pct = std::clamp(*percent, 0.0, 1.0);
    const double effective_percent = (mult > 1.0 && base_pct > 0.0 && base_pct < 1.0)
        ? (base_pct * mult) / (1.0 - base_pct + base_pct * mult)
        : (base_pct * mult);
    for (const auto& rolled : crate_loot().loot(crate->item.variant.item_id, effective_percent, &definitions, crate_loot_dice_)) {
        std::optional<aoc::items::ItemCreationState> creation;
        try {
            creation = aoc::items::ItemCreationRules(definitions).create(rolled.item_id, fdatetime_now_ticks(), rolled.quality);
        } catch (const std::exception& ex) {
            spdlog::warn("[Trade] {} x{} for the crate {} could not be made: {}", item_display_name(rolled.item_id),
                         rolled.quantity, crate_label(crate->item), ex.what());
        }
        if (!creation) continue;
        const auto slot = static_cast<uint32_t>(loot.size());
        loot.emplace(slot, aoc::items::ItemInstance{random_item_instance_id(), {rolled.item_id, 0}, creation, rolled.quantity});
        held += fmt::format("{}{} x{} (q{})", held.empty() ? "" : ", ", item_display_name(rolled.item_id), rolled.quantity,
                            rolled.quality);
    }
    // The crate's row goes BEFORE it is cracked (docs/trading.md "A crate on the ground lasts"): a cracked crate is emptied by its looter and lives in memory only, so a row it kept
    // would stand it whole again at the next start, and it would be looted twice. A delete that failed with its row still there, or whose outcome is not known, leaves the crate whole, with
    // its row. A stored crate with no row of its drop is stale (it was picked up, or its row was deleted): it leaves the ground and its loot is not rolled a second time.
    const auto cracking = crate_ground_.before_crack(crate->stored, crate->item.id, crate->row_dropped_at);
    if (cracking == aoc::net::CrackVerdict::Gone) {
        send_crate_channeling(cs, client_key, *crate, Codec::kChannelFinished, Codec::kBreakOpenZone);
        refuse_crate_pickup(cs, client_key, who, std::string(aoc::world::crate_pickup_callout(aoc::world::CratePickupRefusal::Gone)),
                            "breaking it open: its row is gone (another pick-up got there first, or it was removed), so the crate leaves the ground");
        remove_dropped_crate(serial, "its row is gone; found when it was broken open");
        return;
    }
    if (cracking == aoc::net::CrackVerdict::Refused) {
        send_crate_channeling(cs, client_key, *crate, Codec::kChannelFinished, Codec::kBreakOpenZone);
        refuse_crate_pickup(cs, client_key, who, "The break-open was interrupted.", "breaking it open: its row could not be deleted, so the crate stays whole");
        return;
    }
    crate->stored = false;  // its row is gone: from here the crate is in memory only, as a crate that never had one
    crate->row_dropped_at = 0;
    crate->cracked = true;
    crate->cracked_by_id = state->identity.id;
    crate->cracked_by_name = who;
    crate->loot = loot;
    // 1. The loot window, retail's three (L-pkt832-835): the LootStorage empty, the 240 Adds into it (no toast, no
    //    instigator), the LootStorage with them.
    bool window = send_crate_loot_window(cs, client_key, *crate, false);
    if (!loot.empty()) {
        std::vector<emit::ItemStorageEventWire> adds;
        for (const auto& [slot, item] : loot)
            adds.push_back(emit::StorageEventReplies::event(emit::ItemStorageEventCodec::EventType::Add,
                                                            Codec::loot_storage(crate->actor), slot, item, item.quantity, ""));
        window = send_controller_rpc(cs, cs.addr, client_key, emit::ItemStorageEventCodec::kClientReceiveBatchedStorageEvents,
                                     emit::ItemStorageEventCodec::encode_batch(adds))
                     .has_value() &&
                 window;
    }
    window = send_crate_loot_window(cs, client_key, *crate, true) && window;
    // 2. The breaker Combatant -- input 1's bIsFlaggingAction -- and the pawn's channel finished (L-pkt837).
    note_flagging_interaction(client_key);
    send_crate_channeling(cs, client_key, *crate, Codec::kChannelFinished, Codec::kBreakOpenZone);
    // 3. The crate cracked (L-pkt839): bCracked to everyone who has it open; TopRarity and the IC's loot input to the
    //    breaker, whose pawn it names. Bystanders get TopRarity kNothingLeft and ic_emptied() so they see the cracked
    //    crate prop without a loot beam or clickable [F] prompt (INFERRED: no capture has a second viewer).
    std::vector<aoc::items::RolledItem> rolled;
    for (const auto& [slot, item] : loot) rolled.push_back({item.variant.item_id, item.quantity, item.creation->quality});
    const auto rarity = Codec::loot_top_rarity(loot.empty() ? emit::MobLootCodec::kNothingLeft : aoc::items::top_rarity(rolled, definitions));
    const auto empty_rarity = Codec::loot_top_rarity(emit::MobLootCodec::kNothingLeft);
    const auto empty_ic = Codec::ic_emptied();
    const auto pawn = pawn_reference(client_key);
    size_t viewers = 0;
    for (auto& [key, other] : clients_) {
        const auto view = other.crate_drop.views.find(serial);
        if (view == other.crate_drop.views.end()) continue;
        // An open still on its way would land as the uncracked crate: it is closed instead, and a cracked crate is
        // not opened again (tick_crate_views).
        if (!view->second.delivery.opened) {
            close_crate_view(other, key, serial, "broken open while its open was on its way", true);
            continue;
        }
        const auto channel = channel_for(other, crate->actor.ObjectId, 0);
        if (!channel) continue;
        emit::BunchWriter block;
        Codec::append_actor_block(block, Codec::actor_cracked());
        if (key == client_key) {
            Codec::append_block(block, Codec::loot_comp(crate->actor), &rarity);
            const auto ic = Codec::ic_cracked(emit::FIntrepidNetworkGUID{pawn.object_id, pawn.server_id, pawn.randomizer});
            Codec::append_block(block, Codec::interactable(crate->actor), &ic);
        } else {
            Codec::append_block(block, Codec::loot_comp(crate->actor), &empty_rarity);
            Codec::append_block(block, Codec::interactable(crate->actor), &empty_ic);
        }
        if (send_reliable_blocks(other, other.addr, key, channel, block)) ++viewers;
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
    spdlog::info("[Trade] {} breaks {} open at {} (dropped by {}{}) after {} ms and {} IC tick(s), with a crowbar of {}: {}; "
                 "the loot window {}, the crate cracked for {} viewer(s)", who, crate_label(crate->item), crate_at(*crate),
                 crate->dropped_by_name, crate->dropped_by_id == state->identity.id ? ", their own" : ", another's", ms.count(),
                 ticks, *percent, held.empty() ? std::string("nothing") : held, window ? "sent" : "NOT sent", viewers);
    if (loot.empty()) empty_cracked_crate(*crate);
}

bool GameServer::crate_loot_take(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                                 size_t pos, uint64_t payload_bits, bool single) {
    namespace emit = aoc::protocol::emit;
    using Codec = emit::CargoActorCodec;
    if (dropped_crates_.empty()) return false;
    const size_t end = std::min(data_len * 8, pos + static_cast<size_t>(payload_bits));
    std::vector<emit::ItemStorageEventWire> events;
    try {
        if (single) events.push_back(emit::ItemStorageEventCodec::decode(data, end, pos));
        else events = emit::ItemStorageEventCodec::decode_loot_request(data, end, pos);
    } catch (const std::exception&) {
        return false;  // the corpse's path reads it again and logs what it cannot read
    }
    if (events.empty()) return false;
    const auto& storage = events.front().source.storage;
    aoc::world::DroppedCrate* crate = nullptr;
    for (auto& [serial, lying] : dropped_crates_.all()) {
        const auto own = Codec::loot_storage(lying.actor);
        if (lying.cracked && own.ObjectId == storage.ObjectId && own.ServerId == storage.ServerId &&
            own.Randomizer == storage.Randomizer) {
            crate = &lying;
            break;
        }
    }
    if (!crate) return false;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return true;
    const std::string& who = state->identity.name;
    if (state->identity.id != crate->cracked_by_id) {
        spdlog::info("[Trade] {} takes from the crate {}, which {} broke open; refused", who, crate_label(crate->item),
                     crate->cracked_by_name);
        return true;
    }
    if (refused_while_dead(cs, client_key, "loot")) return true;
    const auto distance = crate_pickup_distance(cs, *crate);
    if (!distance || *distance > 2 * crate_drop_settings().pickup_reach_cm) {
        send_trade_callout(cs, client_key, std::string(aoc::world::crate_pickup_callout(aoc::world::CratePickupRefusal::TooFar)));
        spdlog::info("[Trade] {} takes from the crate {} from {}; refused", who, crate_label(crate->item),
                     distance ? fmt::format("{:.0f} cm", *distance) : std::string("nowhere known"));
        return true;
    }
    // What was asked for, each checked against what the crate holds (the corpse's take, mob_loot.cpp).
    struct Asked { uint32_t slot; uint32_t quantity; };
    std::vector<Asked> asked;
    std::vector<aoc::items::ItemInstance> offered;
    aoc::storage::pg::ItemTag take_tag{aoc::storage::pg::ItemReason::PileTake};
    for (const auto& event : events) {
        if (event.source.storage.ObjectId != storage.ObjectId) continue;
        for (const auto& reference : event.source.slots) {
            const auto held = crate->loot.find(reference.slot);
            if (held == crate->loot.end() || held->second.id != reference.instance_id || !reference.quantity ||
                reference.quantity > held->second.quantity) {
                spdlog::info("[Trade] {} asks the crate {} for slot {} x{}, which is not what it holds; ignored", who,
                             crate_label(crate->item), reference.slot, reference.quantity);
                continue;
            }
            if (std::any_of(asked.begin(), asked.end(), [&](const Asked& a) { return a.slot == reference.slot; })) continue;
            asked.push_back({reference.slot, reference.quantity});
            auto item = held->second;
            // A partial take leaves the rest in the crate under its id, so the part taken needs its own.
            if (reference.quantity < item.quantity) {
                item.id = random_item_instance_id();
                take_tag.from.emplace(item.id, held->second.id);
            }
            item.quantity = reference.quantity;
            offered.push_back(std::move(item));
        }
    }
    if (asked.empty()) return true;
    aoc::items::EquipmentService::LootResult result;
    try {
        postgres_inventory().with_reason(take_tag, [&] {
            result = equipment_service().loot_items(state->identity.id, state->identity.class_name, kBackpackStorage.capacity,
                                                    offered, &GameServer::random_item_instance_id);
        });
    } catch (const std::exception& ex) {
        spdlog::warn("[Trade] {} could not take from the crate {}: {}", who, crate_label(crate->item), ex.what());
        return true;
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(state->identity.id,
                                                                                                result.inventory);
    // What left the crate: what was placed.
    std::vector<size_t> taken;
    std::vector<aoc::items::ItemInstance> looted;
    for (size_t i = 0; i < asked.size(); ++i) {
        uint32_t placed = 0;
        for (const auto& placement : result.placed[i]) placed += placement.quantity;
        if (!placed) continue;
        auto& held = crate->loot.at(asked[i].slot);
        auto item = held;
        item.quantity = placed;
        looted.push_back(item);
        taken.push_back(i);
        held.quantity -= std::min(placed, held.quantity);
        if (!held.quantity) crate->loot.erase(asked[i].slot);
    }
    const bool emptied = crate->loot.empty();
    const std::string instigator = emit::CharacterGuidCodec::parse(state->identity.id) ? state->identity.id : "";
    try {
        for (size_t k = 0; k < taken.size(); ++k) {
            const auto i = taken[k];
            const bool last = emptied && k + 1 == taken.size();
            emit::BunchWriter blocks;
            if (last) {
                // The window's last item: 241 in place of its Remove, in the bunch of its first Add (L-pkt958).
                const auto block = controller_rpc_block(emit::ItemStorageEventCodec::kClientRemoveListenerFromStorage,
                                                        emit::ItemStorageEventCodec::encode_remove_listener(crate->actor));
                blocks.write_bit_range(block.data(), 0, block.bit_pos());
            } else {
                auto remove = emit::StorageEventReplies::event(emit::ItemStorageEventCodec::EventType::Remove,
                                                               Codec::loot_storage(crate->actor), asked[i].slot, looted[k],
                                                               looted[k].quantity, instigator);
                if (!send_controller_rpc(cs, cs.addr, client_key, kClientReceiveStorageEvent,
                                         emit::ItemStorageEventCodec::encode(remove)))
                    cs.equipment_restore_sent = false;
            }
            bool first = true;
            for (const auto& placement : result.placed[i]) {
                const auto add = emit::ItemStorageEventCodec::encode(loot_add_event(cs, client_key, looted[k], placement, instigator));
                if (last && first) {
                    const auto block = controller_rpc_block(kClientReceiveStorageEvent, add);
                    blocks.write_bit_range(block.data(), 0, block.bit_pos());
                    if (!send_reliable_blocks(cs, cs.addr, client_key, 3, blocks)) cs.equipment_restore_sent = false;
                } else if (!send_controller_rpc(cs, cs.addr, client_key, kClientReceiveStorageEvent, add)) {
                    cs.equipment_restore_sent = false;
                }
                first = false;
            }
            if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::PileTake, state->identity.id, "crate", item_display_name(crate->item.variant.item_id), aoc::drop_log::items_of(looted[k]));
            spdlog::info("[Loot] {} takes {} x{} (q{}) from the crate {} they broke open", who,
                         item_display_name(looted[k].variant.item_id), looted[k].quantity,
                         looted[k].creation ? looted[k].creation->quality : 0, crate_label(crate->item));
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Trade] {}'s take from the crate {} could not be described: {}", who, crate_label(crate->item), ex.what());
        cs.equipment_restore_sent = false;
    }
    if (taken.size() < asked.size()) {
        send_trade_callout(cs, client_key, "Your inventory is full.");
        spdlog::info("[Trade] {} has no room for {} of what the crate {} holds; it stays there", who,
                     asked.size() - taken.size(), crate_label(crate->item));
    }
    refresh_item_casts(cs, cs.addr, client_key);
    if (emptied) empty_cracked_crate(*crate);
    return true;
}

void GameServer::empty_cracked_crate(aoc::world::DroppedCrate& crate) {
    namespace emit = aoc::protocol::emit;
    using Codec = emit::CargoActorCodec;
    crate.emptied = true;
    crate.expires_at = std::chrono::steady_clock::now() + aoc::world::kEmptiedCrateLingers;
    // LootComp TopRarity 7 and every input Busy, on the crate's channel (L-pkt958, C-pkt1072).
    const auto rarity = Codec::loot_top_rarity(emit::MobLootCodec::kNothingLeft);
    const auto ic = Codec::ic_emptied();
    for (auto& [key, other] : clients_) {
        const auto view = other.crate_drop.views.find(crate.serial);
        if (view == other.crate_drop.views.end() || !view->second.delivery.opened) continue;
        const auto channel = channel_for(other, crate.actor.ObjectId, 0);
        if (!channel) continue;
        emit::BunchWriter block;
        Codec::append_block(block, Codec::loot_comp(crate.actor), &rarity);
        Codec::append_block(block, Codec::interactable(crate.actor), &ic);
        send_reliable_blocks(other, other.addr, key, channel, block);
    }
    spdlog::info("[Trade] The crate {} broken open by {} is empty; it goes in {} ms", crate_label(crate.item),
                 crate.cracked_by_name, aoc::world::kEmptiedCrateLingers.count());
}

void GameServer::add_crate_drop_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key,
                             const std::string&) {
    table.add({"!dropcrate", "[list]",
               "puts the crate on your back on the ground before you (no ability); list: the crates on the ground",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   if (!in.empty() && in.arguments[0] == "list") {
                       if (dropped_crates_.empty()) return in.reply("No crate is on the ground");
                       const auto now = std::chrono::steady_clock::now();
                       for (const auto& [serial, crate] : dropped_crates_.all()) {
                           double distance = -1;
                           if (cs.position_current) {
                               const auto& at = *cs.position_current;
                               const auto& p = crate.landing.spawn;
                               distance = std::sqrt((at[0] - p[0]) * (at[0] - p[0]) + (at[1] - p[1]) * (at[1] - p[1]) +
                                                    (at[2] - p[2]) * (at[2] - p[2]));
                           }
                           in.reply(fmt::format("{} at {}, {} m away, dropped by {}{}{}, {} s left{}",
                                                crate_label(crate.item), crate_at(crate),
                                                distance < 0 ? std::string("?") : fmt::format("{:.0f}", distance / 100.0),
                                                crate.dropped_by_name, crate.died ? " as they died" : "",
                                                crate.came_from.empty() ? "" : " from " + crate.came_from,
                                                std::chrono::duration_cast<std::chrono::seconds>(crate.expires_at - now).count(),
                                                crate.picker ? " (being picked up)" : ""));
                       }
                       return;
                   }
                   if (!in.empty()) return in.reply("Usage: !dropcrate [list]");
                   std::string why;
                   if (!drop_crate(cs, client_key, "!dropcrate", why)) return in.reply("Nothing dropped: " + why);
                   in.reply("The crate is on the ground before you: F on it to pick it up");
               }});
}

std::optional<size_t> GameServer::drop_ship_cargo(const std::string& id, const std::string& who, const aoc::net::ActiveBoat& boat,
                                                 aoc::world::boats::StabledVehicle& ship, double sunk_at) {
    namespace world = aoc::world;
    const bool rows = !crate_ground_relay_.bags_are_memory_only(id);
    auto staged = ship;
    staged.state = world::boats::CaravanState::Stabled;
    staged.deed_instance_id.clear();
    staged.updated_at = sunk_at;
    staged.sunk_at = sunk_at;
    staged.fish.clear();
    // 1. Each crate onto the water, round where the ship went down, as a killed wagon's lie (world::wagon_crate_spot); over deep
    // water no floor is found and the crate lies at the ship's own height, as a raft's does (world/mule_cargo_drop.h
    // kWagonCrateRingCm). Loot, as a killed mule's (mule_lost: refused to a picker on probation). In memory first: nobody has seen
    // one yet. A crate that cannot be laid stays in the row.
    std::vector<uint64_t> laid;
    std::vector<std::array<double, 3>> occupied;
    for (const auto& [serial, lying] : dropped_crates_.all()) occupied.push_back(lying.landing.spawn);
    for (size_t i = 0; i < ship.fish.size(); ++i) {
        const auto& fish = ship.fish[i];
        aoc::net::CarriedCrateBlock block{};
        if (fish.item.creation) block = allocate_crate_block(fish.item.id);
        if (!fish.item.creation || !block.block.is_valid()) {
            spdlog::warn("[Boat] {} sinks: {} stays in its tank ({})", boat.name, crate_label(fish.item),
                         fish.item.creation ? "no NetGUID block for the crate" : "the crate has no creation state");
            staged.fish.push_back(fish);
            continue;
        }
        const auto spot = world::wagon_crate_spot(boat.where, boat.facing, i, ship.fish.size(), occupied);
        const auto floor = world::crate_floor_z(boat.where[2], world::kMuleCrateSameFloorCm, terrain().ground(spot.x, spot.y),
                                                structure_floors(spot.x, spot.y));
        const auto landing = world::mule_crate_landing(spot, boat.where[2] + world::TerrainHeights::kCapsuleMiddleAboveGroundCm, floor);
        auto& added = dropped_crates_.add(build_dropped_crate(fish.item, id, who, landing, block.block, block.key,
                                                              fmt::format("tank {} of {}", fish.tank_slot, boat.name), false, rows));
        added.mule_lost = true;
        laid.push_back(added.serial);
        occupied.push_back(added.landing.spawn);
    }
    // 2. The row, sunk and without them, and each crate's row of the ground, in ONE transaction (StabledShipStore::save's `also`), as
    // a killed mule's bags and their crates are. Refused, the crates come off the ground again; an outcome a dropped connection hides
    // is read back from the row.
    std::function<void(aoc::storage::pg::Session&)> ground_rows;
    if (rows && !laid.empty())
        ground_rows = [this, &laid](aoc::storage::pg::Session& session) {
            for (const auto serial : laid)
                if (auto* crate = dropped_crates_.find(serial)) crate_ground_relay_.lay_row(session, *crate);
        };
    bool stored = false;
    try {
        stabled_ship_store().save(staged, ground_rows);
        stored = true;
    } catch (const std::exception& ex) {
        spdlog::error("[Boat] {} sank, but its row could not be stored: {}", boat.name, ex.what());
        try {
            for (const auto& again : stabled_ship_store().load(id))
                if (again.guid == staged.guid) stored = again.sunk_at == staged.sunk_at;
        } catch (const std::exception&) {
        }
    }
    if (!stored) {
        for (const auto serial : laid)
            remove_dropped_crate(serial, fmt::format("{} could not be stored sunk; the crate stays in its tank", boat.name));
        return std::nullopt;
    }
    ship = std::move(staged);
    return laid.size();
}
