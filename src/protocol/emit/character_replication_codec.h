#pragma once
#include "world/character.h"
#include "items/stack_size_rule.h"
#include "world/adventuring_experience.h"
#include "world/leveling_types.h"
#include "protocol/emit/experience_replication_codec.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/appearance_replication_codec.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/held_items_replication_codec.h"
#include "protocol/emit/class_identity_codec.h"
#include <algorithm>
#include "protocol/emit/bunch_writer.h"
#include "protocol/wire/stat_int32_delta.h"
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>

namespace aoc::protocol::emit {
// The ExperienceFastMap's replication ids, fixed for as long as the catalog
// is (docs/crafting.md C4). The client keys the map's items by replication
// id. When the ids were the items' sorted places, a character's first
// profession XP (0x638d..., below every weapon's 0x5429e6cf...) took id 2
// and moved each weapon up one: the client then read the weapon's item as
// the profession's and added the weapon anew. Adventuring is 1 -- the id
// the map was first sent with -- and every other leveling type 2 + its place
// in design/leveling-types.json; a type the catalog does not know comes after
// them all, in id order. The flag bit and BaseKey -1 stay as they were.
class ExperienceIds {
public:
    static ExperienceIds from(const world::LevelingCatalog& catalog) {
        ExperienceIds ids;
        for (const auto& type : catalog.types()) {
            if (type.id == ExperienceReplicationCodec::kAdventuring) continue;
            const uint32_t id = 2 + type.ordinal;
            ids.ids_[type.id] = id;
            ids.next_ = std::max(ids.next_, id + 1);
        }
        return ids;
    }
    std::optional<uint32_t> find(uint64_t leveling_type) const {
        if (leveling_type == ExperienceReplicationCodec::kAdventuring) return 1u;
        const auto it = ids_.find(leveling_type);
        return it == ids_.end() ? std::nullopt : std::optional<uint32_t>(it->second);
    }
    /// The first id past the catalog's, for a type it does not know.
    uint32_t next() const { return next_; }
    bool empty() const { return ids_.empty(); }
    size_t size() const { return ids_.size(); }

private:
    std::map<uint64_t, uint32_t> ids_;
    uint32_t next_ = 2;
};

// Version-specific translation of supported domain fields. Unknown class,
// equipment and skill layouts are deliberately absent, not guessed setters.
// CL439850 evidence: docs/client-restart-live.md and character-state-model.md.
class CharacterReplicationCodec {
public:
    // The player's NetGUID block, and the experience map's fixed ids when the
    // server has them (null: the old sorted places).
    struct Binding {
        uint64_t base;
        const ExperienceIds* experience_ids = nullptr;
        bool cap_adventuring_experience = false; // native client compatibility; replay keeps its original totals
    };
    // CL439850 live RepLayout: controller Name (offset 0x3178), handle 53.
    // This is a third identity consumer: its OnRep_CharacterName broadcasts
    // the local controller event, independently of PlayerState/CharacterInfo.
    static BunchWriter controller_properties(const world::CharacterSnapshot& state) {
        BunchWriter out;
        out.write_bit(0);
        out.write_sip(53);
        out.write_fstring_ansi(state.identity.name);
        out.write_sip(0);
        return out;
    }
    static BunchWriter player_state_properties(const world::CharacterSnapshot& state) {
        BunchWriter out;
        out.write_bit(0); // checksums disabled
        out.write_sip(kPlayerName);
        out.write_fstring_ansi(state.identity.name);
        out.write_sip(0);
        return out;
    }
    static BunchWriter identity_properties(const world::CharacterSnapshot& state) {
        BunchWriter out;
        out.write_bit(0);
        CharacterGuidCodec::append_properties(out, state.identity.id);
        out.write_sip(kCharacterName);
        out.write_fstring_ansi(state.identity.name);
        // The race and gender the pawn is built with. They travel here, on the
        // component that is already part of the handover, because everything
        // the client derives from them — the skeleton's proportions above all —
        // is decided while it builds the pawn, before any later component
        // update can reach it.
        if (state.race_declared) {
            out.write_sip(kRace);
            out.write_bits(state.customization.race, kRaceBits);
            out.write_sip(kGender);
            out.write_bits(state.customization.gender, kGenderBits);
        }
        out.write_sip(kLevel);
        out.write_uint32(state.identity.level);
        // CL439850 live PlayerInfo RepLayout confirms bGmHidden handle17
        // (0x162) and bGmNoClip handle18 (0x163). Both abilities were tested
        // in-game; see docs/gm-abilities-live.md. Keep the declaration latch:
        // untouched sessions retain their original bootstrap, and disabling
        // an ability still emits false on subsequent snapshots.
        if (state.gm_abilities_declared) {
            out.write_sip(kGmHidden);
            out.write_bit(state.gm_hidden);
            out.write_sip(kGmNoClip);
            out.write_bit(state.gm_no_clip);
        }
        // Live PlayerInfo RepLayout confirms handle23, offset0x1d1 bit1.
        // Always send false as well, so hiding the tag repairs dropped updates.
        out.write_sip(23);
        out.write_bit(state.show_gm_tag);
        // CL439850 live PlayerInfo RepLayout confirms CharacterTitle handle 26
        // (+0x1d8, FString; design generator handles CharacterTitle).
        // Latched via character_title_declared so untouched sessions keep their
        // byte-identical stream while turning !dev / !supporter off or switching
        // to !gm always clears CharacterTitle cleanly.
        const std::string title = state.effective_character_title();
        if (state.character_title_declared || !title.empty()) {
            out.write_sip(kCharacterTitle);
            out.write_fstring_ansi(title);
        }
        out.write_sip(0);
        return out;
    }
    // The stat FastArray items of a snapshot with stable ReplicationIDs: the
    // eight movement and vital items first (1..8, the movement multipliers
    // stay 1 until their rules are modeled), then either the computed sheet
    // (every replicated stat, docs/stat-system.md) or, for snapshots without
    // design data, the six attributes (9..14) and the equipment-granted stats.
    static std::vector<aoc::wire::StatArrayItem> stat_items(const world::CharacterSnapshot& state) {
        std::vector<aoc::wire::StatArrayItem> items{
            {1, 0x5429e5e8643f0018ULL, 1.0f}, // GravityScale
            {2, 0x6357c09a5679ULL, 1.0f},     // MoveSpeedMult
            {3, 0x631f5d125679ULL, state.health.maximum},
            {4, 0x631f5cd65678ULL, state.health.current},
            {5, 0x634d486d5679ULL, state.mana.maximum},
            {6, 0x634d48455678ULL, state.mana.current},
            {7, 0x5429e671574d01b4ULL, state.stamina.maximum},
            {8, 0x5429e4778c77030cULL, state.stamina.current},
        };
        const auto next = [&]() { return static_cast<uint32_t>(items.size() + 1); };
        if (state.sheet_declared) {
            // A stat the sheet computes wins over the fixed value above.
            // MoveSpeedMult is in both: it was pinned to 1.0 here long before
            // the sheet existed, and a second entry for the same record left
            // the client with the pinned value, so a song's speed bonus never
            // showed (docs/abilities.md).
            for (const auto& stat : state.sheet_stats) {
                const auto fixed = std::find_if(items.begin(), items.end(),
                                                [&](const auto& item) { return item.record == stat.stat_id; });
                if (fixed != items.end()) fixed->value = stat.value;
                // A flagged stat's item is 24 bytes: its buckets travel with it (docs/stat-system.md "Flagged stats").
                else items.push_back({next(), stat.stat_id, stat.value, stat.buckets, stat.base, stat.equipment});
            }
            return items;
        }
        if (state.attributes) {
            using world::Attribute;
            const auto& values = *state.attributes;
            // Live CL439850 definitions: type float, base/equipment flag false.
            for (int i = 0; i < 6; ++i) items.push_back({next(), world::kAttributeStatIds[i], values.get(static_cast<Attribute>(i))});
        }
        if (state.equipment_stats_declared)
            for (const auto& stat : state.equipment_stats) {
                // Without design data the sheet never runs (`Character::refresh_sheet`),
                // so a worn MaxHealth/MaxMana/MaxStamina cannot raise a pool
                // maximum here; skip it rather than push a second FastArray
                // item for the record the fixed items 3/5/7 already carry.
                if (std::find(std::begin(world::kVitalStatIds), std::end(world::kVitalStatIds), stat.stat_id) != std::end(world::kVitalStatIds)) continue;
                // Nor a flagged stat: its item is 24 bytes with the two buckets, which only the
                // sheet can give (`StatSheet::buckets`), and the 16-byte item pushed here would
                // corrupt the whole array for the client (docs/stat-system.md "Flagged stats").
                if (aoc::items::replicates_base_and_equipment(stat.stat_id)) continue;
                items.push_back({next(), stat.stat_id, stat.value});
            }
        return items;
    }
    // The Stats component block (field 3 of 23, legacy FastArray format) with
    // the items as a delta against `base_key` (-1: the complete array).
    static BunchWriter stats_component(const std::vector<aoc::wire::StatArrayItem>& items, Binding binding,
                                       uint32_t array_key, int32_t base_key) {
        BunchWriter out;
        append_component(out, stat_fields(items, array_key, base_key), binding.base + 19, false);
        return out;
    }
    // Which array a stat travels in: 3 reaches the owner alone, 6 reaches
    // everyone who can see the actor. Retail splits the sheet between them --
    // a creature's Health, MaxHealth and MoveSpeedMult ride on 6, where a
    // bystander reads them, and its regeneration on 3.
    static constexpr uint32_t kOwnerStats = 3, kEveryoneStats = 6, kStatsFieldCount = 23;
    // The same array for a stat component that is not the player's own, so it
    // needs its whole network GUID rather than an id out of the player block:
    // a spawned mount carries its own `AoCStatsComponent`, and until it is
    // fed the client's movement code scales every speed by zero
    // (docs/mounts.md).
    static BunchWriter stats_component_at(const std::vector<aoc::wire::StatArrayItem>& items,
                                          uint64_t object_id, uint32_t server_id, uint32_t randomizer,
                                          uint32_t array_key, int32_t base_key,
                                          uint32_t field = kOwnerStats) {
        const auto fields = stat_fields(items, array_key, base_key, field);
        BunchWriter out;
        out.write_bit(0);            // a custom delta, not a rep layout stream
        out.write_bit(0);            // addressed to a subobject
        out.write_uint64(object_id);
        out.write_uint32(server_id);
        out.write_uint32(randomizer);
        out.write_bit(1);            // stably named, exported with the actor
        out.write_sip(fields.bit_pos());
        out.write_bit_range(fields.data(), 0, fields.bit_pos());
        return out;
    }
    // The Pawn's components. `with_stats` carries the complete stat array
    // (BaseKey -1) so a lost unreliable update is repaired by the next one;
    // a declared sheet is too large for that path and travels reliably
    // through stats_component instead.
    static BunchWriter appearance_component_block(const world::CharacterSnapshot& state, Binding binding) {
        BunchWriter out;
        if (state.appearance_declared || state.customization_declared)
            append_component(out, AppearanceReplicationCodec::properties(
                                      state.appearance,
                                      state.customization_declared ? &state.customization : nullptr),
                             appearance_guid(binding), true);
        return out;
    }
    static BunchWriter pawn_components(const world::CharacterSnapshot& state,
                                       Binding binding, uint32_t array_key, bool with_stats = true,
                                       bool include_appearance = true) {
        if (array_key == 0 || array_key > 0x7fffffff)
            throw std::invalid_argument("FastArray key must be positive int32");
        BunchWriter out;
        append_component(out, identity_properties(state), binding.base + 21, true);
        if (with_stats) {
            const auto stats = stats_component(stat_items(state), binding, array_key, -1);
            out.write_bit_range(stats.data(), 0, stats.bit_pos());
        }
        // Same declaration latch as the GM abilities: the AppearanceIDs handle is
        // derived, so sessions that never set an appearance keep the verified stream.
        // The component carries the appearance list and the customization, and
        // either alone is reason enough to send it: a character created a
        // minute ago has no inventory yet, and without this it would never
        // hear what it looks like (docs/character-customization-wire.md).
        if (include_appearance && (state.appearance_declared || state.customization_declared))
            append_component(out, AppearanceReplicationCodec::properties(
                                      state.appearance,
                                      state.customization_declared ? &state.customization : nullptr),
                             appearance_guid(binding), true);
        if (state.held_items_declared) {
            const auto held = HeldItemsReplicationCodec::component(state.held_items, binding.base + 21, array_key);
            out.write_bit_range(held.data(), 0, held.bit_pos());
        }
        // The weapon-set flag lives on CombatInfo (base+22), exported at
        // bootstrap for every class with a known record.
        if (state.ranged_weapon_declared) {
            const auto combat = ClassIdentityCodec::component(state.identity, binding.base + 22, state.using_ranged_weapon);
            out.write_bit_range(combat.data(), 0, combat.bit_pos());
        }
        return out;
    }
    // Dynamic slot after XPTracker (+23); exported at bootstrap as the Pawn's
    // stably named "Character Appearance" subobject.
    static uint64_t appearance_guid(Binding binding) { return binding.base + 24; }
    static BunchWriter player_state_block(const world::CharacterSnapshot& state) {
        return actor_block(player_state_properties(state));
    }
    static BunchWriter actor_block(const BunchWriter& properties) {
        BunchWriter out;
        out.write_bit(1); out.write_bit(1); // RepLayout, actor
        out.write_sip(properties.bit_pos());
        out.write_bit_range(properties.data(), 0, properties.bit_pos());
        return out;
    }
    // The content blocks a changed snapshot produces, per actor channel:
    // the PlayerController (3) with the name and the XP tracker, the
    // PlayerState (21), and the Pawn (19) with identity, appearance, held
    // items and, without a declared sheet, the complete stat array.
    struct UpdateBlocks {
        BunchWriter controller, player_state, pawn;
        static constexpr uint32_t kControllerChannel = 3, kPlayerStateChannel = 21, kPawnChannel = 19;
    };
    // The experience map's items: adventuring first under its stable id 1,
    // then every other leveling type the character has earned on, in the
    // order of their ids. With `ids` each keeps its fixed id (ExperienceIds);
    // without, the ids are the items' places from 2, which a new type
    // earlier in the order shifts.
    static std::vector<ExperienceItem> experience_items(const world::CharacterSnapshot& state,
                                                        const ExperienceIds* ids = nullptr,
                                                        bool cap_adventuring = false) {
        // Both bootstrap and runtime use this list. The client's curve ends
        // at 26 and extrapolates to a false 50 above it; keep older saved XP
        // and GM levels intact while bounding what its HUD consumes.
        // docs/basalt-level-banner.md; design/leveling-types.json (Adventuring).
        std::vector<ExperienceItem> items{{1, ExperienceReplicationCodec::kAdventuring,
                                           cap_adventuring ? world::client_adventuring_experience(state.experience.total)
                                                           : state.experience.total}};
        uint32_t next = ids ? ids->next() : 2;
        for (const auto& [leveling_type, total] : state.leveling_experience) {
            if (leveling_type == ExperienceReplicationCodec::kAdventuring || total < 0) continue;
            const auto fixed = ids ? ids->find(leveling_type) : std::nullopt;
            items.push_back({fixed ? *fixed : next++, leveling_type, total});
        }
        return items;
    }
    // The certification map's items: every profession the character has, at
    // its starting tier -- or, under the test-only AOC_CERT_OVERRIDE switch
    // (config/dev_settings.h), whatever tier the caller's resolver reports
    // for it. Gates the "Requires Novice ... Certification" tool check off;
    // a trainer's promotion or demotion changes a tier afterwards with a delta
    // (docs/gathering-wire.md "Certification gate", "Promotion and demotion"). Reuses ExperienceItem:
    // same struct on the wire (Guid, TypeId, Name, Value), the value just
    // holds a certification-tier guid instead of an XP total.
    static std::vector<ExperienceItem> certification_items(
            const std::vector<world::LevelingType>& professions,
            const std::function<uint64_t(const world::LevelingType&)>& certification_for) {
        std::vector<ExperienceItem> items;
        uint32_t rid = 1;
        for (const auto& profession : professions)
            items.push_back({rid++, profession.id, static_cast<int64_t>(certification_for(profession))});
        return items;
    }
    // The replication id `certification_items` gave `leveling_type` (its place in `professions`, counted from 1): a later
    // delta of the same item (CertificationCodec::tier_delta) must name the id the client already holds it under.
    static std::optional<uint32_t> certification_rid(const std::vector<world::LevelingType>& professions,
                                                     uint64_t leveling_type) {
        uint32_t rid = 1;
        for (const auto& profession : professions) {
            if (profession.id == leveling_type) return rid;
            ++rid;
        }
        return std::nullopt;
    }
    static UpdateBlocks update_blocks(const world::CharacterSnapshot& state, Binding binding, uint32_t array_key,
                                      bool include_appearance = true) {
        UpdateBlocks out;
        out.controller = actor_block(controller_properties(state));
        const auto experience = ExperienceReplicationCodec::component(experience_items(state, binding.experience_ids,
                                                                                       binding.cap_adventuring_experience),
                                                                      binding.base + 23, array_key);
        out.controller.write_bit_range(experience.data(), 0, experience.bit_pos());
        out.player_state = player_state_block(state);
        out.pawn = pawn_components(state, binding, array_key, !state.sheet_declared, include_appearance);
        return out;
    }
    // One actor bunch that travels unreliably: no channel sequence, no
    // place in the reliable order, dropped by the client only if the packet
    // is. What retail sends this way is what changes again before a loss
    // would matter -- the world clock twelve times a second, the periodic
    // property streams -- and what the protocol observations show as unreliable
    // (`classes/cleric/rotation`: the three 12 Hz streams on channels 7, 9
    // and 86 carry no reliability bit; reliable bunches there are the RPCs
    // on channel 3, under three a second). A reliable bunch sent at that
    // rate costs its whole channel a stall for every packet lost and a
    // resend of everything queued behind it (docs/wire-format.md section 18).
    // The bunch is written into `out`, emptied first: a caller that sends many keeps one writer
    // (GameServer::send_unreliable_block, once per viewer and subject in the remote players' pass).
    static void unreliable_bunch(BunchWriter& out, uint32_t channel, const BunchWriter& body) {
        out.reset();
        append_unreliable(out, channel, body);
    }
    // The same blocks as one packet of unreliable bunches (the pre-sheet
    // periodic refresh; kept for the fixtures that pin its bytes).
    static BunchWriter update_bunches(const world::CharacterSnapshot& state,
                                     Binding binding, uint32_t array_key) {
        const auto blocks = update_blocks(state, binding, array_key);
        BunchWriter out;
        append_unreliable(out, UpdateBlocks::kControllerChannel, blocks.controller);
        append_unreliable(out, UpdateBlocks::kPlayerStateChannel, blocks.player_state);
        append_unreliable(out, UpdateBlocks::kPawnChannel, blocks.pawn);
        return out;
    }
    // UCharacterInfo / UPlayerInfo handles, public for the other writer of a
    // player's identity: a test bot drawn as a player (net/npc/player_body.h).
    static constexpr uint32_t kPlayerName = 28, kCharacterName = 8, kLevel = 13;
    // UCharacterInfo's property order puts CreatureOwnerName, Race, Gender and
    // ServerId between CharacterName and Level, which both anchors confirm:
    // 8 + 2 = Race, + 3 = Gender, and Level lands on 13. Enum properties pack
    // into CeilLogTwo(GetMaxEnumValue()) bits, the rule that gave EEquipSlot
    // its verified seven — ECharacterRace_MAX is 10 and ECharacterGender_MAX
    // is 3 (docs/character-customization-wire.md).
    static constexpr uint32_t kRace = 10, kGender = 11;
    static constexpr int kRaceBits = 4, kGenderBits = 2;
    // UPlayerInfo::CharacterTitle (+0x1d8, FString, Net): handle 26.
    static constexpr uint32_t kCharacterTitle = 26;
private:
    static constexpr uint32_t kGmHidden = 17, kGmNoClip = 18;
    static BunchWriter stat_fields(const std::vector<aoc::wire::StatArrayItem>& items,
                                   uint32_t array_key, int32_t base_key,
                                   uint32_t field = kOwnerStats) {
        const auto delta = aoc::wire::stat_array_delta(array_key, base_key, items);
        BunchWriter fields;
        fields.write_serialize_int(field, kStatsFieldCount);
        fields.write_sip(1 + delta.size() * 8);
        fields.write_bit(0); // legacy FastArray, no delta-struct format
        fields.write_bit_range(delta.data(), 0, delta.size() * 8);
        return fields;
    }
    // The one content-block header every property component here writes,
    // now shared with HeldItemsReplicationCodec and FoliageGatheringCodec
    // through component_block.h so it is kept in one place rather than
    // three; this class's own three call sites still go through this name.
    static void append_component(BunchWriter& out, const BunchWriter& body, uint64_t guid, bool rep_layout) {
        append_component_block(out, body, guid, rep_layout);
    }
    static void append_unreliable(BunchWriter& out, uint32_t channel, const BunchWriter& body) {
        out.write_bits(0, 3); // no control, pause or reliability
        out.write_sip(channel);
        out.write_bits(0, 3); // no exports, must-map GUID list or partial fragments
        // By the client's rule (docs/bunch-header-data-bits.md): 14 bits
        // under 32 data bits. Every body so far is longer, where it is 13.
        out.write_serialize_int(static_cast<uint32_t>(body.bit_pos()), ue5::kBunchDataBitsMax);
        out.write_bit_range(body.data(), 0, body.bit_pos());
    }
};
}
