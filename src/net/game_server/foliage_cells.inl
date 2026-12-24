// Included inside GameServer. World foliage cells: one AIntrepidStateIFA
// actor per cell (design/foliage-cells.json, docs/gathering-wire.md
// "AIntrepidStateIFA open"), opened per connection the way the monster
// population is -- a channel this connection took when it came in range,
// closed 1.25x the open radius out. Before this, nothing here opened one of
// these actors at all, which is why the client never drew an "F Interact"
// prompt over a tree (a live memory probe: FoliageStateActorLookup=0 while
// FoliageActorLookup=21).
//
// One actor per cell, minted once at startup like the monster population;
// what varies per connection is only whether it is currently open.

/// foliage_cells catalog, owned by DesignLibrary (src/net/design_library.h).
const aoc::world::FoliageCellCatalog& foliage_cell_catalog() { return catalogs_.foliage_cells(config_.design_directory); }

struct FoliageCellActor {
    aoc::world::FoliageCell cell;
    aoc::protocol::emit::FIntrepidNetworkGUID actor;
    // One live `FoliageComponentState` per `cell.components` entry, index-
    // aligned -- the (cell, component) -> state ownership the net layer
    // holds (docs/gathering-wire.md "Depletion on the wire"); `world/` only
    // names the type and its methods (`src/world/gathering/foliage_cells.h`).
    std::vector<aoc::world::FoliageComponentState> component_state;
    // A settlement-centre actor (node_foliage.inl): the node it belongs to,
    // 0 for a world cell; `retired` once the node's level changed and a new
    // actor took its place -- kept until every view of it is destroyed.
    int64_t node = 0;
    bool retired = false;
    // The node's yaw, which its open carries (FoliageCellOpenFields::yaw_deg).
    std::optional<double> yaw_deg;
    // The key of this actor's NetGUID block, given back when the actor is forgotten.
    std::string guid_key;
};
std::map<uint64_t, FoliageCellActor> foliage_cell_actors_;
// Sparse index of cells holding at least one timed/regrowing FoliageComponentState:
// replaces the 3,886-cell / 44,172-component full scan on every 100 ms tick and season flip.
aoc::world::FoliageRegrowthIndex foliage_regrowth_index_;
void track_foliage_regrowth(uint64_t actor) { foliage_regrowth_index_.track(actor); }
// The cells by where they stand (`foliage_cells_near`). A cell never moves, so this is built once and again only
// after `foliage_cell_actors_` changed (`foliage_cell_grid_stale`: a settlement's actors come and go) or the radius
// did.
std::unordered_map<uint64_t, std::vector<uint64_t>> foliage_cell_grid_;
bool foliage_cell_grid_built_ = false;
double foliage_cell_grid_cm_ = 0, foliage_cell_grid_radius_ = 0;
void foliage_cell_grid_stale() { foliage_cell_grid_built_ = false; }
bool foliage_cells_initialized_ = false;
std::chrono::steady_clock::time_point foliage_cells_next_tick_{};
std::chrono::steady_clock::time_point foliage_prune_next_{};

// The season (and day or night) the regrowing spots' countdowns run at (docs/seasons.md): the world clock's, read
// when a spot is harvested and once a foliage tick. When it changed since the last read, every regrowing spot's
// remaining time is rescaled to the new rate of the state it is in (GatheringCatalog::rescale_timers), so a spot
// depleted in Winter and still empty at the flip counts the rest in Spring's time. The first read has nothing to
// rescale: depletion is not persisted. Harvests use this value, not a fresh read, so one made just after a flip is
// not scaled twice.
std::optional<aoc::world::SeasonTime> foliage_season_;
aoc::world::SeasonTime foliage_season() {
    const auto now_season = world_season_now();
    if (foliage_season_ && !(*foliage_season_ == now_season)) {
        const double now = synchronized_seconds();
        const auto& catalog = gathering_catalog();
        foliage_regrowth_index_.for_each_tracked([&](uint64_t actor) {
            const auto found = foliage_cell_actors_.find(actor);
            if (found == foliage_cell_actors_.end()) return;
            auto& entry = found->second;
            for (size_t i = 0; i < entry.component_state.size(); ++i) {
                auto& state = entry.component_state[i];
                const auto& component = entry.cell.components[i];
                if (!state.timed() || !component.dde_record_id) continue;
                catalog.rescale_timers(state, *component.dde_record_id, *foliage_season_, now_season, now);
            }
        });
        spdlog::info("[Seasons] The foliage season is now {} ({}): regrowing spots count down at its rate",
                     aoc::world::season_name(now_season.season), now_season.day ? "day" : "night");
    }
    foliage_season_ = now_season;
    return now_season;
}

// The draw that spreads each regrowth stage over 0.8-1.2 of its duration (aoc::world::foliage_stage_seconds), as
// the client's rand() in protocol-ref.
std::mt19937_64 foliage_dice_{aoc::util::random_seed64()};
double foliage_spread() { return std::uniform_real_distribution<double>(0.0, 1.0)(foliage_dice_); }

