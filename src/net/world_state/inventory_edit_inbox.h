#pragma once
#include "items/equipment_service.h"
#include "net/world_state/character_equipment_sync.h"
#include "storage/postgres/item_reason.h"
#include "util/json_file.h"
#include <filesystem>
#include <fstream>
#include <functional>
#include <nlohmann/json.hpp>
#include <optional>

namespace aoc::net::world_state {
// Local development adapter for inventory edits, the inventory counterpart of
// CharacterEditInbox: one JSON request file, one result file, never reachable
// over the game network. Requests are absolute so a retry after interrupted
// I/O cannot equip twice: a second identical request finds the item already
// equipped and is rejected by the inventory rules.
class InventoryEditInbox {
public:
    using IdSource = std::function<std::string()>;
    using TimeSource = std::function<uint64_t()>;
    // Runs an edit's inventory save under the item ledger's tag (PostgresInventoryRepository::with_reason); empty runs it bare. The inbox knows no
    // repository, so the server hands this in: every edit is a game master's (gm_give, gm_take for remove_item) and books who asked.
    using Scope = std::function<void(storage::pg::ItemTag, const std::function<void()>&)>;
    InventoryEditInbox(items::EquipmentService& service, WorldState& state,
                       CharacterEquipmentSync sync, std::filesystem::path request,
                       IdSource new_id, TimeSource now, Scope scope = {})
        : service_(service), state_(state), sync_(std::move(sync)), request_(std::move(request)),
          new_id_(std::move(new_id)), now_(std::move(now)), scope_(std::move(scope)) {}

    struct Outcome { nlohmann::json result; std::optional<std::string> changed_character; };

    // Who the ledger names: the request's "operator" (a username, or the dev tool's operator object), else the inbox itself.
    static std::string actor_of(const nlohmann::json& request) {
        if (request.contains("operator")) {
            const auto& who = request.at("operator");
            if (who.is_string() && !who.get<std::string>().empty()) return who.get<std::string>();
            if (who.is_object() && who.contains("username") && who.at("username").is_string() && !who.at("username").get<std::string>().empty())
                return who.at("username").get<std::string>();
        }
        return "edit_inbox";
    }

