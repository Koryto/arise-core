// Out-of-line GameServer members split from game_server_gathering.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "world/gathering/gathering_montage.h"

// Foliage-path gathering: ServerStartInteractionWithFoliage (field 945) and
// the FoliageData block a harvest starts and later resets on
// (docs/gathering-wire.md). A file split, not a class split -- see
// game_server_combat.inl.

/// The gathering design-data chain, owned by `DesignLibrary` (src/net/design_library.h).
const aoc::world::GatheringCatalog& GameServer::gathering_catalog() { return catalogs_.gathering_catalog(config_.design_directory); }

/// Per-archetype hunting-carcass interaction ids (design/hunting-
/// interactions.json, docs/gathering-wire.md "Hunting carcass").
const aoc::world::HuntingInteractionCatalog& GameServer::hunting_interaction_catalog() {
    return catalogs_.hunting_interactions(config_.design_directory);
}

/// Per-instance foliage positions (design/foliage-instances.json,
/// docs/gathering-wire.md "Ground LootPile") -- what `finish_gathering`'s
/// overflow (the grant_up_to remainder) looks a harvested instance's own spawn point up through.
const aoc::world::FoliageInstancePositionCatalog& GameServer::foliage_instance_positions() {
    return catalogs_.foliage_instance_positions(config_.design_directory);
}

/// How near (cm) the pawn must stand to what it interacts with: a foliage instance, a ground pile, a carcass, a gatherable actor
/// (AOC_ANTICHEAT_TUNING reach.interact_cm, docs/anticheat.md "Reach"). With reach.enabled off, the visibility radius those checks used
/// before.
double GameServer::interact_reach_cm() {
    return anticheat_tuning_.reach.enabled ? anticheat_tuning_.reach.interact_cm : foliage_cell_catalog().visibility_radius_cm();
}

/// The reach the plot services check (station window, craft, claim, scaffold), 0 with reach.enabled off: those had no check before.
double GameServer::plot_reach_cm() const { return anticheat_tuning_.reach.enabled ? anticheat_tuning_.reach.interact_cm : 0.0; }

/// The six seeded GatherableActorDef -> PlayerInteractDefinition ids
/// (design/gatherable-actor-pids.json, docs/gathering-wire.md "Rarity"),
/// now owned by `DesignLibrary`.
const aoc::world::GatherableActorPidCatalog& GameServer::gatherable_actor_pid_catalog() {
    return catalogs_.gatherable_actor_pids(config_.design_directory);
}

/// This server's own gathering-roll deviations from retail
/// (config/gathering-tuning.json, src/world/gathering/gathering_tuning.h,
/// docs/gathering-wire.md "Rarity"), read once and cached -- the same
/// "resolve like config/monsters, log once at first read" shape
/// `npc_attacks()` (npc_attacks.inl) already follows: `AOC_GATHERING_TUNING`
/// names the file (a full relative path, not just a directory), so the
/// directory portion alone goes through `resolve_runtime_directory`.
const aoc::world::GatheringTuning& GameServer::gathering_tuning() {
    if (!gathering_tuning_loaded_) {
        gathering_tuning_loaded_ = true;
        const std::filesystem::path configured = aoc::config::dev_settings::text("AOC_GATHERING_TUNING");
        const auto path = aoc::util::resolve_runtime_directory(configured.parent_path()) / configured.filename();
        gathering_tuning_ = aoc::world::GatheringTuning::load(path);
    }
    return gathering_tuning_;
}

/// Forces `gatherable_actor_pid_catalog()` and `gathering_tuning()` to
/// load at startup rather than whenever a gatherable node is first
/// touched, so their own info/coverage lines print unconditionally
/// (called from `start()`). Same gate `initialize_monster_population`/
/// `initialize_foliage_cells`/`restore_loot_piles` use: a native-world
/// default must not change replay/relay startup, and the replay path
/// must not load these files (item 6).
void GameServer::initialize_gatherable_actors() {
    if (!config_.native_mode || is_relay_mode()) return;
    gatherable_actor_pid_catalog();
    gathering_tuning();
    hold_floating_foliage();
}


// The FoliageData block: handles 32-43 of the PlayerInfo subobject
// (allocate_player_block's base+21, the same guid identity_properties and
// HeldItems already address). Sent reliably on the Pawn channel -- unlike
// the unreliable delivery the captures show, there is no periodic resend
// of this block to lean on, so reliable is what makes the client's
// FoliageName/FoliageComponentUUID OnRep fire for certain.
bool GameServer::send_foliage_data(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                       const aoc::protocol::emit::FoliageDataFields& fields) {
    namespace emit = aoc::protocol::emit;
    const auto guid = allocate_player_block(client_key).base + 21;
    const auto block = emit::FoliageGatheringCodec::component(fields, guid);
    // The watchers draw the harvest from the same fields (RemotePlayers::foliage_changed; #469, #501).
    if (!cs.char_id.empty()) remote_players_.foliage_changed(clients_, cs.char_id, fields);
    return send_pawn_blocks(cs, addr, client_key, block);
}


// Retail's 175 ClientInterruptInteractionWithFoliage, echoing a 945's own
// index and both names, numbers included (docs/gathering-wire.md "Interrupt:
// 175"): the client leaves the harvest it began. Sent for every 945
// refused (handle_foliage_interaction: a broken tool, the reach, ... and
// `reply` for the rest) and for a foliage harvest ended without its reward
// (interrupt_gathering). A send that fails only warns: there is nothing
// else to tell that client.
void GameServer::send_foliage_interrupt(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            int32_t original_instance_index, const std::string& foliage_name,
                            int32_t foliage_name_number, const std::string& foliage_component_uuid,
                            int32_t foliage_component_number) {
    namespace emit = aoc::protocol::emit;
    const auto interrupt = emit::FoliageGatheringCodec::interrupt(original_instance_index, foliage_name,
                                                                  foliage_name_number, foliage_component_uuid,
                                                                  foliage_component_number);
    if (!kClientInterruptInteractionWithFoliage ||
        !send_controller_rpc(cs, addr, client_key, kClientInterruptInteractionWithFoliage, interrupt))
        spdlog::warn("[Gathering] 175 ClientInterruptInteractionWithFoliage could not be sent to {}", client_key);
}


// The interaction's own GatheringDurationFormula,
// GetGatheringInteractionBaseDuration bound to BaseGatheringDuration; a
// missing or failed formula leaves `node.duration_s` at that base
// (docs/gathering-wire.md "Loot roll"). Shared by the foliage 945 path
// (handle_foliage_interaction) and a hunting-carcass harvest
// (handle_hunting_interaction, docs/gathering-wire.md "Hunting
// carcass") -- built the same way `grant_gathering_reward`'s roll is:
// this character's own `StatSheet` directly, not
// `Character::evaluate_expression`, so a failure here is this
// function's own log line, not a silent entry in the character's
// unrelated effect-error buffer.
void GameServer::apply_gathering_duration_formula(aoc::world::GatheringNode& node, const std::string& character_id,
                                      const std::string& character_name, const char* log_tag) {
    if (node.gathering_duration_formula.empty()) return;
    const auto design = character_states_.stat_design();
    auto sheet_input = character_states_.sheet_input(character_id);
    if (!design || !sheet_input) return;
    aoc::world::GatheringRollContext duration_ctx;
    duration_ctx.base_gathering_duration = node.duration_s;
    std::mt19937 rng(static_cast<uint32_t>(aoc::util::random_seed64()));
    sheet_input->extra = duration_ctx.extra(rng);
    aoc::stats::StatSheet sheet(*design, std::move(*sheet_input));
    const auto evaluated = sheet.evaluate(node.gathering_duration_formula, "gathering duration");
    for (const auto& error : sheet.errors())
        spdlog::info("[{}] {} duration formula: {}", log_tag, character_name, error);
    if (evaluated > 0 && std::isfinite(evaluated)) node.duration_s = evaluated;
}


// The certification gate a 945 and a 78 both apply before starting a
// session: GetSourceCertificationTier's own required tier for this
// interaction against effective_certification()'s tier for the player
// (docs/gathering-wire.md "Certification gate") -- shared by
// handle_foliage_interaction and handle_hunting_interaction so both
// route through the one comparison and the one effective_certification()
// lookup. `subject` and `unresolved_extra` are each caller's own,
// unchanged log text: handle_foliage_interaction passes the profession
// name already quoted and the "(profession-certifications.json not
// loaded, or an unknown guid)" reason, byte-identical to before this
// helper existed; handle_hunting_interaction passes the bare archetype
// and no extra reason, also unchanged.
bool GameServer::certification_gate(const aoc::world::GatheringNode& node, const std::string& character_id,
                        const std::string& character_name, const std::string& subject, const char* log_tag, const char* unresolved_extra) {
    const auto required_tier = leveling_catalog().tier_of(node.certification_id);
    if (!required_tier) {
        spdlog::warn("[{}] {} rejected: the certification tier for {} ({:#x}) could not be resolved{}",
                    log_tag, character_name, subject, node.certification_id, unresolved_extra);
        return false;
    }
    const auto player_tier = leveling_catalog().tier_of(effective_certification(character_id, node.leveling_type_id)).value_or(0);
    if (*required_tier > player_tier) {
        spdlog::warn("[{}] {} lacks the certification tier for {} (needs tier {}, has {})",
                    log_tag, character_name, subject, *required_tier, player_tier);
        return false;
    }
    return true;
}


