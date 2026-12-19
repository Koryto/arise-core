#pragma once
// ============================================================================
//  protocol/emit/npc_interactable_codec.h
//
//  The UInteractableComponent an NPC opens with when a player can interact
//  with it -- the trader's "Open Vendor" (docs/trading.md, 4.1). Retail puts
//  it in the NPC's own open as a dynamically created sub-object; the only one
//  captured is the Caravan Master's (captured_npc_ic_vendor_lraven_pkt1145,
//  kept whole as npc_interactable_probe.h). No capture holds the Artisan
//  Commodity Vendor's: its ICD 0x5429e8ff687400ad is in none of the 131
//  trading captures or the other five capture bundles, and the Bonfire
//  capture opens its store with the NPC already open.
//
//  So the stream is written from its parts, and the Caravan Master's is the
//  proof: given its ids, its viewer and its FastMap keys, `properties`
//  reproduces the probe payload bit for bit, less the h3 block
//  (test_npc_interactable_codec). The parts:
//
//    [0]           no checksum
//    [SIP 5]       ComponentDefId.Guid, u64: the ICD
//    [SIP 14][u16 4]  InteractionInputData, the fixed four-entry array; per
//                  input i the ICD has, [SIP 30*i + 6][u64 PlayerInteract-
//                  Definition.Guid], in input order; [SIP 0]
//    [SIP 15][u16 4]  CurrentInputStates: [SIP 4*i + 1][4 bits 1, Public-
//                  Interaction] for all four; [SIP 0]
//    [SIP 0]       end of the rep layout
//    fields 9 and 10, InteractVisibleStateMap and InteractGameplayStateMap,
//                  with a viewer: one item per visible input, keyed by the
//                  input's index, {viewer: true}
//
//  What is left out of the probe, and why:
//  * h3 InputEffectStatuses. The Caravan Master's carried [0].bWasInteracted-
//    With = 1; develop's hunting carcass showed no prompt until it was
//    dropped (origin/develop ca84cabd, 552ca79a, live 2026-09-24).
//  * The vendor's own persistent FGuid in the two maps: the viewing
//    character's GUID goes there instead, so the open is built per
//    connection (the same commits; EmberspringEmitter does the same).
//
//  What is written in place of the probe's own, and the evidence:
//  * h14 is the ICD's inputs, every one of them. Retail's h14 is the ICD's
//    input list: the Caravan Master's ICD
//    (ICD_ServiceBuildingNPC_Caravansary_CaravanMaster_Interaction) has one
//    input, OpenDialogueV2 0x5429e8359f1b0007, and that is its h14[0]; the
//    crate mule's saddle bag has inputs 0 and 2, and its h14 carries [0] and
//    [2], handles 6 and 66 (design generator/
//    mule_SaddleBagInteract1_pkt1253_3445b.bits). The trader's ICD has three,
//    read out of CacheDB table 155: Sell Crate, Open Vendor, OpenDialogueV2
//    (design/trade-routes.json). Leaving h14 out, the plan's first try
//    (docs/trading.md risk 2), would leave the client's array empty: the
//    component is made from the native class, whose default has no inputs.
//  * The maps' key is the input index, not always 0. The client's prompt
//    scan looks the map up by the input's index, then by the player's GUID
//    (docs/mounts.md, "What decides the prompt, client side"), and the
//    saddle bag's maps carry two items, keys 0 and 2, one per input. An
//    input with no item falls back to its record's own VisiblePredicate --
//    which is what keeps "Sell Crate" hidden from a player with no crate.
//
//  The handles are the February capture's; CL439850's client names the
//  same properties in the same order (design generator props
//  InteractionInputData: ComponentDefId, bAlwaysShowCue, ..., the two maps,
//  InteractionInputData, CurrentInputStates), and MountLinkCodec writes 14
//  and 15 at these numbers for every mount live.
//
//  Retail's own vendors (2026-09-28, design generator):
//  38 opens of six commodity vendors whose ICDs are the trader's siblings,
//  every bit accounted for. They send more than M1 did, and the writer
//  sends it when asked (NpcInteraction's `icons`, `channeling`, `visible`,
//  `gameplay`; the trader's variants are world/trader_interactable.h):
//  * h14 carries each input's icon, two FNames, beside its PID;
//  * h9 PlayerGuidsActiveChanneling goes out as an empty array;
//  * the maps list a player input by input, true or false, or nobody.
//  `InteractableState` is the stream field by field -- h3 and the maps'
//  replication keys too -- and `write` / `read` go both ways, so
//  test_npc_interactable_codec rebuilds retail's opens and map deltas bit
//  for bit (the Harbor, Citizen and Market vendors' 5732-bit opens, the
//  Corsair's with empty maps, the Citizen's with none, the tank caravan's
//  and the Sportfishing vendor's deltas) and `properties` is held to them.
// ============================================================================
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/guid_bool_map_codec.h"
#include "protocol/emit/interactable_component_class.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/npc_interaction.h"
#include "protocol/wire/packet_reader.h"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace aoc::protocol::emit {