    Outcome execute(const nlohmann::json& request) const {
        if (!scope_) return execute_untagged(request);
        Outcome outcome;
        const auto reason = request.value("operation", std::string()) == "remove_item" ? storage::pg::ItemReason::GmTake : storage::pg::ItemReason::GmGive;
        scope_({reason, actor_of(request)}, [&] { outcome = execute_untagged(request); });
        return outcome;
    }
    Outcome execute_untagged(const nlohmann::json& request) const {
        const auto id = request.at("character_id").get<std::string>();
        const auto op = request.at("operation").get<std::string>();
        const auto character = state_.find(id);
        if (!character) throw std::invalid_argument("Character has no active runtime session");
        if (op == "grant_item") return grant_item(request, id, character->identity.class_name);
        if (op == "remove_item") {
            const auto& instance = request.at("instance_id");
            if (!instance.is_string() || instance.get<std::string>().size() != 32) throw std::invalid_argument("instance_id must be a 32-digit hex id");
            const auto inventory = service_.remove_item(id, character->identity.class_name, kBackpackCapacity, instance.get<std::string>());
            sync_.apply(id, inventory);
            return {nlohmann::json{{"ok", true}, {"character_id", id}, {"operation", op}, {"removed", instance.get<std::string>()}}, id};
        }
        if (op != "equip_new_item")
            throw std::invalid_argument("Unsupported operation; equip_new_item, grant_item and remove_item are available");
        const auto item_id = parse_item_id(request.at("item_id"));
        const auto& slot_value = request.at("slot");
        if (!slot_value.is_number_integer() || slot_value.get<int64_t>() < 0 || slot_value.get<int64_t>() >= 83)
            throw std::invalid_argument("Slot must be an EEquipSlot index below 83");
        const auto slot = static_cast<items::EquipSlot>(slot_value.get<int64_t>());
        const auto result = service_.equip_new_item(id, character->identity.class_name, kBackpackCapacity,
                                                    item_id, slot, new_id_, now_());
        sync_.apply(id, result.inventory);
        nlohmann::json json{{"ok", true}, {"character_id", id}, {"operation", op},
                            {"equipped_instance", result.equipped.id}};
        if (result.previous) json["previous_backpack_slot"] = *result.previous_backpack_slot;
        return {json, id};
    }
    // Processes a pending request file; returns the character whose inventory
    // changed so the owner can re-deliver its containers.
    std::optional<std::string> poll() const {
        if (!std::filesystem::exists(request_)) return std::nullopt;
        Outcome outcome;
        try {
            std::ifstream input(request_);
            outcome = execute(nlohmann::json::parse(input));
        } catch (const std::exception& ex) { outcome.result = {{"ok", false}, {"error", ex.what()}}; }
        // Write the result before consuming the request, as CharacterEditInbox does.
        util::write_json_file(request_.string() + ".result", outcome.result);
        std::filesystem::remove(request_);
        return outcome.changed_character;
    }
private:
    // Verified backpack size of the CL439850 player character.
    static constexpr uint32_t kBackpackCapacity = 70;
    // {"operation":"grant_item","item_id":"0x…","quantity":N[,"slot":S]}: onto an
    // equal stack it fits on whole, else a new stack (without "slot"; EquipmentService::
    // grant_item); resources land in the worn resource bag, other items in the backpack.
    Outcome grant_item(const nlohmann::json& request, const std::string& id, const std::string& class_name) const {
        const auto item_id = parse_item_id(request.at("item_id"));
        uint32_t quantity = 1;
        if (request.contains("quantity")) {
            const auto& value = request.at("quantity");
            if (!value.is_number_integer() || value.get<int64_t>() < 1 || value.get<int64_t>() > 100000)
                throw std::invalid_argument("quantity must be a positive integer");
            quantity = static_cast<uint32_t>(value.get<int64_t>());
        }
        std::optional<uint32_t> slot;
        if (request.contains("slot")) {
            const auto& value = request.at("slot");
            if (!value.is_number_integer() || value.get<int64_t>() < 0 || value.get<int64_t>() >= kBackpackCapacity)
                throw std::invalid_argument("slot must be a container index");
            slot = static_cast<uint32_t>(value.get<int64_t>());
        }
        std::optional<uint32_t> quality;
        if (request.contains("quality")) {
            const auto& value = request.at("quality");
            if (!value.is_number_integer() || value.get<int64_t>() < 1 || value.get<int64_t>() > 1000)
                throw std::invalid_argument("quality must be an integer between 1 and 1000");
            quality = static_cast<uint32_t>(value.get<int64_t>());
        }
        const auto result = service_.grant_item(id, class_name, kBackpackCapacity, item_id, quantity, slot, new_id_, now_(), quality);
        sync_.apply(id, result.inventory);
        return {nlohmann::json{{"ok", true}, {"character_id", id}, {"operation", "grant_item"},
                               {"instance", result.item.id}, {"quantity", result.item.quantity},
                               {"container", result.container.kind == items::ContainerKind::ResourceBag ? "resource_bag"
                                             : result.container.kind == items::ContainerKind::Quest   ? "quest"
                                                                                                      : "backpack"},
                               {"bag_slot", result.container.kind == items::ContainerKind::ResourceBag ? static_cast<int>(result.container.bag) : -1},
                               {"slot", result.slot}}, id};
    }
    static uint64_t parse_item_id(const nlohmann::json& value) {
        if (!value.is_string()) throw std::invalid_argument("item_id must be a hex string");
        const auto text = value.get<std::string>();
        size_t consumed = 0;
        const auto id = std::stoull(text, &consumed, 16);
        if (consumed != text.size() || id == 0) throw std::invalid_argument("item_id must be a nonzero hex string");
        return id;
    }
    items::EquipmentService& service_;
    WorldState& state_;
    CharacterEquipmentSync sync_;
    std::filesystem::path request_;
    IdSource new_id_;
    TimeSource now_;
    Scope scope_;
};
}
