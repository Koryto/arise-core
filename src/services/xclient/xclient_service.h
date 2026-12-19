#pragma once
#include "storage/postgres/character_store.h"
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/inventory_repository.h"
#include "items/inventory.h"
#include <map>
#include <grpcpp/grpcpp.h>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <vector>
#include <thread>
#include <atomic>
#include <iterator>
#include <optional>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <functional>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include "ics_xclient.grpc.pb.h"
#include "util/proxy_logger.h"
#include "util/random_hex.h"
#include "protocol/emit/character_list_equipment_codec.h"
#include "protocol/emit/protobuf_wire.h"
#include "net/connection/entry_tickets.h"
#include "net/connection/udp_tunnel.h"
#include "services/xclient/shop_handoff.h"
#include "net/world_state/character_customization_source.h"
#include "net/world_state/character_repository.h"
#include "features/accounts/net/game_token_resolver.h"
#include "features/metrics/data/server_metrics.h"
#include "features/anticheat/data/suspect.h"

// â”€â”€â”€ UUID generation â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€

static std::string generate_msg_uuid() {
    return aoc::util::random_hex(32);
}

// â”€â”€â”€ Diagnostics â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€

static std::string hex_dump(const std::string& data, size_t max_bytes = 512) {
    std::ostringstream oss;
    size_t len = std::min(data.size(), max_bytes);
    for (size_t i = 0; i < len; ++i) {
        oss << std::hex << std::setw(2) << std::setfill('0')
            << (static_cast<unsigned>(data[i]) & 0xFF);
        if (i + 1 < len) oss << ' ';
    }
    if (data.size() > max_bytes) oss << " ... (" << data.size() << " bytes total)";
    return oss.str();
}

// A tag that carries a secret (the game token in `auth_token`, a refresh token): logged and echoed by length only.
// docs/accounts.md "The game token": no token in any log line.
static bool is_secret_tag(std::string_view key) {
    constexpr std::string_view needle = "token";
    return std::search(key.begin(), key.end(), needle.begin(), needle.end(), [](char a, char b) {
               return std::tolower(static_cast<unsigned char>(a)) == b;
           }) != key.end();
}

static std::string tag_for_log(const std::string& key, const std::string& value) {
    return is_secret_tag(key) ? "<" + std::to_string(value.size()) + " chars>" : value;
}

static void log_system_data(const std::string& label,
                            const ics_common::MessageWrapper& w) {
    if (!w.has_system_data()) {
        spdlog::debug("[XClient] {} system_data: <absent>", label);
        return;
    }
    const auto& sd = w.system_data();
    std::ostringstream oss;
    oss << "tags={";
    for (const auto& kv : sd.tags())
        oss << kv.first << ":" << tag_for_log(kv.first, kv.second) << ", ";
    oss << "} trace_samples=" << sd.trace_samples_size();
    spdlog::debug("[XClient] {} system_data: {}", label, oss.str());
}

// â”€â”€â”€ Wrapper builder â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
// KEY: echo system_data from request (msg_id correlation).

static ics_common::MessageWrapper make_response(
    const std::string& type_name,
    const std::string& payload,
    const ics_common::MessageWrapper* request,
    ics_common::IcsStatusCode status = ics_common::ICS_STATUS_CODE_SUCCESS)
{
    ics_common::MessageWrapper w;
    // Echo system_data from request for msg_id correlation
    if (request && request->has_system_data())
        *w.mutable_system_data() = request->system_data();
    w.set_status_code(status);
    w.set_message_type_name(type_name);
    w.set_message_data(payload); // Always set, even if empty
    return w;
}

// Server-push (no originating request)
static ics_common::MessageWrapper make_push(
    const std::string& type_name,
    const std::string& payload,
    ics_common::IcsStatusCode status = ics_common::ICS_STATUS_CODE_SUCCESS)
{
    ics_common::MessageWrapper w;
    w.set_status_code(status);
    w.set_message_type_name(type_name);
    w.set_message_data(payload);
    return w;
}

// â”€â”€â”€ World config â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€

struct WorldConfig {
    std::string world_id           = "aoc-emu-useast2-local";
    std::string world_display_name = "[US] Local Server";
    bool        available          = true;
    int32_t     fullness           = 0;   // 0 = normal (real server uses 0)
    int32_t     queue_job_count_hi = 0;
    int32_t     character_count    = 0;
};

static constexpr std::string_view kLegacyLocalWorldId = "aoc-emu-useast2-local";
static constexpr std::string_view kClientConfigWorldId = "aoc-dev-minikube-minikube";

static bool is_local_world_alias(std::string_view world_id) {
    return world_id == kLegacyLocalWorldId || world_id == kClientConfigWorldId;
}

static bool world_ids_match(std::string_view lhs, std::string_view rhs) {
    return lhs == rhs || (is_local_world_alias(lhs) && is_local_world_alias(rhs));
}

/// The one spelling a character's world is STORED under: the two ids of the local world are one world (world_ids_match), so
/// they are stored as the client-configured one, and migration 74's unique index (world_id, lower(name)) covers both. Any
/// other id is its own spelling. (A row stored before this under the other alias, a development row, is still found by the
/// alias folding of the readers; real-account rows only exist since migration 74.)
static std::string canonical_world_id(std::string_view world_id) {
    return std::string(is_local_world_alias(world_id) ? kClientConfigWorldId : world_id);
}

/// Default world list - expose the client-configured world and keep the
/// previous local ID only as an internal alias for persisted characters.
/// The id is the one the client is configured with and stays; the name is only what the world
/// list shows. It must not say "Local": a developer who runs a server of their own sees
/// "[EMU] Local Server" in both lists and cannot tell which one the launcher connected them to.
static std::vector<WorldConfig> make_default_worlds() {
    return {
        {"aoc-dev-minikube-minikube", "[EMU] Project Arise", true, 0, 0, 0},
    };
}

// â”€â”€â”€ Protobuf wire encoding (no .proto available for aoc_character) â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€

// proto3 leaves a default value out: a 0, an empty string, bytes or message.
static void pb_encode_uint64(std::string& out, uint32_t field_num, uint64_t val) {
    if (val) aoc::protocol::emit::ProtobufWire::put_uint(out, field_num, val);
}

// A string, bytes or a message: all three are wire type 2.
static void pb_encode_bytes(std::string& out, uint32_t field_num, const std::string& val) {
    if (!val.empty()) aoc::protocol::emit::ProtobufWire::put_bytes(out, field_num, val);
}

// â”€â”€â”€ In-memory character store â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€

struct StoredCharacter {
    std::string character_id;       // 32-char hex (server-generated)
    std::string character_name;
    std::string world_id;
    std::string create_info_raw;    // CreateCharacterInfo proto bytes from client
    uint64_t    created_at_ms;      // epoch milliseconds
    uint64_t    archetype_id = 0;   // Extracted from CreateCharacterInfo
    uint64_t    race_id      = 0;   // Extracted from CreateCharacterInfo
    uint64_t    gender_id    = 0;   // Extracted from CreateCharacterInfo
    uint32_t    level        = 1;   // Default level for new characters
    std::string class_name;         // e.g. "Mage", "Fighter" - from customization JSON
    std::string race_name;          // e.g. "Dunir", "Empyrean" - from customization JSON
    std::string gender_name;        // e.g. "Male", "Female" - from customization JSON
};

// â”€â”€â”€ Raw proto field decoder â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€

struct RawProtoField {
    uint32_t    field_num;
    uint32_t    wire_type;
    uint64_t    varint_val   = 0;  // wire_type 0
    std::string bytes_val;         // wire_type 2
    uint64_t    fixed64_val  = 0;  // wire_type 1
    uint32_t    fixed32_val  = 0;  // wire_type 5
};

// Every field before the first malformed byte (ProtobufWire::read_fields): the log shows what could be read.
static std::vector<RawProtoField> decode_raw_proto(const std::string& data) {
    std::vector<aoc::protocol::emit::ProtobufWire::Field> read;
    aoc::protocol::emit::ProtobufWire::read_fields(data, read);
    std::vector<RawProtoField> fields;
    fields.reserve(read.size());
    for (const auto& field : read) {
        RawProtoField f{};
        f.field_num = field.number;
        f.wire_type = field.wire;
        if (field.wire == 0) f.varint_val = field.varint;
        else if (field.wire == 2) f.bytes_val = std::string(field.payload);
        else if (field.wire == 1) std::memcpy(&f.fixed64_val, field.payload.data(), 8);
        else std::memcpy(&f.fixed32_val, field.payload.data(), 4);
        fields.push_back(std::move(f));
    }
    return fields;
}

// Log all fields from a raw proto message
static void log_raw_proto(const std::string& label, const std::string& data, size_t max_fields = 30) {
    auto fields = decode_raw_proto(data);
    spdlog::info("[XClient] {} decoded {} fields from {}B:", label, fields.size(), data.size());
    size_t count = 0;
    for (const auto& f : fields) {
        if (++count > max_fields) {
            spdlog::info("[XClient]   ... ({} more fields)", fields.size() - max_fields);
            break;
        }
        switch (f.wire_type) {
        case 0: spdlog::info("[XClient]   field {:3d} (varint)  = {}", f.field_num, f.varint_val); break;
        case 1: spdlog::info("[XClient]   field {:3d} (fixed64) = {}", f.field_num, f.fixed64_val); break;
        case 2: {
            // Try to decode as string
            bool is_text = f.bytes_val.size() > 0 && f.bytes_val.size() < 200;
            if (is_text) {
                for (unsigned char c : f.bytes_val) {
                    if (c < 32 && c != '\n' && c != '\r' && c != '\t') { is_text = false; break; }
                    if (c > 126) { is_text = false; break; }
                }
            }
            if (is_text)
                spdlog::info("[XClient]   field {:3d} (string, {:4d}B) = \"{}\"", f.field_num, f.bytes_val.size(),
                             f.bytes_val.size() <= 80 ? f.bytes_val : f.bytes_val.substr(0, 77) + "...");
            else
                spdlog::info("[XClient]   field {:3d} (bytes,  {:4d}B) hex: {}", f.field_num, f.bytes_val.size(),
                             hex_dump(f.bytes_val, 64));
            break;
        }
        case 5: spdlog::info("[XClient]   field {:3d} (fixed32) = {}", f.field_num, f.fixed32_val); break;
        }
    }
}

// â”€â”€â”€ Archetype ID mapping â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
// documented from proxy capture: Hernan (Tank) had field 2 = 17754.
// AoC has 8 primary archetypes. If Tank (alphabetically last = index 7) = 17754,
// then base = 17754 - 7 = 17747, giving us:
//   Bard=17747, Cleric=17748, Fighter=17749, Mage=17750,
//   Ranger=17751, Rogue=17752, Summoner=17753, Tank=17754

static constexpr uint64_t ARCHETYPE_BASE = 17747;