/// h3 [i], FInputEffectStatusFlags: a status word, whether the input was
/// used, and by whom. Retail counts other players' uses in it; develop's
/// hunting carcass showed no prompt until it went, so no live open sends
/// it. Each leaf is optional because a delta sends only what changed
/// (Bonfire pkt149: [1].Status alone).
struct InputEffectStatus {
    std::optional<uint32_t> status;
    std::optional<bool> was_interacted_with;
    std::optional<FIntrepidNetworkGUID> interacting_player;  // {0, 0, 0}: the null reference
    bool operator==(const InputEffectStatus& other) const {
        const auto same_player = interacting_player.has_value() == other.interacting_player.has_value() &&
            (!interacting_player || (interacting_player->ObjectId == other.interacting_player->ObjectId &&
                                     interacting_player->ServerId == other.interacting_player->ServerId &&
                                     interacting_player->Randomizer == other.interacting_player->Randomizer));
        return status == other.status && was_interacted_with == other.was_interacted_with && same_player;
    }
};

/// One item of InteractVisibleStateMap / InteractGameplayStateMap: its
/// ReplicationID, the input index it is keyed by, and the players it names,
/// each with its bool.
struct StateMapItem {
    uint32_t replication_id = 0;
    int64_t key = 0;
    std::vector<std::pair<std::array<uint32_t, 4>, bool>> entries;
    bool operator==(const StateMapItem&) const = default;
};

/// One of the two FastMaps as it goes over the wire: an open's is the whole
/// map against base 0, a delta's the items that changed against the key
/// the client holds.
struct StateMap {
    uint32_t array_key = 0;
    int32_t base = 0;
    std::vector<uint32_t> deleted;
    std::vector<StateMapItem> items;
    bool operator==(const StateMap&) const = default;
};

/// The component's property stream, field by field as retail's decoder
/// lists it (design generator): what `write` sends and
/// `read` gives back. Every part is optional because an open sends some and
/// a delta others.
struct InteractableState {
    /// False: the block has no rep layout, the custom-delta fields alone
    /// (a map delta on a component the client holds).
    bool rep_layout = true;
    std::optional<uint16_t> effect_count;                  // h3's array count; unset, no h3
    std::map<uint32_t, InputEffectStatus> effect_statuses;  // h3 by input
    std::optional<uint64_t> component_def;                 // h5
    std::optional<std::vector<std::array<uint32_t, 4>>> channeling;  // h9
    bool has_inputs = false;                                // h14, four entries
    std::array<uint64_t, 4> inputs{};
    std::array<std::optional<InteractionIcon>, 4> icons{};
    std::array<std::optional<InteractionFailMessage>, 4> fail_messages{};  // h14 leaf 25
    bool input_states = false;                              // h15: PublicInteraction x4
    std::optional<StateMap> visible, gameplay;              // fields 9 and 10
    bool operator==(const InteractableState&) const = default;
};

