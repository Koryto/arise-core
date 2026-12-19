// ============================================================================
//  protocol/actors/npc_spawn_template.h
//
//  A captured NPC ActorOpen, reduced to the parts that do not name the
//  session it was captured in.  One instance per NPC blueprint class, generated
//  by tools/generate_npc_template.py from fixtures/reference trace into
//  npc_templates/*.h -- never written by hand.
//
//  Why a template and not a schema: we do not yet know the RepLayout handles
//  and value encodings of the ~2 kbit of component state an NPC carries
//  (NpcInfo, StatsComponent, ...).  What the decode in
//  docs/npc-actor-open-format.md established is that this state contains
//  exactly two session-bound values -- the actor's own NetGUID inside the
//  actor block and the appearance sub-object's NetGUID inside InteractInfo --
//  and everything else is instance data that is valid under any GUIDs.  So the
//  emitter replays the captured payloads verbatim and rewrites those two
//  references; the offsets of both are recorded here.
//
//  When the property layouts are decoded later, the payloads become values in
//  a schema and this file shrinks to the export/class metadata.
// ============================================================================
#pragma once

#include <cstddef>
#include <cstdint>

namespace aoc::protocol::actors {

/// One level of a package-map export chain: a named object and the checksum
/// the retail server sent with it.  `object_id` is the content-addressable
/// NetGUID (server 0, randomizer 0) -- stable across sessions for assets and
/// class defaults, so it is reused as captured.
struct NpcTemplateObject {
    const char* path;
    uint64_t    object_id;
    uint32_t    checksum;
    bool        has_checksum;  // FExportFlags.bHasNetworkChecksum -- the level entries
                               // carry the flag with a zero value, so it is not implied
    bool        no_load;       // FExportFlags.bNoLoad as captured
};

/// One content block payload: the RepLayout bit stream of the actor or of one
/// component, as captured.  `has_rep_layout` is the block header's first bit;
/// the length is written as SerializeIntPacked regardless of it.
struct NpcTemplateBlock {
    const char*    name;           // component slot name; export path for components
    bool           has_rep_layout;
    const uint8_t* payload;        // LSB-first bit stream
    uint32_t       payload_bits;
    uint32_t       export_checksum; // checksum sent with the component's export entry
};

struct NpcSpawnTemplate {
    const char* name;   // e.g. "Node_Villager_M"

    // Export entries 0 and 1: the class default object with its package, and
    // the persistent level with its world and package.
    NpcTemplateObject class_cdo;       // Default__<Name>_C
    NpcTemplateObject class_package;   // /Game/DesignAssets/Population/NPC/...
    NpcTemplateObject level;           // PersistentLevel
    NpcTemplateObject level_world;     // Verra_World_Master
    NpcTemplateObject level_package;   // /Game/Levels/Verra_World_Master/Verra_World_Master

    // The actor's own RepLayout block, and where inside it the actor's NetGUID
    // sits (128 bits, to be replaced by the emitted actor's GUID).
    NpcTemplateBlock actor;
    uint32_t         actor_self_ref_bit;

    // Stably-named components, in the order they are exported and emitted.
    // Their NetGUIDs are minted per spawn; the export entry's outer is the actor.
    const NpcTemplateBlock* components;
    size_t                  component_count;

    // Optional dynamically created NPCAppearanceComponent.  When present, the
    // component at `appearance_ref_component` references its NetGUID at bit
    // `appearance_ref_bit` of its payload.
    bool              has_appearance;
    NpcTemplateObject appearance_class;    // NPCAppearanceComponent
    NpcTemplateObject appearance_package;  // /Script/GameSystemsPlugin
    NpcTemplateBlock  appearance;
    size_t            appearance_ref_component;
    uint32_t          appearance_ref_bit;

    // Actor scale as captured.  1.0 is not serialized at all; anything else is
    // sent unquantized as three doubles, which is what the retail server did
    // for the 1.5-scaled goblins.
    double scale;

    // Where this instance stood in the capture, for placing it again relative
    // to the captured player spawn (-777762, 616611, 15944 cm).
    double captured_x_cm, captured_y_cm, captured_z_cm;
    double captured_yaw_deg;
};

} // namespace aoc::protocol::actors
