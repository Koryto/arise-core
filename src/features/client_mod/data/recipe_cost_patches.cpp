#include "features/client_mod/data/recipe_cost_patches.h"

#include "features/client_mod/wire/mod_channel.h"

#include <nlohmann/json.hpp>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace aoc::client_mod {

namespace {
using Json = nlohmann::json;

static_assert(kMaxPageDigits == 5 && RecipeCostPatches::kMaxPages < 100000,
              "the last page fits within kMaxPageDigits");
constexpr const char* kIdForm = "0x and 1 to 16 lowercase hex digits, no leading zero";

// Longest valid reply: "rcosts:" (7) + 2-digit page + ' ' + 2-digit pages + ' ' + 18-byte recipe id + ' ' +
// 2-digit general_slot + ' ' + 18-byte item id + ' ' + 10-digit uint32 quantity = 64 bytes, well under kReplyBudget.
static_assert(RecipeCostPatches::kMaxPages <= 99 && RecipeCostPatches::kMaxGeneralSlot <= 99,
              "page count and general_slot fit in 2 decimal digits");
constexpr size_t kLongestPage = 7 + 2 + 1 + 2 + 1 + 18 + 1 + 2 + 1 + 18 + 1 + 10;
static_assert(kLongestPage == 64 && kLongestPage <= kReplyBudget, "a page stays under the channel's reply budget");

[[noreturn]] void refuse(const std::string& what) {
    throw std::runtime_error(std::string(RecipeCostPatches::kFile) + ": " + what);
}
[[noreturn]] void refuse(const std::string& patch, const std::string& what) { refuse(patch + ": " + what); }

std::string shown(const Json& value) { return value.dump(-1, ' ', false, Json::error_handler_t::replace); }

std::string hex(uint64_t value) {
    char digits[16];
    const auto written = std::to_chars(digits, digits + sizeof digits, value, 16);
    return "0x" + std::string(digits, written.ptr);
}

std::optional<uint64_t> parse_id(const Json& value) {
    if (!value.is_string()) return std::nullopt;
    const std::string& text = value.get_ref<const std::string&>();
    if (text.size() < 3 || text.size() > 18 || text.compare(0, 2, "0x") != 0 || text[2] == '0') return std::nullopt;
    for (size_t at = 2; at < text.size(); ++at) {
        const char c = text[at];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return std::nullopt;
    }
    uint64_t id = 0;
    const char* const end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data() + 2, end, id, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != end) return std::nullopt;
    return id;
}

const Json& member(const Json& object, const char* key, const std::string& patch) {
    const auto found = object.find(key);
    if (found == object.end()) refuse(patch, std::string("\"") + key + "\" is missing");
    return *found;
}

uint32_t read_general_slot(const Json& value, const std::string& patch) {
    if (!value.is_number_unsigned() || value.get<uint64_t>() > RecipeCostPatches::kMaxGeneralSlot) {
        refuse(patch, "\"general_slot\" " + shown(value) + " is not a whole number from 0 to " +
                          std::to_string(RecipeCostPatches::kMaxGeneralSlot));
    }
    return static_cast<uint32_t>(value.get<uint64_t>());
}

uint32_t read_quantity(const Json& value, const std::string& patch) {
    if (!value.is_number_unsigned() || value.get<uint64_t>() < 1 ||
        value.get<uint64_t>() > std::numeric_limits<uint32_t>::max()) {
        refuse(patch, "\"quantity\" " + shown(value) + " is not a positive 32-bit whole number");
    }
    return static_cast<uint32_t>(value.get<uint64_t>());
}