class NpcInteractableCodec {
public:
    static constexpr uint64_t kEffectStatuses = 3, kComponentDefId = 5, kChanneling = 9,
                              kInteractionInputData = 14, kCurrentInputStates = 15;
    // MountLinkCodec::kInteractionEntryStride / kInteractionGuid and
    // kInteractionStateStride / kInteractionStateCurrent: the same numbers,
    // not included from there because that header drags the mount's whole
    // link codec along.
    static constexpr uint64_t kInputStride = 30, kInputGuid = 6;
    // FInteractionPoint's icon leaves: DisplayIcon's package and asset, and
    // PointSpecificChannelAnimation's (icdec.py POINT).
    static constexpr uint64_t kDisplayIconPackage = 1, kDisplayIconAsset = 2;
    static constexpr uint64_t kChannelAnimationPackage = 9, kChannelAnimationAsset = 10;
    // FInteractionPoint's FailMessage, an FText (docs/harbours.md R14).
    static constexpr uint64_t kFailMessage = 25;
    static constexpr uint64_t kEffectStride = 3;  // Status, bWasInteractedWith, InteractingPlayer
    static constexpr uint64_t kStateStride = 4, kStateCurrent = 1;
    static constexpr uint64_t kGuidStride = 4;    // an FGuid array element: four words
    static constexpr uint32_t kPublicInteraction = 1;
    static constexpr uint16_t kInputCount = 4;

    /// What `properties` sends, as a state: the rep layout (h5, h9 when
    /// asked, h14 with the icons asked for, h15), then the two maps.
    /// `array_key` and `first_replication_id` are what the maps carry; they
    /// are parameters only so the test can rebuild the Caravan Master's 1169
    /// and 362 -- a live open starts both maps where the mount's and the
    /// shrine's do. Item n of a map carries ReplicationID
    /// `first_replication_id + n`.
    static InteractableState state(const NpcInteraction& interaction,
                                   const std::optional<std::array<uint32_t, 4>>& viewer = std::nullopt,
                                   uint32_t array_key = GuidBoolMapCodec::kLiveArrayKey,
                                   uint32_t first_replication_id = 1) {
        if (!interaction.component_def) throw std::invalid_argument("an interactable needs its ComponentDefId");
        InteractableState out;
        out.component_def = interaction.component_def;
        if (interaction.channeling) out.channeling.emplace();
        out.has_inputs = true;
        out.inputs = interaction.inputs;
        out.icons = interaction.icons;
        out.fail_messages = interaction.fail_messages;
        out.input_states = true;
        const auto map = [&](const std::vector<InteractionMapEntry>& entries) -> std::optional<StateMap> {
            // An item names the viewer; with no viewer, a map with items is
            // not sent at all, and an empty one goes as it is.
            if (!entries.empty() && !viewer) return std::nullopt;
            StateMap sent;
            sent.array_key = array_key;
            for (size_t n = 0; n < entries.size(); ++n)
                sent.items.push_back({first_replication_id + static_cast<uint32_t>(n), entries[n].key,
                                      {{*viewer, entries[n].value}}});
            return sent;
        };
        if (interaction.visible || interaction.gameplay) {
            if (interaction.visible) out.visible = map(*interaction.visible);
            if (interaction.gameplay) out.gameplay = map(*interaction.gameplay);
        } else if (viewer && !interaction.visible_inputs.empty()) {
            std::vector<InteractionMapEntry> entries;
            for (const auto key : interaction.visible_inputs) entries.push_back({key, true});
            out.visible = map(entries);
            out.gameplay = map(entries);
        }
        return out;
    }

    /// The component's property stream (the block body): `state` written.
    static BunchWriter properties(const NpcInteraction& interaction,
                                  const std::optional<std::array<uint32_t, 4>>& viewer = std::nullopt,
                                  uint32_t array_key = GuidBoolMapCodec::kLiveArrayKey,
                                  uint32_t first_replication_id = 1) {
        return write(state(interaction, viewer, array_key, first_replication_id));
    }