static uint64_t archetype_name_to_id(const std::string& name) {
    // Alphabetical order (0-indexed)
    if (name == "Bard")     return ARCHETYPE_BASE + 0;  // 17747
    if (name == "Cleric")   return ARCHETYPE_BASE + 1;  // 17748
    if (name == "Fighter")  return ARCHETYPE_BASE + 2;  // 17749
    if (name == "Mage")     return ARCHETYPE_BASE + 3;  // 17750
    if (name == "Ranger")   return ARCHETYPE_BASE + 4;  // 17751
    if (name == "Rogue")    return ARCHETYPE_BASE + 5;  // 17752
    if (name == "Summoner") return ARCHETYPE_BASE + 6;  // 17753
    if (name == "Tank")     return ARCHETYPE_BASE + 7;  // 17754
    spdlog::warn("[XClient] Unknown archetype name '{}', defaulting to Fighter", name);
    return ARCHETYPE_BASE + 2;  // Fighter as fallback
}

// â”€â”€â”€ Customization extraction from CreateCharacterInfo raw bytes â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€

// Search for the customization JSON inside create_character_info_raw.
// Real server stores it as the value of key "CustomizationDataKey" in field 100.
// Delegates to the shared key-order-independent extractor (#2027).
static std::string extract_customization_json(const std::string& raw) {
    return aoc::net::world_state::extract_customization_json_raw(raw).value_or(std::string{});
}

// Extract a JSON string value by key from a raw JSON string.
// Simple parser - looks for "key":"value" pattern.
static std::string extract_json_string(const std::string& json, const std::string& key) {
    std::string needle = "\"" + key + "\":\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) return "";
    pos += needle.size();
    auto end = json.find('"', pos);
    if (end == std::string::npos) return "";
    return json.substr(pos, end - pos);
}

// Extract archetype/race/gender from the customization JSON inside CreateCharacterInfo.
// The client embeds class, race, and gender as string fields in the JSON:
//   "gender":"Male", "race":"Kaelar", "class":"Bard"
static void extract_create_info(const std::string& raw, StoredCharacter& sc) {
    log_raw_proto("CreateCharacterInfo", raw, 50);

    // Extract the customization JSON (same function used for field 100)
    std::string json = extract_customization_json(raw);
    if (json.empty()) {
        spdlog::warn("[XClient] Could not find customization JSON in CreateCharacterInfo");
        return;
    }

    // Parse class, race, gender from JSON strings
    std::string class_name  = extract_json_string(json, "class");
    std::string race_name   = extract_json_string(json, "race");
    std::string gender_name = extract_json_string(json, "gender");

    spdlog::info("[XClient] Parsed from JSON: class='{}' race='{}' gender='{}'",
                 class_name, race_name, gender_name);

    // Store string names for logging and future use
    sc.class_name  = class_name;
    sc.race_name   = race_name;
    sc.gender_name = gender_name;

    // Store archetype ID from class name (for potential future use)
    if (!class_name.empty()) {
        sc.archetype_id = archetype_name_to_id(class_name);
        spdlog::info("[XClient] Mapped class '{}' to archetype_id={}", class_name, sc.archetype_id);
    }
}

// Extract the raw bytes of a specific field from a protobuf message.
// Returns the first length-delimited (wire_type 2) value for `target_field`.
static std::string extract_proto_field_raw(const std::string& data, uint32_t target_field) {
    auto fields = decode_raw_proto(data);
    for (const auto& f : fields) {
        if (f.field_num == target_field && f.wire_type == 2)
            return f.bytes_val;
    }
    return "";
}

// â”€â”€â”€ Character info field mapping â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
// documented from proxy capture (2026-06-18, release-global / Lyneth).
//
// *** TOP-LEVEL Character proto (used in GetCharactersReply.characters_raw): ***
//   field 2   (varint) = XP/adventure points (17766 for lvl25 Hernan, 35 for lvl3 PhaedraLux)
//   field 5   (string) = character_id  (32-char hex UUID, no dashes)
//   field 6   (string) = character_name
//   field 7   (string) = world_id
//   field 10  (varint) = created_at    (epoch milliseconds)
//   field 11  (varint) = last_played   (epoch milliseconds)
//   field 100 (bytes)  = CharacterData submessage (customization + stats)
//   field 101 (bytes)  = EquipmentData submessage (equipped items)
//
// *** CharacterData (field 100) sub-fields: ***
//   field100.field1 (message) = customization wrapper:
//     field1.field2 (message) = map entry:
//       field1.field2.field1 (string) = "CustomizationDataKey"
//       field1.field2.field2 (string) = JSON blob (~5-7KB)
//   field100.field2  (varint) = LEVEL (25 for Hernan, 3 for PhaedraLux, 1 for new char)
//   field100.field4  (varint) = unknown (seen: 1)  [only in GetChars, NOT in CreateReply]
//   field100.field5  (varint) = archetype/class ID (6=Hernan?, 4=PhaedraLux?)
//   field100.field6  (varint) = race ID (7=Dunir, 8=Empyrean, 2=Kaelar)
//   field100.field9  (varint) = 1 (constant, all chars)
//   field100.field11 (varint) = unix timestamp? (1769540125 - optional)
//   field100.field12 (varint) = 30 (level cap?)
//   field100.field13 (varint) = 1 (optional, only on some chars)
//   field100.field14 (varint) = 2 (constant - maybe game version?)
//
// *** CreateCharacterRequest.create_character_info_raw fields: ***
//   field1 (message) = customization (same nested structure as field100.field1)
//   field4 (varint) = race ID (2 = Kaelar in our capture)
//   field5 (string) = starting zone name ("Riverlands")
//
// *** CreateCharacterReply.character_info_raw fields: ***
//   field1 (message) = customization (echoed back from request)
//   field2 (varint) = gender (1 = Male)
//   field6 (varint) = race ID (2 = Kaelar)
//   field9 (varint) = 1 (constant)
//   field14 (varint) = 2 (constant)
//   NOTE: NO level, NO field4, NO field5, NO field12, NO field13
//
// *** field 101 sub-fields (aoc_character.Inventory): ***
//   The capture showed the item fields below, flattened. The client's own descriptors place them one level deeper and
//   name them (protocol notes and 156311-156336; the numbers are read from the FileDescriptorProto
//   the client embeds for ics-protos/aoc-items/aoc_items.proto, docs/character-select-equipment.md "Wire"):
//   field1 (string) = character_id
//   field2 (message) = equipment, an aoc_items.ItemList: field1 (message, repeated) = one aoc_items.ItemData each:
//     field1 (varint) = slot_index (1-79+)
//     field2 (varint) = item_record (large uint64)
//     field4 (varint) = quantity
//     field5 (varint) = quality
//     field6 (varint) = enchantment_level
//     field9 (fixed32) = durability (float: 16.0, 39.0, etc.)
//     field10 (string) = item_guid (32-char hex)
//     field11 (string) = creation_time ("2026.01.25-05.05.45")
//     field13 (string) = crate_guid, "00000000000000000000000000000000" for none
//     field18 (varint) = item_data_version, 1
//
// *** KEY DIFFERENCE: CreateCharacterRequest vs GetCharactersReply ***
//   The client sends: field1=customization, field4=race, field5=zone_name
//   The server stores and returns in field100: field1=customization, field2=level,
//     field5=archetype, field6=race, field9=1, field12=30, field14=2
//   The CreateCharacterReply returns: field1=customization, field2=gender,
//     field6=race, field9=1, field14=2
//   These are DIFFERENT field layouts for the SAME conceptual data!

// Build the character_info_raw for CreateCharacterReply.
// This is what the server sends back immediately after character creation.
// It has a DIFFERENT field layout than GetCharactersReply field100!
static std::string build_create_reply_info(const StoredCharacter& c) {
    std::string result;

    // field1: customization wrapper (extract from create_info_raw field1)
    if (!c.create_info_raw.empty()) {
        std::string cust_field = extract_proto_field_raw(c.create_info_raw, 1);
        if (!cust_field.empty()) {
            pb_encode_bytes(result, 1, cust_field);
        }
    }

    // field2: gender enum (extract from customization JSON)
    // Map: Male=1, Female=2 (observed: server returned 1 for Male char)
    {
        uint64_t gender_val = 1; // default Male
        if (c.gender_name == "Female") gender_val = 2;
        pb_encode_uint64(result, 2, gender_val);
    }

    // field6: race ID (from create_info_raw field4, or from JSON)
    {
        uint64_t race_val = 2; // default Kaelar
        // Try to extract from create_info_raw field4
        auto fields = decode_raw_proto(c.create_info_raw);
        for (const auto& f : fields) {
            if (f.field_num == 4 && f.wire_type == 0) {
                race_val = f.varint_val;
                break;
            }
        }
        pb_encode_uint64(result, 6, race_val);
    }

    // field9: constant 1
    pb_encode_uint64(result, 9, 1);

    // field14: constant 2
    pb_encode_uint64(result, 14, 2);

    spdlog::info("[XClient] Built CreateReply info: {}B", result.size());
    return result;
}

// Build aoc_character.Character protobuf bytes for GetCharactersReply.
// This builds the full character proto with field100 (CharacterData) and
// field101 (aoc_character.Inventory) matching the real server format.
//
// `look` is what the character wears and its saved Show/Hide Helmet and Cape choice, read from the stored inventory and
// preference rows (XClientServiceImpl::stored_look, never a live session): the character select screen dresses every
// character from field101, whether or not it is, or was last, online. The default (nothing worn, both shown) is a
// character the world has nothing stored for (docs/character-select-equipment.md).
static std::string build_character_proto(const StoredCharacter& c, uint32_t display_level,
                                         const aoc::protocol::emit::CharacterListLook& look = {}) {
    std::string result;

    // field2: XP/adventure points
    // Real server: 17766 for lvl25, 35 for lvl3. Appears to be total XP.
    // For new chars at level 1, we use a small value.
    pb_encode_uint64(result, 2, c.level);

    // fields 5-7: identity
    pb_encode_bytes(result, 5, c.character_id);
    pb_encode_bytes(result, 6, c.character_name);
    pb_encode_bytes(result, 7, c.world_id);

    // fields 10-11: timestamps (epoch millis)
    pb_encode_uint64(result, 10, c.created_at_ms);
    pb_encode_uint64(result, 11, c.created_at_ms);

    // â”€â”€ field 100: CharacterData submessage â”€â”€
    // We rebuild this from scratch to match the real server's field layout.
    // The create_info_raw has: field1=customization, field4=race, field5=zone
    // But field100 needs:      field1=customization, field2=level, field5=archetype,
    //                          field6=race, field9=1, field12=30, field14=2
    {
        std::string f100;

        // field100.1: customization wrapper (extract from create_info_raw)
        if (!c.create_info_raw.empty()) {
            std::string cust_field = extract_proto_field_raw(c.create_info_raw, 1);
            if (!cust_field.empty()) {
                // The saved helmet / cape choice, not the one the client chose at creation.
                cust_field = aoc::protocol::emit::CharacterListEquipmentCodec::with_visibility(cust_field, look.visibility);
                pb_encode_bytes(f100, 1, cust_field);
                spdlog::info("[XClient] field100.1 customization: {}B", cust_field.size());
            }
        }

        // field100.2: LEVEL
        pb_encode_uint64(f100, 2, display_level);

        // field100.5: archetype/class ID
        // We use the archetype_id which was mapped from class name
        if (c.archetype_id > 0) {
            pb_encode_uint64(f100, 5, c.archetype_id);
        }

        // field100.6: race ID (from create_info_raw field4)
        {
            uint64_t race_val = 2; // default
            if (!c.create_info_raw.empty()) {
                auto fields = decode_raw_proto(c.create_info_raw);
                for (const auto& f : fields) {
                    if (f.field_num == 4 && f.wire_type == 0) {
                        race_val = f.varint_val;
                        break;
                    }
                }
            }
            pb_encode_uint64(f100, 6, race_val);
        }

        // field100.9: constant 1
        pb_encode_uint64(f100, 9, 1);

        // field100.12: level cap (30)
        pb_encode_uint64(f100, 12, 30);

        // field100.14: constant 2
        pb_encode_uint64(f100, 14, 2);

        pb_encode_bytes(result, 100, f100);
    }

    // â”€â”€ field 101: EquipmentData submessage â”€â”€
    // aoc_character.Inventory: the character id, then the worn gear as an aoc_items.ItemList (field 2), every worn
    // piece (the hidden helmet / cape travel as the flags in 100.1). A character with nothing worn keeps the bare wrapper retail sends.
    pb_encode_bytes(result, 101, aoc::protocol::emit::CharacterListEquipmentCodec::inventory_field(c.character_id, look));

    spdlog::info("[XClient] Built Character proto: {}B (name='{}', level={}, class='{}', race='{}', gender='{}')",
                 result.size(), c.character_name, display_level,
                 c.class_name, c.race_name, c.gender_name);

    return result;
}