// The dirty-reopen shape, an env-switchable fallback if a live probe finds
// the default wrong (docs/gathering-wire.md "Depletion on the wire" decision
// #3): (a) `NoExportDelta` [default], retail's own evidenced shape -- the
// channel closes with Dormancy after every open, and a dirty view reopens
// with a no-export delta since its own `client_keys`; (b) `ExportDelta`, the
// same delta but re-exporting the class, in case a client that forgot it
// needs it again on a dormant-channel reopen; (c) `FreshReopen`, the known-
// working *pre-dormancy* shape -- the channel stays open after the first
// open (no close at all) and a dirty view closes with reason 7, then does a
// whole fresh open (BaseKey 0, exports), the same as its first one; (d)
// `NoDormancy`, the A/B baseline: channels stay open exactly as they did
// before the dormancy lifecycle existed, and a dirty view is never acted on
// at all -- depletion is invisible, but harvesting itself has to keep
// working regardless of which of (a)-(c) turns out wrong.
enum class FoliageReopenMode { NoExportDelta, ExportDelta, FreshReopen, NoDormancy };

// Read once, from `AOC_FOLIAGE_REOPEN_MODE` (a|b|c|d, case-insensitive,
// default a) via dev_settings (config/dev_settings.h) -- a live probe flips
// this without a rebuild. Not a compile-time constant any more: the live
// session that found the paused-bit bug needed to try more than one shape in
// the same binary.
FoliageReopenMode foliage_reopen_mode() {
    static const FoliageReopenMode mode = [] {
        switch (aoc::config::dev_settings::choice("AOC_FOLIAGE_REOPEN_MODE")[0]) {
        case 'b': return FoliageReopenMode::ExportDelta;
        case 'c': return FoliageReopenMode::FreshReopen;
        case 'd': return FoliageReopenMode::NoDormancy;
        default: return FoliageReopenMode::NoExportDelta;
        }
    }();
    return mode;
}

// Whether an open under `mode` closes afterward at all: only the two delta
// modes do (Dormancy, the evidenced shape); (c) and (d) leave the channel
// open, matching the pre-dormancy behaviour that is known to let a harvest
// finish.
bool foliage_closes_after_open(FoliageReopenMode mode) {
    return mode == FoliageReopenMode::NoExportDelta || mode == FoliageReopenMode::ExportDelta;
}
// What a dormant, dirty, in-range view's reopen payload looks like under (a)
// or (b) -- the delta case. (c) and (d) never reach this: (c) always sends a
// whole fresh open (the same shape a cell's very first open uses) and (d)
// never reopens at all.
struct FoliageReopenShape { bool with_exports; bool fresh; };
FoliageReopenShape foliage_reopen_shape(FoliageReopenMode mode) {
    return {mode == FoliageReopenMode::ExportDelta, false};
}

// The (cell, component) a 945 request or a finished harvest names, so
// `handle_foliage_interaction`/`finish_gathering` (game_server_gathering.inl)
// can reach the live `FoliageComponentState` without their own copy of this
// file's lookup.
struct FoliageComponentRef {
    FoliageCellActor* entry = nullptr;
    aoc::world::FoliageComponentState* state = nullptr;
};
// A lookup into `foliage_component_index_` (item 4): cells are minted once,
// in `initialize_foliage_cells` below, which builds that index right after,
// so this no longer needs its own linear scan over every cell.
std::optional<FoliageComponentRef> find_foliage_component_state(const std::string& foliage_name,
                                                                 int32_t foliage_name_number,
                                                                 const std::string& uuid_name, int32_t uuid_number) {
    const auto it = foliage_component_index_.find({foliage_name, foliage_name_number, uuid_name, uuid_number});
    if (it == foliage_component_index_.end()) return std::nullopt;
    return it->second;
}

// A component's state changed (a harvest's `deplete` or a tick's `expire`):
// every connection that already has a view of this cell needs to know, even
// one currently out of range or already dormant -- it wakes and reopens
// with the accumulated delta the next time it is back in range
// (docs/gathering-wire.md "Depletion on the wire"). A connection with no
// view of this cell yet needs nothing: its eventual first open reads
// current state straight off `fields_since(0, fresh=true)`.
void mark_foliage_cell_dirty(uint64_t actor) {
    for (auto& [client_key, other] : clients_) {
        (void)client_key;
        const auto it = other.foliage_views.find(actor);
        if (it != other.foliage_views.end()) it->second.dirty = true;
    }
}

// A harvest just emptied an instance of `actor`'s cell: tick_foliage_cells reopens that cell, and only it, in this
// combat tick (reopen_foliage_cells_now below) instead of on the cells' next pass, so a dormant view's Empty item
// follows the FoliageData reset as retail's does (coconut pkt 1080 the loot and the reset, pkt 1082 the IFA reopen
// with States=3). Until then the client drew the instance standing, and an F on it began a harvest the server could
// only refuse with the 175; a full bag makes that the player's next press (docs/gathering-wire.md "A full bag and the
// gathering gate"). The cells' cadence, their other views and the Dormancy closes are not touched. The respawn pass
// inside tick_foliage_cells marks cells dirty too and must not call this. AOC_GATHER_DEPLETION_SAME_TICK_OFF leaves the
// reopen to the cadence.
std::set<uint64_t> foliage_reopen_now_;
void foliage_cell_reopen_now(uint64_t actor) {
    if (!aoc::config::dev_settings::flag("AOC_GATHER_DEPLETION_SAME_TICK_OFF")) foliage_reopen_now_.insert(actor);
}