    /// Writes a stream: the rep layout's handles in ascending order and its
    /// terminator, when it has one, then fields 9 and 10.
    static BunchWriter write(const InteractableState& state) {
        BunchWriter out;
        if (state.rep_layout) {
            out.write_bit(0);  // no checksum
            if (state.effect_count) {
                out.write_sip(kEffectStatuses);
                out.write_uint16(*state.effect_count);
                for (const auto& [input, effect] : state.effect_statuses) {
                    const uint64_t at = input * kEffectStride;
                    if (effect.status) {
                        out.write_sip(at + 1);
                        out.write_uint32(*effect.status);
                    }
                    if (effect.was_interacted_with) {
                        out.write_sip(at + 2);
                        out.write_bit(*effect.was_interacted_with);
                    }
                    if (effect.interacting_player) {
                        out.write_sip(at + 3);
                        write_intrepid_guid(out, *effect.interacting_player);
                    }
                }
                out.write_sip(0);
            }
            if (state.component_def) {
                out.write_sip(kComponentDefId);
                out.write_uint64(*state.component_def);
            }
            if (state.channeling) {
                out.write_sip(kChanneling);
                out.write_uint16(static_cast<uint16_t>(state.channeling->size()));
                for (size_t element = 0; element < state.channeling->size(); ++element)
                    for (uint64_t word = 0; word < 4; ++word) {
                        out.write_sip(element * kGuidStride + word + 1);
                        out.write_uint32((*state.channeling)[element][word]);
                    }
                out.write_sip(0);
            }
            if (state.has_inputs) {
                out.write_sip(kInteractionInputData);
                out.write_uint16(kInputCount);
                for (uint64_t input = 0; input < kInputCount; ++input) {
                    const uint64_t at = input * kInputStride;
                    const auto& icon = state.icons[input];
                    if (icon && !icon->channel_animation) write_icon(out, at, kDisplayIconPackage, *icon);
                    if (state.inputs[input]) {
                        out.write_sip(at + kInputGuid);
                        out.write_uint64(state.inputs[input]);
                    }
                    if (icon && icon->channel_animation) write_icon(out, at, kChannelAnimationPackage, *icon);
                    if (const auto& fail = state.fail_messages[input]) {
                        out.write_sip(at + kFailMessage);
                        out.write_int32(0);  // FText flags
                        out.write_uint8(0);  // history: Base
                        out.write_fstring_ansi(fail->text_namespace);
                        out.write_fstring_ansi(fail->key);
                        out.write_fstring_ansi(fail->source);
                    }
                }
                out.write_sip(0);  // end of InteractionInputData's elements
            }
            if (state.input_states) {
                out.write_sip(kCurrentInputStates);
                out.write_uint16(kInputCount);
                for (uint64_t input = 0; input < kInputCount; ++input) {
                    out.write_sip(input * kStateStride + kStateCurrent);
                    out.write_bits(kPublicInteraction, 4);
                }
                out.write_sip(0);  // end of CurrentInputStates' elements
            }
            out.write_sip(0);  // end of the rep layout
        }
        if (state.visible) write_state_map(out, GuidBoolMapCodec::kInteractVisibleStateMap, *state.visible);
        if (state.gameplay) write_state_map(out, GuidBoolMapCodec::kInteractGameplayStateMap, *state.gameplay);
        return out;
    }