// ServerStartInteractionWithFoliage: resolve the node through the design
// chain, check the profession's tool is worn and the certification the
// interaction requires, start the session and tell the client the
// harvest began. Every 945 gets one answer: that start, or the 175
// (`reply`, below; one that does not decode gets it with nothing echoed).
void GameServer::handle_foliage_interaction(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits) {
    namespace emit = aoc::protocol::emit;
    (void)data_len;
    emit::FoliageInteractionRequest request;
    try {
        request = emit::FoliageGatheringCodec::decode_start(data, pos + static_cast<size_t>(payload_bits), pos);
    } catch (const std::exception& ex) {
        spdlog::warn("[Gathering] Interaction from {} not decoded ({} bits): {}", client_key, payload_bits, ex.what());
        // The client began this harvest too, and nothing of the request can be echoed. The client's 175 handler
        // (protocol-ref) ignores its parameters, so the 175 with `request` still at its defaults (index 0, no names)
        // frees it all the same, under the same switch as the refusals below.
        if (!aoc::config::dev_settings::flag("AOC_GATHER_REFUSAL_175_OFF"))
            send_foliage_interrupt(cs, addr, client_key, request.original_instance_index, request.foliage_name,
                                   request.foliage_name_number, request.foliage_component_uuid,
                                   request.foliage_component_number);
        return;
    }
    // The client began this harvest before it sent the 945, and refuses every other resource ("Unable to interact
    // with Item while gathering!") until the FoliageData start or a 175 reaches it; nothing else, a move or /unstuck
    // included, frees it (docs/gathering-wire.md "Every 945 is answered"). So every way out below that has not
    // answered -- a plain `return`, or a throw out of the inventory load -- sends retail's 175 on its way out. A
    // refusal that sends its own 175 marks it answered, and so does the start. AOC_GATHER_REFUSAL_175_OFF disarms it.
    const auto safe_foliage_name = aoc::anticheat::escape_log_text(request.foliage_name, 128);
    const auto safe_component_uuid = aoc::anticheat::escape_log_text(request.foliage_component_uuid, 128);
    aoc::world::FoliageRequestReply reply(aoc::config::dev_settings::flag("AOC_GATHER_REFUSAL_175_OFF")
        ? std::function<void()>{}
        : std::function<void()>{[&] {
              spdlog::info("[Gathering] {}: the 945 for \"{}\" idx {} is refused -- 175 sent, so the client leaves "
                           "the harvest it began", client_key, safe_foliage_name, request.original_instance_index);
              send_foliage_interrupt(cs, addr, client_key, request.original_instance_index, request.foliage_name,
                                     request.foliage_name_number, request.foliage_component_uuid,
                                     request.foliage_component_number);
          }});
    const auto state = character_states_.snapshot(client_key);
    if (!state) {
        send_foliage_interrupt(cs, addr, client_key, request.original_instance_index, request.foliage_name,
                               request.foliage_name_number, request.foliage_component_uuid,
                               request.foliage_component_number);
        reply.answered();
        return;
    }
    // A dead player harvests nothing (retail's foliage request is refused on the server like every other
    // interaction of the dead, `refused_while_dead`): the client's bar is closed by the 175, and no session starts.
    if (refused_while_dead(cs, client_key, "gather")) {
        send_foliage_interrupt(cs, addr, client_key, request.original_instance_index, request.foliage_name,
                               request.foliage_name_number, request.foliage_component_uuid,
                               request.foliage_component_number);
        reply.answered();
        return;
    }
    // Retail AAoCPlayerController::ServerStartInteractionWithFoliage_Implementation (protocol-ref) calls
    // ABaseCharacter::BreakStealth (protocol-ref) at protocol-ref before FoliageData / gathering checks.
    break_stealth(cs, addr, client_key);
    // Reach (docs/anticheat.md): the 945 names an instance by name and index, and nothing else bound how far away that instance
    // stood. Before the inventory is loaded, so a request from across the map costs no database read. An instance whose place the
    // server does not know is refused too: fail closed. A settlement-centre instance (node_foliage.inl) is in no design file;
    // its place is the registry's, as finish_gathering reads it.
    if (anticheat_tuning_.reach.enabled) {
        auto instance_at = foliage_instance_positions().position(
            request.foliage_name, request.foliage_name_number, request.foliage_component_uuid,
            request.foliage_component_number, request.original_instance_index);
        if (!instance_at)
            instance_at = node_foliage_registry_.position(
                request.foliage_name, request.foliage_name_number, request.foliage_component_uuid,
                request.foliage_component_number, request.original_instance_index);
        if (!instance_at || !aoc::anticheat::within_reach(cs.position_current, *instance_at, anticheat_tuning_.reach.interact_cm)) {
            if (instance_at && cs.position_current)
                aoc::anticheat::report(aoc::anticheat::Kind::reach, client_key,
                                       fmt::format("harvests \"{}\" idx {} from beyond {:.0f} cm", safe_foliage_name,
                                                   request.original_instance_index, anticheat_tuning_.reach.interact_cm));
            else if (!instance_at)   // the server's data lacks it (fail closed): counted on its own, so the live counter shows honest players meeting it
                aoc::anticheat::report(aoc::anticheat::Kind::unknown_instance, client_key,
                                       fmt::format("945 for \"{}\" #{} {}#{} idx {}: no position in foliage-instances.json; refused",
                                                   safe_foliage_name, request.foliage_name_number, safe_component_uuid,
                                                   request.foliage_component_number, request.original_instance_index));
            else
                spdlog::info("[Gathering] {}: 945 for \"{}\" idx {} refused, the place of the player is not known", client_key,
                             safe_foliage_name, request.original_instance_index);
            send_foliage_interrupt(cs, addr, client_key, request.original_instance_index, request.foliage_name,
                                   request.foliage_name_number, request.foliage_component_uuid,
                                   request.foliage_component_number);
            reply.answered();
            return;
        }
    }
    const auto inventory = inventory_repository().load(state->identity.id);
    if (!inventory) {
        send_foliage_interrupt(cs, addr, client_key, request.original_instance_index, request.foliage_name,
                               request.foliage_name_number, request.foliage_component_uuid,
                               request.foliage_component_number);
        reply.answered();
        return;
    }
    const aoc::world::GatheringRequest node_request{request.foliage_name, request.foliage_name_number,
                                                    request.foliage_component_uuid, request.foliage_component_number,
                                                    request.foliage_state, request.original_instance_index};
    auto result = aoc::world::Gathering::start(gathering_catalog(), foliage_cell_catalog(), node_request,
                                                inventory->equipment, synchronized_seconds(),
                                                durability().broken_tool_check(), &node_foliage_registry_);
    if (!result.started) {
        if (result.reason == aoc::world::GatheringRejectReason::BrokenTool) {
            // A broken tool (docs/durability.md "Broken", INFERRED): retail's
            // refusal of a 945, a bare 175 echoing the request with no
            // FoliageData (ASH Adult pkt 191), so the client leaves the
            // harvest it began, and a line saying why. `Gathering::start`
            // names the slot it found the tool broken in (`broken_slot`, set
            // with every BrokenTool), so the interaction is not resolved a
            // second time here.
            if (result.broken_slot)
                durability().tell_broken_tool(cs, client_key, *state, inventory->equipment, *result.broken_slot,
                                              "Gathering", safe_foliage_name);
            send_foliage_interrupt(cs, addr, client_key, request.original_instance_index, request.foliage_name,
                                   request.foliage_name_number, request.foliage_component_uuid,
                                   request.foliage_component_number);
            reply.answered();
            return;
        }
        if (result.reason == aoc::world::GatheringRejectReason::UnknownNode)
            spdlog::warn("[Gathering] {} started an unresolved node: \"{}\" / \"{}\"#{} state {} (idx {}) -- "
                        "check design/gathering-records.json and design/foliage-cells.json",
                        state->identity.name, safe_foliage_name, safe_component_uuid,
                        request.foliage_component_number, request.foliage_state, request.original_instance_index);
        else if (result.reason == aoc::world::GatheringRejectReason::InvalidInstanceIndex)
            spdlog::warn("[Gathering] {} sent an OriginalInstanceIndex ({}) that does not fit uint16 -- rejected",
                        state->identity.name, request.original_instance_index);
        else
            spdlog::info("[Gathering] {} has no tool equipped for \"{}\"", state->identity.name, safe_foliage_name);
        // Refuse the client's predicted start just like the broken-tool path (retail ASH Adult pkt 191,
        // docs/gathering-wire.md "Interrupt: 175"). No reset: an earlier harvest may still be running.
        send_foliage_interrupt(cs, addr, client_key, request.original_instance_index, request.foliage_name,
                               request.foliage_name_number, request.foliage_component_uuid,
                               request.foliage_component_number);
        reply.answered();
        return;
    }
    // Reject a 945 for an instance this server already knows is Empty --
    // another harvest (this connection's own retry, or someone else's)
    // got there first. Only meaningful for a target that this server
    // actually depletes (docs/gathering-wire.md "Depletion on the
    // wire"); any other target's instances are never marked Empty in
    // the first place, so `depleted` reads false for them regardless.
    // The likeliest refusal of an honest client: the harvest's reset goes
    // out at once, but the empty cell only on a later foliage tick, so a
    // second F on a tree just felled lands here. The 175 closes that
    // prediction without touching an earlier accepted harvest.
    if (result.session.node.target_foliage_state == aoc::world::kFoliageStateEmpty) {
        const auto ref = find_foliage_component_state(request.foliage_name, request.foliage_name_number,
                                                       request.foliage_component_uuid, request.foliage_component_number);
        if (ref && ref->state->depleted(static_cast<uint32_t>(request.original_instance_index))) {
            spdlog::info("[Gathering] {} tried to harvest an already-empty instance of \"{}\" ({}#{}) idx {}",
                        state->identity.name, safe_foliage_name, safe_component_uuid,
                        request.foliage_component_number, request.original_instance_index);
            send_foliage_interrupt(cs, addr, client_key, request.original_instance_index, request.foliage_name,
                                   request.foliage_name_number, request.foliage_component_uuid,
                                   request.foliage_component_number);
            reply.answered();
            return;
        }
    }
    // The state the 945 names must be the state the instance stands in: the growth state this server wrote for it (Infancy, Juvenile:
    // docs/gathering-wire.md "The transition rule"), or for an instance it has not touched its paint state. A client that names another
    // is claiming the interaction of another state (docs/gathering-wire.md "The 945 FoliageState";
    // GatheringCatalog::painted_state). Empty and suppressed instances were refused above. A lower state than the
    // server's passes: when a stage runs out, the client shows the one before until the reopen arrives, and an
    // honest F in that window names it. That claims the cheaper interaction of the two (Juvenile pays the Medium
    // table), so only a higher one is reported.
    if (anticheat_tuning_.foliage_state.enabled) {
        auto painted = gathering_catalog().painted_state(foliage_cell_catalog(), request.foliage_name,
                                                         request.foliage_name_number, request.foliage_component_uuid,
                                                         request.foliage_component_number);
        // A node layout's foliage is not in the cell catalog but in the registry (the same fallback `GatheringCatalog::resolve` makes):
        // without it a client harvesting there named any state it liked.
        if (!painted)
            if (const auto* component = node_foliage_registry_.find_component(
                    request.foliage_name, request.foliage_name_number, request.foliage_component_uuid,
                    request.foliage_component_number);
                component && component->dde_record_id)
                painted = gathering_catalog().painted_state_of(*component->dde_record_id);
        if (const auto ref = find_foliage_component_state(request.foliage_name, request.foliage_name_number,
                                                          request.foliage_component_uuid, request.foliage_component_number);
            painted && ref)
            if (const auto grown = ref->state->states_of(static_cast<uint32_t>(request.original_instance_index)))
                painted = *grown;
        if (painted && request.foliage_state > *painted) {
            aoc::anticheat::report(aoc::anticheat::Kind::foliage_state, client_key,
                                   fmt::format("harvests \"{}\" in state {}, the instance stands in {}", safe_foliage_name,
                                               request.foliage_state, *painted));
            send_foliage_interrupt(cs, addr, client_key, request.original_instance_index, request.foliage_name,
                                   request.foliage_name_number, request.foliage_component_uuid,
                                   request.foliage_component_number);
            reply.answered();
            return;
        }
    }
    // The 945 request names a certification state the client already
    // checked -- it is a trust boundary, not only a UI gate
    // (docs/gathering-wire.md "Certification gate"). Stage 1 grants
    // every profession Novice and nothing higher, so any interaction
    // that asks for more never passes here yet -- except a profession
    // AOC_CERT_OVERRIDE (config/dev_settings.h) names, which is why this
    // gate and the field-5 certification send both call
    // effective_certification() rather than each hardcoding Novice.
    // Fails *closed*: a tier this server cannot resolve (the
    // certifications export missing, or an unrecognised guid) rejects
    // rather than defaulting to Novice -- `value_or(0)` here would have
    // let every gate through silently.
    if (!certification_gate(result.session.node, state->identity.id, state->identity.name, "\"" + result.session.node.profession + "\"",
                            "Gathering", " (profession-certifications.json not loaded, or an unknown guid)")) {
        send_foliage_interrupt(cs, addr, client_key, request.original_instance_index, request.foliage_name,
                               request.foliage_name_number, request.foliage_component_uuid,
                               request.foliage_component_number);
        reply.answered();
        return;
    }
    // The interaction's own GatheringDurationFormula (docs/gathering-
    // wire.md "Loot roll"), shared with a hunting-carcass harvest
    // (handle_hunting_interaction below).
    apply_gathering_duration_formula(result.session.node, state->identity.id, state->identity.name, "Gathering");
    // A second 945 while a session is already running replaces it here:
    // the running one grants nothing, the new one gets its own
    // FoliageData start. A harvest of anything else is interrupted first
    // -- the 175 and the FoliageData reset, so the client leaves that
    // harvest and can start it again (`commit_gathering`; live
    // 2026-10-01, a snowdrop's 78 overwrote a running herb harvest and
    // left the client gathering for good).
    commit_gathering(cs, addr, client_key, result.session);
    emit::FoliageDataFields fields;
    fields.duration = static_cast<float>(result.session.node.duration_s);
    fields.server_start_time = result.session.started_at;
    fields.original_instance_index = request.original_instance_index;
    // Echoes the REQUEST's own name/UUID/index, not any catalog kind's --
    // that is what the client's OnRep needs to fire on the clicked
    // instance (docs/open-defects.md).
    fields.foliage_name = request.foliage_name;
    fields.foliage_name_number = request.foliage_name_number;
    fields.foliage_component_uuid = request.foliage_component_uuid;
    fields.foliage_component_number = request.foliage_component_number;
    fields.foliage_state = request.foliage_state;
    fields.tool_record_id = result.session.tool.variant.item_id;
    if (const auto guid = emit::CharacterGuidCodec::parse(result.session.tool.id))
        fields.tool_item_instance_guid = *guid;
    if (!send_foliage_data(cs, addr, client_key, fields)) {
        spdlog::warn("[Gathering] FoliageData start could not be sent to {}", client_key);
        cs.gathering.reset();
        send_foliage_interrupt(cs, addr, client_key, request.original_instance_index, request.foliage_name,
                               request.foliage_name_number, request.foliage_component_uuid,
                               request.foliage_component_number);
        reply.answered();
        return;
    }
    reply.answered();
    spdlog::info("[Gathering] {} starts harvesting \"{}\" ({}#{}), due in {:.1f}s", state->identity.name,
                 result.session.node.foliage_name, result.session.node.foliage_component_uuid,
                 result.session.node.foliage_component_number, result.session.node.duration_s);
}


// Retail's callout instead of loot when a harvest's reward has nowhere
// to go (pkt 904, docs/gathering-wire.md "Bag full: callout instead of
// loot"): send_expiring_callout with its text.
void GameServer::send_inventory_full_callout(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    send_expiring_callout(cs, addr, client_key, "Unable to loot, not enough inventory space.");
}


