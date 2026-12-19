#pragma once
// An NPC's dialogue on the wire (docs/trading.md "Dialogue",
// docs/npc-interaction-vendor-quest.md "Dialogue on G").
//
// Pressing G on a trader sends pawn field 78 with ZoneID 2, the ICD's third
// input, OpenDialogueV2 (HomeAttunementCodec::read_interact;
// captured_dialogue_interact_g_tank_pkt122). Retail answers with no RPC at
// all: the dialogue is a replicated property of the player's controller,
// `AAoCPlayerController::CurrentDialogueInstance` (FDialogueInstance, Net +
// RepNotify), sent as a rep-layout block on the controller channel 3 --
// [1 rep layout][1 the channel's actor][SIP payload bits][payload]. The
// client's OnRep (protocol notes) hands the instance to
// the HUD, which opens, advances or closes the dialogue window by it.
//
// The 30 leaves of FDialogueInstance are handles 141-170 of the controller's
// rep layout. Only these are ever written, by retail or here:
//
//   141  QueuedSubDialogues                      (a quest item's sub-dialogue; not written here)
//   143  PreviousNode.Guid                       i64
//   146  PreviousSelectedChoice.SourceNodeId.Guid  i64
//   149  PreviousSelectedChoice.ChoiceIndex      i32
//   151  CurrentNode.Guid                        i64
//   154  CurrentChoices                          TArray<FReplicatedDialogueChoice>
//   155  SourceHandle.SourceType                 2 bits: 0 UObject (an NPC's), 1 Struct (an item's)
//   156  SourceHandle.ObjectSource               the NPC actor (not its IC), 128 bits; null all zero
//   157  SourceHandle.ItemSource                 FItemInstance (ItemInstanceCodec::encode_plain): the item used
//   166  ResponseText.DialogueNodeId.Guid        i64: the node shown
//   169  ExhaustBehavior                         2 bits (a quest item's sub-dialogue; not written here)
//   170  bIsInGreeting                           1 bit
//
// The base 141 is the wire's: all 134 dialogue blocks of 63 protocol observations
// decode with it, and a count of the CL439850 client's own registrations
// lands there too once one-byte members are counted
// (scratchpad villages/verify-dialogue/raw_members.py). tools/re/
// class_registration.py drops params whose gen flags are 0 --
// EPropertyGenFlags::Byte -- and so undercounts a struct with a uint8 in it
// (AccountSoftLockSettings.VisualsMask) and came to 140.
//
// The payload is [0 no checksum], then each changed leaf as [SIP handle]
// [value] in ascending handle order, ending with SIP 0. The array is [u16
// count], then per element the leaves that changed as [SIP 5i+leaf][value]
// (leaf 1 SourceNodeId.Guid, 2 .TypeId, 3 .Name, 4 ChoiceIndex, 5
// ChoiceType), then SIP 0. An element the client did not have is written
// whole: Guid, TypeId 0x45ba7a5ab5725d61 (the DialogueNode table's), Name
// None as [1 hardcoded][SIP 0], its index and ChoiceType 0.
//
// It is a delta against what this connection was sent last (the shadow): a
// leaf goes out only when it differs, and nothing at all when nothing does
// -- so a greeting sent twice fires no OnRep the second time, and a
// dialogue left open has to be reset before it can be opened again.
// Retail's replies, rebuilt bit for bit from (shadow, new state) by
// `instance_payload` in test_dialogue_codec:
//
//   open    the tank's greeting at the Joeva commodity vendor, the very root
//           the Artisan Commodity Vendor has (pkt125, 929 bits): choices
//           a7/0, a7/1, a7/2, source the NPC, response a7, in greeting
//   advance the mage (pkt181), alchemy (pkt104), caravan master (pkt431,
//           pkt508 through an Automatic node)
//   close   everything back to its default: 290 bits from a greeting (guild
//           pkt120), 433 from further in (mage pkt289, alchemy pkt257), 513
//           with a previous node (caravan pkt1151, pkt1580)
//   item    the treasure map used from the bags (pkt63, 2789 bits): its
//           quest offer (141), then 155 = 1 and 157 the map itself, no 156
//           (captured_dialogue_item_source_treasuremap_pkt63.meta.txt;
//           FDialogueSourceHandle, client type layout,
//           EDialogueSourceRuntimeType :287-293)
//
// The client's answer is 834 `ServerSelectDialogueChoice(FDialogueResponse)`
// on the controller, 184 bits: [1 written][3 ResponseType][3 QuestResponse]
// [u64 Choice.SourceNodeId.Guid][u64 TypeId][FName Name][i32 ChoiceIndex]
// [4 ChoiceType][4 WindowType] (client type layout
// FDialogueResponse; enum widths CeilLogTwo(MAX + 1)). 834 is
// AAoCPlayerController's function 717 after the 117 properties
// (net_function_table.inc, pinned in the test).
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/item_instance_codec.h"
#include "protocol/emit/quest_codec.h"
#include "protocol/wire/ue5_primitives.h"