    /// One map field: `[SerializeInt field][SIP bits]`, then retail's delta
    /// `[1][u32 ArrayKey][i32 Base][u32 NumDeleted][u32 NumChanged]`, the
    /// deleted ReplicationIDs, and per item `[u32 ReplicationID][i64 key]
    /// [u32 count]` and count x `[FGuid][u32 bool]`. GuidBoolMapCodec's
    /// shape, which writes one item of trues.
    static void write_state_map(BunchWriter& out, uint32_t field, const StateMap& map) {
        BunchWriter payload;
        payload.write_bit(1);  // delta struct support, as GuidBoolMapCodec writes it
        payload.write_uint32(map.array_key);
        payload.write_int32(map.base);
        payload.write_uint32(static_cast<uint32_t>(map.deleted.size()));
        payload.write_uint32(static_cast<uint32_t>(map.items.size()));
        for (const auto id : map.deleted) payload.write_uint32(id);
        for (const auto& item : map.items) {
            payload.write_uint32(item.replication_id);
            payload.write_uint64(static_cast<uint64_t>(item.key));
            payload.write_uint32(static_cast<uint32_t>(item.entries.size()));
            for (const auto& [guid, value] : item.entries) {
                for (const auto word : guid) payload.write_uint32(word);
                payload.write_uint32(value ? 1 : 0);  // the bool, as a u32
            }
        }
        out.write_serialize_int(field, GuidBoolMapCodec::kFieldMax);
        out.write_sip(payload.bit_pos());
        out.write_bit_range(payload.data(), 0, payload.bit_pos());
    }