// A (foliage_name, #, uuid_name, #) -> live component ref index, built once
// right after every cell is minted (initialize_foliage_cells below): the
// gatherable-spawn applier (net/gatherable_spawns.h,
// IGatherableSpawnApplierSink) resolves on the order of 85 000 suppressions
// at boot (docs/gathering-wire.md "Stage 2: the spawn worker") --
// `find_foliage_component_state`'s own linear scan over every cell is fine
// at 945-request frequency but not at that volume. Keyed by
// GatherableComponentRef itself (item 4): its own `operator<=>`
// (world/gathering/gatherable_spawn_index.h) is this identity's one
// ordering now, replacing the identical-by-hand `FoliageComponentIndexKey`
// that used to duplicate it here.
std::map<aoc::world::GatherableComponentRef, FoliageComponentRef> foliage_component_index_;
void index_foliage_components() {
    for (auto& [actor, entry] : foliage_cell_actors_)
        for (size_t i = 0; i < entry.cell.components.size(); ++i) {
            const auto& c = entry.cell.components[i];
            foliage_component_index_[{entry.cell.foliage_name, entry.cell.foliage_name_number, c.uuid_name,
                                      c.uuid_number}] = FoliageComponentRef{&entry, &entry.component_state[i]};
        }
}

// True when some connection's own `cs.gathering` session currently targets
// this exact (component, key) -- a 945 harvest mid-flight, not yet
// `deplete`d: that only happens at `finish_gathering`, so a plain
// `depleted()` check does not see it (item 2). Checked before a rare
// spawn's own suppress: without this, the spawner could take over the very
// instance a player is mid-harvest on, and the harvester's own `deplete` at
// finish would then read "already depleted" (FoliageComponentState::
// deplete's own refusal, meant for a second player emptying it first,
// foliage_cells.h) and grant nothing.
bool foliage_instance_being_harvested(const aoc::world::GatherableComponentRef& ref, int32_t key) const {
    for (const auto& [client_key, cs] : clients_) {
        if (!cs.gathering) continue;
        const auto& node = cs.gathering->node;
        if (node.foliage_name == ref.foliage_name && node.foliage_name_number == ref.foliage_name_number &&
            node.foliage_component_uuid == ref.uuid_name && node.foliage_component_number == ref.uuid_number &&
            node.original_instance_index == key)
            return true;
    }
    return false;
}

// Suppress/restore by (component ref, OriginalInstanceIndex) through the
// index above -- what a gatherable-spawn Add/reject or Remove calls
// (net/gatherable_spawns.h) instead of reaching into FoliageComponentState
// or foliage_cell_actors_ itself. False the same way FoliageComponentState::
// suppress/restore themselves refuse (unknown ref, or a key already
// depleted/suppressed for suppress, not currently suppressed for restore);
// `suppress` is also refused, before any of that, while a 945 harvest is
// mid-flight on the same (component, key) (`foliage_instance_being_
// harvested` above, item 2). Marks the owning cell's every view dirty on
// success, so a dormant view's next reopen -- or a cell's first open, which
// reads current state unconditionally regardless of dirty -- carries the
// change either way.
bool suppress_foliage_instance(const aoc::world::GatherableComponentRef& ref, int32_t key) {
    if (foliage_instance_being_harvested(ref, key)) return false;
    const auto it = foliage_component_index_.find({ref.foliage_name, ref.foliage_name_number, ref.uuid_name, ref.uuid_number});
    if (it == foliage_component_index_.end() || !it->second.state->suppress(static_cast<uint32_t>(key))) return false;
    mark_foliage_cell_dirty(it->second.entry->actor.ObjectId);
    return true;
}
bool restore_foliage_instance(const aoc::world::GatherableComponentRef& ref, int32_t key) {
    const auto it = foliage_component_index_.find({ref.foliage_name, ref.foliage_name_number, ref.uuid_name, ref.uuid_number});
    if (it == foliage_component_index_.end() || !it->second.state->restore(static_cast<uint32_t>(key))) return false;
    mark_foliage_cell_dirty(it->second.entry->actor.ObjectId);
    return true;
}
// Transitions a suppressed painted foliage instance into Empty + normal regrowth
// when the harvested rare/journeyman actor standing on it disappears (#1915),
// preventing an instant full-grown normal tree pop-in. Falls back to `restore`
// when the component has no species record or no Empty regrowth duration.
bool release_harvested_foliage_instance(const aoc::world::GatherableComponentRef& ref, int32_t key) {
    const auto it = foliage_component_index_.find({ref.foliage_name, ref.foliage_name_number, ref.uuid_name, ref.uuid_number});
    if (it == foliage_component_index_.end()) return false;
    auto& entry = *it->second.entry;
    auto& state = *it->second.state;
    const size_t idx = static_cast<size_t>(&state - entry.component_state.data());
    const auto species = idx < entry.cell.components.size() ? entry.cell.components[idx].dde_record_id : std::nullopt;
    if (species) {
        const double world_now = synchronized_seconds();
        const auto step = gathering_catalog().step_after(
            *species, aoc::world::kFoliageStateEmpty, foliage_season(), world_now,
            aoc::live_rates::factor(aoc::live_rates::Rate::HarvestRespawn), foliage_spread());
        if (!step.leaves && step.due > world_now) {
            if (!state.deplete_suppressed(static_cast<uint32_t>(key), aoc::world::kFoliageStateEmpty, step.due,
                                          step.next))
                return false;
            if (state.timed()) track_foliage_regrowth(entry.actor.ObjectId);
            mark_foliage_cell_dirty(entry.actor.ObjectId);
            return true;
        }
    }
    return restore_foliage_instance(ref, key);
}