#include <cstdint>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::protocol::emit {

/// One of FDialogueInstance::CurrentChoices: the node the choice belongs to
/// and its index there -- the design's own index, not its place in the list
/// (the mage's greeting offers 0 and 4).
struct DialogueChoiceWire {
    uint64_t node = 0;
    int32_t index = 0;
    /// EDialogChoiceType: 0 Default in every protocol observations; 6 Objective and
    /// 7 QuestOffer mark a choice of a talk objective's or a quest offer's
    /// node (the client only picks the choice's icon by it: its text is
    /// always the node's own choice, GetDialogueChoiceDataFromSource,
    /// exe protocol-ref).
    uint8_t type = 0;
    bool operator==(const DialogueChoiceWire& other) const {
        return node == other.node && index == other.index && type == other.type;
    }
    bool operator!=(const DialogueChoiceWire& other) const { return !(*this == other); }
};

/// One of FDialogueInstance::QueuedSubDialogues (FSubDialogueInstance): what
/// the dialogue window shows over the node -- a quest to accept (its
/// FQuestPreview), a confirmation to answer, a quest to complete. Its 29
/// leaves are the element's handles 29i+1..29i+29, decoded on the one
/// captured, the treasure map's quest offer (aoc inventory USE item Quest
/// consumable treasuremap Riverlands, pkt63): SubDialogueType (3 bits);
/// PendingNextNode, PreviousNode and SubDialogueNodeId, each FDialogueNodeId
/// as Guid, TypeId, Name; QuestPreview's InstanceGuid (four u32), QuestId
/// (Guid, TypeId, Name), InitialObjectives (an array of FNarrativeObjectiveV2Id,
/// three leaves an element), BaseQuestRewards (FRewardInstance, NetSerialize
/// -- QuestCodec::write_reward's layout), NodeId (i64), bCompletedAlready
/// (1 bit); QuestGuid (four u32); QuestId; ObjectiveIds (an array as
/// InitialObjectives).
struct SubDialogueWire {
    uint8_t type = 0;               // ESubDialogueType: 1 QuestComplete, 2 QuestAccept, 3 ItemTurnIn, 4 Confirmation
    uint64_t pending_next = 0, previous = 0, node = 0;
    QuestGuid preview_instance{};
    uint64_t preview_quest = 0;
    std::vector<uint64_t> initial_objectives;
    RewardInstanceWire base_rewards;
    int64_t node_id = 0;
    bool completed_already = false;
    QuestGuid quest_guid{};
    uint64_t quest = 0;
    std::vector<uint64_t> objectives;

    bool operator==(const SubDialogueWire& other) const {
        const auto rewards = [](const RewardInstanceWire& r) {
            BunchWriter out;
            QuestCodec::write_reward(out, r);
            return std::string(reinterpret_cast<const char*>(out.data()), (out.bit_pos() + 7) / 8) + ":" +
                   std::to_string(out.bit_pos());
        };
        return type == other.type && pending_next == other.pending_next && previous == other.previous &&
               node == other.node && preview_instance == other.preview_instance &&
               preview_quest == other.preview_quest && initial_objectives == other.initial_objectives &&
               node_id == other.node_id && completed_already == other.completed_already &&
               quest_guid == other.quest_guid && quest == other.quest && objectives == other.objectives &&
               rewards(base_rewards) == rewards(other.base_rewards);
    }
    bool operator!=(const SubDialogueWire& other) const { return !(*this == other); }
};