// A callout with `text` that expire_gathering_callout deletes again about
// 3s later: the bag-full line above and the player trade's cooldown line
// (docs/player-trade.md:2834-2859), which share the connection's callout
// state. Its type, chat category and node level are CalloutQueueCodec's:
// General, DEFAULT, 0, as the cooldown capture's (docs/player-trade.md:775).
// Sent reliably: this server's delta is never re-diffed against
// acknowledged state the way retail's own unreliable send apparently is
// (protocol notes:86), so BaseReplicationKey staying
// equal to what the client actually has depends on ordered, guaranteed
// delivery here. If a previous callout's deletion has not gone out yet,
// this delta deletes it and adds the new one together, so its
// ReplicationID cannot leak (docs/gathering-wire.md).
void GameServer::send_expiring_callout(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                           std::string_view text) {
    namespace emit = aoc::protocol::emit;
    emit::CalloutQueueItem item;
    item.replication_id = cs.callout_next_replication_id++;
    item.message = text;
    item.creation_time_ticks = fdatetime_now_ticks();
    if (const auto guid = emit::CharacterGuidCodec::parse(random_item_instance_id())) item.key = *guid;
    // Not committed to `cs` until the send actually succeeds (below): a
    // failed send must not advance the array key or record a pending
    // delete for a delta the client never received.
    const auto base_key = cs.callout_array_key;
    const auto array_key = base_key + 1;
    const auto delta = cs.callout_pending_delete
        ? emit::CalloutQueueCodec::replace_item(cs.callout_pending_delete->first, item, array_key, base_key)
        : emit::CalloutQueueCodec::add_item(item, array_key, base_key);
    const auto block = controller_rpc_block(emit::CalloutQueueCodec::kField, delta);
    if (!send_reliable_blocks(cs, addr, client_key, kControllerChannel, block)) {
        spdlog::warn("[Callout] \"{}\" could not be sent to {}", text, client_key);
        return;
    }
    cs.callout_array_key = array_key;
    cs.callout_pending_delete = {item.replication_id, std::chrono::steady_clock::now() + std::chrono::milliseconds(3033)}; // pkt 1100 is +3.033s
}


// Every heartbeat, alongside finish_gathering: deletes the callout
// send_expiring_callout sent (the bag-full line, the player trade's
// cooldown line) again once its 3s are up (pkt 1100's own delta shape).
void GameServer::expire_gathering_callout(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    if (!cs.callout_pending_delete || std::chrono::steady_clock::now() < cs.callout_pending_delete->second) return;
    const auto id = cs.callout_pending_delete->first;
    namespace emit = aoc::protocol::emit;
    // Not committed until the send succeeds (below): a failed send must
    // not advance the array key or forget the pending delete, or the
    // next heartbeat would never retry it.
    const auto base_key = cs.callout_array_key;
    const auto array_key = base_key + 1;
    const auto delta = emit::CalloutQueueCodec::remove_item(id, array_key, base_key);
    const auto block = controller_rpc_block(emit::CalloutQueueCodec::kField, delta);
    if (!send_reliable_blocks(cs, addr, client_key, kControllerChannel, block)) {
        spdlog::warn("[Callout] The deletion of a callout could not be sent to {}", client_key);
        return;
    }
    cs.callout_array_key = array_key;
    cs.callout_pending_delete.reset();
}


// TEST-ONLY live-test switch: forces every gathered item's quality to a
// fixed value, so a loot pile's rarity colour can be eyeballed without
// waiting on the drop odds. Read once and cached via dev_settings
// (AOC_GATHERING_FORCE_QUALITY, config/dev_settings.h) -- 0 means off.
// Lives here, where finish_gathering consumes the roll, not inside the
// pure GatheringRoll (world/gathering.h) -- so test_gathering_roll and
// friends are unaffected.
std::optional<uint32_t> GameServer::gathering_force_quality_test_only() {
    static const std::optional<uint32_t> forced = [] {
        const uint32_t value = aoc::config::dev_settings::uint("AOC_GATHERING_FORCE_QUALITY");
        if (value == 0) return std::optional<uint32_t>{};
        spdlog::info("[Gathering] TEST: quality forced to {}", value);
        return std::optional<uint32_t>{value};
    }();
    return forced;
}


// AOC_CERT_OVERRIDE (config/dev_settings.h), parsed once. Shared by
// effective_certification() and effective_leveling_experience() below,
// so the text is read and the pairs resolved only the first time either
// is called -- any pair the parser could not resolve is logged here,
// once; leveling_types.h takes no logging dependency of its own.
const aoc::world::CertificationOverrideResult& GameServer::certification_overrides() {
    static const aoc::world::CertificationOverrideResult parsed = [this] {
        const auto text = aoc::config::dev_settings::text("AOC_CERT_OVERRIDE");
        auto result = aoc::world::parse_certification_overrides(text, leveling_catalog());
        for (const auto& skipped : result.skipped) spdlog::warn("[CertOverride] {}", skipped);
        return result;
    }();
    return parsed;
}


// TEST-ONLY live-test switch: reports a higher certification tier than
// the one every character actually holds (Novice unless promoted), for the professions named
// in AOC_CERT_OVERRIDE (config/dev_settings.h,
// world::parse_certification_overrides). The client itself refused to
// equip Gear_Artisan_Mining_Shirt_T2 for a Novice character and sent no
// activation RPC at all, and the refusal message named the Apprentice
// certification (live, 2026-09-24) -- this switch is how a live test
// gets a character past that client-side gate without real promotion
// via artisan XP (backlog). Both the field-5 certification send
// (game_server_world_entry.inl) and this file's own gate below call
// through here, so client and server always agree on the same tier.
// An override first, else the tier the character holds above Novice
// (player.character_certifications, `stored_.certification`), else
// catalog.starting_certification() -- with no row and no override,
// byte-identical to before promotion existed.
uint64_t GameServer::effective_certification(const std::string& character_id, uint64_t leveling_type_id) {
    return aoc::world::resolve_certification(certification_overrides(), stored_.certification(character_id, leveling_type_id),
                                             leveling_catalog(), leveling_type_id);
}


// TEST-ONLY: the XP floor AOC_CERT_OVERRIDE puts under a profession's
// replicated total (world::leveling_experience_floor), so a gear or
// recipe check that reads the profession's own XP off the wire, rather
// than the certification guid effective_certification() already
// raises, agrees with the same tier: Apprentice (min_level 10) floors
// at 40000, Journeyman (20) at 160000
// (design/profession-certifications.json, design/profession-level-
// curves.json). 0 for a profession AOC_CERT_OVERRIDE does not name --
// byte-identical to before this switch existed. Never reads or writes
// stored XP; the caller adds this to the real total, wire only.
int64_t GameServer::effective_leveling_experience(const aoc::world::LevelingType& profession) {
    const auto& parsed = certification_overrides();
    const auto it = parsed.overrides.find(profession.id);
    if (it == parsed.overrides.end()) return 0;
    return aoc::world::leveling_experience_floor(profession, leveling_catalog(), it->second);
}


// Applies effective_leveling_experience()'s floor to a copy of a
// snapshot's own leveling_experience map -- in place, but the snapshot
// itself is always a fresh copy out of `character_states_.snapshot()`,
// never the stored state, so nothing persisted changes. An overridden
// profession with no XP entry yet gets one (professions() is only 22
// records, this runs once per bootstrap and once per replication poll).
// Unset AOC_CERT_OVERRIDE: every profession floors at 0 and this is a
// no-op, so the map -- and everything built from it -- stays byte-
// identical to before this switch existed.
void GameServer::apply_leveling_experience_overrides(aoc::world::CharacterSnapshot& state) {
    for (const auto& profession : leveling_catalog().professions()) {
        const auto floor = effective_leveling_experience(profession);
        if (floor <= 0) continue;
        // Added, not max()ed: under a max() every real gain below the
        // floor left the replicated total unchanged, so the client showed
        // no XP toast for it (live 2026-09-25). Floor plus real XP keeps
        // the tier's level and still moves with every gain.
        state.leveling_experience[profession.id] += floor;
    }
}