// Mints one actor GUID per cell, once, the same way a population monster's
// GUID is minted (`NpcEmitter::mint`, ServerId 60 and its randomizer --
// npc_emitter.cpp:52-54 -- no component/appearance slots, this actor's
// sub-objects are addressed by hand in `FoliageStateIfaCodec`). Never fails
// startup: a missing or empty catalog just means no cell opens, the state
// before this section existed.
bool initialize_foliage_cells() {
    if (foliage_cells_initialized_) return true;
    // Same gate `initialize_monster_population` uses: a native-world default
    // must not change replay/relay startup.
    if (!config_.native_mode || is_relay_mode()) return true;
    foliage_cells_initialized_ = true;
    const auto& catalog = foliage_cell_catalog();
    for (const auto& cell : catalog.cells()) {
        // The number is part of the mint key: 391 cell names in the
        // whole-world export occur twice (numbers 1 and 2,
        // docs/gathering-wire.md "391 duplicate cell names"). Without it the
        // second same-named cell's `allocate_player_block` call is treated
        // as idempotent (game_server_send.inl's own "return existing block"
        // rule) and gets cell #1's block back, so its actor collides with
        // cell #1's in `foliage_cell_actors_` below and is silently dropped
        // by `emplace` -- only 3 495 of 3 886 cells were minted before this.
        const auto block = allocate_player_block("ifa:" + cell.foliage_name + "#" + std::to_string(cell.foliage_name_number));
        if (!block.is_valid()) {
            spdlog::error("[Foliage] {}: NetGUID allocation failed", cell.foliage_name);
            continue;
        }
        const auto actor = aoc::net::NpcEmitter::mint(block, /*component_count=*/0, /*has_appearance=*/false).actor;
        FoliageCellActor entry{cell, actor, {}};
        entry.component_state.resize(cell.components.size());
        foliage_cell_actors_.emplace(actor.ObjectId, std::move(entry));
    }
    index_foliage_components();
    foliage_cell_grid_stale();
    if (!foliage_cell_actors_.empty())
        spdlog::info("[Foliage] {} world foliage cells minted", foliage_cell_actors_.size());
    return true;
}

// Holds every painted instance that is in the air or buried past sight and reach suppressed (States 11, as a rare's
// spot) -- the client draws it from its own data, so the server cannot move it -- and stands its species' actor on the
// ground in its place (config/world/gatherable-off-ground.json, world/gathering/gatherable_ground.h). A rare cannot
// take a held spot (`suppress` refuses it, the spawner blocks it). Called once the gatherable actors are up
// (`initialize_gatherable_actors`); logs how many.
void hold_floating_foliage();