/// The leaves of FDialogueInstance this server writes; every other one
/// stays at its default, as retail's do. All default is "no dialogue".
struct DialogueInstanceWire {
    std::vector<SubDialogueWire> sub_dialogues;  // 141: QueuedSubDialogues
    uint64_t previous_node = 0;          // 143
    uint64_t previous_choice_node = 0;   // 146
    int32_t previous_choice_index = 0;   // 149
    uint64_t current_node = 0;           // 151: 0 while in the greeting
    std::vector<DialogueChoiceWire> choices;  // 154
    uint8_t source_type = 0;             // 155: EDialogueSourceRuntimeType, DialogueCodec::kSourceObject or kSourceItem
    FIntrepidNetworkGUID source;         // 156: the NPC actor
    std::optional<PlainItemWireState> item_source;  // 157: the item used; nothing is the present bit 0
    uint64_t response_node = 0;          // 166: the node shown
    uint8_t exhaust = 0;                 // 169: EDialogueExhaustBehavior, 2 bits
    bool in_greeting = false;            // 170

    bool operator==(const DialogueInstanceWire& other) const {
        return sub_dialogues == other.sub_dialogues && exhaust == other.exhaust &&
               previous_node == other.previous_node && previous_choice_node == other.previous_choice_node &&
               previous_choice_index == other.previous_choice_index && current_node == other.current_node &&
               choices == other.choices && source_type == other.source_type && same_source(source, other.source) &&
               item_source == other.item_source && response_node == other.response_node &&
               in_greeting == other.in_greeting;
    }
    bool operator!=(const DialogueInstanceWire& other) const { return !(*this == other); }
    bool empty() const { return *this == DialogueInstanceWire{}; }

    static bool same_source(const FIntrepidNetworkGUID& a, const FIntrepidNetworkGUID& b) {
        return a.ObjectId == b.ObjectId && a.ServerId == b.ServerId && a.Randomizer == b.Randomizer;
    }
};

/// 834's FDialogueResponse, read.
struct DialogueResponse {
    uint8_t type = 0;          // EDialogueResponseType
    uint8_t quest = 0;         // ESubDialogueResponse
    uint64_t node = 0;         // Choice.SourceNodeId.Guid: the node the choice was on
    uint64_t type_id = 0;      // Choice.SourceNodeId.TypeId
    int32_t index = 0;         // Choice.ChoiceIndex
    uint8_t choice_type = 0;   // EDialogChoiceType
    uint8_t window = 0;        // EDialogueActionWindowType
};

class DialogueCodec {
public:
    /// `AAoCPlayerController::ServerSelectDialogueChoice`, client to server.
    static constexpr uint32_t kServerSelectDialogueChoice = 834;
    /// The DialogueNode table's type id (CacheDB t201): every
    /// SourceNodeId's TypeId, an empty choice's too.
    static constexpr uint64_t kDialogueNodeTypeId = 0x45ba7a5ab5725d61ULL;

    // CurrentDialogueInstance's leaves in the controller's rep layout.
    static constexpr uint64_t kQueuedSubDialogues = 141;
    static constexpr uint64_t kPreviousNode = 143;
    static constexpr uint64_t kPreviousChoiceNode = 146;
    static constexpr uint64_t kPreviousChoiceIndex = 149;
    static constexpr uint64_t kCurrentNode = 151;
    static constexpr uint64_t kCurrentChoices = 154;
    static constexpr uint64_t kSourceType = 155;
    static constexpr uint64_t kObjectSource = 156;
    static constexpr uint64_t kItemSource = 157;
    static constexpr uint64_t kResponseNode = 166;
    static constexpr uint64_t kExhaustBehavior = 169;
    static constexpr uint64_t kInGreeting = 170;
    /// FReplicatedDialogueChoice's five leaves, an element's handles 5i+1..5i+5.
    static constexpr uint64_t kChoiceLeaves = 5;
    static constexpr int kChoiceTypeBits = 4;
    /// FSubDialogueInstance's 29 leaves, an element's handles 29i+1..29i+29
    /// (SubDialogueWire).
    static constexpr uint64_t kSubDialogueLeaves = 29;
    static constexpr int kSubDialogueTypeBits = 3;   // ESubDialogueType, MAX 6
    static constexpr int kExhaustBits = 2;           // EDialogueExhaustBehavior
    /// EDialogueSourceRuntimeType (2 bits, MAX 3): the source an NPC's
    /// dialogue names, and the one an item's does (pkt63 sends 1).
    static constexpr int kSourceTypeBits = 2;
    static constexpr uint8_t kSourceObject = 0, kSourceItem = 1;
    static constexpr uint8_t kSubQuestComplete = 1, kSubQuestAccept = 2, kSubItemTurnIn = 3, kSubConfirmation = 4;
    /// EDialogChoiceType's two a quest's dialogue uses.
    static constexpr uint8_t kChoiceObjective = 6, kChoiceQuestOffer = 7;
    /// The quest and objective tables' type ids (CacheDB t365, t366): every
    /// FNarrativeQuestV2Id's and FNarrativeObjectiveV2Id's TypeId (pkt63).
    static constexpr uint64_t kQuestTypeId = 0x5d6d50f250efd688ULL;
    static constexpr uint64_t kObjectiveTypeId = 0x1e2eae1f92e369e1ULL;