// The roll, grant, XP, storage-change toast and bag-full overflow pile
// one harvest's reward is worth -- factored out of finish_gathering so a
// hunting-carcass harvest (game_server_gathering.inl's
// `handle_hunting_interaction`, docs/gathering-wire.md "Hunting
// carcass") and a foliage harvest share the one path. `pile_position` is
// the ground pile's own resolved position for an overflow item that
// does not fit any bag -- the foliage instance's own spawn point
// (design/foliage-instances.json) for a foliage harvest, the carcass's
// own position for a hunting one; nullopt when the caller has no better
// position than the harvester's own (foliage: no design/foliage-
// instances.json entry for this instance), in which case the harvester's
// own feet are the fallback -- `cs.position_current`, else
// `cs.position_last_saved` (aoc::world::gathering_overflow_spot). A
// caller-resolved `pile_position` does not need the harvester's own
// position known at all. Returns whether the grant path was
// reached at all -- false on any of the three rejections right below,
// true from here on regardless of what the grant itself does further
// down (including a caught exception) -- exactly the condition the old,
// unfactored finish_gathering used to gate foliage depletion on its own
// final `else` branch; `finish_gathering` below deplete()s only when
// this returns true, so a hunting harvest (which never reaches
// depletion at all) and the three rejections here behave identically to
// before this function existed.
//
// AFK fishing (fishing.inl, docs/fishing.md "The result of a cycle")
// pays its catch through here too: `prepare_roll` gives the roll the
// answers a fishing tier table's predicate asks (the Fishing
// certification and the rod's tier, world/fishing/fishing_roll.h), and
// `rolled` hands back what the roll made, so the caller can tell a
// catch from an empty cast. Every other caller passes neither and is
// unchanged.
bool GameServer::grant_gathering_reward(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const aoc::world::CharacterSnapshot& state, const aoc::world::GatheringNode& node,
                            const std::optional<aoc::net::CharacterPosition>& pile_position,
                            const std::function<void(aoc::world::GatheringRollContext&)>& prepare_roll,
                            aoc::world::RollResult* rolled) {
    // What each log line below names: the foliage's own name for a
    // foliage harvest, the creature's own archetype (its actor id if its
    // population entry has since despawned) for a hunting-carcass one --
    // whose GatheringNode carries no foliage_name at all
    // (docs/gathering-wire.md "Hunting carcass").
    const std::string subject = node.carcass_actor
        ? [&] {
              const auto pop = population_actors_.find(node.carcass_actor);
              return pop != population_actors_.end() ? pop->second.placement.archetype
                                                      : fmt::format("actor {:#x}", node.carcass_actor);
          }()
        : node.foliage_name;
    const auto* reward_table = gathering_catalog().reward_table(node.reward_table_id);
    const auto design = character_states_.stat_design();
    auto sheet_input = character_states_.sheet_input(state.identity.id);
    if (!reward_table) {
        spdlog::warn("[Gathering] {} finished \"{}\" but reward table {:#x} is not a resident record -- no loot",
                    state.identity.name, subject, node.reward_table_id);
        return false;
    }
    if (!design || !sheet_input) {
        spdlog::warn("[Gathering] {} finished \"{}\" but no stat design data is loaded -- no loot",
                    state.identity.name, subject);
        return false;
    }
    // Hunting records carry target_foliage_state 3 (kFoliageStateEmpty)
    // same as a depletable foliage species, but never have a
    // FoliageComponentState to look up -- gated on `!node.carcass_actor`
    // so a hunt does not run this scan at all, not just skip its result.
    if (!node.carcass_actor && node.target_foliage_state == aoc::world::kFoliageStateEmpty &&
        [&] {
            const auto ref = find_foliage_component_state(node.foliage_name, node.foliage_name_number,
                                                          node.foliage_component_uuid, node.foliage_component_number);
            return ref && ref->state->depleted(static_cast<uint32_t>(node.original_instance_index));
        }()) {
        // Another harvest (a retry from this same connection, or
        // someone else's) emptied this instance between the 945's
        // own check and this finish -- grant nothing, not even
        // XP, and log it (docs/gathering-wire.md "Depletion on the
        // wire").
        spdlog::info("[Gathering] {} finished \"{}\" but idx {} was emptied by another harvest first -- no loot",
                    state.identity.name, subject, node.original_instance_index);
        return false;
    }
    // The tool's wear (docs/durability.md "Tools"): the interaction's own
    // DurabilityLossFormula off the tool the harvest started with, stored
    // and told with a 302 before the grant -- retail's order, the 302 ahead
    // of the reward's 236 in one packet (ASH Adol pkt 850) -- and before
    // the grant's `before` inventory is read, so the storage change below
    // diffs from the worn tool. An interrupted harvest never comes here, and
    // never wears (retail: one 302 in a capture with a refused 945). Not a
    // fishing cycle (`rolled` set): fishing wears its rod itself, once a
    // cycle (fishing.inl wear_fishing_rod).
    //
    // The wear is stored before the reward, as a commit of its own, and
    // stays when the reward then fails: a load or a grant below that throws
    // anything but std::invalid_argument (a dropped database connection)
    // reaches the catch at the end, "no loot or XP", and the tool has lost
    // durability for a harvest that paid nothing. No capture shows a failed
    // grant, so there is no retail order to copy; every finished harvest wears
    // the tool first, kept by the owner's decision of 2026-10-09
    // (docs/durability.md "Tools", docs/open-defects.md).
    if (!rolled) durability().wear_gathering_tool(cs, client_key, state, node, subject);
    aoc::world::GatheringRollContext ctx;
    // GetSourceCertificationTier's "recipeCert" is the
    // interaction's own required tier, not the player's
    // (docs/gathering-wire.md "Loot roll") -- resolved the same
    // way the start-time gate above resolves it; unresolved
    // reads as tier 0 here (Novice pricing) rather than
    // rejecting a harvest already in progress.
    ctx.certification_tier = leveling_catalog().tier_of(node.certification_id).value_or(0);
    ctx.base_gathering_duration = node.duration_s;
    // GetGatherableActorRarity(): unset for an ordinary foliage/945-path
    // harvest (carcass_actor is also unset there, but gatherable_actor is the
    // field that means anything to this hook -- docs/gathering-wire.md
    // "Rarity"), the node's own tier for the actor path.
    if (node.gatherable_actor) ctx.gatherable_actor_rarity = node.gatherable_rarity;
    // GetNodeBiome(): the Biome of the zone of influence the node stands in
    // -- the foliage instance's, the GatherableActor's or the carcass's own
    // position (`pile_position`), the harvester's where the caller has none
    // -- looked up in the same area map a creature's loot and a fishing
    // spot read (design/creature-zones.json, CreatureLootCatalog::zone_at).
    // The mining stones pick their bonus pool by it: an Anvils
    // (TabletopMountains) granite pays Tendonite and Rough Roughrime, a
    // Riverlands one Zinc and Rough Ruby (docs/gathering-wire.md "Loot
    // roll"). No map, or a point in no ZOI: unset, -1, the ungated pools.
    // world/gathering/node_biome.h; test_gathering_roll follows two Anvils
    // granites through it and pins this line ahead of prepare_roll.
    const auto where = aoc::world::gathering_node_biome(creature_loot(), pile_position, cs.position_current);
    ctx.node_biome = where.biome;
    // The harvester's quest, for a quest drop: Plant_Daffodil's Solvanna Root drops only while The Final Call's 05d is
    // Active and fewer than five roots are carried (world/loot_quest_state.h, docs/gathering-wire.md "Quest drops").
    // Asked only when a table reaches the question; the roll is over before this function returns, so the
    // references hold. Quests off, or not readable: no objective is Active. test_gathering_roll pins both lines
    // ahead of the roll.
    ctx.objective_state_equals = [this, &cs, &state](std::string_view objective,
                                                     std::string_view asked) -> std::optional<bool> {
        if (story_catalog().empty() || !story_settings().story_quests) return false;
        const auto* book = story_book(cs, state);
        if (!book) return false;
        return aoc::world::LootQuestState(story_catalog(), *book).objective_state_equals(objective, asked);
    };
    // Player_GetItemCount: what the character carries of one item, the backpack, the quest storage and the resource
    // bags (the same stacks a Collect objective counts, InventorySnapshot::for_each_carried).
    ctx.item_count = [this, id = state.identity.id](uint64_t item) -> std::optional<uint32_t> {
        try {
            const auto inventory = inventory_repository().load(id);
            if (!inventory) return std::nullopt;
            uint32_t carried = 0;
            inventory->for_each_carried([&](const aoc::items::ItemInstance& stack) {
                if (stack.variant.item_id == item) carried += stack.quantity;
            });
            return carried;
        } catch (const std::exception&) {
            return std::nullopt;
        }
    };
    ctx.has_item_equipped = [this, id = state.identity.id](uint64_t item) -> bool {
        try {
            const auto inventory = inventory_repository().load(id);
            if (!inventory) return false;
            for (const auto& [slot, inst] : inventory->equipment)
                if (inst.variant.item_id == item) return true;
        } catch (const std::exception&) {}
        return false;
    };
    ctx.relic_instances_available = [this](uint64_t relic) -> int32_t {
        return relic_instances_available(std::to_string(relic));
    };
    // A caller's own answers for the roll (fishing.inl: the Fishing
    // certification and the rod's tier) -- after the biome, so a caller
    // can still override it.
    if (prepare_roll) prepare_roll(ctx);
    std::mt19937 rng(static_cast<uint32_t>(aoc::util::random_seed64()));
    sheet_input->extra = ctx.extra(rng);
    aoc::stats::StatSheet sheet(*design, std::move(*sheet_input));
    auto roll = aoc::world::GatheringRoll::roll(gathering_catalog(), *reward_table,
                                                design_catalogs().definitions, sheet, ctx, rng);
    // This server's own tuning layer (config/gathering-tuning.json,
    // src/world/gathering/gathering_tuning.h, docs/gathering-wire.md "Rarity"):
    // off by default (retail's own formulas run unchanged); the one
    // knob it has today only means anything for a GatherableActor's own
    // rarity, so it is applied here only for that path. A freehold's planted
    // plant is the exception to "off": its harvest is never below the floor of
    // the rarity it was planted with, the switch notwithstanding -- the user's
    // decision of 2026-10-15 (docs/freeholds.md "Planting"), told to
    // raise_quality by the node's own `gatherable_planted`.
    if (node.gatherable_actor)
        for (auto& item : roll.items)
            gathering_tuning().raise_quality(item.quality, node.gatherable_rarity, node.gatherable_planted);
    // TEST-ONLY: AOC_GATHERING_FORCE_QUALITY overrides every
    // item's quality after the normal roll -- quantities and XP
    // above are unaffected.
    if (const auto forced_quality = gathering_force_quality_test_only())
        for (auto& item : roll.items) item.quality = *forced_quality;
    // The owner's rune rule (config/items-tuning.json): after the tuning above, so the pile and the bag agree.
    for (auto& item : roll.items) item.quality = design_catalogs().definitions.canonical_quality(item.item_id, item.quality);
    // The operator's live harvest_yield factor (features/live_rates): foliage, actors, carcasses and fishing alike.
    for (auto& item : roll.items) item.quantity = aoc::live_rates::scaled_count(item.quantity, aoc::live_rates::Rate::HarvestYield);
    if (rolled) *rolled = roll;
    std::set<std::string> logged_notes;
    for (const auto& note : roll.notes)
        if (logged_notes.insert(note).second) spdlog::info("[Gathering] {}: {}", state.identity.name, note);

    try {
        const auto before = inventory_repository().load(state.identity.id);
        if (!before) throw std::invalid_argument("No inventory to grant into");
        auto latest = *before;
        // The item ledger's reason is the drop log's kind of this harvest (told below, once, by what was made).
        const auto harvest_reason = node.carcass_actor ? aoc::storage::pg::ItemReason::Hunt : rolled ? aoc::storage::pg::ItemReason::Fish : aoc::storage::pg::ItemReason::Gather;
        bool granted_any = false, no_room = false;
        std::vector<std::string> granted, skipped;
        // What did not fit, for the ground pile below
        // (docs/gathering-wire.md "Ground LootPile") -- retail's
        // own capture only ever shows one item failing to fit at
        // a time, so a multi-item pile is this server's own
        // reading of "the same shape, more items", not an
        // evidenced one (matching the callout's own comment
        // above it).
        std::vector<aoc::world::RolledItem> unfit;
        std::vector<uint64_t> landed;   // what reached the bags, for the story quests' Gather Materials
        std::vector<aoc::drop_log::DropItem> created;   // what the harvest made -- into the bags or onto the ground pile --, for the drop log
        struct DestinyGathered { uint64_t item; uint32_t quantity; uint32_t quality; };
        std::vector<DestinyGathered> destiny_gathered;
        // A freehold's planted plant is harvested once: its row goes in the same
        // transaction as the loot's first save (freehold_harvest_grant,
        // freehold_planting.inl), so a crash cannot bring back a full-grown plant
        // that has paid. Empty for every other harvest, which grants as it always did.
        std::string plant_row = node.gatherable_planted
            ? freehold_planting_.id_of(node.gatherable_actor) : std::string();
        for (const auto& item : roll.items) {
            const auto label = std::to_string(item.item_id) + " x" + std::to_string(item.quantity)
                + " (quality " + std::to_string(item.quality) + ")";
            try {
                const auto grant = postgres_inventory().with_reason({harvest_reason}, [&] {
                    return freehold_harvest_grant(plant_row, [&] {
                        return equipment_service().grant_up_to(
                            state.identity.id, state.identity.class_name, latest.backpack_capacity, item.item_id,
                            item.quantity, &GameServer::random_item_instance_id, fdatetime_now_ticks(), item.quality);
                    });
                });
                if (grant.granted > 0) {
                    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}
                        .apply(state.identity.id, grant.inventory);
                    latest = grant.inventory;
                    granted_any = true;
                    landed.push_back(item.item_id);
                    created.push_back({item.item_id, static_cast<uint32_t>(grant.granted), item.quality, -1});
                    // The Destinies' gathering tasks, asked once the harvest's own storage change is out: a task it
                    // finishes may pay an item, and sent between two grants that item's Add would go out twice.
                    destiny_gathered.push_back({item.item_id, static_cast<uint32_t>(grant.granted), item.quality});
                    // grant.granted, not the rolled item.quantity `label`
                    // uses: grant_up_to can grant less than the roll, and
                    // the log must say what actually landed.
                    granted.push_back(std::to_string(item.item_id) + " x" + std::to_string(grant.granted)
                        + " (quality " + std::to_string(item.quality) + ")");
                }
                if (grant.granted < item.quantity) {
                    // What did fit above stays granted; XP is
                    // paid regardless (docs/gathering-wire.md
                    // "Bag full: callout instead of loot"); one
                    // callout covers the whole harvest, not one
                    // per item that missed. grant_up_to fills
                    // equal stacks and free cells first
                    // (equipment_service.h), so this is only the
                    // part that did not fit, not the whole
                    // rolled quantity.
                    no_room = true;
                    auto remainder = item;
                    remainder.quantity = item.quantity - grant.granted;
                    created.push_back({item.item_id, remainder.quantity, item.quality, -1});   // onto the ground pile below
                    skipped.push_back(label + ": no room for " + std::to_string(remainder.quantity) + " of it");
                    unfit.push_back(remainder);
                }
            } catch (const std::invalid_argument& ex) {
                // An item the bags refuse outright -- no resource bag
                // worn at all (EquipmentService::accepting_bags: a worn
                // bag takes every resource, docs/resource-bag-wire.md
                // "Which resources a bag takes (2026-10-17)"), or a
                // non-resource item and a full backpack
                // (first_free_backpack_slot) -- distinct from "the bag
                // is full": no callout fires for it, and it does not
                // take the rest of the harvest with it. Items granted
                // above this one stay granted. A real item still goes
                // on the ground pile below rather than vanishing;
                // only an item that could never come off a
                // pile is dropped: an id the catalog does not know
                // (LootPile::top_rarity throws on it) or one with no
                // creation policy (taking it back would refuse it the
                // same way grant_up_to just did).
                const auto& definitions = design_catalogs().definitions;
                if (definitions.all().contains(item.item_id) &&
                    aoc::items::ItemCreationRules(definitions).create(item.item_id, fdatetime_now_ticks(),
                                                                      item.quality)) {
                    unfit.push_back(item);
                    created.push_back({item.item_id, item.quantity, item.quality, -1});   // onto the ground pile below
                    skipped.push_back(label + ": " + ex.what() + " -- left on the ground");
                } else {
                    skipped.push_back(label + ": " + ex.what());
                }
            }
        }
        // Told to the drop log by what was made, not by what was rolled: an item no bag takes and no pile can hold is not in it. The resource is the
        // reward table's (one per species of plant, ore, carcass or fishing tier), not the foliage cell's actor name, which names a cell.
        const std::string resource = reward_table->name.empty() ? fmt::format("{:#x}", node.reward_table_id) : reward_table->name;
        const std::string resource_name = node.carcass_actor ? subject : node.profession;   // a carcass by its creature; a plant or ore by its profession
        if (drop_log_.running()) drop_log_.record(node.carcass_actor ? aoc::drop_log::Kind::Hunt : rolled ? aoc::drop_log::Kind::Fish : aoc::drop_log::Kind::Gather, state.identity.id, resource, resource_name, std::move(created), static_cast<int64_t>(where.zoi));
        // The plant's row, when the loot's own save did not take it (nothing fit, so
        // nothing was saved): gone now, before a ground pile is written below, so a
        // crash loses a pile and never leaves a plant that pays twice. A delete that
        // throws is the planting tick's to repeat.
        freehold_harvest_row_gone(plant_row);
        // Profession XP (4), and Adventuring (1) where the
        // table names it -- the oak's own table does
        // (AdventuringXP_Activity_Harvest_Medium), and pkt 718's
        // ExperienceDebt decrement in the same capture is
        // consistent with an adventuring gain
        // (docs/gathering-wire.md "Loot roll"). The debt itself
        // is not modelled.
        std::map<uint64_t, int64_t> profession_xp;
        int64_t adventuring_xp = 0;
        for (const auto& xp : roll.experience) {
            if (xp.amount == 0) continue;
            if (xp.experience_type == aoc::world::kExperienceContextProfession) {
                const auto leveling_type = xp.leveling_type_id ? xp.leveling_type_id : node.leveling_type_id;
                if (leveling_type) profession_xp[leveling_type] += static_cast<int64_t>(std::lround(xp.amount));
            } else if (xp.experience_type == aoc::world::kExperienceContextAdventuring) {
                adventuring_xp += static_cast<int64_t>(std::lround(xp.amount));
            }
        }
        // Under the profession's certification cap, as our crafting's
        // XP is (artisan_xp.inl `profession_experience_cap`, Novice
        // 48,399; develop-sync S9).
        const auto xp_source = rolled ? aoc::telemetry::XpSource::Fish : aoc::telemetry::XpSource::Gather;
        for (const auto& [leveling_type, amount] : profession_xp) {
            const auto grant = character_states_.add_leveling_experience_capped(state.identity.id, leveling_type, amount,
                                                                                profession_experience_cap(state.identity.id, leveling_type));
            if (grant && telemetry_.on(aoc::telemetry::Family::Progression)) telemetry_.xp(state.identity.id, xp_source, "", leveling_type, amount, grant->granted());
        }
        if (adventuring_xp) {
            character_states_.grant_experience(state.identity.id, 0, adventuring_xp);
            if (telemetry_.on(aoc::telemetry::Family::Progression)) telemetry_.xp(state.identity.id, xp_source, "", 0, adventuring_xp, adventuring_xp);
        }
        // The node's own experience: flat, whatever the table says (node_experience.inl). Not for a fishing
        // cycle (`rolled` set): fishing earns it per catch, never per cast, and sends its own one line
        // (fishing.inl fishing_result; docs/fishing.md "The result of a cycle").
        if (!rolled) earn_gathering_node_experience(cs, client_key);
        if (granted_any && !send_storage_change(cs, addr, client_key, *before, latest, "", "Gathering", true))
            cs.equipment_restore_sent = false; // the containers go out again on the next heartbeat
        // The Destinies' gathering tasks: by the node's profession, what landed (features/destinies).
        for (const auto& landed_item : destiny_gathered)
            destinies_.on_gathered(client_key, destiny_relay_.profession_of(node.leveling_type_id), landed_item.item,
                                   landed_item.quantity, landed_item.quality);
        // A harvested material is a story quest's MaterialItemAcquisition
        // (Buckle Down's "Gather Materials", 1440-1443), and its Collect
        // objectives are asked now -- as a purchase, a craft or loot does
        // (story_quests.inl story_items_changed).
        if (!landed.empty()) story_items_changed(cs, client_key, "gathered", landed);
        // The Artisan commissions' Gather objectives: one count per harvest of an interaction they name (features/commissions).
        commission_progress_.harvested(cs, client_key, state, node.interaction_id);
        // A world event's Gather objective that names the interaction (M4b, features/dynamic_events).
        note_dynamic_event_gather(client_key, node.interaction_id);
        if (no_room) send_inventory_full_callout(cs, addr, client_key);
        // What did not fit -- a full bag's remainder, or an item no bag
        // takes at all -- lands on the ground instead of vanishing
        // (docs/gathering-wire.md "Ground LootPile"):
        // a pile owned by the harvester alone (LootPile::take checks the
        // owner), gone after AOC_LOOT_PILE_SECONDS unclaimed
        // (tick_loot_piles). It opens at `pile_position` when the caller
        // has one; at the harvester's own feet otherwise, from the live
        // position or, failing that, the last saved one
        // (aoc::world::gathering_overflow_spot).
        if (!unfit.empty()) {
            // ponytail: 88 cm is UE5's own stock ACharacter capsule half
            // height, not a retail-measured offset for this pile --
            // upgrade the day design/foliage-instances.json actually
            // names this instance.
            constexpr double kUnevidencedCapsuleHalfHeightCm = 88.0;
            const auto spot = aoc::world::gathering_overflow_spot(
                pile_position, cs.position_current, cs.position_last_saved, kUnevidencedCapsuleHalfHeightCm);
            std::string leftovers;
            for (const auto& item : unfit)
                leftovers += (leftovers.empty() ? "" : ", ") + std::to_string(item.item_id) + " x"
                    + std::to_string(item.quantity) + " (quality " + std::to_string(item.quality) + ")";
            if (!spot) {
                // No spot at all: a harvester whose position was never
                // known. Nothing can open a pile anywhere, so say exactly
                // what was lost, at error level, for a GM to restore.
                spdlog::error("[Gathering] {} ({}) has no known position: the harvest's leftovers [{}] "
                             "could not be left on the ground and are lost",
                             state.identity.name, state.identity.id, leftovers);
            } else {
                if (spot->at_harvester)
                    spdlog::info("[Gathering] {}'s harvest of \"{}\" has no known node position -- the "
                                "pile opens near the harvester's own feet instead", state.identity.name,
                                subject);
                auto pile_items = aoc::world::gathering_overflow_pile_items(
                    unfit,
                    [this](uint64_t item_id) { return equipment_service().max_stack_of({item_id, 0}); },
                    &GameServer::random_item_instance_id);
                // Its own try: the bags and XP above are already paid, so a
                // throw here must not reach the outer "no loot or XP" catch
                // and must still name what was left over.
                try {
                    // Empty only if every leftover had quantity 0, which the
                    // roll never yields (gathering.cpp drops those); no pile.
                    if (!pile_items.empty() &&
                        !spawn_loot_pile(state.identity.id, spot->at[0], spot->at[1], spot->at[2],
                                         std::move(pile_items)))
                        // spawn_loot_pile saves the row before it registers
                        // it, so a registration failure (NetGUID allocation)
                        // still leaves the pile in the database for
                        // restore_loot_piles at the next start -- delayed,
                        // not destroyed. Say so with the items named.
                        spdlog::error("[Gathering] {} ({}): the ground pile for [{}] could not open this "
                                     "session; unless its save failed too, it reopens at the next restart",
                                     state.identity.name, state.identity.id, leftovers);
                } catch (const std::exception& ex) {
                    spdlog::error("[Gathering] {} ({}): the ground pile for [{}] failed ({}); unless its "
                                 "row was saved, the leftovers are lost", state.identity.name,
                                 state.identity.id, leftovers, ex.what());
                }
            }
        }
        if (!granted.empty() || !skipped.empty()) {
            std::string summary;
            for (const auto& g : granted) summary += (summary.empty() ? "" : "; ") + g;
            for (const auto& s : skipped) summary += (summary.empty() ? "" : "; ") + std::string("skipped ") + s;
            spdlog::info("[Gathering] {} finishes harvesting \"{}\": {} -- {}", state.identity.name, subject, summary,
                         where.said);
        } else if (profession_xp.empty() && !adventuring_xp) {
            spdlog::info("[Gathering] {} finishes harvesting \"{}\" with an empty roll -- {}",
                        state.identity.name, subject, where.said);
        }
    } catch (const std::exception& ex) {
        spdlog::warn("[Gathering] Grant for {} failed, no loot or XP: {}", client_key, ex.what());
    }
    return true;
}