/// Whose lobby stream this is, held for the stream's lifetime by ProcessXClientMessage and handed to every handler
/// (docs/accounts.md "The game token"; plan 4.2). Bound once, by the stream's first SessionRequest OPEN: nothing about a
/// stream is shared with another stream, so two accounts connected at once never see each other.
struct LobbyCaller {
    bool bound = false;
    std::string account_id;         ///< 32 lowercase hex digits; aoc::accounts::kDevAccountId for the development account
    std::string username;
    std::string session_id;         ///< the launcher session's uuid ("sid", what a revocation names); empty for the development account
    uint32_t server_session_id = 0; ///< the number the echoed system_data tags as server_session_id
    std::string game_token;         ///< the token this stream was bound with (empty for the development account); kept in memory only,
                                    ///< for caller-sensitive request rechecks; never logged, never echoed
    std::string peer;               ///< ServerContext::peer() of the stream: the key of the bind rate limit

    /// The account an entry ticket carries. The handshake compares it only with a tunnel's account (a virtual source;
    /// handshake_service.h Host::account_of): the development account is kLocalAccount (the loopback tunnel's account), a
    /// real account is its own id. A plaintext source is not compared.
    std::string ticket_account() const {
        return account_id == aoc::accounts::kDevAccountId ? std::string(aoc::net::kLocalAccount) : account_id;
    }
};

// â”€â”€â”€ XClientService â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€