    // EDialogueResponseType (3 bits), ESubDialogueResponse (3 bits) and
    // EDialogueActionWindowType (4 bits), the values 834 carries.
    static constexpr uint8_t kResponseNone = 0, kResponseChoice = 1, kResponseSubDialogue = 2,
                             kResponseActionWindow = 3;
    static constexpr uint8_t kQuestNone = 0, kQuestAccept = 1, kQuestDecline = 2, kQuestClose = 3;
    static constexpr uint8_t kWindowVendor = 0, kWindowPlayerWarehouse = 1, kWindowNodeSummary = 4;
    static constexpr size_t kResponseBits = 184;
    /// No dialogue offers more; a longer list is refused rather than sent.
    static constexpr size_t kMaxChoices = 64;

    /// The payload that takes a client holding `sent` to `next`, or nothing
    /// when the two are the same (retail sends nothing then). More than
    /// kMaxChoices choices is a caller's mistake, and throws.
    static std::optional<BunchWriter> instance_payload(const DialogueInstanceWire& sent,
                                                       const DialogueInstanceWire& next) {
        if (next.choices.size() > kMaxChoices) throw std::invalid_argument("a dialogue offers 64 choices at most");
        if (sent == next) return std::nullopt;
        BunchWriter out;
        out.write_bit(0);  // no checksum
        if (next.sub_dialogues != sent.sub_dialogues) {
            out.write_sip(kQueuedSubDialogues);
            write_sub_dialogues(out, sent.sub_dialogues, next.sub_dialogues);
        }
        if (next.previous_node != sent.previous_node) {
            out.write_sip(kPreviousNode);
            out.write_uint64(next.previous_node);
        }
        if (next.previous_choice_node != sent.previous_choice_node) {
            out.write_sip(kPreviousChoiceNode);
            out.write_uint64(next.previous_choice_node);
        }
        if (next.previous_choice_index != sent.previous_choice_index) {
            out.write_sip(kPreviousChoiceIndex);
            out.write_int32(next.previous_choice_index);
        }
        if (next.current_node != sent.current_node) {
            out.write_sip(kCurrentNode);
            out.write_uint64(next.current_node);
        }
        if (next.choices != sent.choices) {
            out.write_sip(kCurrentChoices);
            out.write_uint16(static_cast<uint16_t>(next.choices.size()));
            for (size_t i = 0; i < next.choices.size(); ++i) {
                const auto& choice = next.choices[i];
                const bool fresh = i >= sent.choices.size();
                const uint64_t base = kChoiceLeaves * i;
                if (fresh || choice.node != sent.choices[i].node) {
                    out.write_sip(base + 1);
                    out.write_uint64(choice.node);
                }
                if (fresh) {
                    out.write_sip(base + 2);
                    out.write_uint64(kDialogueNodeTypeId);
                    out.write_sip(base + 3);
                    write_fname_none(out);
                }
                if (fresh || choice.index != sent.choices[i].index) {
                    out.write_sip(base + 4);
                    out.write_int32(choice.index);
                }
                if (fresh || choice.type != sent.choices[i].type) {
                    out.write_sip(base + 5);
                    out.write_bits(choice.type, kChoiceTypeBits);  // EDialogChoiceType, Default 0 in every capture
                }
            }
            out.write_sip(0);  // end of the array
        }
        if (next.source_type != sent.source_type) {
            out.write_sip(kSourceType);
            out.write_bits(next.source_type, kSourceTypeBits);
        }
        if (!DialogueInstanceWire::same_source(next.source, sent.source)) {
            out.write_sip(kObjectSource);
            write_intrepid_guid(out, next.source);
        }
        if (next.item_source != sent.item_source) {
            out.write_sip(kItemSource);
            if (next.item_source) {
                const auto item = ItemInstanceCodec::encode_plain(*next.item_source);
                out.write_bit_range(item.data(), 0, item.bit_pos());
            } else {
                out.write_bit(0);  // FItemInstance's present bit: none
            }
        }
        if (next.response_node != sent.response_node) {
            out.write_sip(kResponseNode);
            out.write_uint64(next.response_node);
        }
        if (next.exhaust != sent.exhaust) {
            out.write_sip(kExhaustBehavior);
            out.write_bits(next.exhaust, kExhaustBits);
        }
        if (next.in_greeting != sent.in_greeting) {
            out.write_sip(kInGreeting);
            out.write_bit(next.in_greeting ? 1 : 0);
        }
        out.write_sip(0);  // end of the changed handles
        return out;
    }

