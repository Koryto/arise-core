// A death drop whose inventory removal committed before the reply was lost.
// The drop runs on the real CarriedCrateTransfer and CarriedCrateDrop: this driver
// supplies the sinks' database and ground boundaries, not a second drop algorithm.
// The repository double models PostgresInventoryRepository's attached cache,
// committed revision, empty-SQLSTATE transport failure and AR002 resync.
// GameServer is the component's only caller and needs a live database, so the last checks are pins: they read
// src/net/game_server/crate_drop.cpp (and crate_drop.inl) through AOC_REPO_ROOT and hold what its heads hand the
// component. Each pin anchors on its function's definition and reads inside its body, so it fails when its rule
// leaves the function, not only when the text leaves the file.
#include "features/inventory/net/carried_crate_drop.h"
#include "features/inventory/net/carried_crate_transfer.h"
#include "items/equipment_service.h"
#include "items/inventory_cache.h"
#include "items/transient_inventory_repository.h"
#include "net/character/character_position.h"
#include "net/character/character_persistence.h"
#include "net/connection/crate_drop_views.h"
#include "protocol/net_guid_allocator.h"
#include "storage/postgres/connection.h"
#include "storage/postgres/item_reason.h"
#include "tests/source_pins.h"
#include "world/death_crate_drop.h"
#include "world/dropped_crates.h"

#include <spdlog/spdlog.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <map>
#include <new>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace aoc::items;
using aoc::storage::pg::DatabaseError;
using Clock = std::chrono::steady_clock;
constexpr uint64_t kCrateItem = 0x5429e8fa38110001ULL; // same trade crate as test_death_crate_drop

void check(bool condition, const std::string& reason) {
    if (!condition) throw std::runtime_error(reason);
}

// ---- Reading GameServer's source (the pins) ----
// Shaped as test_atomic_call_sites.cpp's: the file read with its carriage returns dropped, the code without its // comments, one
// function between its opening and its closing brace, white space squashed. They throw instead of exiting, so a pin whose anchor
// is gone fails by its number and name like a scene.

std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    check(static_cast<bool>(input), "cannot read " + path.string());
    std::ostringstream contents;
    contents << input.rdbuf();
    auto source = contents.str();
    source.erase(std::remove(source.begin(), source.end(), '\r'), source.end());
    return source;
}

/// The code of a file: a rule that a comment quotes is not the rule.
std::string code_of(const std::filesystem::path& path) { return source_pins::without_comments(read_source(path)); }

/// One function of `code`: from `opening`, which stands once, to the "\n}" that closes it (a function's closing brace is the only one
/// in column 0), its white space squashed so a pin does not depend on how a statement is wrapped.
std::string function_body(const std::string& code, const std::string& opening) {
    const auto begin = code.find(opening);
    check(begin != std::string::npos, "the function is gone: " + opening);
    check(code.find(opening, begin + 1) == std::string::npos, "the function stands twice: " + opening);
    const auto end = code.find("\n}", begin);
    check(end != std::string::npos, "the function ends nowhere: " + opening);
    return source_pins::squash(std::string_view(code).substr(begin, end + 2 - begin));
}

/// `needle` stands in `body`.
void contains(const std::string& body, std::string_view needle) {
    check(body.find(needle) != std::string::npos, "missing from the function: " + std::string(needle));
}

/// The needles stand in `body` in this order, each after the one before.
void in_order(const std::string& body, std::initializer_list<std::string_view> needles) {
    size_t at = 0;
    for (const auto needle : needles) {
        const auto found = body.find(needle, at);
        check(found != std::string::npos, "missing, or out of order: " + std::string(needle));
        at = found + needle.size();
    }
}

struct Repository final : IInventoryRepository {
    enum class Fault { None, Refused, Stale, UnknownBeforeCommit, UnknownAfterCommit } next_fault = Fault::None;
    InventorySnapshot durable;
    mutable InventoryCache cache;
    bool reads_unavailable = false;
    std::string transport_sqlstate;
    unsigned saves = 0;
    unsigned gated = 0;     // operations run under with_companion (the real one takes the commit gate there)
    template <class Operation>
    auto with_reason(aoc::storage::pg::ItemTag, Operation&& operation) -> decltype(operation()) {
        return operation();
    }
    template <class Companion, class Operation>
    void with_companion(Companion&&, Operation&& operation) {
        ++gated;
        operation();
    }
    static void lock_commit(aoc::storage::pg::Session&, const std::string&) {}

    std::optional<InventorySnapshot> load(const std::string& owner) const override {
        if (auto held = cache.get(owner)) return held;
        if (reads_unavailable) throw DatabaseError("server closed the connection during reread");
        cache.put(durable);
        return durable;
    }
    void resync(const std::string& owner) {
        cache.invalidate(owner);
        try { (void)load(owner); } catch (const std::exception&) {}
    }
    std::pair<std::optional<InventorySnapshot>, bool> reread_instance(const std::string& owner, const std::string& instance) {
        // The test repository exposes one coherent durable state and registration,
        // modeling the production read-only snapshot without a second cache read.
        cache.invalidate(owner);
        const auto snapshot = load(owner);
        bool registered = false;
        if (snapshot) {
            for (const auto& [slot, item] : snapshot->equipment) registered |= item.id == instance;
            for (const auto& [slot, item] : snapshot->backpack) registered |= item.id == instance;
            for (const auto& [bag, items] : snapshot->resource_bags)
                for (const auto& [slot, item] : items) registered |= item.id == instance;
        }
        return {snapshot, registered};
    }
    void save(const InventorySnapshot& snapshot) override { (void)save_from(snapshot, durable.revision); }
    uint64_t save_from(const InventorySnapshot& snapshot, uint64_t loaded_revision) override {
        ++saves;
        if (loaded_revision != durable.revision) {
            resync(snapshot.owner_id);
            throw DatabaseError("inventory revision changed", aoc::storage::pg::kStaleRevision);
        }
        const auto fault = std::exchange(next_fault, Fault::None);
        if (fault == Fault::Refused) throw DatabaseError("inventory CHECK refused removal", "23514");
        // Another writer's save landed between the removal's load and its save.
        if (fault == Fault::Stale) throw DatabaseError("inventory revision changed", aoc::storage::pg::kStaleRevision);
        if (fault == Fault::UnknownBeforeCommit) throw DatabaseError("connection went away before the write", transport_sqlstate);
        durable = snapshot;
        durable.revision = loaded_revision + 1;
        if (fault == Fault::UnknownAfterCommit)
            throw DatabaseError("server closed the connection after committing removal", transport_sqlstate);
        cache.put(durable);
        return durable.revision;
    }
};

struct ClientState {
    aoc::net::CrateDropViews crate_drop;
    std::optional<std::array<double, 3>> position_current, position_last_saved;
    double facing_deg = 0;
};
struct Character {
    struct Identity { std::string id, name, class_name; } identity;
    bool dead = true;
    Clock::time_point died_at = Clock::now() - std::chrono::seconds(10);
};
struct CharacterStates {
    Character value{{"carrier", "Carrier", "Fighter"}};
    bool connected = true;
    std::optional<Character> snapshot(const std::string&) const { return connected ? std::optional<Character>{value} : std::nullopt; }
    std::optional<Character> find(const std::string& id) const {
        return connected && id == value.identity.id ? std::optional<Character>{value} : std::nullopt;
    }
};
struct Allocator {
    void release_player_block(const std::string&) {}
};

