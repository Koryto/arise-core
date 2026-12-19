#pragma once
// ============================================================================
//  protocol/emit/npc_interaction.h
//
//  What an NPC's InteractableComponent says, as plain data: its ICD, its
//  inputs and their icons, and the two FastMaps for the viewing player.
//  NpcInteractableCodec (npc_interactable_codec.h) writes it; the world's
//  placement carries it (world/npc.h, NpcPlacement::Interactable), which is
//  why it lives apart from the codec and its writer.
//
//  The leaves are FInteractionPoint's, CL439850's own numbering
//  (design generator, `members InteractionPoint`):
//  DisplayIcon's soft path at 1..3, the PlayerInteractDefinition at 6..8,
//  PointSpecificChannelAnimation's soft path at 9..11.
// ============================================================================
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

/// An input's icon, a soft object path as retail's h14 sends it: two FNames,
/// the package and the asset. Every retail commodity vendor sends one per
/// input (design generator, Table 1). The ICD says which
/// leaves hold it: DisplayIcon (1, 2) for the trader's and the Citizen
/// vendor's, PointSpecificChannelAnimation (9, 10) for the Harbor vendor's
/// input 0, a quirk of that record.
struct InteractionIcon {
    std::string package;  // "/Game/UI/Icons/InteractPrompt/TUI_Icon_Interaction_SellCrate"
    std::string asset;    // "TUI_Icon_Interaction_SellCrate"
    bool channel_animation = false;
    bool operator==(const InteractionIcon&) const = default;
};

/// One FastMap item for the viewer: the input index it is keyed by, and the
/// An input's FailMessage (h14 leaf 25 of its FInteractionPoint), an FText as
/// the rep layout sends it: flags 0, history Base, namespace, key, source --
/// retail's Sportfishing Vendor's "Requires a Fish Crate" (Corsair docking
/// pkt232). The client shows it when the input's predicate fails.
#define AOC_NPC_INTERACTION_FAIL_MESSAGES 1
struct InteractionFailMessage {
    std::string text_namespace;  // "[FEA8EFE747B6BFEF48AD2AB3CBEF2B13]"
    std::string key;             // "72835FD141043853893377886FC24A82"
    std::string source;          // "Requires a Fish Crate"
    bool operator==(const InteractionFailMessage&) const = default;
};

/// bool the viewer's FGuid maps to there.
struct InteractionMapEntry {
    int64_t key = 0;
    bool value = true;
    bool operator==(const InteractionMapEntry&) const = default;
};

/// What an NPC's InteractableComponent says: which interaction it is, its
/// inputs, and what it tells the viewer outright.
struct NpcInteraction {
    /// h5 ComponentDefId.Guid, the ICD record (CacheDB table 155).
    uint64_t component_def = 0;
    /// h14 [i].PlayerInteractDefinition.Guid, by input index -- the ZoneID a
    /// 78 on this component carries. Zero: nothing is sent for it.
    std::array<uint64_t, 4> inputs{};
    /// h14 [i]'s icon leaves; none sends the PID alone, as M1 did.
    std::array<std::optional<InteractionIcon>, 4> icons{};
    /// Each input's FailMessage (h14 leaf 25), when its ICD names one.
    std::array<std::optional<InteractionFailMessage>, 4> fail_messages{};
    /// h9 PlayerGuidsActiveChanneling, sent as an empty array: 32 of the 38
    /// retail commodity-vendor opens carry it so.
    bool channeling = false;
    /// M1's maps: both carry one item per key, each {viewer: true}. Sent
    /// only with a viewer, and only when `visible` and `gameplay` are unset.
    std::vector<int64_t> visible_inputs;
    /// Each map item by item, for the viewer: InteractVisibleStateMap (9)
    /// and InteractGameplayStateMap (10). Set, they replace
    /// `visible_inputs`; an empty list sends that map with no item at all,
    /// the `[1][AK][0][0][0]` of retail's opens that list nobody. Items are
    /// sent only with a viewer.
    std::optional<std::vector<InteractionMapEntry>> visible, gameplay;
};

}  // namespace aoc::protocol::emit