    /// QueuedSubDialogues after its handle: [u16 count], each element that
    /// is new or changed written whole -- every leaf but an array that is
    /// and was empty (pkt63 leaves its ObjectiveIds out) -- then SIP 0.
    static void write_sub_dialogues(BunchWriter& out, const std::vector<SubDialogueWire>& sent,
                                    const std::vector<SubDialogueWire>& next) {
        if (next.size() > 0xffff) throw std::invalid_argument("too many queued sub-dialogues");
        out.write_uint16(static_cast<uint16_t>(next.size()));
        for (size_t i = 0; i < next.size(); ++i) {
            if (i < sent.size() && sent[i] == next[i]) continue;
            write_sub_dialogue(out, kSubDialogueLeaves * i, next[i], i < sent.size() ? &sent[i] : nullptr);
        }
        out.write_sip(0);
    }
    static void write_sub_dialogue(BunchWriter& out, uint64_t base, const SubDialogueWire& e,
                                   const SubDialogueWire* was) {
        const auto node = [&](uint64_t leaf, uint64_t guid) {
            out.write_sip(base + leaf);
            out.write_uint64(guid);
            out.write_sip(base + leaf + 1);
            out.write_uint64(kDialogueNodeTypeId);
            out.write_sip(base + leaf + 2);
            write_fname_none(out);
        };
        const auto guid = [&](uint64_t leaf, const QuestGuid& words) {
            for (size_t k = 0; k < 4; ++k) {
                out.write_sip(base + leaf + k);
                out.write_uint32(words[k]);
            }
        };
        const auto quest = [&](uint64_t leaf, uint64_t id) {
            out.write_sip(base + leaf);
            out.write_uint64(id);
            out.write_sip(base + leaf + 1);
            out.write_uint64(kQuestTypeId);
            out.write_sip(base + leaf + 2);
            write_fname_none(out);
        };
        const auto ids = [&](uint64_t leaf, const std::vector<uint64_t>& list, bool was_empty) {
            if (list.empty() && was_empty) return;
            if (list.size() > 0xffff) throw std::invalid_argument("too many objectives");
            out.write_sip(base + leaf);
            out.write_uint16(static_cast<uint16_t>(list.size()));
            for (size_t j = 0; j < list.size(); ++j) {
                out.write_sip(3 * j + 1);
                out.write_uint64(list[j]);
                out.write_sip(3 * j + 2);
                out.write_uint64(kObjectiveTypeId);
                out.write_sip(3 * j + 3);
                write_fname_none(out);
            }
            out.write_sip(0);
        };
        out.write_sip(base + 1);
        out.write_bits(e.type, kSubDialogueTypeBits);
        node(2, e.pending_next);
        node(5, e.previous);
        node(8, e.node);
        guid(11, e.preview_instance);
        quest(15, e.preview_quest);
        ids(18, e.initial_objectives, !was || was->initial_objectives.empty());
        out.write_sip(base + 19);
        QuestCodec::write_reward(out, e.base_rewards);
        out.write_sip(base + 20);
        out.write_uint64(static_cast<uint64_t>(e.node_id));
        out.write_sip(base + 21);
        out.write_bit(e.completed_already ? 1 : 0);
        guid(22, e.quest_guid);
        quest(26, e.quest);
        ids(29, e.objectives, !was || was->objectives.empty());
    }

    /// The whole content block for the controller channel: [1 rep layout]
    /// [1 the channel's actor][SIP payload bits][payload]; nothing when
    /// nothing changed.
    static std::optional<BunchWriter> instance_update(const DialogueInstanceWire& sent,
                                                      const DialogueInstanceWire& next) {
        const auto payload = instance_payload(sent, next);
        if (!payload) return std::nullopt;
        BunchWriter out;
        out.write_bit(1);  // a rep layout stream
        out.write_bit(1);  // the channel's actor itself
        out.write_sip(payload->bit_pos());
        out.write_bit_range(payload->data(), 0, payload->bit_pos());
        return out;
    }