struct Driver final : aoc::net::ICarriedCrateDropSink, aoc::net::ICarriedCrateTransferSink {
    Repository repository;
    StartingEquipmentCatalog catalog{std::map<std::string, std::vector<StartingItem>>{{"Fighter", {{EquipSlot::Chest, {0x1001, 0}}}}}};
    ItemDefinitionCatalog definitions = ItemDefinitionCatalog::from_json(nlohmann::json::parse(R"({"items":[
        {"item_id":"0x1001","name":"starter chest","default_quality":1,"level":1,"rarity_min":0,"rarity_max":5,
         "stats":[],"equip_slots":[2],"item_type_tags":[]},
        {"item_id":"0x5429e8fa38110001","name":"trade crate","default_quality":1,"level":1,"rarity_min":0,"rarity_max":5,
         "stats":[],"equip_slots":[53],"item_type_tags":["Item.Crate.Commodity.Starter"]}
    ]})"));
    TransientInventoryRepository inventories{repository};
    EquipmentService service{catalog, definitions, inventories};
    // The real component and the real transfer. The driver is both sinks: remove and reread go to
    // the transfer, the persistence/read/publication boundaries below are the test's own.
    aoc::net::CarriedCrateDrop carried_crate_drop_{*this};
    aoc::net::CarriedCrateTransfer transfer_{carried_crate_drop_, *this};
    CharacterStates character_states_;
    Allocator native_pc_allocator_;
    aoc::world::DroppedCrates dropped_crates_;
    aoc::world::CrateDropSettings settings;
    uint64_t crate_guid_blocks_ = 0;
    unsigned allocated = 0;
    bool allocation_throws = false, invalid_block = false;
    ClientState client;
    bool transient_throw_before = false, transient_throw_after = false, transient_unread = false;
    bool removal_throws_unknown = false;  // remove_crate throws a type that is no std::exception
    bool ground_throws_unknown = false;   // the death's floor lookup throws a type that is no std::exception
    std::optional<double> landscape_z;    // the landscape's own ground under the crate, when there is one
    // The crate's row of item.ground_crates (#646, migration 190): a durable removal writes it in the transaction that takes the crate off the back, and the row's insert registers the crate.
    // So after a commit -- whose answer may be lost -- the crate is registered, by the row of `row_owner`. `foreign_registration` is another writer's registration of it (another owner's
    // bags, another table); `lays_row` off models a removal that wrote no row.
    bool lays_row = true;
    std::string row_owner;
    bool foreign_registration = false;
    unsigned publish_failures = 0;        // that many publications throw first (the row could not be read), the removal having committed
    unsigned ground_row_asks = 0;         // how often the transfer asked whether a registration is its own ground row
    struct Storage { uint32_t capacity; };
    static constexpr Storage kBackpackStorage{8};

    Driver() {
        catalog.allow({kCrateItem, 0}, EquipSlot::CargoHold);
        repository.durable.owner_id = "carrier";
        repository.durable.class_name = "Fighter";
        repository.durable.backpack_capacity = 8;
        repository.durable.starting_equipment_granted = true;
        repository.durable.revision = 7;
        repository.durable.equipment.emplace(EquipSlot::CargoHold, original());
        repository.cache.attach("carrier");
        inventories.set_write_blocked([this](const std::string& owner) {
            return carried_crate_drop_.writes_blocked(owner);
        });
        (void)repository.load("carrier");
        client.position_current = std::array<double, 3>{1000, 2000, 5000};
    }
    static ItemInstance original() {
        ItemInstance item{"11112222333344445555666677778888", {kCrateItem, 0}, ItemCreationState{3, 85.5f, 1759400000}, 1};
        item.crate = CrateOrigin{"0123456789abcdef0123456789abcdef", 0x5429e3cd7b120000ULL};
        return item;
    }

    // ---- ICarriedCrateDropSink: the removal and the read go to the transfer ----
    aoc::net::CarriedCrateRemoval remove_carried(const aoc::net::CarriedCrateDropRequest& request) override {
        return transfer_.remove(request);
    }
    aoc::net::CarriedCrateRead reread_carried(const aoc::net::CarriedCrateDropRequest& request) override {
        if (transient_unread) throw std::runtime_error("injected unread transient proof");
        return transfer_.reread(request);
    }
    bool publish_ground(const aoc::net::CarriedCrateDropRequest& request) override {
        if (publish_failures > 0) {
            --publish_failures;
            throw std::runtime_error("the ground crate's row could not be read");
        }
        auto& added = add_dropped_crate(request.item, request.owner_id, request.name, request.landing,
                                        request.allocation, request.guid_key);
        added.died = request.died;
        return true;
    }
    void release_allocation(const aoc::net::CarriedCrateDropRequest& request) override {
        native_pc_allocator_.release_player_block(request.guid_key);
    }
    void notify_published(const aoc::net::CarriedCrateDropRequest&, const InventorySnapshot&,
                          const InventorySnapshot&) override {}

    // ---- ICarriedCrateTransferSink: the boundaries of the transfer's rules ----
    bool memory_held(const std::string& owner) override { return inventories.holds(owner); }
    std::optional<InventorySnapshot> remove_crate(const aoc::net::CarriedCrateDropRequest& request,
                                                  bool commit_gate) override {
        if (transient_throw_before) throw std::bad_alloc{};
        if (removal_throws_unknown) throw 42;
        std::optional<InventorySnapshot> after;
        // The item ledger books the removal as a crate drop.
        const auto remove = [&] {
            after = repository.with_reason({aoc::storage::pg::ItemReason::CrateDrop}, [&] {
                return service.remove_item(request.owner_id, request.class_name, kBackpackStorage.capacity,
                                           request.item.id);
            });
        };
        if (!commit_gate) {
            remove();
        } else {
            // The row is the removal's companion: both commit, or neither -- whatever the answer of the COMMIT is.
            const auto lay_row = [&] {
                if (lays_row && !repository.durable.equipment.contains(EquipSlot::CargoHold)) row_owner = request.owner_id;
            };
            try {
                repository.with_companion(
                    [&](aoc::storage::pg::Session& session) { repository.lock_commit(session, request.owner_id); }, remove);
            } catch (...) {
                lay_row();
                throw;
            }
            lay_row();
        }
        if (transient_throw_after) throw std::bad_alloc{};
        return after;
    }
    InstanceRead reread_held(const aoc::net::CarriedCrateDropRequest& request) override {
        return inventories.reread_instance(request.owner_id, request.item.id);
    }
    InstanceRead reread_durable(const aoc::net::CarriedCrateDropRequest& request) override {
        auto read = repository.reread_instance(request.owner_id, request.item.id);
        // The registry is one table of instances: the ground row registers the crate as the bags did, though it is off the back.
        read.second = read.second || !row_owner.empty() || foreign_registration;
        return read;
    }
    bool registered_as_ground_row(const aoc::net::CarriedCrateDropRequest& request) override {
        ++ground_row_asks;
        return row_owner == request.owner_id;
    }
    bool nothing_committed(const std::exception& failure) override {
        return aoc::net::CharacterPersistence::nothing_committed(failure);
    }
    bool stale_revision(const std::exception& failure) override {
        const auto* database = dynamic_cast<const DatabaseError*>(&failure);
        return database && database->is(aoc::storage::pg::kStaleRevision);
    }
    std::optional<InventorySnapshot> inventory(const std::string& owner) override { return inventories.load(owner); }
    aoc::net::CarriedCrateBlock allocate_crate_block(const ItemInstance& crate) override {
        const auto key = fmt::format("dropped-crate:{}:{}", crate.id, ++crate_guid_blocks_);
        if (allocation_throws) throw std::bad_alloc{};
        aoc::protocol::PlayerNetGuidBlock block;
        ++allocated;
        if (!invalid_block) block.base = 0x1000000 + (allocated * 256);
        return {key, block};
    }
    bool in_world(const std::string& id) override { return character_states_.find(id).has_value(); }
    bool death_drops_crate() override { return settings.death_drops_crate; }
    std::optional<double> ground(double, double) override {
        if (ground_throws_unknown) throw 7;
        return landscape_z;
    }
    std::vector<double> structure_floors(double, double) override { return {}; }
    std::string crate_label(const ItemInstance& item) override { return item.id; }

    aoc::world::DroppedCrate& add_dropped_crate(const ItemInstance& item, const std::string& owner,
                                               const std::string& name, const aoc::world::CrateLanding& landing,
                                               const aoc::protocol::PlayerNetGuidBlock& block, const std::string& key,
                                               const std::string& = {}) {
        aoc::world::DroppedCrate crate;
        crate.item = item;
        crate.dropped_by_id = owner;
        crate.dropped_by_name = name;
        crate.landing = landing;
        crate.actor.ObjectId = block.base;
        crate.guid_key = key;
        return dropped_crates_.add(std::move(crate));
    }

    // GameServer::settle_death_crate's call: the snapshot of the character on the connection, where the
    // server last had them, then the transfer's death drop.
    void settle(bool reviving = false) {
        const auto state = character_states_.snapshot("connection");
        if (!state) return;
        transfer_.settle_death({"connection", state->identity.id, state->identity.name, state->identity.class_name,
                                state->dead, state->died_at,
                                client.position_current ? client.position_current : client.position_last_saved,
                                client.facing_deg},
                               client.crate_drop, reviving);
    }
    // forget_connection_locked notes the departure, then the character leaves the world.
    void depart() {
        const auto state = character_states_.snapshot("connection");
        if (state && client.position_current)
            transfer_.depart({state->identity.id, state->identity.name, state->identity.class_name,
                              *client.position_current, client.facing_deg});
        character_states_.connected = false;
    }
    size_t departing() const { return transfer_.departing(); }
    // tick_dropped_crates' order: the component, transient releases, then departures.
    void crate_tick(int seconds) {
        const auto now = Clock::now() + std::chrono::seconds(seconds);
        carried_crate_drop_.tick(now);
        inventories.finish_releases();
        transfer_.drop_departed(now);
    }
    // The single ground crate is the original, laid down at `landing` by a logout (not a death).
    void logout_drop_at(const aoc::world::CrateLanding& landing, const std::string& scene) const {
        check(!on_back() && dropped_crates_.size() == 1, scene + ": the original crate is on the ground exactly once");
        const auto& crate = dropped_crates_.all().begin()->second;
        check(crate.item == original() && crate.dropped_by_id == "carrier" && !crate.died,
              scene + ": ground keeps identity, content and logout provenance");
        check(crate.landing.spawn == landing.spawn && crate.landing.rest == landing.rest,
              scene + ": the crate lands where the carrier logged out");
    }
    void retry_now() {
        client.crate_drop.death.retry_at = Clock::time_point{};
        settle();
    }
    InventorySnapshot owned_inventory() const {
        return inventories.holds("carrier") ? *inventories.load("carrier") : repository.durable;
    }
    bool on_back() const { return owned_inventory().equipment.contains(EquipSlot::CargoHold); }
    void exactly_one_original(const std::string& scene) const {
        const size_t copies = (on_back() ? 1 : 0) + dropped_crates_.size();
        check(copies == 1, scene + ": the original crate is present exactly once on the back or ground");
        if (on_back()) check(owned_inventory().equipment.at(EquipSlot::CargoHold) == original(), scene + ": back retains identity and content");
        for (const auto& [serial, crate] : dropped_crates_.all()) {
            check(crate.item == original(), scene + ": ground retains instance, variant, quantity, creation, CrateGuid and node");
            check(crate.died && crate.dropped_by_id == "carrier", scene + ": ground retains death and carrier provenance");
        }
    }
};
} // namespace

