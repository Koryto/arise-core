#pragma once
// The face one NPC of a kind wears, picked from the faces retail sent for its kind.
//
// Retail rolls a face for every spawn of a record that randomizes its customization (bRandomizeCustomization,
// FNPCAppearanceRecordBase +0x68, client type layout). The recording shows it:
// 13 Node_Villager_M stand in 13 places with 13 different blobs and 15 Node_Villager_F in 15 with 15, and an actor
// that is opened again keeps its blob -- five actors are opened three to six times each, one blob every time (packets
// 301/680/991, 305/684/1001/1098/1419/1489, 309/688/1016/1102/1423/1493, 316/695/1033/1109/1500 and 381/754/1065/1170 of
// fixtures/reference trace; docs/npc-interaction-vendor-quest.md). A seed alone changes nothing on the client (the same
// file), so the server rolls no face: it hands out blobs retail sent, the pools of design/npc-body-looks.json
// (NpcAppearanceCatalog::pick_look), by a key that depends on the spawn and nothing else.
#include "world/npc.h"
#include "world/npc_appearance_catalog.h"

#include <cstdint>
#include <string>

namespace aoc::world {

// The number that names a spawn's face in its pool: splitmix64 (util/random_hex.h) over the spawn record, then over that
// xor the metres of x, then over that xor the metres of y, each rounded half away from zero. Nothing else of the placement
// goes in -- not its id, level, height, facing or name -- so a re-open, a restart and a second server process of one world
// give the same NPC the same face, on every compiler (std::hash is not that). Two spawns of one record a metre apart
// differ; a placement without a spawn record (a roster NPC, a GM spawn) is keyed by its place alone.
uint64_t npc_spawn_key(const NpcPlacement& placement);

// Dresses `placement` in appearance record `record`, as a wearer of race and gender `wearer`: the record, the outfit
// `outfits` has for it on an actor of Blueprint class `archetype` (NpcAppearanceCatalog::find), and the face pick_look picks
// for it by npc_spawn_key(placement). Whatever the placement wore before -- outfit, face -- is dropped, so a record with no
// outfit or no face leaves none. With no catalog (`outfits` null) the record alone. Each caller says which class and which
// race and gender: a population creature's Blueprint (dress_npc_face), a starting-area character's retail class
// (dress_starter_npc).
void wear_appearance_record(NpcPlacement& placement, uint64_t record, const std::string& archetype, RaceGender wearer,
                            const NpcAppearanceCatalog* outfits);

// Gives a population creature that nothing dressed the face the pool of its class gives it (NpcAppearanceCatalog::pick_look
// with npc_spawn_key): the placement takes the Blueprint's own record and outfit, which the emitter then prefers to the
// Blueprint's look, and the picked face -- as a starter NPC and a quest pawn take theirs, and `!mob ... seed` its seeded
// one. The reserved GUIDs of its open do not change (placement_has_appearance counts the Blueprint's record already).
// False, and the placement as it was, when it has a record of its own (a starting-area character, a quest pawn), when its
// Blueprint carries no record (a creature with a mesh of its own, a placement with no Blueprint), when the catalog has no
// face to pick for it, and when the face it picks is the one its class already wears (the Blueprint's `look`): a vendor's
// class look, a fixed record, a pool of one face.
bool dress_npc_face(NpcPlacement& placement, const NpcAppearanceCatalog& outfits);

}  // namespace aoc::world