    /// QueuedSubDialogues after its handle, on top of what `list` holds:
    /// [u16 count], the changed leaves, SIP 0. False when it does not read.
    static bool read_sub_dialogues(const uint8_t* data, size_t data_len, size_t& pos, size_t end,
                                   std::vector<SubDialogueWire>& list) {
        const auto fits = [&](size_t n) { return pos + n <= end; };
        const auto sip = [&]() -> std::optional<uint64_t> {
            if (!fits(8)) return std::nullopt;
            return ue5::read_sip(data, data_len, pos);
        };
        const auto take = [&](int n) -> std::optional<uint64_t> {
            if (!fits(static_cast<size_t>(n))) return std::nullopt;
            return ue5::read_bits(data, data_len, pos, n);
        };
        const auto fname_none = [&]() {
            const auto hardcoded = take(1);
            if (!hardcoded || *hardcoded != 1) return false;
            const auto name = sip();
            return name && *name == 0;
        };
        const auto count = take(16);
        if (!count || *count > 64) return false;
        list.resize(static_cast<size_t>(*count));
        uint64_t last = 0;
        for (;;) {
            const auto handle = sip();
            if (!handle) return false;
            if (*handle == 0) return true;
            if (*handle <= last) return false;
            last = *handle;
            const size_t element = static_cast<size_t>((*handle - 1) / kSubDialogueLeaves);
            if (element >= list.size()) return false;
            auto& e = list[element];
            const uint64_t leaf = (*handle - 1) % kSubDialogueLeaves + 1;
            const auto u64 = [&](uint64_t& into) {
                const auto v = take(64);
                if (v) into = *v;
                return v.has_value();
            };
            uint64_t ignored = 0;
            switch (leaf) {
            case 1: {
                const auto v = take(kSubDialogueTypeBits);
                if (!v) return false;
                e.type = static_cast<uint8_t>(*v);
                break;
            }
            case 2: if (!u64(e.pending_next)) return false; break;
            case 5: if (!u64(e.previous)) return false; break;
            case 8: if (!u64(e.node)) return false; break;
            case 15: if (!u64(e.preview_quest)) return false; break;
            case 26: if (!u64(e.quest)) return false; break;
            case 3: case 6: case 9: case 16: case 27:
                if (!u64(ignored)) return false;
                break;
            case 4: case 7: case 10: case 17: case 28:
                if (!fname_none()) return false;
                break;
            case 11: case 12: case 13: case 14: {
                const auto v = take(32);
                if (!v) return false;
                e.preview_instance[leaf - 11] = static_cast<uint32_t>(*v);
                break;
            }
            case 22: case 23: case 24: case 25: {
                const auto v = take(32);
                if (!v) return false;
                e.quest_guid[leaf - 22] = static_cast<uint32_t>(*v);
                break;
            }
            case 18: case 29: {
                auto& ids = leaf == 18 ? e.initial_objectives : e.objectives;
                const auto n = take(16);
                if (!n || *n > 64) return false;
                ids.resize(static_cast<size_t>(*n));
                uint64_t inner_last = 0;
                for (;;) {
                    const auto inner = sip();
                    if (!inner) return false;
                    if (*inner == 0) break;
                    if (*inner <= inner_last) return false;
                    inner_last = *inner;
                    const size_t j = static_cast<size_t>((*inner - 1) / 3);
                    if (j >= ids.size()) return false;
                    switch ((*inner - 1) % 3) {
                    case 0: if (!u64(ids[j])) return false; break;
                    case 1: if (!u64(ignored)) return false; break;
                    case 2: if (!fname_none()) return false; break;
                    }
                }
                break;
            }
            case 19: {
                craft_wire::Reader in{data, data_len, pos, end};
                auto reward = QuestCodec::read_reward(in);
                if (!reward) return false;
                e.base_rewards = std::move(*reward);
                pos = in.pos;
                break;
            }
            case 20: {
                const auto v = take(64);
                if (!v) return false;
                e.node_id = static_cast<int64_t>(*v);
                break;
            }
            case 21: {
                const auto v = take(1);
                if (!v) return false;
                e.completed_already = *v != 0;
                break;
            }
            default:
                return false;
            }
        }
    }