    /// Reads a stream `write` could have written: nothing when it holds a
    /// handle, a leaf or a field this codec does not write (h14's
    /// FailMessage, an h15 state other than Public, a hardcoded name), or
    /// does not end where the stream does. `rep_layout` is the block
    /// header's own bit.
    static std::optional<InteractableState> read(const uint8_t* data, size_t bits, bool rep_layout = true) {
        constexpr uint64_t kBad = ~0ull;
        wire::PacketReader in(data, (bits + 7) / 8, bits);
        InteractableState state;
        state.rep_layout = rep_layout;
        const auto sip = [&]() -> uint64_t { const auto value = in.read_sip(); return value ? *value : kBad; };
        const auto fname = [&]() -> std::optional<std::string> {
            if (in.read_bit()) return std::nullopt;  // a hardcoded name
            const auto length = static_cast<int32_t>(in.read_uint32());
            if (length < 1 || length > 1024) return std::nullopt;
            std::string text;
            for (int32_t i = 0; i + 1 < length; ++i) text.push_back(static_cast<char>(in.read_uint8()));
            if (in.read_uint8() != 0 || in.read_uint32() != 0) return std::nullopt;  // NUL, number 0
            return text;
        };
        if (rep_layout) {
            if (in.read_bit()) return std::nullopt;  // a checksum
            for (uint64_t handle = sip(); handle; handle = sip()) {
                if (in.overflowed() || handle == kBad) return std::nullopt;
                if (handle == kEffectStatuses) {
                    state.effect_count = in.read_uint16();
                    for (uint64_t leaf = sip(); leaf; leaf = sip()) {
                        if (in.overflowed() || leaf == kBad) return std::nullopt;
                        auto& effect = state.effect_statuses[static_cast<uint32_t>((leaf - 1) / kEffectStride)];
                        switch ((leaf - 1) % kEffectStride) {
                        case 0: effect.status = in.read_uint32(); break;
                        case 1: effect.was_interacted_with = in.read_bit() != 0; break;
                        default: {
                            FIntrepidNetworkGUID player;
                            player.ObjectId = in.read_uint64();
                            player.ServerId = in.read_uint32();
                            player.Randomizer = in.read_uint32();
                            effect.interacting_player = player;
                        }
                        }
                    }
                } else if (handle == kComponentDefId) {
                    state.component_def = in.read_uint64();
                } else if (handle == kChanneling) {
                    std::vector<std::array<uint32_t, 4>> guids(in.read_uint16());
                    for (uint64_t leaf = sip(); leaf; leaf = sip()) {
                        if (in.overflowed() || leaf == kBad || (leaf - 1) / kGuidStride >= guids.size())
                            return std::nullopt;
                        guids[(leaf - 1) / kGuidStride][(leaf - 1) % kGuidStride] = in.read_uint32();
                    }
                    state.channeling = std::move(guids);
                } else if (handle == kInteractionInputData) {
                    if (in.read_uint16() != kInputCount) return std::nullopt;
                    state.has_inputs = true;
                    for (uint64_t leaf = sip(); leaf; leaf = sip()) {
                        if (in.overflowed() || leaf == kBad || (leaf - 1) / kInputStride >= kInputCount)
                            return std::nullopt;
                        const auto input = (leaf - 1) / kInputStride, at = (leaf - 1) % kInputStride + 1;
                        auto& icon = state.icons[input];
                        if (at == kInputGuid) {
                            state.inputs[input] = in.read_uint64();
                        } else if (at == kDisplayIconPackage || at == kChannelAnimationPackage) {
                            const auto name = fname();
                            if (!name || icon) return std::nullopt;
                            icon = InteractionIcon{*name, {}, at == kChannelAnimationPackage};
                        } else if (at == kDisplayIconAsset || at == kChannelAnimationAsset) {
                            const auto name = fname();
                            if (!name || !icon || icon->channel_animation != (at == kChannelAnimationAsset))
                                return std::nullopt;
                            icon->asset = *name;
                        } else if (at == kFailMessage) {
                            // An FText of history Base: flags, the history byte, three FStrings.
                            const auto fstring = [&]() -> std::optional<std::string> {
                                const auto length = static_cast<int32_t>(in.read_uint32());
                                if (length < 0 || length > 4096) return std::nullopt;
                                std::string text;
                                for (int32_t i = 0; i + 1 < length; ++i) text.push_back(static_cast<char>(in.read_uint8()));
                                if (length && in.read_uint8() != 0) return std::nullopt;
                                return text;
                            };
                            in.read_uint32();  // flags
                            if (in.read_uint8() != 0 || state.fail_messages[input]) return std::nullopt;
                            InteractionFailMessage fail;
                            const auto ns = fstring(), key = fstring(), source = fstring();
                            if (!ns || !key || !source) return std::nullopt;
                            fail.text_namespace = *ns;
                            fail.key = *key;
                            fail.source = *source;
                            state.fail_messages[input] = std::move(fail);
                        } else {
                            return std::nullopt;
                        }
                    }
                } else if (handle == kCurrentInputStates) {
                    if (in.read_uint16() != kInputCount) return std::nullopt;
                    uint64_t expected = 0;
                    for (uint64_t leaf = sip(); leaf; leaf = sip()) {
                        if (in.overflowed() || leaf != expected * kStateStride + kStateCurrent ||
                            in.read_bits(4) != kPublicInteraction)
                            return std::nullopt;
                        ++expected;
                    }
                    if (expected != kInputCount) return std::nullopt;
                    state.input_states = true;
                } else {
                    return std::nullopt;
                }
            }
        }
        while (!in.overflowed() && in.pos() < bits) {
            const auto field = in.read_serialize_int(GuidBoolMapCodec::kFieldMax);
            const auto length = sip();
            if (length == kBad || length > bits - in.pos()) return std::nullopt;
            const size_t end = in.pos() + length;
            if (in.read_bit() != 1) return std::nullopt;
            StateMap map;
            map.array_key = in.read_uint32();
            map.base = static_cast<int32_t>(in.read_uint32());
            const auto deleted = in.read_uint32(), changed = in.read_uint32();
            if (deleted > 4096 || changed > 4096) return std::nullopt;
            for (uint32_t i = 0; i < deleted; ++i) map.deleted.push_back(in.read_uint32());
            for (uint32_t i = 0; i < changed && !in.overflowed(); ++i) {
                StateMapItem item;
                item.replication_id = in.read_uint32();
                item.key = static_cast<int64_t>(in.read_uint64());
                const auto count = in.read_uint32();
                if (count > 4096) return std::nullopt;
                for (uint32_t n = 0; n < count && !in.overflowed(); ++n) {
                    std::array<uint32_t, 4> guid{};
                    for (auto& word : guid) word = in.read_uint32();
                    item.entries.emplace_back(guid, in.read_uint32() != 0);
                }
                map.items.push_back(std::move(item));
            }
            if (in.pos() != end) return std::nullopt;
            if (field == GuidBoolMapCodec::kInteractVisibleStateMap && !state.visible && !state.gameplay)
                state.visible = std::move(map);
            else if (field == GuidBoolMapCodec::kInteractGameplayStateMap && !state.gameplay)
                state.gameplay = std::move(map);
            else
                return std::nullopt;
        }
        if (in.overflowed() || in.pos() != bits) return std::nullopt;
        return state;
    }