int main() {
    unsigned failed = 0, scenes = 0, pins = 0;
    // A scene or a pin that fails, or throws anything, is reported by its kind, number and name; the others still run.
    const auto run = [&](const char* kind, unsigned& number, const char* name, const std::function<void()>& body) {
        ++number;
        try { body(); std::cout << "[ok] " << kind << ' ' << number << ": " << name << '\n'; }
        catch (const std::exception& error) {
            ++failed;
            std::cerr << "[FAIL] " << kind << ' ' << number << ": " << name << ": " << error.what() << '\n';
        }
        catch (...) {
            ++failed;
            std::cerr << "[FAIL] " << kind << ' ' << number << ": " << name << ": threw something that is no std::exception\n";
        }
    };
    const auto scene = [&](const char* name, const std::function<void()>& body) { run("scene", scenes, name, body); };
    const auto pin = [&](const char* name, const std::function<void()>& body) { run("pin", pins, name, body); };
    scene("successful death and repeated settlement", [] {
        Driver driver;
        driver.client.crate_drop.drop_due = Clock::now();  // a General_DropCrate in flight
        driver.settle(); driver.settle(); driver.retry_now();
        driver.exactly_one_original("successful death");
        check(!driver.on_back() && driver.dropped_crates_.size() == 1 && driver.repository.saves == 1,
              "repeated settlement neither removes nor publishes the crate twice");
        check(!driver.client.crate_drop.drop_due, "a General_DropCrate in flight dies with its user");
        check(driver.repository.gated == 1, "the durable removal holds the commit gate its read-back waits on");
        check(driver.client.crate_drop.death.settled_for == driver.character_states_.value.died_at, "the death is settled");
    });
    scene("definite refusal preserves back before retry", [] {
        Driver driver;
        driver.repository.next_fault = Repository::Fault::Refused;
        driver.settle();
        driver.exactly_one_original("definite refusal");
        check(driver.on_back() && driver.dropped_crates_.empty(), "a rejected removal publishes nothing");
        check(!driver.client.crate_drop.death.settled_for, "a rejected death drop remains unsettled");
        driver.retry_now();
        driver.exactly_one_original("refusal then retry");
        check(!driver.on_back() && driver.dropped_crates_.size() == 1, "retry drops the retained crate");
    });
    scene("transport failure before commit preserves crate", [] {
        Driver driver;
        driver.repository.next_fault = Repository::Fault::UnknownBeforeCommit;
        driver.settle();
        driver.exactly_one_original("uncommitted transport failure");
        check(driver.on_back(), "an uncommitted removal does not publish a ground duplicate");
        driver.retry_now();
        driver.exactly_one_original("uncommitted then retry");
    });
    scene("committed removal with lost response survives retry and NoCrate", [] {
        Driver driver;
        driver.repository.next_fault = Repository::Fault::UnknownAfterCommit;
        driver.settle();
        // The real repository keeps its pre-commit cache on a transport error. The next
        // removal gets AR002 and resyncs; the following death pass reads an empty back.
        driver.retry_now(); driver.retry_now();
        driver.exactly_one_original("committed removal with lost response");
        check(!driver.on_back() && driver.dropped_crates_.size() == 1, "the committed removal produces its original ground crate");
        driver.retry_now();
        driver.exactly_one_original("settled after reconciliation");
    });
    scene("unavailable reread defers then preserves committed crate", [] {
        Driver driver;
        driver.repository.next_fault = Repository::Fault::UnknownAfterCommit;
        driver.repository.reads_unavailable = true;
        driver.settle(); driver.retry_now(); driver.retry_now();
        check(!driver.client.crate_drop.death.settled_for, "an unread outcome must not settle as NoCrate");
        check(driver.dropped_crates_.empty(), "an unread outcome must not publish an unproved ground duplicate");
        driver.repository.reads_unavailable = false;
        driver.retry_now(); driver.retry_now();
        driver.exactly_one_original("reread recovered after commit");
    });
    scene("connection and backend errors after commit preserve crate", [] {
        for (const std::string state : {"08006", "57P01", "58030", "XX000"}) {
            Driver driver;
            driver.repository.next_fault = Repository::Fault::UnknownAfterCommit;
            driver.repository.transport_sqlstate = state;
            driver.settle(); driver.retry_now();
            driver.exactly_one_original("committed error " + state);
            check(driver.dropped_crates_.size() == 1 && driver.repository.saves == 1,
                  "ambiguous SQLSTATE is reconciled without a repeated removal");
        }
    });
    scene("revived carrier and reset client reconcile original pending death", [] {
        Driver driver;
        driver.repository.next_fault = Repository::Fault::UnknownAfterCommit;
        driver.repository.reads_unavailable = true;
        const auto original_landing = aoc::world::death_crate_landing(*driver.client.position_current, driver.client.facing_deg, std::nullopt);
        driver.settle();
        check(driver.carried_crate_drop_.pending("carrier"), "unread committed removal remains pending");
        driver.client = ClientState{};
        driver.client.crate_drop.drop_due = Clock::now();  // a General_DropCrate in flight
        driver.character_states_.value.dead = false;
        driver.repository.reads_unavailable = false;
        driver.settle(); driver.settle();
        driver.exactly_one_original("revived/reset pending death");
        check(!driver.client.crate_drop.drop_due, "the reconciled pending death ends a General_DropCrate in flight");
        check(driver.dropped_crates_.size() == 1 && driver.repository.saves == 1 && driver.allocated == 1,
              "pending reconciliation precedes Alive and does not need a new allocation");
        check(driver.dropped_crates_.all().begin()->second.landing.spawn == original_landing.spawn &&
              driver.dropped_crates_.all().begin()->second.landing.rest == original_landing.rest,
              "reset or revival cannot move the original death drop");
    });
    scene("server-owned pending transfer survives disconnected character state", [] {
        Driver driver;
        driver.repository.next_fault = Repository::Fault::UnknownAfterCommit;
        driver.repository.reads_unavailable = true;
        driver.settle();
        check(driver.carried_crate_drop_.pending("carrier"), "unread committed transfer is retained");
        driver.client = ClientState{};
        driver.character_states_.connected = false;
        driver.repository.reads_unavailable = false;
        // Exercise the independent component tick, with no connection or pawn
        // snapshot; actual GameServer scheduling is validated by its build.
        driver.carried_crate_drop_.tick(Clock::now() + std::chrono::seconds(2));
        driver.carried_crate_drop_.tick(Clock::now() + std::chrono::seconds(3));
        driver.exactly_one_original("disconnected pending death");
        check(driver.dropped_crates_.size() == 1 && driver.repository.saves == 1 && driver.allocated == 1,
              "independent retry completes the original transfer exactly once");
    });
    scene("ordinary write cannot erase uncertain removal proof", [] {
        Driver driver;
        driver.repository.next_fault = Repository::Fault::UnknownAfterCommit;
        driver.repository.reads_unavailable = true;
        driver.settle();
        check(driver.carried_crate_drop_.pending("carrier"), "lost reply and unread storage leave pending intent");
        driver.character_states_.value.dead = false;
        driver.repository.reads_unavailable = false;
        bool refused = false;
        try {
            InventorySession loot(driver.catalog, driver.inventories, "carrier", "Fighter", 8);
            loot.grant_item(0, ItemInstance{"99990000111122223333444455556666", {0x1001, 0}, ItemCreationState{1, 95, 1000}, 1});
        } catch (const std::logic_error&) { refused = true; }
        check(refused, "ordinary inventory write must wait for unknown crate removal reconciliation");
        check(driver.repository.durable.revision == 8 && driver.repository.saves == 1,
              "attempted loot cannot advance the exact removal proof");
        driver.inventories.hold("unrelated");
        InventorySession other(driver.catalog, driver.inventories, "unrelated", "Fighter", 8);
        other.grant_item(0, ItemInstance{"88880000111122223333444455556666", {0x1001, 0}, ItemCreationState{1, 95, 1000}, 1});
        check(driver.inventories.load("unrelated")->backpack.size() == 1, "unrelated owner writes remain available");
        driver.character_states_.connected = false;
        driver.carried_crate_drop_.tick(Clock::now() + std::chrono::seconds(2));
        driver.carried_crate_drop_.tick(Clock::now() + std::chrono::seconds(3));
        driver.exactly_one_original("later write refused then disconnected recovery");
        check(!driver.carried_crate_drop_.pending("carrier") && driver.dropped_crates_.size() == 1,
              "recovery publishes original once and releases owner write barrier");
        InventorySession loot(driver.catalog, driver.inventories, "carrier", "Fighter", 8);
        loot.grant_item(0, ItemInstance{"99990000111122223333444455556666", {0x1001, 0}, ItemCreationState{1, 95, 1000}, 1});
        check(driver.repository.durable.backpack.at(0).id == "99990000111122223333444455556666", "normal owner writes resume after recovery");
    });
    scene("no commit write barrier clears after proven refusal", [] {
        Driver driver;
        driver.repository.next_fault = Repository::Fault::UnknownBeforeCommit;
        driver.repository.reads_unavailable = true;
        driver.settle();
        check(driver.carried_crate_drop_.writes_blocked("carrier"), "unread noncommit pins owner writes");
        driver.repository.reads_unavailable = false;
        driver.character_states_.value.dead = false;
        driver.carried_crate_drop_.tick(Clock::now() + std::chrono::seconds(2));
        driver.exactly_one_original("no commit recovery");
        check(!driver.carried_crate_drop_.writes_blocked("carrier") && driver.dropped_crates_.size() == 0,
              "proven noncommit releases guard without ground copy");
        InventorySession loot(driver.catalog, driver.inventories, "carrier", "Fighter", 8);
        loot.grant_item(0, ItemInstance{"99990000111122223333444455556666", {0x1001, 0}, ItemCreationState{1, 95, 1000}, 1});
        check(driver.inventories.load("carrier")->backpack.size() == 1, "normal writes resume after noncommit");
    });
    scene("transient uncertain save resolves exact ownership", [] {
        for (const bool committed : {false, true}) {
            Driver driver;
            driver.inventories.hold("carrier");
            driver.inventories.save(driver.repository.durable);
            driver.repository.durable.equipment.clear(); // bot has no durable crate
            driver.transient_throw_before = !committed;
            driver.transient_throw_after = committed;
            driver.transient_unread = true;
            driver.settle();
            check(driver.carried_crate_drop_.writes_blocked("carrier"), "transient unknown pins owner proof");
            check(driver.repository.saves == 0, "bot save never touches durable repository");
            check(driver.repository.gated == 0, "a memory-held removal takes no database commit gate");
            driver.character_states_.value.dead = false;
            driver.transient_unread = false;
            driver.carried_crate_drop_.tick(Clock::now() + std::chrono::seconds(2));
            driver.carried_crate_drop_.tick(Clock::now() + std::chrono::seconds(3));
            driver.exactly_one_original("transient uncertainty recovered");
            check(!driver.carried_crate_drop_.pending("carrier") && driver.dropped_crates_.size() == (committed ? 1 : 0),
                  "transient exact proof settles once without duplicate");
            if (!committed) {
                driver.transient_throw_before = false;
                driver.character_states_.value.dead = true;
                driver.retry_now();
                check(driver.dropped_crates_.size() == 1, "subsequent bot death can drop original after noncommit");
            }
        }
    });
    scene("ordinary disconnect lays the carried crate where the carrier stood", [] {
        Driver driver;
        driver.character_states_.value.dead = false;
        const auto landing = aoc::world::crate_landing(*driver.client.position_current, driver.client.facing_deg);
        driver.depart();
        check(driver.departing() == 1, "an ordinary departure is queued");
        driver.crate_tick(1);
        driver.logout_drop_at(landing, "ordinary disconnect");
        check(driver.departing() == 0 && driver.repository.saves == 1, "an ordinary departure is laid down once");
    });
    scene("a logout lays the crate on the floor where the carrier stood, by the death's rule", [] {
        // Left from a jump: the landscape is 1 m under their feet, so the crate is laid on it and does not hang in the air (#646).
        Driver driver;
        driver.character_states_.value.dead = false;
        driver.landscape_z = aoc::world::death_crate_feet_z((*driver.client.position_current)[2]) - 100;
        const auto landing = aoc::world::death_crate_landing(*driver.client.position_current, driver.client.facing_deg, driver.landscape_z);
        check(landing.spawn[2] != aoc::world::crate_landing(*driver.client.position_current, driver.client.facing_deg).spawn[2],
              "the floor moves the crate: otherwise this scene proves nothing");
        driver.depart();
        driver.crate_tick(1);
        driver.logout_drop_at(landing, "logout over a floor");
    });
    scene("unread noncommit across disconnect completes the logout drop", [] {
        Driver driver;
        driver.repository.next_fault = Repository::Fault::UnknownBeforeCommit;
        driver.repository.reads_unavailable = true;
        driver.settle();
        check(driver.carried_crate_drop_.pending("carrier"), "unread noncommitted removal remains pending");
        driver.character_states_.value.dead = false;
        driver.client.position_current = std::array<double, 3>{3000, -4000, 5000};
        driver.client.facing_deg = 90;
        const auto landing = aoc::world::crate_landing(*driver.client.position_current, driver.client.facing_deg);
        driver.depart();
        driver.crate_tick(2); driver.crate_tick(3);
        check(driver.carried_crate_drop_.pending("carrier") && driver.dropped_crates_.empty() && driver.on_back(),
              "an unread outcome neither publishes nor forgets the carried crate");
        check(driver.departing() == 1, "the departure waits for the unresolved transfer");
        driver.repository.reads_unavailable = false;
        driver.crate_tick(4);
        driver.logout_drop_at(landing, "noncommit recovered after disconnect");
        check(!driver.carried_crate_drop_.pending("carrier") && driver.departing() == 0 &&
              driver.repository.saves == 2 && driver.allocated == 2,
              "proven noncommit then one logout removal and one publication");
        driver.crate_tick(5);
        driver.logout_drop_at(landing, "settled logout");
    });
    scene("unread committed removal across disconnect publishes once", [] {
        Driver driver;
        driver.repository.next_fault = Repository::Fault::UnknownAfterCommit;
        driver.repository.reads_unavailable = true;
        driver.settle();
        driver.character_states_.value.dead = false;
        driver.depart();
        driver.crate_tick(2);
        check(driver.dropped_crates_.empty() && driver.carried_crate_drop_.pending("carrier"),
              "an unread commit publishes nothing yet");
        driver.repository.reads_unavailable = false;
        driver.crate_tick(3); driver.crate_tick(4);
        driver.exactly_one_original("committed recovery after disconnect");
        check(driver.dropped_crates_.size() == 1 && driver.repository.saves == 1 && driver.allocated == 1 &&
              driver.departing() == 0,
              "the committed death crate is the only ground crate: no second removal or publication");
    });
    scene("relog before the deferred departure resolves drops nothing", [] {
        Driver driver;
        driver.repository.next_fault = Repository::Fault::UnknownBeforeCommit;
        driver.repository.reads_unavailable = true;
        driver.settle();
        driver.character_states_.value.dead = false;
        driver.depart();
        driver.crate_tick(2);
        driver.character_states_.connected = true; // back in the world on a new connection
        driver.repository.reads_unavailable = false;
        driver.crate_tick(3);
        driver.exactly_one_original("relog during pending departure");
        check(driver.on_back() && driver.dropped_crates_.empty() && driver.departing() == 0 &&
              driver.repository.saves == 1,
              "a carrier back in the world keeps the crate, as a relog does");
    });
    scene("unread noncommit of the logout drop itself still lays the crate down", [] {
        Driver driver;
        driver.character_states_.value.dead = false;
        const auto landing = aoc::world::crate_landing(*driver.client.position_current, driver.client.facing_deg);
        driver.depart();
        driver.repository.next_fault = Repository::Fault::UnknownBeforeCommit;
        driver.repository.reads_unavailable = true;
        driver.crate_tick(1);
        check(driver.carried_crate_drop_.pending("carrier") && driver.dropped_crates_.empty() && driver.on_back(),
              "the logout removal's unread outcome publishes nothing");
        check(driver.departing() == 1, "the departure waits for its own unresolved removal");
        driver.repository.reads_unavailable = false;
        driver.crate_tick(2);
        driver.logout_drop_at(landing, "logout noncommit recovered");
        check(!driver.carried_crate_drop_.pending("carrier") && driver.departing() == 0 &&
              driver.repository.saves == 2 && driver.allocated == 2,
              "proven noncommit then one more logout removal and one publication");
    });
    scene("unread commit of the logout drop itself publishes once", [] {
        Driver driver;
        driver.character_states_.value.dead = false;
        const auto landing = aoc::world::crate_landing(*driver.client.position_current, driver.client.facing_deg);
        driver.depart();
        driver.repository.next_fault = Repository::Fault::UnknownAfterCommit;
        driver.repository.reads_unavailable = true;
        driver.crate_tick(1);
        check(driver.carried_crate_drop_.pending("carrier") && driver.dropped_crates_.empty(),
              "an unread logout commit publishes nothing yet");
        driver.repository.reads_unavailable = false;
        driver.crate_tick(2); driver.crate_tick(3);
        driver.logout_drop_at(landing, "logout commit recovered");
        check(driver.departing() == 0 && driver.repository.saves == 1 && driver.allocated == 1,
              "the committed logout crate is the only ground crate: no second removal or publication");
    });
    scene("relog while the logout drop's own outcome is unread drops nothing", [] {
        Driver driver;
        driver.character_states_.value.dead = false;
        driver.depart();
        driver.repository.next_fault = Repository::Fault::UnknownBeforeCommit;
        driver.repository.reads_unavailable = true;
        driver.crate_tick(1);
        driver.character_states_.connected = true; // back in the world on a new connection
        driver.repository.reads_unavailable = false;
        driver.crate_tick(2);
        check(driver.on_back() && driver.dropped_crates_.empty() && driver.departing() == 0 &&
              !driver.carried_crate_drop_.pending("carrier") && driver.repository.saves == 1,
              "a carrier back in the world keeps the crate after a proven noncommit");
    });
    scene("a logout drop proven uncommitted in the same tick is tried again", [] {
        Driver driver;
        driver.character_states_.value.dead = false;
        const auto landing = aoc::world::crate_landing(*driver.client.position_current, driver.client.facing_deg);
        driver.depart();
        // The removal's reply is lost and the reread at once proves no commit.
        driver.repository.next_fault = Repository::Fault::UnknownBeforeCommit;
        driver.crate_tick(1);
        check(driver.on_back() && driver.dropped_crates_.empty() && !driver.carried_crate_drop_.pending("carrier"),
              "a proven noncommit leaves the crate on the back");
        check(driver.departing() == 1, "the departure is kept for another try");
        driver.crate_tick(1);
        check(driver.on_back() && driver.repository.saves == 1, "the next try waits the retry interval");
        driver.crate_tick(3);
        driver.logout_drop_at(landing, "logout retried after a proven noncommit");
        check(driver.departing() == 0 && driver.repository.saves == 2 && driver.allocated == 2,
              "one more removal and one publication");
    });
    scene("a logout drop refused by another writer's revision is tried again", [] {
        Driver driver;
        driver.character_states_.value.dead = false;
        const auto landing = aoc::world::crate_landing(*driver.client.position_current, driver.client.facing_deg);
        driver.depart();
        driver.repository.next_fault = Repository::Fault::Stale;
        driver.crate_tick(1);
        check(driver.on_back() && driver.dropped_crates_.empty() && !driver.carried_crate_drop_.pending("carrier"),
              "a stale revision commits nothing");
        check(driver.departing() == 1, "the departure is kept for another try");
        driver.crate_tick(3);
        driver.logout_drop_at(landing, "logout retried after a stale revision");
        check(driver.departing() == 0 && driver.repository.saves == 2,
              "one more removal and one publication");
    });
    scene("a definite refusal of a logout drop is not retried", [] {
        Driver driver;
        driver.character_states_.value.dead = false;
        driver.depart();
        driver.repository.next_fault = Repository::Fault::Refused;
        driver.crate_tick(1); driver.crate_tick(3);
        check(driver.on_back() && driver.dropped_crates_.empty() && driver.departing() == 0 &&
              driver.repository.saves == 1, "a refused removal leaves the crate on the back, once");
    });
    scene("a logout drop that throws keeps every departure", [] {
        Driver driver;
        driver.character_states_.value.dead = false;
        const auto landing = aoc::world::crate_landing(*driver.client.position_current, driver.client.facing_deg);
        driver.depart();
        driver.allocation_throws = true;
        driver.crate_tick(1);
        check(driver.on_back() && driver.dropped_crates_.empty() && driver.departing() == 1,
              "the failed try neither drops the crate nor forgets the departure");
        driver.allocation_throws = false;
        driver.crate_tick(3);
        driver.logout_drop_at(landing, "logout retried after a throw");
        check(driver.departing() == 0, "the departure is settled");
    });
    scene("disabled death rule preserves crate", [] {
        Driver driver;
        driver.settings.death_drops_crate = false;
        driver.settle(); driver.retry_now();
        driver.exactly_one_original("disabled death rule");
        check(driver.on_back() && driver.repository.saves == 0 && driver.allocated == 0, "disabled rule changes no ownership");
    });
    scene("a removal that throws no std::exception keeps the transfer pending", [] {
        Driver driver;
        driver.removal_throws_unknown = true;
        driver.repository.reads_unavailable = true;
        driver.settle();
        check(driver.carried_crate_drop_.pending("carrier"), "a removal with no definite outcome is no refusal: the transfer stays pending");
        check(driver.carried_crate_drop_.writes_blocked("carrier"), "the unknown outcome pins owner writes");
        check(driver.on_back() && driver.dropped_crates_.empty() && driver.repository.saves == 0,
              "nothing is published for a removal nobody saw");
        check(!driver.client.crate_drop.death.settled_for, "the death is not settled on an unknown outcome");
        driver.removal_throws_unknown = false;
        driver.repository.reads_unavailable = false;
        driver.carried_crate_drop_.tick(Clock::now() + std::chrono::seconds(2));
        driver.exactly_one_original("unknown removal proven uncommitted");
        check(!driver.carried_crate_drop_.pending("carrier") && driver.on_back() && driver.dropped_crates_.empty(),
              "the read proves the removal never happened and the crate stays on the back");
    });
    scene("a crate with no creation state is refused before a block is allocated", [] {
        Driver driver;
        driver.repository.durable.equipment.at(EquipSlot::CargoHold).creation.reset();
        driver.repository.resync("carrier");
        const auto before = driver.owned_inventory();
        const auto landing = aoc::world::crate_landing(*driver.client.position_current, driver.client.facing_deg);
        std::string why;
        const auto after = driver.transfer_.lay_down("carrier", "Carrier", "Fighter", before, landing, "a test", why);
        check(!after && why == "the crate has no creation state", "a crate with no creation state is refused, with that reason");
        check(driver.allocated == 0, "no NetGUID block is allocated for a crate that cannot be dropped");
        check(!driver.carried_crate_drop_.pending("carrier") && driver.on_back() && driver.repository.saves == 0,
              "a refused crate is not pending and stays on the back");
        driver.settle();
        check(driver.allocated == 0 && driver.on_back() && driver.dropped_crates_.empty() &&
              !driver.carried_crate_drop_.pending("carrier") && driver.repository.saves == 0,
              "a death with such a crate allocates and removes nothing");
        check(!driver.client.crate_drop.death.settled_for, "the death stays unsettled");
    });
    scene("a NetGUID block that is not valid is refused and nothing is pending", [] {
        Driver driver;
        driver.invalid_block = true;
        const auto before = driver.owned_inventory();
        const auto landing = aoc::world::crate_landing(*driver.client.position_current, driver.client.facing_deg);
        std::string why;
        const auto after = driver.transfer_.lay_down("carrier", "Carrier", "Fighter", before, landing, "a test", why);
        check(!after && why == "no NetGUID block for the crate", "an invalid block is refused, with that reason");
        check(!driver.carried_crate_drop_.pending("carrier") && driver.on_back() && driver.dropped_crates_.empty() &&
              driver.repository.saves == 0, "a refused block starts no transfer and removes nothing");
        driver.settle();
        check(!driver.carried_crate_drop_.pending("carrier") && driver.on_back() && driver.repository.saves == 0,
              "a death with no block leaves the crate on the back");
        check(!driver.client.crate_drop.death.settled_for, "the death stays unsettled");
    });
    scene("a death whose sink throws returns and leaves the ledger unsettled", [] {
        Driver driver;
        driver.allocation_throws = true;
        driver.settle();  // settle_death never throws: a crate must not keep a death from being settled
        check(!driver.client.crate_drop.death.settled_for, "a death whose drop threw is not settled");
        check(driver.on_back() && driver.dropped_crates_.empty() && !driver.carried_crate_drop_.pending("carrier") &&
              driver.repository.saves == 0, "nothing was transferred");
        Driver other;
        other.ground_throws_unknown = true;
        other.settle();  // a throw that is no std::exception is held back too
        check(!other.client.crate_drop.death.settled_for && other.on_back() && other.dropped_crates_.empty(),
              "a death whose floor lookup threw something else is not settled either");
        driver.allocation_throws = false;
        driver.retry_now();
        driver.exactly_one_original("death drop after the sink recovered");
        check(!driver.on_back() && driver.client.crate_drop.death.settled_for == driver.character_states_.value.died_at,
              "the next ask drops the crate and settles the death");
    });
    scene("a character that departs twice is dropped once, where they left last", [] {
        Driver driver;
        driver.character_states_.value.dead = false;
        driver.depart();
        driver.character_states_.connected = true;  // back in the world, then out again from somewhere else
        driver.client.position_current = std::array<double, 3>{3000, -4000, 5000};
        driver.client.facing_deg = 90;
        const auto landing = aoc::world::crate_landing(*driver.client.position_current, driver.client.facing_deg);
        driver.depart();
        check(driver.departing() == 1, "the latest departure of a character replaces the earlier one");
        driver.crate_tick(1);
        driver.logout_drop_at(landing, "twice departed");
        check(driver.departing() == 0 && driver.repository.saves == 1 && driver.allocated == 1,
              "one removal and one publication, at the last place they stood");
    });
    scene("a drop that meets a pending transfer retries it and allocates nothing", [] {
        Driver driver;
        driver.repository.next_fault = Repository::Fault::UnknownAfterCommit;
        driver.repository.reads_unavailable = true;
        const auto before = driver.owned_inventory();
        driver.settle();
        check(driver.carried_crate_drop_.pending("carrier"), "unread committed removal remains pending");
        driver.repository.reads_unavailable = false;
        const auto landing = aoc::world::crate_landing(*driver.client.position_current, driver.client.facing_deg);
        std::string why;
        bool try_again = true;
        const auto after = driver.transfer_.lay_down("carrier", "Carrier", "Fighter", before, landing, "a second ask",
                                                     why, true, &try_again);
        check(after.has_value() && !try_again, "the pending transfer's own retry proves the commit");
        check(!driver.carried_crate_drop_.pending("carrier") && driver.dropped_crates_.size() == 1 &&
              driver.repository.saves == 1 && driver.allocated == 1,
              "the first allocation is the one it publishes under: no second block, no second removal");
        driver.exactly_one_original("a drop that met a pending transfer");
    });
    scene("a held owner's removal whose durable registry still names the crate stays pending", [] {
        Driver driver;
        driver.inventories.hold("carrier");
        driver.inventories.save(driver.repository.durable);  // the memory copy has the crate; durable keeps it too
        driver.transient_throw_after = true;  // the memory removal happens, its reply is lost
        driver.transient_unread = true;
        driver.settle();
        check(driver.carried_crate_drop_.pending("carrier"), "a removal with a lost reply and an unread outcome is pending");
        driver.transient_throw_after = false;
        driver.transient_unread = false;
        driver.character_states_.value.dead = false;
        driver.carried_crate_drop_.tick(Clock::now() + std::chrono::seconds(2));
        check(driver.carried_crate_drop_.pending("carrier") && driver.dropped_crates_.empty(),
              "the held read lost the crate but the durable registry names it: not proof of this removal");
        driver.carried_crate_drop_.tick(Clock::now() + std::chrono::seconds(3));
        check(driver.carried_crate_drop_.pending("carrier") && driver.dropped_crates_.empty(),
              "and it stays unproven on the next read");
        driver.repository.durable.equipment.clear();  // the durable registry lets the crate go
        driver.carried_crate_drop_.tick(Clock::now() + std::chrono::seconds(5));
        driver.exactly_one_original("held removal proven by both reads");
        check(!driver.carried_crate_drop_.pending("carrier") && driver.dropped_crates_.size() == 1 &&
              driver.repository.saves == 0, "both reads agree: the crate is published once");
    });
    // ---- The removal's own ground row (#646, migration 190) ----
    // A durable removal writes the crate's row in the transaction that takes it off the back, and the row's insert registers the crate. A drop whose COMMIT answer was lost used to be
    // read back as "registered: another writer's", so it never stood on the ground and the owner's saves stayed blocked; the removal's own row now proves it.
    scene("a lost commit answer: the removal's own ground row proves it, the crate stands and the saves are free", [] {
        Driver driver;
        driver.repository.next_fault = Repository::Fault::UnknownAfterCommit;
        driver.settle();
        check(driver.row_owner == "carrier", "the durable removal wrote its ground row with the removal");
        driver.exactly_one_original("lost commit answer, ground row");
        check(!driver.on_back() && driver.dropped_crates_.size() == 1 && !driver.carried_crate_drop_.pending("carrier") &&
              !driver.carried_crate_drop_.writes_blocked("carrier"),
              "the crate stands on the ground at once, and nothing holds the owner's saves");
        check(driver.repository.saves == 1 && driver.allocated == 1 && driver.ground_row_asks == 1,
              "one removal, one block, and the transfer asked once whether the registration is its own row");
        InventorySession loot(driver.catalog, driver.inventories, "carrier", "Fighter", 8);
        loot.grant_item(0, ItemInstance{"99990000111122223333444455556666", {0x1001, 0}, ItemCreationState{1, 95, 1000}, 1});
        check(driver.repository.durable.backpack.at(0).id == "99990000111122223333444455556666", "the owner's saves resume");
    });
    scene("a publication that failed after the commit is tried again, and the row it wrote proves the removal", [] {
        Driver driver;
        driver.publish_failures = 1;
        driver.settle();
        check(driver.row_owner == "carrier" && !driver.on_back() && driver.dropped_crates_.empty() &&
              driver.carried_crate_drop_.pending("carrier") && driver.carried_crate_drop_.writes_blocked("carrier"),
              "the removal and its row committed, the publication failed: nothing stands yet, the saves are held");
        driver.carried_crate_drop_.tick(Clock::now() + std::chrono::seconds(2));
        driver.exactly_one_original("publication retried over the removal's own row");
        check(!driver.carried_crate_drop_.pending("carrier") && !driver.carried_crate_drop_.writes_blocked("carrier") &&
              driver.dropped_crates_.size() == 1 && driver.repository.saves == 1 && driver.allocated == 1,
              "the retry proves the commit by the row, stands the crate under the first block, and removes nothing again");
    });
    scene("a registration that is not the removal's own row keeps the drop unresolved", [] {
        Driver driver;
        driver.repository.next_fault = Repository::Fault::UnknownAfterCommit;
        driver.lays_row = false;
        driver.foreign_registration = true;  // the crate is registered somewhere else: another writer's
        driver.settle(); driver.retry_now();
        check(driver.carried_crate_drop_.pending("carrier") && driver.carried_crate_drop_.writes_blocked("carrier") &&
              driver.dropped_crates_.empty() && !driver.client.crate_drop.death.settled_for,
              "no ground crate and the saves stay held: a crate registered by another writer is not this removal's");
        check(driver.ground_row_asks >= 1, "the transfer asked, and the answer was no");
        // Another dropper's ground row of the same instance: registered by a row, but not by this owner's.
        driver.foreign_registration = false;
        driver.row_owner = "another-dropper";
        driver.retry_now();
        check(driver.carried_crate_drop_.pending("carrier") && driver.dropped_crates_.empty(), "a row of another dropper's is another writer's too");
        driver.row_owner.clear();  // nothing registers the crate now: the committed removal is the only explanation
        driver.retry_now();
        driver.exactly_one_original("the other registration left");
        check(driver.dropped_crates_.size() == 1 && driver.repository.saves == 1 && !driver.carried_crate_drop_.pending("carrier"),
              "then it is proven and published once, the removal never repeated");
    });
    scene("an uncommitted removal never asks about a ground row", [] {
        Driver driver;
        driver.repository.next_fault = Repository::Fault::UnknownBeforeCommit;
        driver.settle();
        driver.exactly_one_original("uncommitted, the crate still on the back");
        check(driver.on_back() && driver.row_owner.empty() && driver.ground_row_asks == 0,
              "no row was written, and the crate that never left the bags needs none to be proven carried");
    });

    // ---- The pins: what GameServer's crate heads hand the component ----
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto server_function = [&](const char* opening) {
        return function_body(code_of(root / "src/net/game_server/crate_drop.cpp"), opening);
    };
    pin("drop_crate lays the crate down through the transfer's lay_down", [&] {
        contains(server_function("bool GameServer::drop_crate("),
                 "const auto after = carried_crate_transfer_.lay_down(id, who, state->identity.class_name, *inventory, aoc::world::crate_landing(*cs.position_current, cs.facing_deg), via, why);");
    });
    pin("note_departing_carrier notes a departure only with a position, through the transfer's depart, a rider's from the mount", [&] {
        in_order(server_function("GameServer::note_departing_carrier("),
                 {"const auto state = character_states_.snapshot(client_key);",
                  "if (!state || !cs.position_current) return;",
                  "const bool riding = cs.active_mount && cs.active_mount->ridden;",
                  "carried_crate_transfer_.depart({state->identity.id, state->identity.name, state->identity.class_name, riding ? cs.active_mount->where : *cs.position_current, cs.facing_deg});"});
    });
    pin("settle_death_crate builds the dying carrier under a guard, then hands it to settle_death", [&] {
        in_order(server_function("GameServer::settle_death_crate("),
                 {"try {", "const auto state = character_states_.snapshot(client_key);", "if (!state) return;",
                  "dying = aoc::net::DyingCarrier{client_key, state->identity.id,", "} catch (const std::exception& ex) {",
                  "} catch (...) {", "carried_crate_transfer_.settle_death(*dying, cs.crate_drop, reviving);"});
    });
    pin("settle_death_crate puts the carrier where the server last had them", [&] {
        in_order(server_function("GameServer::settle_death_crate("),
                 {"dying = aoc::net::DyingCarrier{client_key,",
                  "state->died_at, cs.position_current ? cs.position_current : cs.position_last_saved, cs.facing_deg};",
                  "carried_crate_transfer_.settle_death("});
    });
    pin("the removal is booked as a crate drop on the item ledger", [&] {
        in_order(server_function("GameServer::remove_carried_crate("),
                 {"postgres_inventory().with_reason({aoc::storage::pg::ItemReason::CrateDrop}, [&] {",
                  "equipment_service().remove_item(request.owner_id, request.class_name, kBackpackStorage.capacity, request.item.id);"});
    });
    pin("a durable removal holds the commit gate its read-back waits on, then writes the crate's row, in one transaction with the removal", [&] {
        // The row is the companion of the removal (the lock first, as the ashes' companion takes it, then the row), the
        // removal runs under it: one transaction. A memory-only owner's removal (no `commit_gate`) has no row and no companion.
        in_order(server_function("GameServer::remove_carried_crate("),
                 {"if (!commit_gate) { take_off_back(); return after; }",
                  "auto dropped = build_dropped_crate(request.item, request.owner_id, request.name, request.landing, request.allocation, request.guid_key, std::string(), request.died, true);",
                  "postgres_inventory().with_companion(",
                  "postgres_inventory().lock_commit(session, request.owner_id);",
                  "crate_ground_relay_.lay_row(session, dropped);",
                  "}, take_off_back);"});
    });
    pin("the removal puts nothing on the ground: the crate stands only when it is published", [&] {
        const auto removal = server_function("GameServer::remove_carried_crate(");
        check(removal.find("dropped_crates_") == std::string::npos && removal.find("allocate_crate_block") == std::string::npos,
              "remove_carried_crate touches the ground or the NetGUID blocks");
    });
    pin("the transfer's failure classifier is CharacterPersistence::nothing_committed", [&] {
        contains(server_function("GameServer::CarriedCrateTransferRelay::nothing_committed("),
                 "return aoc::net::CharacterPersistence::nothing_committed(failure);");
    });
    pin("the transfer's stale revision is a DatabaseError with kStaleRevision", [&] {
        in_order(server_function("GameServer::CarriedCrateTransferRelay::stale_revision("),
                 {"dynamic_cast<const aoc::storage::pg::DatabaseError*>(&failure);",
                  "return database && database->is(aoc::storage::pg::kStaleRevision);"});
    });
    pin("the drop relay's removal goes to the transfer", [&] {
        contains(server_function("GameServer::CarriedCrateDropRelay::remove_carried("),
                 "return server.carried_crate_transfer_.remove(request);");
    });
    pin("the drop relay's read goes to the transfer", [&] {
        contains(server_function("GameServer::CarriedCrateDropRelay::reread_carried("),
                 "return server.carried_crate_transfer_.reread(request);");
    });
    pin("a published crate keeps whether its carrier died, and stands on its row's clock", [&] {
        // The row the removal wrote is read, not made again: its drop is what the expiry deletes it by, its seconds left the deadline.
        in_order(server_function("GameServer::publish_carried_crate("),
                 {"const bool stored_bags = !crate_ground_relay_.bags_are_memory_only(request.owner_id);", "if (stored_bags) row = crate_ground_relay_.find_row(request.item.id);",
                  "auto dropped = build_dropped_crate(request.item, request.owner_id, request.name, request.landing, request.allocation, request.guid_key, std::string(), request.died, row.has_value());",
                  "dropped.row_dropped_at = row->crate.row_dropped_at;",
                  "dropped.expires_at = aoc::net::CrateGround::deadline(std::chrono::steady_clock::now(), row->remaining_seconds);",
                  "dropped_crates_.add(std::move(dropped));", "return true;"});
    });
    pin("tick_dropped_crates ticks the drop, then the transient releases, then the departures", [&] {
        in_order(server_function("GameServer::tick_dropped_crates()"),
                 {"carried_crate_drop_.tick(now);", "transient_inventories_->finish_releases();", "carried_crate_transfer_.drop_departed(now);"});
    });
    pin("the transfer is declared after the drop and the relay it is built from", [&] {
        // carried_crate_transfer_ holds references to both: a member declared after it is not yet constructed when it binds.
        in_order(source_pins::squash(code_of(root / "src/net/game_server/crate_drop.inl")),
                 {"aoc::net::CarriedCrateDrop carried_crate_drop_{carried_crate_drop_relay_};",
                  "CarriedCrateTransferRelay carried_crate_transfer_relay_{*this};",
                  "aoc::net::CarriedCrateTransfer carried_crate_transfer_{carried_crate_drop_, carried_crate_transfer_relay_};"});
    });
    if (failed) std::cerr << "test_death_crate_unknown_outcome: " << failed << " scene(s) or pin(s) failed\n";
    return failed ? 1 : 0;
}