// Every heartbeat: whether the harvest in progress has run its duration,
// and if so rolls the reward table, grants every item the roll produced,
// grants the XP the roll produced (Profession, and Adventuring where the
// table names it -- docs/gathering-wire.md "Loot roll"), and resets the
// FoliageData block so the same instance index can be started again.
//
// Whether the gatherer is dead: shown dead to the client, or dead in the character state before the death has
// been shown. The dead earn nothing: no harvest is started, paid or settled for them.
bool GameServer::gatherer_dead(ClientState& cs, const std::string& client_key) {
    if (cs.player_death.shown_dead()) return true;
    return character_states_.read(client_key, [](const aoc::world::Character& character) {
        return character.dead();
    }).value_or(false);
}


// `settle`: an interrupt or a tool change pays a harvest already earned, before its `due` (GatheringSession).
void GameServer::finish_gathering(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, bool settle) {
    const double now = synchronized_seconds();
    if (!cs.gathering || !(settle ? cs.gathering->earned(now) : cs.gathering->due(now))) return;
    // A harvest that turns due, or is settled, after its gatherer died is not paid: the heartbeat can reach it
    // before the combat pass that interrupts it for the death (interrupt_gathering_if_broken), and the interrupt
    // is what it gets. interrupt_gathering never pays the dead, so this does not come back here.
    if (gatherer_dead(cs, client_key)) {
        interrupt_gathering(cs, addr, client_key, "died", /*tool_gone=*/true);
        return;
    }
    const auto session = *cs.gathering;
    cs.gathering.reset();
    const auto& node = session.node;
    if (telemetry_.on(aoc::telemetry::Family::Actions)) telemetry_.harvest(cs.char_id, node.foliage_name, aoc::telemetry::HarvestStage::Finished, cs.gathering_began, node.carcass_actor | node.gatherable_actor, cs.position_current ? &*cs.position_current : nullptr);
    const auto state = character_states_.snapshot(client_key);
    struct FinishRelay final : aoc::world::IHarvestFinishSink {
        GameServer& server;
        ClientState& cs;
        const sockaddr_in& addr;
        const std::string& client_key;
        const std::optional<aoc::world::CharacterSnapshot>& state;

        FinishRelay(GameServer& s, ClientState& c, const sockaddr_in& a, const std::string& k,
                    const std::optional<aoc::world::CharacterSnapshot>& st)
            : server(s), cs(c), addr(a), client_key(k), state(st) {}

        bool carcass_present(uint64_t carcass_actor) const override {
            return server.population_actors_.find(carcass_actor) != server.population_actors_.end();
        }
        void pay_hunting_carcass(const aoc::world::GatheringNode& node) override {
            server.finish_hunting_harvest(cs, addr, client_key, *state, node);
        }
        void fail_hunting_carcass(uint64_t carcass_actor, const char* why) override {
            server.fail_hunting_harvest(cs, addr, client_key, carcass_actor, why);
        }
        void finish_gatherable_actor(const aoc::world::GatheringNode& node) override {
            server.gatherable_actors().finish(server.clients_, cs, client_key, *state, node);
        }
        void fail_gatherable_actor(const aoc::world::GatheringNode& node, const char* why) override {
            server.gatherable_actors().abandon(cs, client_key, node.gatherable_actor);
            spdlog::warn("[Gatherable] {} harvest of {} (node {:#x}) ended at finish without reward ({}) -- "
                         "ChannelingData FINISH_FAIL sent and node released",
                         client_key, node.foliage_name, node.gatherable_actor, why);
        }
        void pay_foliage(const aoc::world::GatheringNode& node) override {
            // Whatever the grant or the depletion throws, the reset below still goes out: the client left its harvest only
            // on it (docs/gathering-wire.md "Every 945 is answered").
            try {
            auto instance_position = server.foliage_instance_positions().position(
                node.foliage_name, node.foliage_name_number, node.foliage_component_uuid, node.foliage_component_number,
                node.original_instance_index);
            // A settlement-centre instance (node_foliage.inl) is in no design file.
            if (!instance_position)
                instance_position = server.node_foliage_registry_.position(
                    node.foliage_name, node.foliage_name_number, node.foliage_component_uuid,
                    node.foliage_component_number, node.original_instance_index);
            // Depletion runs only when the grant reached its own grant path
            // (grant_gathering_reward's own return) -- exactly the old,
            // unfactored code's final `else` branch, which the three
            // rejections inside that function (reward table not resident, no
            // stat design/sheet input, idx already emptied) never reached
            // either.
            if (server.grant_gathering_reward(cs, addr, client_key, *state, node, instance_position)) {
                // The node itself: only a target of Empty is acted on here --
                // any other target keeps today's behaviour (loot and XP
                // above, no depletion), logged so a species that names one is
                // visible rather than silently ignored (docs/gathering-wire.md
                // "Depletion on the wire").
                if (node.target_foliage_state == aoc::world::kFoliageStateEmpty && node.empty_duration <= 0) {
                    // `respawn_at = now + empty_duration` would be `now`
                    // itself (or in the past) -- `expire` would remove the
                    // depletion again the very next tick, "Empty" for a
                    // fraction of a second. Treated as "this species has no
                    // depletion timer", not "instant respawn": no wire
                    // change at all, same as any other target.
                    spdlog::debug("[Gathering] {} finished \"{}\": empty_duration is {} (0 or unset) -- "
                                  "not depleted on the wire",
                                  state->identity.name, node.foliage_name, node.empty_duration);
                } else if (node.target_foliage_state == aoc::world::kFoliageStateEmpty) {
                    if (const auto ref = server.find_foliage_component_state(
                            node.foliage_name, node.foliage_name_number, node.foliage_component_uuid,
                            node.foliage_component_number)) {
                        // Empty, then the species' regrowth (docs/gathering-wire.md "The transition rule"): the
                        // spread Empty time at the swept season's rate, with the live HarvestRespawn factor on the
                        // nominal seconds as before.
                        const auto step = server.gathering_catalog().step_after(
                            node.foliage_data_id, aoc::world::kFoliageStateEmpty, server.foliage_season(),
                            server.synchronized_seconds(), aoc::live_rates::factor(aoc::live_rates::Rate::HarvestRespawn),
                            server.foliage_spread());
                        if (ref->state->deplete(static_cast<uint32_t>(node.original_instance_index),
                                                aoc::world::kFoliageStateEmpty, step.due, step.next)) {
                            if (ref->state->timed()) server.track_foliage_regrowth(ref->entry->actor.ObjectId);
                            server.mark_foliage_cell_dirty(ref->entry->actor.ObjectId);
                            server.foliage_cell_reopen_now(ref->entry->actor.ObjectId);
                        }
                    } else {
                        spdlog::warn("[Gathering] {} finished \"{}\" but its (cell, component) has no live "
                                     "FoliageComponentState -- not depleted on the wire",
                                     state->identity.name, node.foliage_name);
                    }
                } else {
                    spdlog::debug("[Gathering] {} finished \"{}\": target_foliage_state {} is not acted on, "
                                  "keeping today's behaviour",
                                  state->identity.name, node.foliage_name, node.target_foliage_state);
                }
            }
            } catch (const std::exception& ex) {
                spdlog::error("[Gathering] the harvest of \"{}\" by {} could not be paid: {} -- the FoliageData reset still "
                              "goes out", node.foliage_name, client_key, ex.what());
            }
            // The reset FoliageData, sent whether or not the grant succeeded: it
            // is what lets the client's OnRep fire for the next start of this
            // same instance index (docs/gathering-wire.md).
            server.send_foliage_data(cs, addr, client_key, aoc::protocol::emit::FoliageDataFields{});
        }
        void fail_foliage(const aoc::world::GatheringNode& node, const char* why) override {
            server.send_foliage_interrupt(cs, addr, client_key, node.original_instance_index, node.foliage_name,
                                          node.foliage_name_number, node.foliage_component_uuid,
                                          node.foliage_component_number);
            if (!server.send_foliage_data(cs, addr, client_key, aoc::protocol::emit::FoliageDataFields{}))
                spdlog::warn("[Gathering] FoliageData reset (failed finish) could not be sent to {}", client_key);
            spdlog::warn("[Gathering] {} harvest of \"{}\" ({}#{}) idx {} ended at finish without reward ({}) -- "
                         "175 and FoliageData reset sent",
                         client_key, node.foliage_name, node.foliage_component_uuid, node.foliage_component_number,
                         node.original_instance_index, why);
        }
    } relay(*this, cs, addr, client_key, state);
    aoc::world::HarvestFinish(relay).finish_node(node, state.has_value());
}