// The open (or reopen) chain for one cell on one connection: exports (when
// `with_exports`) + SerializeNewActor + the actor block + one block per
// component, split into an N-fragment partial chain by `open_fragments`
// (docs/gathering-wire.md "N-fragment opens") -- cell -32_19 (25 components)
// is the first cell that needs more than the two-fragment form. A fresh
// open re-exports, as the replay does on every one of its 15 captured IFA
// opens (bit-identical 1473-bit export sections each time); a reopen under
// the default fallback mode does not (docs/gathering-wire.md "Later
// opens", "Depletion on the wire").
//
// `base_client_keys` is the view's own per-component BaseReplicationKey
// (ignored when `fresh`); `out_client_keys`, when given, receives every
// component's own current ArrayReplicationKey right after this call --
// correct whether or not that component's map was actually sent this time,
// since a map-less send only happens when the client is already caught up
// to it (`FoliageComponentState::fields_since`).
std::vector<aoc::protocol::emit::BunchWriter> build_foliage_cell_payload(
        FoliageCellActor& entry, const std::vector<uint32_t>& base_client_keys,
        uint32_t channel, uint32_t ch_sequence, bool with_exports, bool fresh,
        std::vector<uint32_t>* out_client_keys = nullptr) {
    namespace emit = aoc::protocol::emit;
    emit::FoliageCellOpenFields fields;
    fields.actor = entry.actor;
    fields.x_cm = entry.cell.x_cm; fields.y_cm = entry.cell.y_cm; fields.z_cm = entry.cell.z_cm;
    fields.h1 = foliage_cell_catalog().auth_server_id();
    fields.foliage_name = entry.cell.foliage_name;
    fields.foliage_name_number = entry.cell.foliage_name_number;
    fields.yaw_deg = entry.yaw_deg;
    if (out_client_keys) out_client_keys->assign(entry.cell.components.size(), 0u);
    for (size_t i = 0; i < entry.cell.components.size(); ++i) {
        const auto& comp = entry.cell.components[i];
        auto& live = entry.component_state[i];
        emit::FoliageComponentFields c;
        c.uuid_name = comp.uuid_name;
        c.uuid_number = comp.uuid_number;
        const uint32_t base = fresh ? 0u : (i < base_client_keys.size() ? base_client_keys[i] : 0u);
        if (const auto delta = live.fields_since(base, fresh)) {
            c.array_rep_key = delta->array_key;
            c.base_key = delta->base_key;
            for (const auto& d : delta->deleted) c.deleted.push_back(d.rep_id);
            std::vector<emit::FoliageComponentItem> items;
            for (const auto& changed : delta->items)
                items.push_back({changed.rep_id, changed.states, static_cast<uint16_t>(changed.key)});
            c.items = std::move(items);
        }
        // No delta: stays map-less, decision #3's original default, now
        // reached through `fields_since` returning nothing newer rather
        // than an unconditional skip.
        if (out_client_keys) (*out_client_keys)[i] = live.array_key();
        fields.components.push_back(std::move(c));
    }
    emit::BunchWriter payload;
    size_t split = 0;
    emit::FoliageStateIfaCodec::open_payload(fields, payload, &split, with_exports);
    return aoc::net::NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

// Push whatever a delivery still has. Returns whether this call is the one
// that finished it (false either while still sending, or when it was
// already finished before this call) -- the caller decides what happens
// next, since that depends on the reopen mode (a close to schedule, or
// nothing at all). Shared by every view type that carries a
// `PopulationDelivery` (`ClientState::FoliageView`, `ClientState::
// LootPileView`) -- there is nothing foliage-specific left in this
// function, so it takes the delivery directly rather than one view struct
// per caller (docs/gathering-wire.md "Ground LootPile", review round 2:
// `deliver_loot_pile_view` used to be its own copy of this).
bool deliver_population_view(ClientState& cs, const std::string& client_key, aoc::net::PopulationDelivery& delivery,
                             uint32_t channel) {
    const bool was_opened = delivery.opened;
    deliver_open(cs, client_key, channel, delivery);
    return !was_opened && delivery.opened;
}

// The grid `foliage_cells_near` reads, built when there is none for this radius: apart, so the pass's workers
// (`tick_foliage_cells`) only read it.
void ensure_foliage_cell_grid(double radius) {
    if (foliage_cell_grid_built_ && foliage_cell_grid_radius_ == radius) return;
    double half = 0;
    for (const auto& [actor, entry] : foliage_cell_actors_) half = std::max(half, entry.cell.half_extent_cm);
    foliage_cell_grid_.clear();
    foliage_cell_grid_cm_ = std::max(radius + half, 1000.0);   // the population grid's own floor
    foliage_cell_grid_radius_ = radius;
    for (const auto& [actor, entry] : foliage_cell_actors_)
        foliage_cell_grid_[population_cell(entry.cell.x_cm, entry.cell.y_cm, foliage_cell_grid_cm_)]
            .push_back(actor);
    foliage_cell_grid_built_ = true;
}

// The cells within `radius` of (x, y) by `foliage_cell_distance_cm`, and perhaps a few more, in actor order -- the
// order a walk over `foliage_cell_actors_` meets them. `tick_foliage_cells` orders its own list nearest first
// (`order_foliage_opens_nearest_first`) before it spends the per-tick open budget.
// The grid's cell is the radius plus the widest cell's half extent: a cell in range has its centre no more than that
// from the player on either axis, so in the 3 x 3 cells around them. Until 2026-10-17 every connection walked all
// 3 886 cells every population tick.
void foliage_cells_near(double x, double y, double radius, std::vector<uint64_t>& out) {
    out.clear();
    ensure_foliage_cell_grid(radius);
    const auto cx = static_cast<int64_t>(std::floor(x / foliage_cell_grid_cm_));
    const auto cy = static_cast<int64_t>(std::floor(y / foliage_cell_grid_cm_));
    for (int64_t dx = -1; dx <= 1; ++dx)
        for (int64_t dy = -1; dy <= 1; ++dy) {
            if (const auto found = foliage_cell_grid_.find(population_cell_key(cx + dx, cy + dy));
                found != foliage_cell_grid_.end())
                out.insert(out.end(), found->second.begin(), found->second.end());
        }
    std::sort(out.begin(), out.end());
}

// What happens right after a delivery just finished: under the two delta
// modes, schedule the Dormancy close (`close_at`, consulted the tick after
// by the pending-close pass below); under the two fallback modes, there is
// nothing more to do -- the channel stays open, so the view is simply idle
// again (`dormant`).
void foliage_after_delivery(ClientState::FoliageView& view, FoliageReopenMode mode,
                            std::chrono::steady_clock::time_point now) {
    if (foliage_closes_after_open(mode)) view.close_at = now;
    else view.dormant = true;
}

// One open of `actor`'s cell on this connection: the first (`exists` false: whole, with exports), or the reopen of a
// dormant, dirty view with whatever changed since its own `client_keys` (delta modes), or a reason-7 close and a fresh
// open (`FreshReopen`). Pass 2 of tick_foliage_cells below, and reopen_foliage_cells_now for a cell a harvest just
// emptied. False when nothing was attempted (no channel, or FreshReopen's close not sent), so it costs no budget.
bool open_foliage_view(ClientState& cs, const std::string& client_key, uint64_t actor, FoliageCellActor& entry,
                       bool exists, FoliageReopenMode mode, std::chrono::steady_clock::time_point now) {
    const auto channel = acquire_channel(cs, actor);
    if (!channel) return false;
    auto& view = cs.foliage_views[actor];
    if (exists && mode == FoliageReopenMode::FreshReopen) {
        // Close with reason 7 first -- the channel was left open
        // after its last open, so a second bOpen without one would
        // read as "channel already opened locally" to the client.
        // Same remember/no-release reasoning as the Dormancy close.
        if (!send_channel_close(cs, cs.addr, client_key, channel, aoc::net::NpcEmitter::kCloseReasonDefault,
                                /*paused=*/true, /*remember=*/true))
            return false;
        view.dirty = false;
    } else if (exists) {
        view.dirty = false; // consumed -- a change past this point re-marks it
    }
    const auto ch_sequence = aoc::net::NpcEmitter::first_open_sequence(reliable_sequence_sent(cs, channel));
    std::vector<uint32_t> new_keys;
    if (!exists || mode == FoliageReopenMode::FreshReopen) {
        view.delivery.fragments = build_foliage_cell_payload(entry, {}, channel, ch_sequence,
            /*with_exports=*/true, /*fresh=*/true, &new_keys);
    } else {
        const auto shape = foliage_reopen_shape(mode);
        view.delivery.fragments = build_foliage_cell_payload(entry, view.client_keys, channel, ch_sequence,
            shape.with_exports, shape.fresh, &new_keys);
    }
    view.client_keys = std::move(new_keys);
    view.dormant = false;
    cs.active_foliage_views.activate(actor);
    if (deliver_population_view(cs, client_key, view.delivery, channel)) {
        foliage_after_delivery(view, mode, now);
        if (view.dormant) cs.active_foliage_views.deactivate(actor);
        spdlog::debug("[Foliage] {} {} to {} actor={:#x} ch={}", entry.cell.foliage_name,
                     exists ? "reopened" : "opened", client_key, actor, channel);
    }
    return true;
}

// Between two of the cells' own passes: the cells foliage_cell_reopen_now named (a harvest emptied one of their
// instances in this combat tick) reopen on every connection the pass would serve whose view of them is dormant, dirty
// and in range -- Pass 2's reopen, under the same per-connection open budget. Nothing else runs: no respawn scan, no
// first open, no Dormancy close, no other cell, and the cadence stays as it was. A view this skips (still delivering
// or awaiting its close, out of range, the WorldTraffic window held, over the budget) stays dirty, and the next pass
// reopens it as before.
void reopen_foliage_cells_now(std::chrono::steady_clock::time_point now) {
    const auto mode = foliage_reopen_mode();
    if (mode == FoliageReopenMode::NoDormancy) return;   // dirty is never acted on there
    const double radius = foliage_cell_catalog().visibility_radius_cm();
    for (auto& [client_key, cs] : clients_) {
        if (cs.phase < ClientState::CONNECTED || !cs.world_bootstrap_complete || !cs.position_current) continue;
        if (!cs.world_traffic_ready(client_key)) continue;
        const double px = (*cs.position_current)[0], py = (*cs.position_current)[1];
        int attempted = 0;
        for (const auto actor : foliage_reopen_now_) {
            const auto found = foliage_cell_actors_.find(actor);
            if (found == foliage_cell_actors_.end() || found->second.retired) continue;
            if (node_foliage_retiring_.count(actor)) continue;   // Pass 0's, on the next pass (node_foliage.inl)
            const auto view_it = cs.foliage_views.find(actor);
            if (view_it == cs.foliage_views.end() || !view_it->second.dormant || !view_it->second.dirty) continue;
            if (aoc::world::foliage_cell_distance_cm(found->second.cell, px, py) > radius) continue;
            if (!open_foliage_view(cs, client_key, actor, found->second, /*exists=*/true, mode, now)) continue;
            if (++attempted >= population_opens_per_tick_) break;
        }
    }
}

// #1747: a bunch of a foliage cell's channel the resend record forgot (`ever_forgotten`) leaves a gap on the client
// that nothing fills, and every later bunch of that cell -- the Dormancy reopen that hides a harvested mesh
// (docs/gathering-wire.md "Depletion on the wire") -- queues behind it until a relog. The cell's channel lives as long
// as the connection, so its view is dropped and its index let go (`PopulationChannelPool::retire_if_forgotten`); the
// cell is then newly in range and opens whole, on a new index, with the state it has now.
// UNVERIFIED on a client: what it does with a second channel for a NetGUID it may still hold on the wedged one is in
// nothing this repo holds (population_channels.h, "stranded"); manual-test-steps.md of #1747 is that probe.
// Two limits: an actor owing its Destroyed close (`node_foliage_retiring_`, a node's level changed) is left to
// `retire_node_foliage_views`, which owns its close and its reaping; and a cell is recovered once a connection, so a
// client that is truly gone cannot make a retire-and-reopen loop that spends the connection's channel indexes.
void recover_forgotten_foliage_views(ClientState& cs, const std::string& client_key) {
    for (auto view = cs.foliage_views.begin(); view != cs.foliage_views.end();) {
        const auto actor = view->first;
        if (node_foliage_retiring_.count(actor) || cs.foliage_recovered.count(actor)) { ++view; continue; }
        const uint32_t channel = cs.population_channels.retire_if_forgotten(actor, cs.reliable_resend);
        if (channel == 0) {
            ++view;
            continue;
        }
        spdlog::warn("[Foliage] {} actor={:#x} ch={}: a bunch was forgotten unacknowledged; the channel is retired and the cell opens again whole",
                     client_key, actor, channel);
        cs.foliage_recovered.insert(actor);
        cs.active_foliage_views.deactivate(actor);   // as every other erase of a view does (node_foliage.cpp)
        view = cs.foliage_views.erase(view);
    }
}

// Gated the same way the monster population is
// (position_current/world_bootstrap_complete), reusing its channel pool and
// tick cadence/opens-per-tick (`population_tick_ms_`/`population_opens_per_tick_`,
// set from config/monsters/populations/world.json) -- the catalog held only
// 21 live-scanned cells when that reuse was decided; it is 3 886 now
// (design/foliage-cells.json, docs/gathering-wire.md "Where design/foliage-
// cells.json now comes from"), but a player is only ever in range of a
// handful at once, so nothing here still needed its own copy of those
// numbers. Unlike the monster
// population, a foliage channel is never released back to the pool once
// acquired: `release_channel`'s own comment is the reason (a close resent
// onto a channel a different actor has since reused would take that actor
// down with it) -- keeping the channel meant for this one actor for the
// connection's whole life is what lets a lost close be remembered and
// resent safely (below) without that risk ever arising, and it happens to
// match every capture, which always reopens the *same* channel index a
// cell's first open used. There is no relevancy close for an IFA any more
// either (docs/gathering-wire.md "Depletion on the wire" -- "No exports"):
// once a view exists it stays, dormant or not, and a change wakes it again
// whenever the player is next in range.
void tick_foliage_cells() {
    if (foliage_cell_actors_.empty()) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < foliage_cells_next_tick_) {
        if (!foliage_reopen_now_.empty()) reopen_foliage_cells_now(now);
        foliage_reopen_now_.clear();
        return;
    }
    foliage_reopen_now_.clear();   // this pass's own Pass 2 reopens them, with every other dirty view
    foliage_cells_next_tick_ = aoc::util::next_on_phase(now, std::chrono::milliseconds(population_tick_ms_), aoc::util::kFoliagePhase);
    const double radius = foliage_cell_catalog().visibility_radius_cm();
    const auto mode = foliage_reopen_mode();

    // Regrowth: every instance whose stage has run out enters the next one -- Empty to Infancy to Juvenile, and
    // out of the map at the species' paint state (docs/gathering-wire.md "The transition rule") -- and every
    // connection already watching that cell is marked dirty the same way a harvest's own `deplete` does
    // (`mark_foliage_cell_dirty`, called from `finish_gathering`, game_server_gathering.inl). A component without
    // a species record lets its instances go at the end of Empty.
    const auto season = foliage_season();   // a flip rescales the countdowns before they are tested
    if (!foliage_regrowth_index_.empty()) {
        const double world_now = synchronized_seconds();
        const double respawn_factor = aoc::live_rates::factor(aoc::live_rates::Rate::HarvestRespawn);
        const auto& catalog = gathering_catalog();
        foliage_regrowth_index_.sweep([&](uint64_t actor) -> bool {
            const auto found = foliage_cell_actors_.find(actor);
            if (found == foliage_cell_actors_.end()) return false;
            auto& entry = found->second;
            bool changed = false;
            bool still_timed = false;
            for (size_t i = 0; i < entry.component_state.size(); ++i) {
                const auto species = entry.cell.components[i].dde_record_id;
                if (entry.component_state[i].advance(world_now, [&](uint8_t entered) {
                        return species ? catalog.step_after(*species, entered, season, world_now, respawn_factor, foliage_spread())
                                       : aoc::world::FoliageStep{true};
                    }))
                    changed = true;
                if (entry.component_state[i].timed()) still_timed = true;
            }
            if (changed) mark_foliage_cell_dirty(actor);
            return still_timed;
        });
    }

    // Pass 2's question first, of every connection at once on the tick's workers (util/tick_workers.h): which cells near
    // it could open or reopen -- 2.2 ms of every population pass on the combat thread at 600 swarm bots, nearly all of it
    // this (docs/load-test.md). A job reads the cells and its own connection's views, which nothing changes meanwhile,
    // into the connection's own list. A superset: passes 0 and 1 run before pass 2 and may change a view (pass 0 drops
    // only a retired cell's, which is never listed; pass 1 only puts one to sleep), so pass 2 asks each listed cell again.
    ensure_foliage_cell_grid(radius);
    std::vector<std::pair<const std::string*, ClientState*>> serving;
    for (auto& [client_key, cs] : clients_)
        if (cs.phase >= ClientState::CONNECTED && cs.world_bootstrap_complete && cs.position_current) {
            recover_forgotten_foliage_views(cs, client_key);   // before `ask`: a dropped view is a cell to open
            serving.emplace_back(&client_key, &cs);
        }
    std::vector<std::vector<uint64_t>> openable(serving.size());
    std::vector<std::vector<uint64_t>> cells_near(tick_workers_ ? tick_workers_->workers() : 1);
    const auto ask = [&](size_t i, size_t worker) {
        const auto& cs = *serving[i].second;
        const double px = (*cs.position_current)[0], py = (*cs.position_current)[1];
        foliage_cells_near(px, py, radius, cells_near[worker]);
        for (const auto actor : cells_near[worker]) {
            const auto found = foliage_cell_actors_.find(actor);
            if (found == foliage_cell_actors_.end() || found->second.retired) continue;
            if (!(aoc::world::foliage_cell_distance_cm(found->second.cell, px, py) <= radius)) continue;
            const auto view = cs.foliage_views.find(actor);
            if (view != cs.foliage_views.end() && (mode == FoliageReopenMode::NoDormancy || !view->second.dirty)) continue;
            openable[i].push_back(actor);
        }
        // Nearest first (foliage_cells.h): Pass 2's open budget goes to the cell the player stands in, then the ones
        // nearest it -- the first tick after a login or a teleport included.
        aoc::world::order_foliage_opens_nearest_first(openable[i], [&](uint64_t actor) {
            return aoc::world::foliage_cell_distance_cm(foliage_cell_actors_.at(actor).cell, px, py);
        });
    };
    if (tick_workers_)
        tick_workers_->run(serving.size(), ask);
    else
        for (size_t i = 0; i < serving.size(); ++i) ask(i, 0);

    for (size_t served = 0; served < serving.size(); ++served) {
        const auto& client_key = *serving[served].first;
        auto& cs = *serving[served].second;
        // Held back while this connection's ack-history window is full
        // (world_traffic_window.h): no relevancy close exists here to leave
        // unguarded (the file's own header, "No exports"). Resumes next
        // tick once the client catches up on its acks.
        if (!cs.world_traffic_ready(client_key)) continue;
        const double px = (*cs.position_current)[0], py = (*cs.position_current)[1];

        // Pass 0: a settlement-centre actor a level change retired is woken,
        // finished and Destroyed (node_foliage.inl); pass 1 leaves it alone.
        if (!node_foliage_retiring_.empty()) {
            reclaim_channels(cs);  // a retired actor's index comes back once its close is acknowledged
            retire_node_foliage_views(cs, client_key);
        }

        // Pass 1: a delivery still in flight (send more of it), or one whose
        // Dormancy close is now owed -- the tick after it finished, never
        // the same one (`close_at`, scheduled by `foliage_after_delivery`).
        // Only reached under the two delta modes: `foliage_after_delivery`
        // never schedules a close under the two fallback modes, so a view
        // there goes `dormant` immediately and this loop skips it.
        cs.active_foliage_views.sweep([&](uint64_t actor) -> bool {
            const auto view_it = cs.foliage_views.find(actor);
            if (view_it == cs.foliage_views.end()) return false;
            auto& view = view_it->second;
            if (view.dormant) return false;
            if (node_foliage_retiring_.count(actor)) return true; // retire_node_foliage_views' own
            if (!view.delivery.opened) {
                const auto channel = channel_for(cs, actor, 0);
                if (channel && deliver_population_view(cs, client_key, view.delivery, channel))
                    foliage_after_delivery(view, mode, now);
                return !view.dormant;
            }
            if (now < view.close_at) return true;
            const auto channel = channel_for(cs, actor, 0);
            // Dormancy, paused=false (pkt 1090) -- remembered, so a lost
            // close is sent again rather than stalling the channel for
            // every reopen after it (the channel is never released to
            // another actor in between, so resending it is always safe).
            if (!channel || !send_channel_close(cs, cs.addr, client_key, channel,
                                                aoc::net::NpcEmitter::kCloseReasonDormancy,
                                                /*paused=*/false, /*remember=*/true)) return true;
            view.delivery = {};
            view.dormant = true;
            return false;
        });

        // Pass 2: a cell newly in range opens for the first time; a dormant,
        // dirty, in-range view reopens with whatever changed since its own
        // `client_keys` (delta modes), or closes with reason 7 and opens
        // fresh (`FreshReopen`). `NoDormancy` never reopens at all -- dirty
        // is simply not read under it. A dirty view that is out of range is
        // left alone -- it stays dirty and wakes on a later tick once back
        // in range.
        int attempted = 0;
        for (const auto near_actor : openable[served]) {
            const auto found = foliage_cell_actors_.find(near_actor);
            if (found == foliage_cell_actors_.end()) continue;
            auto& [actor, entry] = *found;
            if (entry.retired) continue;
            const bool in_range = aoc::world::foliage_cell_distance_cm(entry.cell, px, py) <= radius;
            const auto view_it = cs.foliage_views.find(actor);
            const bool exists = view_it != cs.foliage_views.end();
            if (!exists) {
                if (!in_range) continue;
                // Never two actors of one name at once on a connection: the
                // new generation waits for the old one's Destroyed close.
                if (entry.node && node_foliage_awaiting_destroy(cs, entry.node)) continue;
            } else if (mode == FoliageReopenMode::NoDormancy || !view_it->second.dormant ||
                      !view_it->second.dirty || !in_range) {
                continue;
            }
            if (!open_foliage_view(cs, client_key, actor, entry, exists, mode, now)) continue;
            if (++attempted >= population_opens_per_tick_) break;
        }
    }
    reap_retired_node_foliage();
    prune_foliage_deletions(now);
}