RecipeCostPatch read_patch(const Json& entry, size_t position) {
    const std::string where = "patch " + std::to_string(position);
    if (!entry.is_object()) refuse(where + " is not an object");
    const auto name = entry.find("name");
    if (name == entry.end() || !name->is_string() || name->get_ref<const std::string&>().empty()) {
        refuse(where + " has no name");
    }
    RecipeCostPatch patch;
    patch.name = name->get<std::string>();

    const Json& recipe_val = member(entry, "recipe_id", patch.name);
    const auto recipe_id = parse_id(recipe_val);
    if (!recipe_id) refuse(patch.name, "\"recipe_id\" " + shown(recipe_val) + " is not an id (" + kIdForm + ")");
    patch.recipe_id = *recipe_id;

    patch.general_slot = read_general_slot(member(entry, "general_slot", patch.name), patch.name);

    const Json& item_val = member(entry, "item_id", patch.name);
    const auto item_id = parse_id(item_val);
    if (!item_id) refuse(patch.name, "\"item_id\" " + shown(item_val) + " is not an id (" + kIdForm + ")");
    patch.item_id = *item_id;

    patch.quantity = read_quantity(member(entry, "quantity", patch.name), patch.name);
    return patch;
}

std::string error_reply(const char* code) { return std::string("rcosts:error ") + code; }
}  // namespace

RecipeCostPatches RecipeCostPatches::load(const std::filesystem::path& path, const HasItem& has_item) {
    std::error_code ignored;
    if (!std::filesystem::exists(path, ignored)) return RecipeCostPatches{};
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot open " + path.string());
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return from_json(text, has_item);
}

RecipeCostPatches RecipeCostPatches::from_json(const std::string& text, const HasItem& has_item) {
    RecipeCostPatches result;
    try {
        const Json document = Json::parse(text);
        if (!document.is_object()) refuse("the document is not an object");
        const auto schema = document.find("schema");
        if (schema == document.end() || !schema->is_string() || schema->get_ref<const std::string&>() != kSchema) {
            refuse(std::string("\"schema\" is not ") + kSchema);
        }
        const auto patches = document.find("patches");
        if (patches == document.end() || !patches->is_array()) refuse("\"patches\" is not a list");
        if (patches->size() > kMaxPages) {
            refuse("\"patches\" has " + std::to_string(patches->size()) + " entries, more than " +
                   std::to_string(kMaxPages));
        }
        std::set<std::pair<uint64_t, uint32_t>> seen;
        result.patches_.reserve(patches->size());
        for (size_t position = 0; position < patches->size(); ++position) {
            RecipeCostPatch patch = read_patch((*patches)[position], position);
            if (!seen.emplace(patch.recipe_id, patch.general_slot).second) {
                refuse(patch.name, "duplicate patch for recipe " + hex(patch.recipe_id) + " general slot " +
                                       std::to_string(patch.general_slot));
            }
            if (!has_item || !has_item(patch.item_id)) {
                refuse(patch.name, "unknown item_id " + hex(patch.item_id));
            }
            result.patches_.push_back(std::move(patch));
        }
    } catch (const Json::exception& error) {
        refuse(error.what());
    }
    return result;
}

std::string RecipeCostPatches::answer(std::string_view request) const {
    constexpr std::string_view verb = "rcosts:";
    if (!request.starts_with(verb)) return error_reply("usage");
    const std::string_view word = request.substr(verb.size());
    if (word.empty() || word.find(' ') != std::string_view::npos) return error_reply("usage");
    const auto page = page_of(word);
    if (!page) return error_reply("page");
    if (patches_.empty()) return *page == 0 ? std::string("rcosts:0 0") : error_reply("page");
    if (*page >= patches_.size()) return error_reply("page");
    return page_text(*page);
}

std::string RecipeCostPatches::page_text(size_t page) const {
    const RecipeCostPatch& patch = patches_[page];
    return "rcosts:" + std::to_string(page) + " " + std::to_string(patches_.size()) + " " + hex(patch.recipe_id) + " " +
           std::to_string(patch.general_slot) + " " + hex(patch.item_id) + " " + std::to_string(patch.quantity);
}

}  // namespace aoc::client_mod