// Clears a hunting carcass's UInteractableComponent in place (`ic_channel_clear`:
// h3 InputEffectStatuses[0] = {0x18000000, 0/0/0} + h9 emptied) across observers
// without tearing down the creature's channel (#1104), falling back to dropping a
// view only when its channel send fails or the population entry is gone.
void GameServer::clear_hunting_carcass_channel(uint64_t actor, const std::string& skip_client_key) {
    // Drop views so the population tick reopens the carcass cleanly in its idle shape:
    // the unverified 0x18000000 IC delta left interrupted nodes stuck on the client.
    for (auto& [other_key, other_cs] : clients_) {
        if (other_key == skip_client_key) continue;
        let_go_of_population_view(other_cs, other_key, actor);
    }
}


// Ends a carcass harvest at finish time without a reward (`!state` in
// `finish_gathering`, or `actor` missing from `population_actors_` in
// `finish_hunting_harvest`): sends ChannelingData FINISH_FAIL and clears the
// carcass IC across observers, matching `interrupt_gathering`'s carcass branch.
void GameServer::fail_hunting_harvest(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                          uint64_t actor, const char* why) {
    namespace emit = aoc::protocol::emit;
    const auto pop = population_actors_.find(actor);
    const bool known = pop != population_actors_.end();
    const std::string archetype = known ? pop->second.placement.archetype : fmt::format("actor {:#x}", actor);
    if (!send_channeling_finish(cs, addr, client_key, known ? pop->second.guids.actor : emit::FIntrepidNetworkGUID{},
                                emit::InteractableChannelCodec::kChannelingFinishFail))
        spdlog::warn("[Hunting] ChannelingData finish (failed) could not be sent to {}", client_key);
    clear_hunting_carcass_channel(actor);
    spdlog::warn("[Hunting] {} harvest of {} (actor {:#x}) ended at finish without reward ({}) -- "
                 "ChannelingData FINISH_FAIL and IC clear sent",
                 client_key, archetype, actor, why);
}


// A hunting carcass's own finish: the roll/grant/XP path (shared with
// foliage through `grant_gathering_reward`) at the creature's own
// position, the kill (the same publish_npc_health/queue_npc_death path
// a combat kill takes), the IC lock to every observer and
// ChannelingData Status 1 (all four slots unset) to the harvester --
// no FoliageData reset, no depletion (docs/gathering-wire.md "Hunting
// carcass", "Harvest").
void GameServer::finish_hunting_harvest(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const aoc::world::CharacterSnapshot& state, const aoc::world::GatheringNode& node) {
    namespace emit = aoc::protocol::emit;
    const auto actor = node.carcass_actor;
    const auto pop = population_actors_.find(actor);
    if (pop == population_actors_.end()) {
        fail_hunting_harvest(cs, addr, client_key, actor,
                             "finish_hunting_harvest: carcass actor no longer in population_actors");
        return;
    }
    // The creature's own live position (npc_combat_, the same source
    // handle_hunting_interaction's own range gate reads), not
    // pop->second.placement's roster spawn point -- a creature that has
    // wandered since spawning drops its overflow pile where it stands,
    // not back at its spawn.
    const auto* npc = npc_combat_.find(actor);
    const aoc::net::CharacterPosition npc_xyz = npc ? aoc::net::CharacterPosition{npc->x, npc->y, npc->z}
        : aoc::net::CharacterPosition{pop->second.placement.x_cm, pop->second.placement.y_cm,
                                      pop->second.placement.z_cm};
    // A grant that throws (before grant_gathering_reward's own catch) ends the harvest as an interrupt does a
    // carcass's: FINISH_FAIL and every view dropped, so the client's bar ends and the carcass is free again. Without
    // this the throw left through the tick's catch with the bar open and the IC still in use.
    try {
        grant_gathering_reward(cs, addr, client_key, state, node, npc_xyz);
    } catch (const std::exception& ex) {
        const auto again = population_actors_.find(actor);
        const bool known = again != population_actors_.end();
        if (!send_channeling_finish(cs, addr, client_key, known ? again->second.guids.actor : emit::FIntrepidNetworkGUID{},
                                    emit::InteractableChannelCodec::kChannelingFinishFail))
            spdlog::warn("[Hunting] ChannelingData finish (not paid) could not be sent to {}", client_key);
        clear_hunting_carcass_channel(actor);
        spdlog::error("[Hunting] the harvest of actor {:#x} by {} could not be paid: {} -- FINISH_FAIL sent, the "
                      "carcass is free again", actor, state.identity.name, ex.what());
        return;
    }
    if (npc_combat_.kill(actor)) {
        publish_npc_health(cs, addr, client_key, actor);
        queue_npc_death(cs, actor);
        // Its carcass goes like any corpse with nothing on it, 15 s after the death (DeathLifespan, mob_loot.inl
        // `ensure_population_corpse`), and stays gone until the creature stands up at its point (`corpses_gone_`). A
        // hunting creature stands up in place, so `note_population_death` gives it no corpse of its own, and the
        // harvested body lay on its point for the whole respawn -- 20 to 60 minutes for the RVR_Hunting_Bear bears
        // (#535). INFERRED: retail's carcass goes; no capture follows one past its harvest.
        if (const auto* dead = npc_combat_.find(actor)) ensure_population_corpse(actor, dead->died_at);
    }
    const auto ic_guid = pop->second.guids.interactable;
    if (ic_guid.is_valid()) {
        const auto pawn = pawn_reference(client_key);
        const emit::FIntrepidNetworkGUID interacting_pawn{pawn.object_id, pawn.server_id, pawn.randomizer};
        const auto lock = emit::InteractableChannelCodec::ic_lock(
            ic_guid, interacting_pawn, emit::InteractableChannelCodec::kHuntingIcLockStatus);
        // Broadcast to every observer, the same set kill_npc's own
        // caller (tick_npc_attacks) sends a death to -- npc_observed
        // plus this connection's own channel for the actor.
        for (auto& [other_key, other_cs] : clients_) {
            if (other_cs.phase < ClientState::CONNECTED || !npc_observed(other_cs, actor)) continue;
            const auto channel = channel_for(other_cs, actor, 0);
            if (!channel || !send_reliable_blocks(other_cs, other_cs.addr, other_key, channel, lock))
                spdlog::warn("[Hunting] IC lock for actor {:#x} could not be sent to {}", actor, other_key);
        }
    }
    if (!send_channeling_finish(cs, addr, client_key, pop->second.guids.actor))
        spdlog::warn("[Hunting] ChannelingData finish could not be sent to {}", client_key);
    spdlog::info("[Hunting] {} finishes harvesting actor {:#x}", state.identity.name, actor);
}


// Extracted out of handle_hunting_interaction below (docs/gathering-wire.md
// "Certification gate", "Hunting carcass"), shared with the gatherable-
// actor field-78 path (src/net/gathering/gatherable_actors.h's own sink,
// `try_interact`): the certification gate, the duration formula and
// committing `cs.gathering` -- everything between a caller's own
// already-started `Gathering::start_interaction` result and that
// caller's own wire notification, which has to run after this and
// before `send_channeling_start` below, so neither a caller's own
// notification (hunting's IC channel-start broadcast to observers; a
// gatherable node's wake-up reopen to its one viewer) nor the
// ChannelingData send moves in here -- a pure move for hunting keeps
// both exactly where they already are, just reading `cs.gathering` back
// out afterward instead of the `result.session` this call now consumes.
// `carcass_actor` xor (`gatherable_actor`,`gatherable_rarity`) is the
// one field each caller's own GatheringNode needs beyond what
// `start_interaction` already filled in (0 = not this caller's kind).
// False (nothing committed) when the character is dead, or when the certification gate itself
// rejects -- it logs its own line, so the caller has nothing further to
// log and must not send its own notification or ChannelingData either.
bool GameServer::start_interaction_session(ClientState& cs, const std::string& client_key, aoc::world::GatheringSession session,
                               const aoc::world::CharacterSnapshot& state, const std::string& subject,
                               const char* log_tag, const char* unresolved_extra,
                               uint64_t carcass_actor, uint64_t gatherable_actor, uint8_t gatherable_rarity) {
    // A carcass is not harvested by the dead either (handle_foliage_interaction).
    if (refused_while_dead(cs, client_key, "gather")) return false;
    if (!certification_gate(session.node, state.identity.id, state.identity.name, subject, log_tag, unresolved_extra)) return false;
    apply_gathering_duration_formula(session.node, state.identity.id, state.identity.name, log_tag);
    if (carcass_actor) session.node.carcass_actor = carcass_actor;
    if (gatherable_actor) {
        session.node.gatherable_actor = gatherable_actor;
        session.node.gatherable_rarity = gatherable_rarity;
    }
    // Whatever else was being harvested ends first (`commit_gathering`):
    // live 2026-10-01 this very line, then a bare assignment, overwrote
    // a running herb harvest with a snowdrop's and the client never
    // heard the herb's end.
    commit_gathering(cs, cs.addr, client_key, std::move(session));
    return true;
}