// Reclaims FoliageComponentState tombstones no active connection can ever ask for again:
// runs at most once a minute so long-lived servers do not grow `deleted_` without bound.
void prune_foliage_deletions(std::chrono::steady_clock::time_point now) {
    if (now < foliage_prune_next_) return;
    foliage_prune_next_ = now + std::chrono::seconds(60);

    // Track per-cell, per-component minimum acknowledged client_key across all live views.
    std::unordered_map<uint64_t, std::vector<uint32_t>> min_keys_by_cell;
    for (const auto& [client_key, cs] : clients_) {
        (void)client_key;
        for (const auto& [actor, view] : cs.foliage_views) {
            auto& mins = min_keys_by_cell[actor];
            if (mins.empty()) {
                const auto found = foliage_cell_actors_.find(actor);
                if (found == foliage_cell_actors_.end()) continue;
                mins.assign(found->second.component_state.size(), std::numeric_limits<uint32_t>::max());
            }
            for (size_t i = 0; i < mins.size(); ++i) {
                const uint32_t k = i < view.client_keys.size() ? view.client_keys[i] : 0u;
                mins[i] = std::min(mins[i], k);
            }
        }
    }

    size_t reclaimed = 0;
    for (auto& [actor, entry] : foliage_cell_actors_) {
        const auto watched = min_keys_by_cell.find(actor);
        for (size_t i = 0; i < entry.component_state.size(); ++i) {
            auto& state = entry.component_state[i];
            if (state.deletion_count() == 0) continue;
            // Unwatched cell: future first opens use `fresh = true` and ignore tombstones completely.
            const uint32_t through = (watched == min_keys_by_cell.end()) ? state.array_key() : watched->second[i];
            reclaimed += state.prune_deletions(through);
        }
    }
    if (reclaimed > 0)
        spdlog::debug("[Foliage] pruned {} obsolete deletion tombstone(s)", reclaimed);
}