class XClientServiceImpl final
    : public ics_xclient::XClientService::Service {
public:
    /// The most characters one account holds (plan decision D8, docs/accounts.md): the 9th create is
    /// ICS_STATUS_CODE_ERROR_CHARACTER_COUNT_CHECK_FAILED (proto/ics_common.proto:52).
    static constexpr int64_t kMaxCharactersPerAccount = 8;

    /// Normal emulation mode
    // The character list lives in the operator's database, not beside the
    // binary (docs/persistence.md); the lobby and the world write the same
    // rows, each owning its own columns.
    XClientServiceImpl(std::vector<WorldConfig> worlds, aoc::storage::pg::Database& database)
        : worlds_(std::move(worlds)), characters_store_(database), database_(database)
    {
        if (worlds_.empty()) worlds_ = make_default_worlds();
    }

    /// Set the storefront URL returned in GetShopHandoffCodeReply (AOC_SHOP_RETURN_URL).
    void set_shop_url(std::string_view url) {
        shop_url_ = aoc::xclient::normalize_shop_url(url);
        spdlog::info("[XClient] Shop URL set to {}", shop_url_);
    }

    /// Set the game server address returned in PlayReply
    void set_game_address(const std::string& ip, int port) {
        game_addr_ = ip + ":" + std::to_string(port);
        spdlog::info("[XClient] Game address set to {}", game_addr_);
    }

    /// Told of a character about to be deleted: returns what to run once the deletion is stored (empty: nothing), so
    /// the world can fix what the character's rows counted -- a citizen of a node leaves its count (idx 29).
    void set_character_deleting_hook(std::function<std::function<void()>(const std::string&)> hook) {
        deleting_hook_ = std::move(hook);
    }

    /// The tickets PlayReply hands out; the game port's handshake redeems them.
    aoc::net::EntryTickets& entry_tickets() { return entry_tickets_; }

    /// AOC_AUTH (main.cpp reads it once). `resolver` names the account behind a game token. With `require` a stream that
    /// presents no valid token in its first SessionRequest OPEN is answered ICS_STATUS_CODE_ERROR_AUTHENTICATION_FAILED and
    /// ended UNAUTHENTICATED (a message before the bind gets the same); without it such a stream is the development account.
    /// A null resolver in require mode refuses every stream. Call before the server starts; not synchronised with streams.
    void set_account_binding(const aoc::accounts::GameTokenResolver* resolver, bool require) {
        resolver_ = resolver;
        require_auth_ = require;
    }

    /// The UDP tunnel table (main.cpp; none in DS/relay mode or with AOC_UDP_TUNNEL=off), read only for on_play's tunnel line.
    void set_tunnels(const aoc::net::UdpTunnels* tunnels) { tunnels_ = tunnels; }

    /// Link to GameServer for dynamic relay activation in proxy mode
    void set_relay_callback(std::function<bool(const std::string&)> cb) {
        relay_callback_ = std::move(cb);
    }

    /// Proxy mode: forward all traffic to real server and log everything
    void set_proxy_channel(std::shared_ptr<grpc::Channel> channel) {
        proxy_channel_ = std::move(channel);
        proxy_stub_ = ics_xclient::XClientService::NewStub(proxy_channel_);
        spdlog::info("[XClient] PROXY MODE enabled");
    }

    bool is_proxy_mode() const { return proxy_stub_ != nullptr; }

    grpc::Status ProcessXClientMessage(
        grpc::ServerContext* ctx,
        grpc::ServerReaderWriter<ics_common::MessageWrapper,
                                 ics_common::MessageWrapper>* stream) override
    {
        spdlog::info("[XClient] Stream opened from {}", ctx->peer());

        // â”€â”€ PROXY MODE â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
        if (proxy_stub_) {
            return proxy_forward(ctx, stream);
        }

        // â”€â”€ EMULATION MODE â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
        LobbyCaller caller;   // this stream's, bound by the first message that may bind (see bind_caller)
        caller.peer = ctx->peer();
        // arise_lobby_streams: bind_caller counts a stream in, this takes it out on every way the stream can end (a return, an exception).
        struct BoundStreamCount {
            const LobbyCaller& caller;
            ~BoundStreamCount() {
                if (caller.bound) aoc::metrics::g_metrics.lobby_streams.fetch_sub(1, std::memory_order_relaxed);
            }
        } bound_stream_count{caller};
        ics_common::MessageWrapper in;
        while (stream->Read(&in)) {
            // The type name is client text: escaped wherever it is logged (anticheat/data/suspect.h).
            const auto& t = in.message_type_name();
            if (t == "ics_common.KeepAliveMessage") {
                spdlog::debug("[XClient] << {} (status={} data={}B)",
                              aoc::anticheat::escape_log_text(t), (int)in.status_code(), in.message_data().size());
            } else {
                spdlog::info("[XClient] << {} (status={} data={}B)",
                             aoc::anticheat::escape_log_text(t), (int)in.status_code(), in.message_data().size());
            }
            log_system_data("<<", in);

            // A revocation consumed during either authority read must also fence later ticket issuance.
            const auto ticket_generation = t == "ics_xclient.PlayRequest" ? entry_tickets_.issuance_generation() : 0;
            const bool was_bound = caller.bound;
            if (!was_bound && !bind_caller(in, stream, caller)) {
                // The refusal is written; the stream ends with it.
                return grpc::Status(grpc::StatusCode::UNAUTHENTICATED, "authentication failed");
            }
            const LobbyCaller& c = caller;
            // AUTH-01: cached identity is not current authority. Recheck before account reads/actions, including
            // world replies' per-account character counts. The bind already checked this first message. Public name
            // checks, keepalive, version and placeholder replies spend no authentication lookup budget.
            const bool caller_sensitive = t == "ics_common.SessionRequest" || t == "ics_xclient.GetWorldsRequest" ||
                t == "ics_xclient.GameClientInterestEvent" || t == "ics_xclient.GetCharactersRequest" ||
                t == "ics_xclient.CreateCharacterRequest" || t == "ics_xclient.SelectCharacterRequest" ||
                t == "ics_xclient.CanDeleteCharacterRequest" || t == "ics_xclient.DeleteCharacterRequest" ||
                t == "ics_xclient.PlayRequest";
            if (was_bound && caller_sensitive && !recheck_caller(in, stream, c))
                return grpc::Status(grpc::StatusCode::UNAUTHENTICATED, "authentication failed");

            // A database that cannot answer fails this one request (status 205, nothing changed) and never the stream or the process.
            try {
                if      (t == "ics_common.SessionRequest")              on_session(in, stream, c);
                else if (t == "ics_common.KeepAliveMessage")            on_keepalive(in, stream, c);
                else if (t == "ics_xclient.CheckGameVersionRequest")    on_check_version(in, stream, c);
                else if (t == "ics_xclient.AuthRefreshRequest")         on_auth_refresh(in, stream, c);
                else if (t == "ics_xclient.GetWorldsRequest")           on_get_worlds(in, stream, c);
                else if (t == "ics_xclient.GameClientInterestEvent")    on_interest(in, stream, c);
                else if (t == "ics_xclient.GetCharactersRequest")       on_get_chars(in, stream, c);
                else if (t == "ics_xclient.CheckCharacterNameRequest")  on_check_name(in, stream, c);
                else if (t == "ics_xclient.CreateCharacterRequest")     on_create_char(in, stream, c);
                else if (t == "ics_xclient.SelectCharacterRequest")     on_select_char(in, stream, c);
                else if (t == "ics_xclient.CanDeleteCharacterRequest")  on_can_delete(in, stream, c);
                else if (t == "ics_xclient.DeleteCharacterRequest")     on_delete_char(in, stream, c);
                else if (t == "ics_xclient.PlayRequest")                on_play(in, stream, c, ticket_generation);
                else if (t == "ics_xclient.PlayEndRequest")             on_play_end(in, stream, c);
                else if (t == "ics_xclient.GetShopHandoffCodeRequest")  on_shop(in, stream, c);
                else {
                    spdlog::warn("[XClient] !! UNHANDLED '{}' hex:\n{}", aoc::anticheat::escape_log_text(t), hex_dump(in.message_data()));
                    send(stream, c, make_response(t, "", &in));
                }
            } catch (const std::exception& error) {
                spdlog::error("[XClient] '{}' failed: {}", aoc::anticheat::escape_log_text(t), error.what());
                send(stream, c, make_response(reply_type_of(t), "", &in, ics_common::ICS_STATUS_CODE_ERROR_REQUEST_FAILED));
            }
        }
        spdlog::info("[XClient] Stream closed");
        return grpc::Status::OK;
    }

private:
    using Stream = grpc::ServerReaderWriter<ics_common::MessageWrapper,
                                            ics_common::MessageWrapper>;
    std::vector<WorldConfig> worlds_;
    std::string game_addr_ = "127.0.0.1:7777";
    std::string shop_url_{aoc::xclient::kDefaultShopUrl};
    aoc::net::EntryTickets entry_tickets_;
    std::atomic<uint32_t> next_server_session_{10000};  // the numbers of server_session_id, one per bound stream
    const aoc::accounts::GameTokenResolver* resolver_ = nullptr;  // set_account_binding
    const aoc::net::UdpTunnels* tunnels_ = nullptr;               // set_tunnels
    bool require_auth_ = false;                                   // AOC_AUTH=require
    std::function<bool(const std::string&)> relay_callback_;
    std::function<std::function<void()>(const std::string&)> deleting_hook_;
    // The lobby keeps no character list of its own: every handler reads the database for the caller's account
    // (CharacterStore::list_for / owned / count_for) and every write names that account (docs/accounts.md, "Characters").
    // A player sees and touches only their own characters, and nothing here is shared between two streams.

    mutable aoc::storage::pg::CharacterStore characters_store_;
    aoc::storage::pg::Database& database_;

    /// What Character Select draws for a character: its worn gear and its saved Show/Hide Helmet and Cape choice, from
    /// the stored inventory and preference rows (no cache, no live session: the same answer for a character that is
    /// online, was online last, or never logged in). A database error only leaves that one entry undressed, or with both
    /// pieces shown: the list itself must still be answered.
    aoc::protocol::emit::CharacterListLook stored_look(const std::string& character_id) const {
        aoc::protocol::emit::CharacterListLook look;
        try {
            auto session = database_.session();
            look.inventory = aoc::items::PostgresInventoryRepository::load_stored(session, character_id);
        } catch (const std::exception& error) {
            spdlog::warn("[XClient] equipment of {} not read for the character list: {}", character_id, error.what());
        }
        try {
            if (const auto preferences = aoc::storage::pg::PreferenceStore(database_).load(character_id))
                look.visibility = {preferences->helmet_visible, preferences->cape_visible};
        } catch (const std::exception& error) {
            spdlog::warn("[XClient] Show/Hide Helmet and Cape of {} not read for the character list: {}", character_id,
                         error.what());
        }
        return look;
    }

    static std::string hex_encode(const std::string& bytes) {
        std::string out;
        out.reserve(bytes.size() * 2);
        static const char hex[] = "0123456789abcdef";
        for (unsigned char b : bytes) {
            out += hex[b >> 4];
            out += hex[b & 0xF];
        }
        return out;
    }

    static std::string hex_decode(const std::string& hex) {
        std::string out;
        if (hex.size() & 1) return out;
        out.reserve(hex.size() / 2);
        auto nyb = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
            if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
            return -1;
        };
        for (size_t i = 0; i < hex.size(); i += 2) {
            int hi = nyb(hex[i]), lo = nyb(hex[i + 1]);
            if (hi < 0 || lo < 0) { out.clear(); return out; }
            out += static_cast<char>((hi << 4) | lo);
        }
        return out;
    }

    /// A stored row as the proto builders want it.
    static StoredCharacter stored_of(const aoc::storage::pg::CharacterRecord& record) {
        StoredCharacter c;
        c.character_id    = record.id;
        c.character_name  = record.name;
        c.world_id        = record.world_id;
        c.create_info_raw = hex_decode(record.create_info_hex);
        c.created_at_ms   = record.created_at_ms;
        c.archetype_id    = record.archetype_id;
        c.race_id         = record.race_id;
        c.gender_id       = record.gender_id;
        c.level           = record.level;
        c.class_name      = record.class_name;
        c.race_name       = record.race_name;
        c.gender_name     = record.gender_name;
        return c;
    }

    /// The account's characters in `world_id`; the two ids of the local world count as one.
    int32_t count_in_world(const std::string& account, const std::string& world_id) const {
        if (!is_local_world_alias(world_id)) return static_cast<int32_t>(characters_store_.count_for(account, world_id));
        return static_cast<int32_t>(characters_store_.count_for(account, std::string(kLegacyLocalWorldId)) +
                                    characters_store_.count_for(account, std::string(kClientConfigWorldId)));
    }

    /// The reply type that answers a request type ("ics_xclient.GetWorldsRequest" -> "ics_xclient.GetWorldsReply").
    static std::string reply_type_of(const std::string& request_type) {
        constexpr std::string_view suffix = "Request";
        if (request_type.size() > suffix.size() && request_type.compare(request_type.size() - suffix.size(), suffix.size(), suffix) == 0)
            return request_type.substr(0, request_type.size() - suffix.size()) + "Reply";
        return request_type;
    }

    std::string advertised_world_id_for(std::string_view stored_world_id,
                                        std::string_view requested_world_id = {}) const {
        if (!requested_world_id.empty() && world_ids_match(stored_world_id, requested_world_id))
            return std::string(requested_world_id);
        if (is_local_world_alias(stored_world_id))
            return std::string(kClientConfigWorldId);
        return std::string(stored_world_id);
    }

    // Proxy mode members
    std::shared_ptr<grpc::Channel> proxy_channel_;
    std::unique_ptr<ics_xclient::XClientService::Stub> proxy_stub_;

    // â”€â”€ Proxy bidirectional forwarding â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€

    static void log_wrapper_detail(const std::string& direction,
                                    const ics_common::MessageWrapper& w) {
        auto wire = w.SerializeAsString();
        spdlog::info("[PROXY] {} type='{}' status={} inner={}B wire={}B",
                     direction, w.message_type_name(),
                     (int)w.status_code(), w.message_data().size(), wire.size());

        // Log system_data tags
        if (w.has_system_data()) {
            std::ostringstream oss;
            for (const auto& kv : w.system_data().tags())
                oss << kv.first << ":" << kv.second << ", ";
            spdlog::info("[PROXY]    system_data: tags={{{}}}", oss.str());
        } else {
            spdlog::info("[PROXY]    system_data: <absent>");
        }

        // Hex dump of wrapper wire bytes
        spdlog::info("[PROXY]    WIRE: {}", hex_dump(wire, 32768));

        // Hex dump of inner message_data
        if (!w.message_data().empty()) {
            spdlog::info("[PROXY]    INNER: {}", hex_dump(w.message_data(), 32768));
        }

        // Try to decode known types for human-readable output
        const auto& t = w.message_type_name();
        if (t == "ics_xclient.GetWorldsReply") {
            ics_xclient::GetWorldsReply rep;
            if (rep.ParseFromString(w.message_data())) {
                spdlog::info("[PROXY]    DECODED GetWorldsReply: {} worlds", rep.worlds_size());
                for (int i = 0; i < rep.worlds_size(); ++i) {
                    auto& wi = rep.worlds(i);
                    spdlog::info("[PROXY]      [{}] id='{}' name='{}' avail={} full={} q={} c={}",
                                 i, wi.world_id(), wi.world_display_name(),
                                 wi.available(), wi.fullness(),
                                 wi.queue_job_count_hi(), wi.character_count());
                }
            }
        } else if (t == "ics_xclient.GetCharactersReply") {
            ics_xclient::GetCharactersReply rep;
            if (rep.ParseFromString(w.message_data())) {
                spdlog::info("[PROXY]    DECODED GetCharactersReply: {} characters", rep.characters_raw_size());
                for (int i = 0; i < rep.characters_raw_size(); ++i) {
                    const auto& raw = rep.characters_raw(i);
                    spdlog::info("[PROXY]      â”€â”€ Character [{}] raw={}B â”€â”€", i, raw.size());
                    // Decode every field in the Character proto
                    auto cfields = decode_raw_proto(raw);
                    for (const auto& cf : cfields) {
                        switch (cf.wire_type) {
                        case 0:
                            spdlog::info("[PROXY]        field {:3d} (varint)  = {} (0x{:X})",
                                         cf.field_num, cf.varint_val, cf.varint_val);
                            break;
                        case 1:
                            spdlog::info("[PROXY]        field {:3d} (fixed64) = {} (0x{:X})",
                                         cf.field_num, cf.fixed64_val, cf.fixed64_val);
                            break;
                        case 2: {
                            bool is_text = cf.bytes_val.size() > 0 && cf.bytes_val.size() < 300;
                            if (is_text) {
                                for (unsigned char c : cf.bytes_val) {
                                    if (c < 32 && c != '\n' && c != '\r' && c != '\t') { is_text = false; break; }
                                    if (c > 126) { is_text = false; break; }
                                }
                            }
                            if (is_text)
                                spdlog::info("[PROXY]        field {:3d} (string, {:5d}B) = \"{}\"",
                                             cf.field_num, cf.bytes_val.size(),
                                             cf.bytes_val.size() <= 120 ? cf.bytes_val : cf.bytes_val.substr(0, 117) + "...");
                            else {
                                spdlog::info("[PROXY]        field {:3d} (bytes,  {:5d}B) hex: {}",
                                             cf.field_num, cf.bytes_val.size(), hex_dump(cf.bytes_val, 64));
                                // If it's field 100 (customization), decode sub-fields
                                if (cf.field_num == 100) {
                                    auto subfields = decode_raw_proto(cf.bytes_val);
                                    for (const auto& sf : subfields) {
                                        if (sf.wire_type == 2) {
                                            spdlog::info("[PROXY]          field100.{} (bytes, {}B)", sf.field_num, sf.bytes_val.size());
                                            // Go one more level
                                            auto sub2 = decode_raw_proto(sf.bytes_val);
                                            for (const auto& s2 : sub2) {
                                                if (s2.wire_type == 2) {
                                                    bool txt = s2.bytes_val.size() < 200;
                                                    if (txt) for (unsigned char c : s2.bytes_val) { if (c < 32 || c > 126) { txt = false; break; } }
                                                    if (txt)
                                                        spdlog::info("[PROXY]            .{}.{} (str, {}B) = \"{}\"",
                                                                     sf.field_num, s2.field_num, s2.bytes_val.size(),
                                                                     s2.bytes_val.size() <= 120 ? s2.bytes_val : s2.bytes_val.substr(0, 117) + "...");
                                                    else
                                                        spdlog::info("[PROXY]            .{}.{} (bytes, {}B)", sf.field_num, s2.field_num, s2.bytes_val.size());
                                                } else if (s2.wire_type == 0) {
                                                    spdlog::info("[PROXY]            .{}.{} (varint) = {}", sf.field_num, s2.field_num, s2.varint_val);
                                                }
                                            }
                                        } else if (sf.wire_type == 0) {
                                            spdlog::info("[PROXY]          field100.{} (varint) = {}", sf.field_num, sf.varint_val);
                                        }
                                    }
                                }
                            }
                            break;
                        }
                        case 5:
                            spdlog::info("[PROXY]        field {:3d} (fixed32) = {} (0x{:X})",
                                         cf.field_num, cf.fixed32_val, cf.fixed32_val);
                            break;
                        }
                    }
                    // Also extract and summarize customization JSON
                    std::string json = extract_customization_json(raw);
                    if (!json.empty()) {
                        spdlog::info("[PROXY]        customization JSON: {}B", json.size());
                        // Extract key fields from JSON
                        std::string cls = extract_json_string(json, "class");
                        std::string race = extract_json_string(json, "race");
                        std::string gender = extract_json_string(json, "gender");
                        if (!cls.empty() || !race.empty() || !gender.empty())
                            spdlog::info("[PROXY]        JSON: class='{}' race='{}' gender='{}'", cls, race, gender);
                    }
                }
            }
        } else if (t == "ics_xclient.WorldStatusEvent") {
            ics_xclient::WorldStatusEvent evt;
            if (evt.ParseFromString(w.message_data())) {
                spdlog::info("[PROXY]    DECODED WorldStatusEvent: {} worlds", evt.worlds_size());
                for (int i = 0; i < evt.worlds_size(); ++i) {
                    auto& wi = evt.worlds(i);
                    spdlog::info("[PROXY]      [{}] id='{}' name='{}' avail={} full={} q={} c={}",
                                 i, wi.world_id(), wi.world_display_name(),
                                 wi.available(), wi.fullness(),
                                 wi.queue_job_count_hi(), wi.character_count());
                }
            }
        } else if (t == "ics_xclient.CreateCharacterRequest") {
            ics_xclient::CreateCharacterRequest creq;
            if (creq.ParseFromString(w.message_data())) {
                spdlog::info("[PROXY]    DECODED CreateCharacterRequest: name='{}' world='{}' info_raw={}B",
                             creq.character_name(), creq.world_id(), creq.create_character_info_raw().size());
                if (!creq.create_character_info_raw().empty()) {
                    auto cfields = decode_raw_proto(creq.create_character_info_raw());
                    spdlog::info("[PROXY]      CreateCharacterInfo fields ({}):", cfields.size());
                    for (const auto& cf : cfields) {
                        if (cf.wire_type == 0) spdlog::info("[PROXY]        field {:3d} (varint) = {} (0x{:X})", cf.field_num, cf.varint_val, cf.varint_val);
                        else if (cf.wire_type == 2) {
                            bool txt = cf.bytes_val.size() < 200;
                            if (txt) for (unsigned char c : cf.bytes_val) { if (c < 32 || c > 126) { txt = false; break; } }
                            if (txt) spdlog::info("[PROXY]        field {:3d} (string, {}B) = \"{}\"", cf.field_num, cf.bytes_val.size(),
                                                  cf.bytes_val.size() <= 120 ? cf.bytes_val : cf.bytes_val.substr(0, 117) + "...");
                            else spdlog::info("[PROXY]        field {:3d} (bytes, {}B)", cf.field_num, cf.bytes_val.size());
                        }
                    }
                    std::string json = extract_customization_json(creq.create_character_info_raw());
                    if (!json.empty()) {
                        std::string cls = extract_json_string(json, "class");
                        std::string race = extract_json_string(json, "race");
                        std::string gender = extract_json_string(json, "gender");
                        spdlog::info("[PROXY]      JSON: class='{}' race='{}' gender='{}'", cls, race, gender);
                    }
                }
            }
        } else if (t == "ics_xclient.CreateCharacterReply") {
            ics_xclient::CreateCharacterReply crep;
            if (crep.ParseFromString(w.message_data())) {
                spdlog::info("[PROXY]    DECODED CreateCharacterReply: id='{}' name='{}' world='{}' info_raw={}B",
                             crep.character_id(), crep.character_name(), crep.world_id(), crep.character_info_raw().size());
                if (!crep.character_info_raw().empty()) {
                    auto cfields = decode_raw_proto(crep.character_info_raw());
                    spdlog::info("[PROXY]      character_info_raw fields ({}):", cfields.size());
                    for (const auto& cf : cfields) {
                        if (cf.wire_type == 0) spdlog::info("[PROXY]        field {:3d} (varint) = {} (0x{:X})", cf.field_num, cf.varint_val, cf.varint_val);
                        else if (cf.wire_type == 2) {
                            bool txt = cf.bytes_val.size() < 300;
                            if (txt) for (unsigned char c : cf.bytes_val) { if (c < 32 || c > 126) { txt = false; break; } }
                            if (txt) spdlog::info("[PROXY]        field {:3d} (string, {}B) = \"{}\"", cf.field_num, cf.bytes_val.size(),
                                                  cf.bytes_val.size() <= 120 ? cf.bytes_val : cf.bytes_val.substr(0, 117) + "...");
                            else spdlog::info("[PROXY]        field {:3d} (bytes, {}B) hex: {}", cf.field_num, cf.bytes_val.size(), hex_dump(cf.bytes_val, 64));
                        }
                    }
                }
            }
        } else if (t == "ics_xclient.SelectCharacterRequest") {
            ics_xclient::SelectCharacterRequest sreq;
            if (sreq.ParseFromString(w.message_data()))
                spdlog::info("[PROXY]    DECODED SelectCharacterRequest: char_id='{}'", sreq.character_id());
        } else if (t == "ics_xclient.SelectCharacterReply") {
            ics_xclient::SelectCharacterReply srep;
            if (srep.ParseFromString(w.message_data()))
                spdlog::info("[PROXY]    DECODED SelectCharacterReply: char_id='{}'", srep.character_id());
        } else if (t == "ics_xclient.PlayRequest") {
            ics_xclient::PlayRequest preq;
            if (preq.ParseFromString(w.message_data()))
                spdlog::info("[PROXY]    DECODED PlayRequest: char_id='{}' world='{}'", preq.character_id(), preq.world_id());
        } else if (t == "ics_xclient.PlayReply") {
            ics_xclient::PlayReply prep;
            if (prep.ParseFromString(w.message_data()))
                spdlog::info("[PROXY]    DECODED PlayReply: conn='{}'", prep.game_connection_string());
        } else if (t == "ics_xclient.PlayerSessionState") {
            ics_xclient::PlayerSessionState st;
            if (st.ParseFromString(w.message_data())) {
                spdlog::info("[PROXY]    DECODED PlayerSessionState: char='{}' world='{}' pending={} mini_records={}",
                             st.character_id(), st.world_id(),
                             st.has_pending_play_request(), st.character_mini_records_size());
                for (int i = 0; i < st.character_mini_records_size(); ++i) {
                    auto& r = st.character_mini_records(i);
                    spdlog::info("[PROXY]      mini_record[{}]: id='{}' name='{}' world='{}'",
                                 i, r.character_id(), r.character_name(), r.world_id());
                }
            }
        } else if (t == "ics_common.SessionReply") {
            ics_common::SessionReply rep;
            if (rep.ParseFromString(w.message_data())) {
                spdlog::info("[PROXY]    DECODED SessionReply: result={} type={}",
                             (int)rep.result_code(), (int)rep.request_type());
            }
        } else if (t == "ics_xclient.CheckGameVersionReply") {
            ics_xclient::CheckGameVersionReply rep;
            if (rep.ParseFromString(w.message_data())) {
                spdlog::info("[PROXY]    DECODED CheckGameVersionReply: supported={} msg='{}'",
                             rep.supported(), rep.message());
            }
        } else if (t == "ics_xclient.GameClientInterestEvent") {
            ics_xclient::GameClientInterestEvent evt;
            if (evt.ParseFromString(w.message_data())) {
                spdlog::info("[PROXY]    DECODED InterestEvent: start=0x{:X} stop=0x{:X}",
                             evt.start_interest_bitmask(), evt.stop_interest_bitmask());
            }
        }
    }

    grpc::Status proxy_forward(
        grpc::ServerContext* server_ctx,
        Stream* client_stream)
    {
        spdlog::info("[PROXY] ======== PROXY SESSION START ========");
        ProxyLogger::instance().log_event("xclient", "session_start");

        // Open bidi stream to real server
        grpc::ClientContext upstream_ctx;

        // Forward client metadata (skip reserved/transport headers)
        for (const auto& md : server_ctx->client_metadata()) {
            std::string key(md.first.data(), md.first.size());
            std::string val(md.second.data(), md.second.size());
            // Skip reserved gRPC headers, pseudo-headers, and transport headers
            // user-agent is set on the channel via GRPC_ARG_PRIMARY_USER_AGENT_STRING
            if (key.find("grpc-") == 0 || (!key.empty() && key[0] == ':') ||
                key == "user-agent" || key == "te" || key == "content-type") continue;
            upstream_ctx.AddMetadata(key, val);
            spdlog::info("[PROXY] Forwarding metadata: {}={}", key, val);
        }

        auto upstream_stream = proxy_stub_->ProcessXClientMessage(&upstream_ctx);
        if (!upstream_stream) {
            spdlog::error("[PROXY] Failed to open upstream stream!");
            return grpc::Status(grpc::StatusCode::UNAVAILABLE,
                               "proxy: cannot connect to upstream");
        }
        spdlog::info("[PROXY] Upstream stream opened to real server");

        std::atomic<bool> client_done{false};
        std::atomic<bool> server_done{false};
        grpc::Status upstream_status;

        // Thread: read from REAL SERVER â†’ log â†’ (rewrite if needed) â†’ write to CLIENT
        std::thread server_reader([&]() {
            ics_common::MessageWrapper msg;
            int count = 0;
            while (upstream_stream->Read(&msg)) {
                ++count;
                spdlog::info("[PROXY] â”€â”€â”€â”€ SERVER >> CLIENT #{} â”€â”€â”€â”€", count);
                log_wrapper_detail("SERVER>>", msg);
                ProxyLogger::instance().log("xclient", "S>C", count, msg);

                // ── Intercept PlayReply to rewrite connection address ────
                // The real server returns an AWS EC2 hostname for the realm
                // server (something like "ec2-X-Y-Z-W.region.compute.amazonaws.com:7229").
                // We replace it with our loopback so the client connects
                // through our local UDP relay proxy.
                if (msg.message_type_name() == "ics_xclient.PlayReply") {
                    ics_xclient::PlayReply prep;
                    if (prep.ParseFromString(msg.message_data()) &&
                        !prep.game_connection_string().empty()) {
                        std::string original = prep.game_connection_string();
                        std::string rewritten = game_addr_;
                        prep.set_game_connection_string(rewritten);
                        msg.set_message_data(prep.SerializeAsString());
                        spdlog::warn("[PROXY] *** PlayReply REWRITE: '{}' â†’ '{}'",
                                     original, rewritten);
                        ProxyLogger::instance().log_event("xclient", "playreply_rewrite", {
                            {"original", original},
                            {"rewritten", rewritten},
                            {"token_prefix", prep.game_connection_token().substr(0,
                                std::min<size_t>(4, prep.game_connection_token().size()))}
                        });
                        // Dynamically activate UDP relay to the real game server
                        if (relay_callback_ && !original.empty()) {
                            spdlog::warn("[PROXY] Activating UDP relay to '{}'", original);
                            if (!relay_callback_(original)) {
                                spdlog::error("[PROXY] Failed to activate UDP relay!");
                            }
                        }
                    }
                }
                if (!client_stream->Write(msg)) {
                    spdlog::error("[PROXY] Write to client FAILED at msg #{}", count);
                    break;
                }
            }
            server_done = true;
            spdlog::info("[PROXY] Server reader done ({} messages)", count);
        });

        // Main thread: read from CLIENT â†’ log â†’ write to REAL SERVER
        {
            ics_common::MessageWrapper msg;
            int count = 0;
            while (client_stream->Read(&msg)) {
                ++count;
                spdlog::info("[PROXY] â”€â”€â”€â”€ CLIENT >> SERVER #{} â”€â”€â”€â”€", count);
                log_wrapper_detail("CLIENT>>", msg);
                ProxyLogger::instance().log("xclient", "C>S", count, msg);
                if (!upstream_stream->Write(msg)) {
                    spdlog::error("[PROXY] Write to upstream FAILED at msg #{}", count);
                    break;
                }
            }
            client_done = true;
            spdlog::info("[PROXY] Client reader done ({} messages)", count);
            upstream_stream->WritesDone();
        }

        // Wait for server reader thread
        server_reader.join();
        upstream_status = upstream_stream->Finish();

        spdlog::info("[PROXY] ======== PROXY SESSION END ========");
        spdlog::info("[PROXY] Upstream status: {} ({})",
                     (int)upstream_status.error_code(),
                     upstream_status.error_message());
        ProxyLogger::instance().log_event("xclient", "session_end", {
            {"status_code", (int)upstream_status.error_code()},
            {"status_msg", upstream_status.error_message()}
        });

        return grpc::Status::OK;
    }

    static void fill(ics_xclient::WorldInfo* wi, const WorldConfig& c) {
        wi->set_world_id(c.world_id);
        wi->set_world_display_name(c.world_display_name);
        wi->set_available(c.available);
        wi->set_fullness(c.fullness);
        wi->set_queue_job_count_hi(c.queue_job_count_hi);
        wi->set_character_count(c.character_count);
    }

    /// Binds `caller` from the stream's first message. True: bound. False: refused, and the refusal (status 220) is already
    /// written, so the caller ends the stream. One database read at most (the resolver), once per stream.
    ///  - The token is `system_data.tags["auth_token"]` of the message (the client sends it on every one, plan section 0).
    ///  - require: only a SessionRequest OPEN binds, and only with a token the resolver accepts; anything else is 220.
    ///  - allow: a valid token binds its account; otherwise the development account, one warning per stream. The first
    ///    message binds even when it is not an OPEN, as before this package.
    bool bind_caller(const ics_common::MessageWrapper& in, Stream* s, LobbyCaller& caller) {
        const bool is_open = [&] {
            if (in.message_type_name() != "ics_common.SessionRequest") return false;
            ics_common::SessionRequest req;
            return req.ParseFromString(in.message_data()) && req.request_type() == ics_common::SESSION_REQUEST_TYPE_OPEN;
        }();
        std::optional<aoc::accounts::Caller> who;
        if (resolver_ && (is_open || !require_auth_) && in.has_system_data()) {
            const auto& tags = in.system_data().tags();
            if (const auto it = tags.find("auth_token"); it != tags.end() && !it->second.empty()) {
                who = resolver_->resolve(it->second, caller.peer);
                if (who) caller.game_token = it->second;
            }
        }
        if (!who && !require_auth_) {
            // allow: today's behaviour for development. Warned once per stream: this is the only place a stream is bound.
            spdlog::warn("[XClient] stream has no valid game token: bound to the development account (AOC_AUTH=allow)");
            who = aoc::accounts::dev_caller();
        }
        if (!who) {
            spdlog::warn("[XClient] stream refused: no valid game token (AOC_AUTH=require), message '{}'", aoc::anticheat::escape_log_text(in.message_type_name()));
            refuse_unauthenticated(in, s);
            return false;
        }
        caller.bound = true;
        aoc::metrics::g_metrics.lobby_streams.fetch_add(1, std::memory_order_relaxed);
        aoc::metrics::g_metrics.accounts_bound_total.fetch_add(1, std::memory_order_relaxed);
        caller.account_id = std::move(who->account_id);
        caller.username = std::move(who->username);
        caller.session_id = std::move(who->session_id);
        caller.server_session_id = next_server_session_.fetch_add(1);
        spdlog::info("[XClient] stream bound to account {} ('{}', server_session_id={})", caller.account_id, caller.username,
                     caller.server_session_id);
        return true;
    }

    /// The 220 answer of a stream that is not (or no longer) allowed: the request's own reply type (reply_type_of), with a SessionReply body for SessionRequest.
    void refuse_unauthenticated(const ics_common::MessageWrapper& in, Stream* s) {
        const bool session = in.message_type_name() == "ics_common.SessionRequest";
        ics_common::SessionReply refusal;
        refusal.set_result_code(ics_common::ICS_STATUS_CODE_ERROR_AUTHENTICATION_FAILED);
        if (session) {
            ics_common::SessionRequest req;
            if (req.ParseFromString(in.message_data())) refusal.set_request_type(req.request_type());
        }
        LobbyCaller unbound;
        unbound.server_session_id = next_server_session_.fetch_add(1);
        send(s, unbound, make_response(reply_type_of(in.message_type_name()),
                                       session ? refusal.SerializeAsString() : std::string(), &in,
                                       ics_common::ICS_STATUS_CODE_ERROR_AUTHENTICATION_FAILED));
    }

    /// The request-time check of a stream bound with a game token: does the token still name this account and session (not logged out,
    /// revoked or expired, account still active)? One resolver call without charging the per-address new-bind burst gate, so normal
    /// lobby clicks (or shared NAT peers) on an already-bound stream never exhaust bind_burst while revocation/expiry is still enforced.
    /// False: 220 is written and the caller ends the stream UNAUTHENTICATED. True without any read for the development account
    /// (AOC_AUTH=allow: no token, nothing to check). A real-account binding never falls back to the development account after a refusal.
    bool recheck_caller(const ics_common::MessageWrapper& in, Stream* s, const LobbyCaller& c) {
        if (c.game_token.empty()) return true;
        const auto who = resolver_ ? resolver_->resolve(c.game_token, {}) : std::nullopt;
        if (who && who->account_id == c.account_id && who->session_id == c.session_id) return true;
        spdlog::warn("[XClient] request refused: the game token of account {} no longer resolves to the bound session", c.account_id);
        refuse_unauthenticated(in, s);
        return false;
    }

    bool send(Stream* s, const LobbyCaller& c, ics_common::MessageWrapper m,
              const std::string& ftag_val = "", bool dump = false) {
        // Enrich system_data with server-side tags (like real Intrepid server)
        auto* tags = m.mutable_system_data()->mutable_tags();
        // The request's system_data is echoed for msg_id correlation, and carries the game token: drop every secret tag
        // (docs/accounts.md "The game token"; the client does not need its own token back, plan 4.2).
        for (auto it = tags->begin(); it != tags->end();)
            it = is_secret_tag(it->first) ? tags->erase(it) : std::next(it);
        if (!ftag_val.empty())
            (*tags)["ftag"] = ftag_val;
        (*tags)["server_id"] = "aoc-emu-local";
        (*tags)["msg_uuid"] = generate_msg_uuid();
        (*tags)["server_session_id"] = std::to_string(c.server_session_id);
        (*tags)["server_epoch_nanosec"] = std::to_string(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());

        // Hex dumps of every lobby message are debug: at info they filled the live log with bytes nobody
        // reads unless a message is being decoded.
        if (dump && spdlog::should_log(spdlog::level::debug)) {
            auto wire = m.SerializeAsString();
            spdlog::debug("[XClient] >> WIRE {} bytes type='{}'\n  {}",
                          wire.size(), m.message_type_name(), hex_dump(wire));
            spdlog::debug("[XClient] >> INNER {} bytes\n  {}",
                          m.message_data().size(), hex_dump(m.message_data()));
        }
        bool ok = s->Write(m);
        if (!ok) spdlog::error("[XClient] !! Write FAILED '{}'", m.message_type_name());
        return ok;
    }

    // â”€â”€ handlers â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€

    void on_session(const ics_common::MessageWrapper& in, Stream* s, const LobbyCaller& c) {
        ics_common::SessionRequest req;
        if (!req.ParseFromString(in.message_data())) {
            spdlog::error("[XClient] parse SessionRequest FAILED"); return;
        }
        spdlog::info("[XClient] SessionRequest type={}", (int)req.request_type());
        for (auto& kv : req.tags())     spdlog::info("[XClient]   tag  {}={}", kv.first, tag_for_log(kv.first, kv.second));
        for (auto& kv : req.data_map()) spdlog::info("[XClient]   data {}={}", kv.first, tag_for_log(kv.first, kv.second));
        if (!req.data_string().empty()) spdlog::info("[XClient]   data_string='{}'", req.data_string());

        // The server session id was assigned when the stream was bound (bind_caller), which an OPEN is the first message of.

        // Build SessionReply matching real server structure
        ics_common::SessionReply rep;
        rep.set_result_code(ics_common::ICS_STATUS_CODE_SUCCESS);
        rep.set_request_type(req.request_type());

        if (req.request_type() == ics_common::SESSION_REQUEST_TYPE_OPEN) {
            // data_map entry 1: ping client configuration
            // (real server sends this to configure client ping/latency system)
            // Real server sends actual ping hosts for latency measurement
            (*rep.mutable_data_map())["ics_ping_client_config.json"] =
                R"({"log_level":"info","ping_hosts":[{"host":"localhost","name":"local"}],"ping_period_msec":2000,"version":"0.2.13"})";

            // data_map entry 2: player session state
            // (real server embeds the serialized PlayerSessionState here)
            ics_xclient::PlayerSessionState state;
            // Populate mini records from the CALLER's characters, read now (no list kept between calls)
            for (const auto& stored : characters_store_.list_for(c.account_id)) {
                auto* rec = state.add_character_mini_records();
                rec->set_character_id(stored.id);
                rec->set_character_name(stored.name);
                rec->set_world_id(advertised_world_id_for(stored.world_id));
            }
            (*rep.mutable_data_map())["player_session_state"] =
                state.SerializeAsString();

            spdlog::info("[XClient] SessionReply data_map: ping_config + player_session_state ({}B)",
                         state.ByteSizeLong());
        }

        send(s, c, make_response("ics_common.SessionReply", rep.SerializeAsString(), &in),
             "ics_session", true);
        spdlog::info("[XClient] >> SessionReply OK (data_map={} entries, session_id={})",
                     rep.data_map_size(), c.server_session_id);
    }

    void on_keepalive(const ics_common::MessageWrapper& in, Stream* s, const LobbyCaller& c) {
        ics_common::KeepAliveMessage ka;
        ka.set_timestamp_msec(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
        send(s, c, make_response("ics_common.KeepAliveMessage", ka.SerializeAsString(), &in),
             "ics_keep_alive");
    }

    void on_check_version(const ics_common::MessageWrapper& in, Stream* s, const LobbyCaller& c) {
        ics_xclient::CheckGameVersionRequest req;
        req.ParseFromString(in.message_data());
        spdlog::info("[XClient] CheckGameVersion '{}'", req.game_version());
        ics_xclient::CheckGameVersionReply rep;
        rep.set_supported(true);
        // Leave message empty - non-empty might trigger client popup
        send(s, c, make_response("ics_xclient.CheckGameVersionReply", rep.SerializeAsString(), &in),
             "ics_lobby", true);
        spdlog::info("[XClient] >> CheckGameVersionReply supported=true (with system_data)");
    }

    void on_auth_refresh(const ics_common::MessageWrapper& in, Stream* s, const LobbyCaller& c) {
        spdlog::info("[XClient] AuthRefresh");
        // The stream is already bound to the account its game token names, so there is nothing to rotate: the request's tokens
        // go back as they came (never logged). An empty one keeps the old emulator placeholder (development without a launcher).
        ics_xclient::AuthRefreshRequest req;
        req.ParseFromString(in.message_data());
        ics_xclient::AuthRefreshReply rep;
        rep.set_auth_token(req.auth_token().empty() ? "emu-auth-refreshed" : req.auth_token());
        rep.set_refresh_token(req.refresh_token().empty() ? "emu-refresh-refreshed" : req.refresh_token());
        send(s, c, make_response("ics_xclient.AuthRefreshReply", rep.SerializeAsString(), &in));
    }

    void on_get_worlds(const ics_common::MessageWrapper& in, Stream* s, const LobbyCaller& c) {
        spdlog::info("[XClient] GetWorlds ({} configured)", worlds_.size());
        ics_xclient::GetWorldsReply rep;
        for (const auto& w : worlds_) {
            WorldConfig out = w;
            out.character_count = count_in_world(c.account_id, w.world_id);
            fill(rep.add_worlds(), out);
        }
        auto inner = rep.SerializeAsString();

        for (int i = 0; i < rep.worlds_size(); ++i) {
            auto& wi = rep.worlds(i);
            spdlog::info("[XClient]   [{}] id='{}' name='{}' avail={} full={} q={} c={}",
                         i, wi.world_id(), wi.world_display_name(),
                         wi.available(), wi.fullness(),
                         wi.queue_job_count_hi(), wi.character_count());
        }

        send(s, c, make_response("ics_xclient.GetWorldsReply", inner, &in),
             "ics_lobby", true);
        spdlog::info("[XClient] >> GetWorldsReply OK ({} realms, {} inner bytes, with system_data)",
                     rep.worlds_size(), inner.size());
    }

    void on_interest(const ics_common::MessageWrapper& in, Stream* s, const LobbyCaller& c) {
        ics_xclient::GameClientInterestEvent evt;
        evt.ParseFromString(in.message_data());
        spdlog::info("[XClient] Interest start=0x{:X} stop=0x{:X}",
                     evt.start_interest_bitmask(), evt.stop_interest_bitmask());

        // WorldStatus subscription - push current world status
        // Bit 1 = WorldStatus (enum value 1), but also try bit 0 just in case
        if (evt.start_interest_bitmask() != 0) {
            ics_xclient::WorldStatusEvent wse;
            for (const auto& w : worlds_) {
                WorldConfig out = w;
                out.character_count = count_in_world(c.account_id, w.world_id);
                fill(wse.add_worlds(), out);
            }
            send(s, c, make_push("ics_xclient.WorldStatusEvent", wse.SerializeAsString()),
                 "ics_lobby", true);
            spdlog::info("[XClient] >> WorldStatusEvent push ({} realms)", wse.worlds_size());
        }
    }

    void on_get_chars(const ics_common::MessageWrapper& in, Stream* s, const LobbyCaller& c) {
        ics_xclient::GetCharactersRequest req; req.ParseFromString(in.message_data());
        spdlog::info("[XClient] GetCharacters world='{}'", req.world_id());
        ics_xclient::GetCharactersReply rep;
        for (const auto& record : characters_store_.list_for(c.account_id)) {   // the caller's own, read now
            if (world_ids_match(record.world_id, req.world_id())) {
                const StoredCharacter stored = stored_of(record);
                StoredCharacter out = stored;
                out.world_id = advertised_world_id_for(stored.world_id, req.world_id());
                // Project saved XP into the confirmed CharacterData.level field.
                // Do not mutate XClient's metadata or the undecoded top-level field2.
                const auto level = characters_store_.display_level(stored.character_id, stored.level,
                    *aoc::world::adventuring_experience_curve());
                std::string char_proto = build_character_proto(out, level, stored_look(stored.character_id));
                rep.add_characters_raw(char_proto);
                spdlog::info("[XClient]   char '{}' id={} stored_world='{}' reply_world='{}' proto={}B",
                             stored.character_name, stored.character_id, stored.world_id, out.world_id,
                             char_proto.size());
                spdlog::debug("[XClient]   char proto hex:\n{}",
                              hex_dump(char_proto, 256));
            }
        }
        spdlog::info("[XClient] >> GetCharactersReply {} chars for world '{}'",
                     rep.characters_raw_size(), req.world_id());
        send(s, c, make_response("ics_xclient.GetCharactersReply", rep.SerializeAsString(), &in),
             "", true);
    }

    void on_check_name(const ics_common::MessageWrapper& in, Stream* s, const LobbyCaller& c) {
        ics_xclient::CheckCharacterNameRequest req; req.ParseFromString(in.message_data());
        spdlog::info("[XClient] CheckName '{}' world='{}'", req.character_name(), req.world_id());
        ics_xclient::CheckCharacterNameReply rep;
        // A real lookup, case-insensitive within the world, of exactly what a create would be refused for (migration 74's index
        // leaves the development account's rows out, so for the development caller every name is available).
        rep.set_character_name(req.character_name());
        rep.set_available(c.account_id == aoc::accounts::kDevAccountId ||
                          !characters_store_.name_taken(req.character_name(), canonical_world_id(req.world_id())));
        send(s, c, make_response("ics_xclient.CheckCharacterNameReply", rep.SerializeAsString(), &in));
    }

    /// A world this lobby advertises (the two ids of the local world are one).
    bool known_world(std::string_view world_id) const {
        return std::any_of(worlds_.begin(), worlds_.end(), [&](const WorldConfig& w) { return world_ids_match(w.world_id, world_id); });
    }

    void on_create_char(const ics_common::MessageWrapper& in, Stream* s, const LobbyCaller& c) {
        // Before the message is parsed (which would copy the blob): nothing legitimate is larger than the blob bound plus a little
        // for the name, the world id and the field headers.
        if (in.message_data().size() > aoc::storage::pg::kMaxCreateInfoBytes + 1024) {
            spdlog::warn("[XClient] >> CreateChar refused: the request is {} bytes", in.message_data().size());
            send(s, c, make_response("ics_xclient.CreateCharacterReply", "", &in, ics_common::ICS_STATUS_CODE_ERROR_REQUEST_FAILED));
            return;
        }
        ics_xclient::CreateCharacterRequest req; req.ParseFromString(in.message_data());
        // The request is the client's text: what it may be is checked here, BEFORE the blob is decoded, hex-encoded, logged or
        // stored (bounds: character_store.h kMaxCreateInfoBytes / valid_character_name). A world the server does not advertise and
        // an unusable name or blob are refused, and nothing is written.
        const auto bad = [&](ics_common::IcsStatusCode status, const char* why) {
            spdlog::warn("[XClient] >> CreateChar refused: {} (name {}B, info_raw {}B)", why, req.character_name().size(),
                         req.create_character_info_raw().size());
            send(s, c, make_response("ics_xclient.CreateCharacterReply", "", &in, status));
        };
        if (req.create_character_info_raw().size() > aoc::storage::pg::kMaxCreateInfoBytes)
            return bad(ics_common::ICS_STATUS_CODE_ERROR_REQUEST_FAILED, "the creation blob is too large");
        if (!aoc::storage::pg::valid_character_name(req.character_name()))
            return bad(ics_common::ICS_STATUS_CODE_ERROR_INVALID_REQUEST, "the name is not usable");
        if (!known_world(req.world_id()))
            return bad(ics_common::ICS_STATUS_CODE_ERROR_WORLD_CONFIG_REC_NOT_FOUND, "unknown world");
        spdlog::info("[XClient] CreateChar '{}' world='{}' info_raw={}B",
                     req.character_name(), req.world_id(),
                     req.create_character_info_raw().size());

        // Raw creation data for proto analysis: trace level only, and the head of it (a blob is up to ~26 KB).
        if (!req.create_character_info_raw().empty() && spdlog::should_log(spdlog::level::trace)) {
            spdlog::trace("[XClient] create_character_info_raw:\n{}", hex_dump(req.create_character_info_raw(), 256));
        }

        // Generate 32-char hex character ID (matching real server format)
        std::string char_id = generate_msg_uuid();

        // Store character in memory
        StoredCharacter sc;
        sc.character_id    = char_id;
        sc.character_name  = req.character_name();
        sc.world_id        = canonical_world_id(req.world_id());   // one spelling per world, so the unique name index covers both ids
        sc.create_info_raw = req.create_character_info_raw();
        sc.created_at_ms   = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
        sc.level = 1;  // New characters start at level 1

        // Extract archetype/race/gender from CreateCharacterInfo
        if (!req.create_character_info_raw().empty()) {
            extract_create_info(req.create_character_info_raw(), sc);
        }

        // One transaction: the cap and the insert cannot be split by another stream of the same account, and the unique name
        // index (migration 74) turns a name clash into SQLSTATE 23505. Either way nothing is written. The row's owner is the CALLER.
        const aoc::storage::pg::CharacterRecord record{
            char_id, sc.character_name, sc.world_id, sc.class_name, sc.race_name, sc.gender_name,
            hex_encode(sc.create_info_raw), sc.archetype_id, sc.race_id, sc.gender_id, sc.level, sc.created_at_ms,
            false, c.account_id};
        auto refused = ics_common::ICS_STATUS_CODE_SUCCESS;
        try {
            if (characters_store_.add_within(record, kMaxCharactersPerAccount) == aoc::storage::pg::CharacterStore::Added::Full)
                refused = ics_common::ICS_STATUS_CODE_ERROR_CHARACTER_COUNT_CHECK_FAILED;   // 228
        } catch (const aoc::storage::pg::DatabaseError& error) {
            if (error.is("23505") || error.is("AR001")) {
                // A taken name, or one a restricted-name rule forbids (migration 144's trigger): the client says the name
                // cannot be used either way, and a restricted rule is not shown to the player.
                refused = ics_common::ICS_STATUS_CODE_ERROR_EXISTING_NAME_FOUND;            // 227
            } else {
                spdlog::error("[XClient] Character creation was not saved: {}", error.what());
                refused = ics_common::ICS_STATUS_CODE_ERROR_REQUEST_FAILED;
            }
        } catch (const std::exception& error) {
            spdlog::error("[XClient] Character creation was not saved: {}", error.what());
            refused = ics_common::ICS_STATUS_CODE_ERROR_REQUEST_FAILED;
        }
        if (refused != ics_common::ICS_STATUS_CODE_SUCCESS) {
            spdlog::warn("[XClient] >> CreateChar refused: status {}", static_cast<int>(refused));
            send(s, c, make_response("ics_xclient.CreateCharacterReply", "", &in, refused));
            return;
        }

        spdlog::info("[XClient] Stored char '{}' id={} for account {}", req.character_name(), char_id, c.account_id);

        ics_xclient::CreateCharacterReply rep;
        rep.set_character_id(char_id);
        rep.set_character_name(req.character_name());
        rep.set_world_id(req.world_id());
        // Build the CreateCharacterReply character_info_raw.
        // IMPORTANT: This uses a DIFFERENT field layout than GetCharactersReply!
        // CreateCharacterReply: field1=customization, field2=gender, field6=race, field9=1, field14=2
        // GetCharactersReply field100: field1=customization, field2=level, field5=archetype, field6=race, etc.
        {
            std::string reply_info = build_create_reply_info(sc);  // this request's character, not whatever is last by now
            rep.set_character_info_raw(reply_info);
            spdlog::info("[XClient] CreateCharacterReply character_info_raw={}B (CreateReply format)",
                         reply_info.size());
            spdlog::debug("[XClient] CreateCharacterReply info hex:\n{}",
                          hex_dump(reply_info, 512));
        }
        send(s, c, make_response("ics_xclient.CreateCharacterReply", rep.SerializeAsString(), &in));
    }

    /// The one answer for a character that is not the caller's: the same for a missing id and for another account's, so the
    /// reply cannot tell whether somebody else's character exists (ICS_STATUS_CODE_ERROR_CHARACTER_REC_NOT_FOUND, 239).
    void refuse_not_found(Stream* s, const LobbyCaller& c, const ics_common::MessageWrapper& in, const char* reply_type,
                          const std::string& character_id, const char* what) {
        spdlog::warn("[XClient] >> {} refused: no such character of this account (id {})", what, character_id);
        send(s, c, make_response(reply_type, "", &in, ics_common::ICS_STATUS_CODE_ERROR_CHARACTER_REC_NOT_FOUND));
    }

    void on_select_char(const ics_common::MessageWrapper& in, Stream* s, const LobbyCaller& c) {
        ics_xclient::SelectCharacterRequest req; req.ParseFromString(in.message_data());
        spdlog::info("[XClient] SelectChar '{}'", req.character_id());
        if (!characters_store_.owned(req.character_id(), c.account_id))
            return refuse_not_found(s, c, in, "ics_xclient.SelectCharacterReply", req.character_id(), "SelectChar");
        ics_xclient::SelectCharacterReply rep; rep.set_character_id(req.character_id());
        send(s, c, make_response("ics_xclient.SelectCharacterReply", rep.SerializeAsString(), &in));
    }

    void on_can_delete(const ics_common::MessageWrapper& in, Stream* s, const LobbyCaller& c) {
        ics_xclient::CanDeleteCharacterRequest req; req.ParseFromString(in.message_data());
        if (!characters_store_.owned(req.character_id(), c.account_id))
            return refuse_not_found(s, c, in, "ics_xclient.CanDeleteCharacterReply", req.character_id(), "CanDelete");
        ics_xclient::CanDeleteCharacterReply rep;
        rep.set_character_id(req.character_id()); rep.set_can_delete(true);
        send(s, c, make_response("ics_xclient.CanDeleteCharacterReply", rep.SerializeAsString(), &in));
    }

    void on_delete_char(const ics_common::MessageWrapper& in, Stream* s, const LobbyCaller& c) {
        ics_xclient::DeleteCharacterRequest req; req.ParseFromString(in.message_data());
        spdlog::info("[XClient] DeleteChar '{}' name='{}' world='{}'",
                     req.character_id(), req.character_name(), req.world_id());

        // Not the caller's (or missing): refused BEFORE the world's hook, which must hear only of a character that is going.
        if (!characters_store_.owned(req.character_id(), c.account_id))
            return refuse_not_found(s, c, in, "ics_xclient.DeleteCharacterReply", req.character_id(), "DeleteChar");

        // Read before the delete: the roles go with the character's rows.
        std::function<void()> after_delete;
        if (deleting_hook_) {
            try { after_delete = deleting_hook_(req.character_id()); }
            catch (const std::exception& error) { spdlog::warn("[XClient] DeleteChar hook: {}", error.what()); }
        }
        // Persist the deletion before acknowledging it: one statement that names the owner. A database error is a failed
        // request and the character stays.
        bool removed = false;
        try { removed = characters_store_.remove_owned(req.character_id(), c.account_id); }
        catch (const std::exception& error) {
            spdlog::error("[XClient] Character deletion was not saved: {}", error.what());
            send(s, c, make_response("ics_xclient.DeleteCharacterReply", "", &in,
                 ics_common::ICS_STATUS_CODE_ERROR_REQUEST_FAILED));
            return;
        }
        if (!removed)   // gone between the check and the delete (another stream of the account)
            return refuse_not_found(s, c, in, "ics_xclient.DeleteCharacterReply", req.character_id(), "DeleteChar");

        if (after_delete) after_delete();
        ics_xclient::DeleteCharacterReply rep; rep.set_character_id(req.character_id());
        send(s, c, make_response("ics_xclient.DeleteCharacterReply", rep.SerializeAsString(), &in));
    }

    void on_play(const ics_common::MessageWrapper& in, Stream* s, const LobbyCaller& c, uint64_t ticket_generation) {
        ics_xclient::PlayRequest req; req.ParseFromString(in.message_data());
        spdlog::info("[XClient] Play char='{}' world='{}'", req.character_id(), req.world_id());

        // The character must be the CALLER's: a ticket is only ever issued for a character of the caller's own account (and the
        // table is not a place to park arbitrary client-chosen strings: EntryTickets refuses over-long ids too). A missing id and
        // another account's are the same answer, and nothing is recorded.
        const auto mine = characters_store_.owned(req.character_id(), c.account_id);
        if (!mine) {
            spdlog::warn("[XClient] >> Play refused: no such character of this account");
            send(s, c, make_response("ics_xclient.PlayReply", "", &in, ics_common::ICS_STATUS_CODE_ERROR_CHARACTER_REC_NOT_FOUND),
                 "ics_play_character");
            return;
        }
        spdlog::info("[XClient] >> on_play: '{}' (archetype={} race={} gender={})", mine->name, mine->archetype_id,
                     mine->race_name, mine->gender_name);

        // The game ticket: its token is what the client puts into the Initial packet's Intrepid extension, and
        // what the game port will ask for (net/connection/entry_tickets.h). Logged by serial, never as bytes.
        const auto ticket = entry_tickets_.issue(c.ticket_account(), req.character_id(), req.world_id(),
                                                aoc::net::EntryTickets::Clock::now(), c.session_id, ticket_generation);
        if (!ticket) {
            spdlog::warn("[XClient] >> Play refused: no entry ticket (revocation during authorization, table full or an id too long)");
            send(s, c, make_response("ics_xclient.PlayReply", "", &in, ics_common::ICS_STATUS_CODE_ERROR_REQUEST_FAILED),
                 "ics_play_character");
            return;
        }
        spdlog::info("[XClient] >> Play ticket #{}", ticket->serial);
        // Whether this Play can reach the game port at all (#1675): with no live tunnel it cannot until the launcher
        // opens a new one; a tunnel not heard for longer than the launcher's 15 s keepalive means the launcher is not reaching
        // us; a live, recently heard tunnel that still fails points at the handshake instead.
        if (tunnels_) {
            const auto idle = tunnels_->idle_of(c.ticket_account());
            if (idle && idle->heard)
                spdlog::info("[XClient] >> Play ticket #{} tunnel: live, last heard {}s ago", ticket->serial, idle->since.count());
            else if (idle)
                spdlog::info("[XClient] >> Play ticket #{} tunnel: live, opened {}s ago, nothing heard yet", ticket->serial,
                             idle->since.count());
            else
                spdlog::info("[XClient] >> Play ticket #{} tunnel: none for this account", ticket->serial);
        }
        const std::string token = aoc::net::format_token(ticket->token);

        // Phase 1: Send PlayReply with status=1 (ACKNOWLEDGED / in-progress)
        // Real server sends this ~59ms after PlayRequest with empty inner data.
        // The status_code in the wrapper = 1 (ICS_STATUS_CODE_ACKNOWLEDGED)
        {
            auto pending = make_response("ics_xclient.PlayReply", "", &in,
                                          ics_common::ICS_STATUS_CODE_ACKNOWLEDGED);
            send(s, c, pending, "ics_play_character");
            spdlog::info("[XClient] >> PlayReply phase 1 (status=ACKNOWLEDGED, in-progress)");
        }

        // Phase 2: Send PlayRequestStatusReport (queue position = 0 = ready)
        // Real server sends ~437ms after PlayRequest (~378ms after phase 1)
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        {
            ics_xclient::PlayRequestStatusReport report;
            report.set_queue_position(0);
            send(s, c, make_push("ics_xclient.PlayRequestStatusReport",
                              report.SerializeAsString()), "ics_play_character");
            spdlog::info("[XClient] >> PlayRequestStatusReport (queue_position=0)");
        }

        // Phase 3: Send final PlayReply with connection info (status=SUCCESS)
        // Real server sends ~852ms after PlayRequest (~415ms after phase 2)
        // Inner protobuf: field1(string)=token, field2(string)=connection
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        {
            ics_xclient::PlayReply rep;
            rep.set_game_connection_token(token);
            rep.set_game_connection_string(game_addr_);
            send(s, c, make_response("ics_xclient.PlayReply", rep.SerializeAsString(), &in),
                 "ics_play_character");
            spdlog::info("[XClient] >> PlayReply phase 3 (conn='{}')", game_addr_);
        }
    }

    void on_play_end(const ics_common::MessageWrapper& in, Stream* s, const LobbyCaller& c) {
        spdlog::info("[XClient] PlayEnd");
        ics_xclient::PlayEndReply rep;
        send(s, c, make_response("ics_xclient.PlayEndReply", rep.SerializeAsString(), &in));
    }

    void on_shop(const ics_common::MessageWrapper& in, Stream* s, const LobbyCaller& c) {
        const auto payload = aoc::xclient::format_shop_handoff_json(shop_url_);
        spdlog::info("[XClient] GetShopHandoffCode -> {}", shop_url_);
        ics_xclient::GetShopHandoffCodeReply rep;
        rep.set_shop_handoff_code(payload);
        send(s, c, make_response("ics_xclient.GetShopHandoffCodeReply", rep.SerializeAsString(), &in));
    }
};