// ── A harvest that ends without its reward ─────────────────────────────
// docs/gathering-wire.md "Interrupt: 175". The server decides: retail's
// client sends no cancel for foliage, and retail's one interrupt on the
// wire is its own 175. The rules for when are world/gathering/
// harvest_interrupt.h's; the sends are here.

/// Commits `session` as the harvest in progress. One of something else
/// still running is interrupted first; one of the same carcass, node or
/// foliage instance is simply restarted (`same_harvest_subject`) -- the
/// new start's own sends follow, and an interrupt's release would only
/// close the view the restart is about to use.
void GameServer::commit_gathering(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                      aoc::world::GatheringSession session) {
    // An axe harvest is paid when the client's last swing lands, not at Duration: the axe montage's authoring makes
    // the client plan one loop too many, so a tree paid at Duration fell at 80-90 % of the bar, mid-swing
    // (gathering_montage.h; docs/gathering-wire.md "Harvest bar"). The delay follows the Duration the client was sent
    // -- harvest speed from gear is already in it, so the client's plan and this one shrink together. Foliage only: a
    // gatherable actor's or a carcass's bar runs on ChannelingData, not measured. AOC_AXE_LAST_HIT_OFF pays at Duration.
    if (session.node.tool_slot == aoc::items::EquipSlot::Axe && !session.node.gatherable_actor &&
        !session.node.carcass_actor && !aoc::config::dev_settings::flag("AOC_AXE_LAST_HIT_OFF"))
        session.pay_after_s = aoc::world::axe_pay_delay_s(static_cast<float>(session.node.duration_s));
    if (cs.gathering && !aoc::world::same_harvest_subject(cs.gathering->node, session.node)) {
        interrupt_gathering(cs, addr, client_key, "replaced by another interaction");
    } else if (cs.gathering && (cs.gathering->node.carcass_actor || cs.gathering->node.gatherable_actor)) {
        // #652: end and zero ChannelingData's reflected UPROPERTY shadow buffer before send_channeling_start
        // sends the restarted session on the same target actor, without closing the actor view.
        namespace emit = aoc::protocol::emit;
        emit::FIntrepidNetworkGUID prev_target{};
        if (cs.gathering->node.carcass_actor) {
            if (const auto pop = population_actors_.find(cs.gathering->node.carcass_actor);
                pop != population_actors_.end())
                prev_target = pop->second.guids.actor;
        } else if (const auto actor_guid = gatherable_actors().actor_guid(cs.gathering->node.gatherable_actor)) {
            prev_target = *actor_guid;
        }
        send_channeling_finish(cs, addr, client_key, prev_target,
                               emit::InteractableChannelCodec::kChannelingFinishFail);
    }
    // The same subject started again (nothing above interrupted it): the harvest that was open ends, so every start has an end.
    if (cs.gathering && telemetry_.on(aoc::telemetry::Family::Actions)) telemetry_.harvest(cs.char_id, cs.gathering->node.foliage_name, aoc::telemetry::HarvestStage::Interrupted, cs.gathering_began, cs.gathering->node.carcass_actor | cs.gathering->node.gatherable_actor, cs.position_current ? &*cs.position_current : nullptr);
    cs.gathering = std::move(session);
    cs.gathering_began = std::chrono::steady_clock::now();
    if (telemetry_.on(aoc::telemetry::Family::Actions)) telemetry_.harvest(cs.char_id, cs.gathering->node.foliage_name, aoc::telemetry::HarvestStage::Start, cs.gathering_began, cs.gathering->node.carcass_actor | cs.gathering->node.gatherable_actor, cs.position_current ? &*cs.position_current : nullptr);
}


/// Ends the harvest in progress, if there is one, without its reward:
/// nothing granted, nothing depleted or gathered, no XP. The client is
/// told it ended, the way each kind's start told it it began, and
/// whatever the harvest held is let go at once, so the same player can
/// start it again straight away. Every call logs one "stops harvesting"
/// line naming `why`. False when nothing was being harvested.
///
/// - Foliage (a 945): retail's 175 ClientInterruptInteractionWithFoliage,
///   echoing the 945's own index and names, then the same FoliageData
///   reset a finish sends. Retail's 175 came with no FoliageData change
///   because its start never went out; this server's did, and nothing
///   else clears it -- left standing, the client stays in its gathering
///   state and never sends that instance's 945 again (live 2026-10-01).
///   A foliage instance holds no server-side lock.
/// - A gatherable actor (a 78): ChannelingData finish, FINISH_FAIL, and
///   the node's lock released (GatherableActors::abandon).
/// - A hunting carcass (a 78): ChannelingData finish, FINISH_FAIL, and
///   every connection's view of the creature dropped, so the population
///   tick reopens it with a fresh InteractableComponent rather than the
///   channel-start the harvest's own start broadcast -- the same release
///   the respawn path gives a carcass (docs/open-defects.md "A carcass a
///   harvest never finishes stays in use forever").
///
/// `tool_gone`: the interrupt is the harvest's tool taken off or changed
/// (gathering_gear_changed). A harvest that turned due after
/// settle_due_harvest looked is then not paid either -- the tool is gone
/// and could not be worn (world::interrupt_pays).
bool GameServer::interrupt_gathering(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                         const char* why, bool tool_gone) {
    namespace emit = aoc::protocol::emit;
    if (!cs.gathering) return false;
    // The dead are paid nothing, whatever ends the harvest: a lethal blow interrupts it "was hit" with the bar
    // already run, and the corpse must not collect. Dead counts as the tool gone.
    if (!tool_gone && gatherer_dead(cs, client_key)) tool_gone = true;
    // A harvest already due is paid, not interrupted: finish_gathering
    // runs on the heartbeat, tens to a few hundred ms after `due`, and a
    // blow, a press or a step in that gap must not take a finished
    // harvest away -- unless the tool went (`tool_gone`), which no wear
    // could follow. True: the session is over either way.
    if (aoc::world::interrupt_pays(cs.gathering->earned(synchronized_seconds()), tool_gone)) {
        spdlog::info("[Gathering] {}: {} after the harvest was due; it is paid, not interrupted", client_key, why);
        finish_gathering(cs, addr, client_key, true);
        return true;
    }
    const auto session = std::move(*cs.gathering);
    cs.gathering.reset();
    const auto& node = session.node;
    if (telemetry_.on(aoc::telemetry::Family::Actions)) telemetry_.harvest(cs.char_id, node.foliage_name, aoc::telemetry::HarvestStage::Interrupted, cs.gathering_began, node.carcass_actor | node.gatherable_actor, cs.position_current ? &*cs.position_current : nullptr);
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    if (node.carcass_actor) {
        const auto actor = node.carcass_actor;
        const auto pop = population_actors_.find(actor);
        const bool known = pop != population_actors_.end();
        const std::string archetype = known ? pop->second.placement.archetype : fmt::format("actor {:#x}", actor);
        if (!send_channeling_finish(cs, addr, client_key, known ? pop->second.guids.actor : emit::FIntrepidNetworkGUID{},
                                    emit::InteractableChannelCodec::kChannelingFinishFail))
            spdlog::warn("[Hunting] ChannelingData finish (interrupted) could not be sent to {}", client_key);
        clear_hunting_carcass_channel(actor);
        spdlog::info("[Hunting] {} stops harvesting {} (actor {:#x}): {} -- no loot, the carcass is free again",
                     who, archetype, actor, why);
        return true;
    }
    if (node.gatherable_actor) {
        gatherable_actors().abandon(cs, client_key, node.gatherable_actor);
        spdlog::info("[Gatherable] {} stops harvesting {} (node {:#x}): {} -- no loot, the node is free again",
                     who, node.foliage_name, node.gatherable_actor, why);
        return true;
    }
    // Send RPC 175 unconditionally before the FoliageData reset: if the client's RepLayout
    // shadow buffer already holds OriginalInstanceIndex=-1 from a prior finish while local
    // prediction holds >=0, a bare FoliageData reset skips OnRep_FoliageData and strands the
    // client in "Unable to interact with Item while gathering!" until relog.
    send_foliage_interrupt(cs, addr, client_key, node.original_instance_index, node.foliage_name,
                           node.foliage_name_number, node.foliage_component_uuid, node.foliage_component_number);
    if (!send_foliage_data(cs, addr, client_key, emit::FoliageDataFields{}))
        spdlog::warn("[Gathering] FoliageData reset (interrupted) could not be sent to {}", client_key);
    spdlog::info("[Gathering] {} stops harvesting \"{}\" ({}#{}) idx {}: {} -- no loot, 175 and FoliageData reset sent",
                 who, node.foliage_name, node.foliage_component_uuid, node.foliage_component_number,
                 node.original_instance_index, why);
    return true;
}


/// Every combat pass: a harvest the character has walked away from (past
/// world::kHarvestMoveGrace) or died during ends here, and a hunting catch
/// under crowd control (world::harvest_ended_by_crowd_control). A blow and an
/// ability end it where they happen (land_npc_attack, strike_player_in_zone,
/// run_admitted_trigger).
void GameServer::interrupt_gathering_if_broken(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    if (!cs.gathering) return;
    const bool dead = gatherer_dead(cs, client_key);
    // A death ends the harvest unpaid even when its bar had run (an axe's last swing still to land): the dead
    // swing no tool and earn nothing, so the no-pay of a tool gone applies (world::interrupt_pays).
    if (const auto why = aoc::world::harvest_broken(cs.gathering_began, cs.last_moved_at, dead)) {
        interrupt_gathering(cs, addr, client_key, why, /*tool_gone=*/dead);
        return;
    }
    // Only a catch reads the character's effects here, so a gatherer's pass stays as cheap as it was.
    if (!cs.gathering->node.carcass_actor) return;
    const auto now = std::chrono::steady_clock::now();
    const bool held = character_states_.read(client_key, [&](const aoc::world::Character& character) {
        const auto& effects = character.status().effects;
        return aoc::world::locks_abilities(effects, now, effect_records(), crowd_control_records()) ||
               aoc::world::locks_movement(effects, now, effect_records(), crowd_control_records());
    }).value_or(false);
    if (aoc::world::harvest_ended_by_crowd_control(cs.gathering->node, held))
        interrupt_gathering(cs, addr, client_key, "crowd controlled");
}


bool GameServer::interrupt_gathering_on_blow(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                             const char* why) {
    if (cs.gathering && !aoc::world::harvest_ended_by_blow(cs.gathering->node) && !gatherer_dead(cs, client_key)) {
        spdlog::debug("[Hunting] {}: {} -- the catch goes on, only crowd control ends it", client_key, why);
        return false;
    }
    return interrupt_gathering(cs, addr, client_key, why);
}


/// Just before an equip, an unequip or a swap goes through
/// (game_server_inventory.cpp's ServerActivateItem and storage-event paths):
/// a harvest already due is paid now, while the tool it began with is still
/// worn, so that tool is the one worn down (docs/durability.md "Tools").
/// The heartbeat would pay it a few ms later anyway -- after the change,
/// with the tool gone. Never throws: the change goes through regardless.
void GameServer::settle_due_harvest(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    if (!cs.gathering || !cs.gathering->earned(synchronized_seconds())) return;
    try {
        finish_gathering(cs, addr, client_key, true);
    } catch (const std::exception& ex) {
        spdlog::warn("[Gathering] {}: the harvest due before an equipment change could not be paid: {}", client_key,
                     ex.what());
    }
}


/// After an equip, an unequip or a swap went through: a harvest whose tool
/// is no longer worn in its slot -- taken off, or another put on in its
/// place -- ends without its reward (world::harvest_tool_changed). Left
/// running, it would finish, pay in full and never wear the tool.
void GameServer::gathering_gear_changed(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const aoc::items::InventorySnapshot& after) {
    if (!cs.gathering) return;
    if (const auto why = aoc::world::harvest_tool_changed(cs.gathering->node, after.equipment))
        interrupt_gathering(cs, addr, client_key, why, true);
}