    /// A payload read on top of `base`, what the client holds after it;
    /// nothing unless every bit of `bits` is one of the leaves above.
    static std::optional<DialogueInstanceWire> read_payload(const uint8_t* data, size_t data_len, size_t position,
                                                            uint64_t bits, const DialogueInstanceWire& base) {
        const size_t end = position + static_cast<size_t>(bits);
        if ((end + 7) / 8 > data_len) return std::nullopt;
        size_t pos = position;
        const auto fits = [&](size_t n) { return pos + n <= end; };
        const auto sip = [&]() -> std::optional<uint64_t> {
            if (!fits(8)) return std::nullopt;
            return ue5::read_sip(data, data_len, pos);
        };
        DialogueInstanceWire out = base;
        if (!fits(1) || ue5::read_bits(data, data_len, pos, 1) != 0) return std::nullopt;  // no checksum
        uint64_t last = 0;
        for (;;) {
            const auto handle = sip();
            if (!handle) return std::nullopt;
            if (*handle == 0) break;
            if (*handle <= last) return std::nullopt;  // ascending, each once
            last = *handle;
            switch (*handle) {
            case kPreviousNode:
                if (!fits(64)) return std::nullopt;
                out.previous_node = ue5::read_bits(data, data_len, pos, 64);
                break;
            case kPreviousChoiceNode:
                if (!fits(64)) return std::nullopt;
                out.previous_choice_node = ue5::read_bits(data, data_len, pos, 64);
                break;
            case kPreviousChoiceIndex:
                if (!fits(32)) return std::nullopt;
                out.previous_choice_index = static_cast<int32_t>(ue5::read_bits(data, data_len, pos, 32));
                break;
            case kCurrentNode:
                if (!fits(64)) return std::nullopt;
                out.current_node = ue5::read_bits(data, data_len, pos, 64);
                break;
            case kCurrentChoices: {
                if (!fits(16)) return std::nullopt;
                const auto count = static_cast<size_t>(ue5::read_bits(data, data_len, pos, 16));
                if (count > kMaxChoices) return std::nullopt;
                out.choices.resize(count);
                uint64_t last_leaf = 0;
                for (;;) {
                    const auto leaf = sip();
                    if (!leaf) return std::nullopt;
                    if (*leaf == 0) break;
                    if (*leaf <= last_leaf) return std::nullopt;
                    last_leaf = *leaf;
                    const size_t element = static_cast<size_t>((*leaf - 1) / kChoiceLeaves);
                    if (element >= count) return std::nullopt;
                    auto& choice = out.choices[element];
                    switch ((*leaf - 1) % kChoiceLeaves) {
                    case 0:
                        if (!fits(64)) return std::nullopt;
                        choice.node = ue5::read_bits(data, data_len, pos, 64);
                        break;
                    case 1:
                        if (!fits(64) || ue5::read_bits(data, data_len, pos, 64) != kDialogueNodeTypeId)
                            return std::nullopt;
                        break;
                    case 2: {
                        // Name: None, [1 hardcoded][SIP 0], in every one seen.
                        if (!fits(1) || ue5::read_bits(data, data_len, pos, 1) != 1) return std::nullopt;
                        const auto name = sip();
                        if (!name || *name != 0) return std::nullopt;
                        break;
                    }
                    case 3:
                        if (!fits(32)) return std::nullopt;
                        choice.index = static_cast<int32_t>(ue5::read_bits(data, data_len, pos, 32));
                        break;
                    case 4:
                        if (!fits(kChoiceTypeBits)) return std::nullopt;
                        choice.type = static_cast<uint8_t>(ue5::read_bits(data, data_len, pos, kChoiceTypeBits));
                        break;
                    }
                }
                break;
            }
            case kQueuedSubDialogues:
                if (!read_sub_dialogues(data, data_len, pos, end, out.sub_dialogues)) return std::nullopt;
                break;
            case kExhaustBehavior:
                if (!fits(kExhaustBits)) return std::nullopt;
                out.exhaust = static_cast<uint8_t>(ue5::read_bits(data, data_len, pos, kExhaustBits));
                break;
            case kSourceType:
                if (!fits(kSourceTypeBits)) return std::nullopt;
                out.source_type = static_cast<uint8_t>(ue5::read_bits(data, data_len, pos, kSourceTypeBits));
                break;
            case kObjectSource:
                if (!fits(128)) return std::nullopt;
                out.source = read_intrepid_guid(data, data_len, pos);
                break;
            case kItemSource:
                if (!fits(1)) return std::nullopt;
                // decode_plain reads the present bit itself, and throws on what it
                // does not model or on running past `end`: not a payload of ours.
                try {
                    out.item_source = ItemInstanceCodec::decode_plain(data, end, pos);
                } catch (const std::exception&) {
                    return std::nullopt;
                }
                break;
            case kResponseNode:
                if (!fits(64)) return std::nullopt;
                out.response_node = ue5::read_bits(data, data_len, pos, 64);
                break;
            case kInGreeting:
                if (!fits(1)) return std::nullopt;
                out.in_greeting = ue5::read_bits(data, data_len, pos, 1) != 0;
                break;
            default:
                return std::nullopt;
            }
        }
        if (pos != end) return std::nullopt;
        return out;
    }