    /// Fields 9 and 10 with one item per key, each {viewer: true}, item n
    /// carrying ReplicationID `first_replication_id + n`. GuidBoolMapCodec's
    /// shape, which writes one item; the saddle bag's maps are two
    /// (mule_SaddleBagInteract1_pkt1253_3445b.bits [1995,3445): ArrayKey 4,
    /// items {1: key 0}, {2: key 2}), and test_npc_interactable_codec holds
    /// this against both.
    static void append_state_maps(BunchWriter& out, const std::vector<int64_t>& keys,
                                  const std::array<uint32_t, 4>& viewer, uint32_t array_key,
                                  uint32_t first_replication_id = 1) {
        StateMap map;
        map.array_key = array_key;
        for (size_t item = 0; item < keys.size(); ++item)
            map.items.push_back({first_replication_id + static_cast<uint32_t>(item), keys[item], {{viewer, true}}});
        write_state_map(out, GuidBoolMapCodec::kInteractVisibleStateMap, map);
        write_state_map(out, GuidBoolMapCodec::kInteractGameplayStateMap, map);
    }

    /// The whole content block: a sub-object this open creates, of
    /// UInteractableComponent's class, outer the actor (component_block.h).
    static void append_block(BunchWriter& out, const FIntrepidNetworkGUID& component, const BunchWriter& properties) {
        append_dynamic_component_block(out, properties, component,
                                       FIntrepidNetworkGUID{InteractableComponentClass::kClassGuid, 0, 0});
    }

    /// The fields of a later block that changes one map item: the map's
    /// next ArrayReplicationKey against `base_key`, the one the client
    /// holds, and the item whole -- every player it names. Retail's
    /// Sportfishing vendor turning its Sell input (key 0) false for the
    /// seller after a sale is this with {1103, key 0, two players}, 8624
    /// against 8623 (pkt265).
    static BunchWriter map_delta(uint32_t field, uint32_t base_key, const StateMapItem& item) {
        InteractableState delta;
        delta.rep_layout = false;
        const StateMap map{base_key + 1, static_cast<int32_t>(base_key), {}, {item}};
        if (field == GuidBoolMapCodec::kInteractGameplayStateMap) delta.gameplay = map;
        else delta.visible = map;
        return write(delta);
    }

    /// A later block on the same component with no rep layout, the map
    /// fields alone (`write` of a state with `rep_layout` false): how
    /// retail's Sportfishing vendor flips its Sell input for a player
    /// (pkt265 and pkt566, 597 bits each). The component is still a dynamic
    /// sub-object, so the header names its class again, as the open's did.
    static void append_update_block(BunchWriter& out, const FIntrepidNetworkGUID& component,
                                    const BunchWriter& fields) {
        append_dynamic_component_block(out, fields, component,
                                       FIntrepidNetworkGUID{InteractableComponentClass::kClassGuid, 0, 0},
                                       /*rep_layout=*/false);
    }

private:
    static void write_icon(BunchWriter& out, uint64_t at, uint64_t package_leaf, const InteractionIcon& icon) {
        out.write_sip(at + package_leaf);
        out.write_fname_string(icon.package);
        out.write_sip(at + package_leaf + 1);
        out.write_fname_string(icon.asset);
    }
};

}  // namespace aoc::protocol::emit