/// A connection leaving the world mid-harvest (logout, time-out, a
/// restart on the same port): nothing is sent to it, but what the
/// harvest held is let go for everyone else. A gatherable node's lock is
/// released by its own next tick once no session names it
/// (GatherableActors::release_abandoned_harvests); a carcass needs its
/// views dropped, or every other player keeps seeing it in use.
void GameServer::abandon_gathering_on_departure(ClientState& cs, const std::string& client_key) {
    if (!cs.gathering) return;
    const auto node = cs.gathering->node;
    cs.gathering.reset();
    const auto state = character_states_.snapshot(client_key);
    const std::string who = state ? state->identity.name : client_key;
    if (node.carcass_actor) {
        clear_hunting_carcass_channel(node.carcass_actor, client_key);
        spdlog::info("[Hunting] {} stops harvesting actor {:#x}: left the world -- the carcass is free again",
                     who, node.carcass_actor);
    } else if (node.gatherable_actor) {
        spdlog::info("[Gatherable] {} stops harvesting {} (node {:#x}): left the world -- the node is freed "
                     "on its next tick", who, node.foliage_name, node.gatherable_actor);
    } else {
        spdlog::info("[Gathering] {} stops harvesting \"{}\" ({}#{}) idx {}: left the world", who,
                     node.foliage_name, node.foliage_component_uuid, node.foliage_component_number,
                     node.original_instance_index);
    }
}


// UCharacterSecondaryInfo.ChannelingData start on the harvester's own
// pawn, target = `target_actor`, InteractInfo 0/0 -- hunting's own send,
// factored out so the gatherable-actor path can reuse it too (docs/
// gathering-wire.md "The IC block, decoded": InteractableChannelCodec::
// channeling reproduces the willow's own start fixture unchanged).
// Reads `cs.gathering` (which `start_interaction_session` above must
// already have committed) rather than taking the session by parameter,
// so a caller cannot reach this before that commit.
bool GameServer::send_channeling_start(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                           const aoc::protocol::emit::FIntrepidNetworkGUID& target_actor) {
    namespace emit = aoc::protocol::emit;
    if (!cs.gathering) return false;
    const auto& session = *cs.gathering;
    const auto tool_id = static_cast<int64_t>(session.tool.variant.item_id);
    const auto tool_guid = emit::CharacterGuidCodec::parse(session.tool.id);
    const double clock = synchronized_seconds();
    const auto channeling_block = emit::InteractableChannelCodec::channeling(
        interact_info_guid(client_key), 0, 0, target_actor, /*status=*/0,  // 0/0: see the finish
        clock, static_cast<float>(session.node.duration_s), tool_id, tool_guid);
    // The players who see this one's body are told the same state on its other-player InteractInfo (INFERRED: no
    // capture shows it; docs/remote-players.md "Gathering"), so they play the harvest and show the tool that began it.
    if (!cs.char_id.empty()) {
        aoc::net::RemotePlayers::Channeling onlooker;
        onlooker.target = target_actor;
        onlooker.status = emit::InteractableChannelCodec::kChannelingRunning;
        onlooker.clock_seconds = clock;
        onlooker.duration_seconds = static_cast<float>(session.node.duration_s);
        onlooker.tool_item_id = tool_id;
        onlooker.tool_instance_guid = tool_guid;
        remote_players_.channeling_changed(clients_, cs.char_id, onlooker);
    }
    return send_pawn_blocks(cs, addr, client_key, channeling_block);
}


// UCharacterSecondaryInfo.ChannelingData finish (all four optional
// slots unset) -- hunting's own finish send, shared with the
// gatherable-actor path the same way `send_channeling_start` above is
// (item 7: this used to be duplicated, one copy here and one in
// `GameServer::GatherableActorRelay::channeling_finish`).
// ServerId/Randomizer 0/0: the pawn's InteractInfo is exported by
// ObjectId alone (ExportEntry::asset, game_server_world_entry.inl
// ~825), the same convention MountLinkCodec::component uses. The live
// pawn GUID's own ServerId/Randomizer made the client log
// "ReadContentBlockPayload failed to find/create object" on ch 19
// (2026-09-24) and drop the cast bar. Reliable -- the same deliberate
// deviation from retail's own unreliable ChannelingData send as the
// start above.
//
// `status`: FINISH_SUCCESS (every captured finish) unless the harvest was
// interrupted (`interrupt_gathering`), which sends FINISH_FAIL --
// EChannelingStatus's own value for it, not seen on the wire.
bool GameServer::send_channeling_finish(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const aoc::protocol::emit::FIntrepidNetworkGUID& target_actor,
                            uint8_t status) {
    namespace emit = aoc::protocol::emit;
    const auto guid = interact_info_guid(client_key);
    const auto finish_block = emit::InteractableChannelCodec::channeling(guid, 0, 0, target_actor, status);
    if (!cs.char_id.empty()) {
        aoc::net::RemotePlayers::Channeling onlooker;   // no slots set: an ended() channel, which also clears the standing one
        onlooker.target = target_actor;
        onlooker.status = status;
        remote_players_.channeling_changed(clients_, cs.char_id, onlooker);
    }
    const bool sent_finish = send_pawn_blocks(cs, addr, client_key, finish_block);
    // #652: follow FINISH_SUCCESS / FINISH_FAIL in a separate reliable bunch with Type=EChannelingType::NONE(0)
    // and null target so PostReceivedBunch runs OnRep_ChannelingData for the finish first (stopping the montage)
    // and then zeroes the client's 4-UPROPERTY shadow buffer for any subsequent harvest start.
    const auto clear_block = emit::InteractableChannelCodec::channeling_clear(guid, 0, 0);
    (void)send_pawn_blocks(cs, addr, client_key, clear_block);
    return sent_finish;
}


// ServerInteractWithInteractableComponent (field 78) naming a hunting
// carcass's own IC (actor+24) instead of a loot pile's -- loot_piles.inl's
// `handle_loot_pile_interact` calls here when its own lookup by
// loot-pile IC misses. `guids.interactable` is set for every actor
// (monster_population.inl), so the real gate below is the explicit
// `hunting_interactable_component_def` check: an actor whose population
// asset has no `hunting-interactions.json` row is rejected there, logged
// (docs/gathering-wire.md "Hunting carcass", "Harvest").
bool GameServer::handle_hunting_interaction(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                uint64_t interactable_object_id) {
    namespace emit = aoc::protocol::emit;
    if (interactable_object_id < kHuntingInteractableOffset) return false;
    const auto actor = interactable_object_id - kHuntingInteractableOffset;
    const auto pop = population_actors_.find(actor);
    // Nothing this server recognises at all -- not our concern, silent,
    // the same fallthrough the old probe log block left for anything
    // that was not a population actor (loot_piles.inl's own caller
    // already logs an unmatched field generically).
    if (pop == population_actors_.end() || pop->second.guids.interactable.ObjectId != interactable_object_id)
        return false;
    const auto& archetype = pop->second.placement.archetype;
    // From here on this IS a population actor's own carcass IC -- every
    // further rejection is logged (docs/gathering-wire.md "Hunting
    // carcass", "Harvest").
    // Not a huntable creature: its InteractableComponent at actor + 24 is
    // a trader's, a vendor's, a starter NPC's, a quest pawn's or a
    // corpse's (develop-sync), so the 78 is someone else's to answer
    // (`handle_interact`, the RPC 78 chain in game_server.h).
    if (!pop->second.placement.hunting_interactable_component_def) return false;
    const auto* hunting = hunting_interaction_catalog().find(pop->second.placement.definition_guid);
    if (!hunting) {
        spdlog::warn("[Hunting] {}: 78 on its IC but hunting-interactions.json has no entry -- ignored", archetype);
        return true;
    }
    const auto* npc = npc_combat_.find(actor);
    if (!npc || !npc->alive()) {
        spdlog::info("[Hunting] {} interacted with {} but it is not alive -- ignored", client_key, archetype);
        return true;
    }
    if (!npc_observed(cs, actor)) {
        spdlog::info("[Hunting] {} interacted with {} but does not observe it -- ignored", client_key, archetype);
        return true;
    }
    // ponytail: no capture bounds a carcass's own interaction range
    // specifically; reusing the foliage/pile catalog's radius, the same
    // rule `loot_pile_in_range` uses for a ground pile.
    if (!cs.position_current || std::hypot(npc->x - (*cs.position_current)[0], npc->y - (*cs.position_current)[1])
                                    > interact_reach_cm()) {
        spdlog::info("[Hunting] {} interacted with {} out of range -- ignored", client_key, archetype);
        return true;
    }
    // A second 78 from the SAME connection replaces its own session, the
    // same rule a second 945 follows for foliage (handle_foliage_
    // interaction's own comment) -- only another connection already on
    // this carcass blocks the start.
    for (auto& [other_key, other_cs] : clients_) {
        if (other_key == client_key) continue;
        if (other_cs.gathering && other_cs.gathering->node.carcass_actor == actor) {
            spdlog::info("[Hunting] {} interacted with {} but {} is already harvesting it -- ignored",
                        client_key, archetype, other_key);
            return true;
        }
    }
    const auto state = character_states_.snapshot(client_key);
    if (!state) return true;
    const auto inventory = inventory_repository().load(state->identity.id);
    if (!inventory) return true;
    const auto* interaction = gathering_catalog().interaction(hunting->gathering_interaction_id);
    if (!interaction) {
        spdlog::warn("[Hunting] {}: gathering interaction {:#x} is not a resident record -- ignored",
                    archetype, hunting->gathering_interaction_id);
        return true;
    }
    auto result = aoc::world::Gathering::start_interaction(*interaction, inventory->equipment, synchronized_seconds(),
                                                            durability().broken_tool_check());
    if (!result.started) {
        if (result.reason == aoc::world::GatheringRejectReason::WrongToolEquipped)
            spdlog::info("[Hunting] {} has no bow equipped for {}", state->identity.name, archetype);
        else if (result.reason == aoc::world::GatheringRejectReason::BrokenTool)
            durability().tell_broken_tool(cs, client_key, *state, inventory->equipment,
                                          static_cast<aoc::items::EquipSlot>(interaction->tool_type), "Hunting",
                                          archetype);
        else
            spdlog::warn("[Hunting] {}: an unmodelled tool slot for {} -- ignored", state->identity.name, archetype);
        return true;
    }
    // The certification gate, the duration formula and committing
    // cs.gathering, shared with the gatherable-actor field-78 path
    // through start_interaction_session above (docs/gathering-wire.md
    // "Certification gate") -- the 78 names a certification state the
    // client already checked, same trust boundary as the 945.
    // A harvest that ends early -- replaced, crowd control or a killing
    // blow (an ordinary blow does not end a catch), an ability, a move,
    // death, a logout -- lets the carcass go again
    // (`interrupt_gathering`, `abandon_gathering_on_departure`).
    if (!start_interaction_session(cs, client_key, std::move(result.session), *state, archetype, "Hunting", "",
                                   /*carcass_actor=*/actor, /*gatherable_actor=*/0, /*gatherable_rarity=*/0))
        return true;

    const auto pawn = pawn_reference(client_key);
    const emit::FIntrepidNetworkGUID interacting_pawn{pawn.object_id, pawn.server_id, pawn.randomizer};
    const auto channeler = emit::CharacterGuidCodec::parse(cs.char_id);
    if (channeler) {
        const auto ic_block = emit::InteractableChannelCodec::ic_channel_start(
            pop->second.guids.interactable, interacting_pawn, *channeler,
            emit::InteractableChannelCodec::kHuntingIcStatus);
        for (auto& [other_key, other_cs] : clients_) {
            if (other_cs.phase < ClientState::CONNECTED || !npc_observed(other_cs, actor)) continue;
            const auto channel = channel_for(other_cs, actor, 0);
            if (!channel || !send_reliable_blocks(other_cs, other_cs.addr, other_key, channel, ic_block))
                spdlog::warn("[Hunting] IC channel-start for {} could not be sent to {}", archetype, other_key);
        }
    } else {
        spdlog::warn("[Hunting] {}: char_id does not parse to a GUID -- IC channel-start not sent",
                    state->identity.name);
    }

    // Reliable, a deliberate deviation from the unreliable ChannelingData
    // send every captured fixture shows (docs/gathering-wire.md "Hunting
    // carcass"): this server keeps no periodic resend of an unreliable
    // ChannelingData block the way retail's own replication apparently
    // covers a loss, so an unreliable send here risks a cast bar that
    // never starts for the harvester.
    if (!send_channeling_start(cs, addr, client_key, pop->second.guids.actor))
        spdlog::warn("[Hunting] ChannelingData start could not be sent to {}", client_key);

    spdlog::info("[Hunting] {} starts harvesting {} (actor {:#x}), due in {:.1f}s", state->identity.name,
                archetype, actor, cs.gathering->node.duration_s);
    return true;
}