    /// 834's parameters written the way the client writes them; what the
    /// test holds against the captures, and a reader's mirror.
    static BunchWriter response_parameters(const DialogueResponse& response) {
        BunchWriter out;
        out.write_bit(1);  // the parameter is written
        out.write_bits(response.type, 3);
        out.write_bits(response.quest, 3);
        out.write_uint64(response.node);
        out.write_uint64(response.type_id);
        write_fname_none(out);
        out.write_int32(response.index);
        out.write_bits(response.choice_type, kChoiceTypeBits);
        out.write_bits(response.window, 4);
        return out;
    }

    /// 834's parameters read; nothing when they do not fill `bits` exactly.
    /// An unwritten parameter is the default response (None). The choice's
    /// Name is read either way an FName comes, though every one seen is
    /// None.
    static std::optional<DialogueResponse> read_response(const uint8_t* data, size_t data_len, size_t position,
                                                         uint64_t bits) {
        const size_t end = position + static_cast<size_t>(bits);
        if ((end + 7) / 8 > data_len) return std::nullopt;
        size_t pos = position;
        const auto take = [&](int n) -> std::optional<uint64_t> {
            if (pos + static_cast<size_t>(n) > end) return std::nullopt;
            return ue5::read_bits(data, data_len, pos, n);
        };
        DialogueResponse out;
        const auto written = take(1);
        if (!written) return std::nullopt;
        if (!*written) return pos == end ? std::optional<DialogueResponse>(out) : std::nullopt;
        const auto type = take(3);
        const auto quest = take(3);
        const auto node = take(64);
        const auto type_id = take(64);
        const auto hardcoded = take(1);
        if (!type || !quest || !node || !type_id || !hardcoded) return std::nullopt;
        if (*hardcoded) {
            if (pos + 8 > end) return std::nullopt;
            ue5::read_sip(data, data_len, pos);
        } else {
            const auto length = take(32);
            if (!length) return std::nullopt;
            const auto signed_length = static_cast<int32_t>(*length);
            if (signed_length < -1024 || signed_length > 1024) return std::nullopt;
            const size_t chars = static_cast<size_t>(signed_length < 0 ? -signed_length : signed_length);
            const size_t skip = chars * (signed_length < 0 ? 16 : 8);
            if (pos + skip > end) return std::nullopt;
            pos += skip;
            if (!take(32)) return std::nullopt;  // the name's number
        }
        const auto index = take(32);
        const auto choice_type = take(kChoiceTypeBits);
        const auto window = take(4);
        if (!index || !choice_type || !window || pos != end) return std::nullopt;
        out.type = static_cast<uint8_t>(*type);
        out.quest = static_cast<uint8_t>(*quest);
        out.node = *node;
        out.type_id = *type_id;
        out.index = static_cast<int32_t>(*index);
        out.choice_type = static_cast<uint8_t>(*choice_type);
        out.window = static_cast<uint8_t>(*window);
        return out;
    }

    static std::string_view response_type_name(uint8_t type) {
        switch (type) {
        case kResponseNone: return "None";
        case kResponseChoice: return "Choice";
        case kResponseSubDialogue: return "SubDialogue";
        case kResponseActionWindow: return "DialogueActionWindow";
        }
        return "unknown";
    }
    static std::string_view window_name(uint8_t window) {
        static constexpr std::string_view kNames[] = {
            "Vendor", "PlayerWarehouse", "ServiceBuildingContribution", "Caravan", "NodeSummary",
            "BuyOrderFulfillment", "NodePlotManagement", "ProfessionCertificateChange"};
        return window < std::size(kNames) ? kNames[window] : std::string_view("unknown");
    }

private:
    // FName None: EName's index 0, hardcoded.
    static void write_fname_none(BunchWriter& out) {
        out.write_bit(1);
        out.write_sip(0);
    }
};

}  // namespace aoc::protocol::emit
