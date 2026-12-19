#include "features/gm_items/net/gm_item_service.h"

#include "features/client_mod/wire/mod_channel.h"
#include "features/gm_items/data/item_categories.h"

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <charconv>
#include <exception>
#include <optional>
#include <utility>
#include <vector>

namespace aoc::gm_items {
namespace {

using aoc::items::ItemDefinitionCatalog;

std::string error(std::string_view code) { return "gm:error " + std::string(code); }

bool is_control(char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; }

/// Text over `limit` bytes is cut on a UTF-8 boundary and ends in "...", the whole at most `limit` bytes (so the row byte budget does
/// not grow, and the reader can tell a cut text from a natural one).
std::string cut(std::string out, size_t limit) {
    if (out.size() > limit) {
        size_t end = limit - 3;  // room for the 3 ASCII bytes of "..."
        while (end > 0 && (static_cast<unsigned char>(out[end]) & 0xC0) == 0x80) --end;
        out.resize(end);
        out += "...";
    }
    return out;
}

/// ';' ',' and control characters become spaces, then cut(): a name, which sits between the separators of a row.
std::string clean(std::string_view text, size_t limit = kNameBytes) {
    std::string out(text);
    for (auto& c : out) if (c == ';' || c == ',' || is_control(c)) c = ' ';
    return cut(std::move(out), limit);
}

std::optional<uint64_t> number(std::string_view text, int base = 10) {
    uint64_t value = 0;
    if (text.empty()) return std::nullopt;
    const auto r = std::from_chars(text.data(), text.data() + text.size(), value, base);
    if (r.ec != std::errc{} || r.ptr != text.data() + text.size()) return std::nullopt;
    return value;
}

/// "0x" and 1..16 hex digits.
std::optional<uint64_t> record_id(std::string_view text) {
    if (!text.starts_with("0x") || text.size() > 18) return std::nullopt;
    return number(text.substr(2), 16);
}

std::string hex(uint64_t id) { return fmt::format("{:#x}", id); }

/// The first word and the rest after one space.
std::pair<std::string_view, std::string_view> split(std::string_view text) {
    const auto at = text.find(' ');
    if (at == std::string_view::npos) return {text, {}};
    return {text.substr(0, at), text.substr(at + 1)};
}

size_t pages_of(size_t total) { return std::max<size_t>(1, (total + kRowsPerPage - 1) / kRowsPerPage); }

std::string rows(const ItemDefinitionCatalog& catalog, const std::vector<uint64_t>& ids, size_t from) {
    std::string out;
    for (size_t i = from; i < ids.size() && i < from + kRowsPerPage; ++i) {
        const auto& def = catalog.at(ids[i]);
        out += (out.empty() ? "" : ";") + hex(ids[i]) + "," + std::to_string(def.level) + "," + clean(shown_name(def));
    }
    return out;
}

/// The icon path as the wire carries it: verbatim when it is short and plain, else empty. The mod builds a texture path from it, so a byte
/// outside [A-Za-z0-9_/-] (which also covers ';' ',' ' ') or a path over kIconBytes is no icon.
std::string_view icon_of(const ItemDefinitionCatalog& catalog, uint64_t id) {
    const auto it = catalog.all().find(id);
    if (it == catalog.all().end()) return {};
    const std::string_view path = it->second.display_icon;
    if (path.size() > kIconBytes) return {};
    for (const char c : path)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '/' || c == '-')) return {};
    return path;
}

/// The quality a give at rarity `t` grants, and whether it is allowed. A record with a curve is given the lowest quality of the
/// tier (quality_at_rarity), allowed when the inventory takes it (1..1000, inventory_edit_inbox.h) and the catalog rates it as `t`
/// (a band gap or a record whose rarity_min is above its rarity_max could say otherwise). A record without a curve has one rarity,
/// its floor (ItemDefinitionCatalog::rarity), and is granted at its default quality: no quality.
/// A record whose rarity_min is above its rarity_max (real: 0x5429e5786fdd02ac, 0x5429e5393ee500a8, min 6 > max 5) is treated as a record without
/// a curve: ItemDefinitionCatalog::rarity sorts the bounds, but the client clamps with the stored min and max (docs/inventory-wire.md:121-125)
/// and the order of its two clamps is undocumented (no dump of protocol-ref), so a quality rated as one of the two tiers could land there as the
/// other. Only the default rarity is offered, at the default quality, which the client never has to clamp.
struct Choice {
    bool allowed = false;
    std::optional<uint32_t> quality;
};

bool reversed(const aoc::items::ItemDefinition& item) { return item.rarity_min > item.rarity_max; }

Choice choice(const ItemDefinitionCatalog& catalog, uint64_t id, uint8_t t) {
    const uint8_t def = catalog.rarity(id, catalog.at(id).default_quality);
    if (!catalog.at(id).quality_thresholds || reversed(catalog.at(id))) return {t == def, std::nullopt};
    const auto q = catalog.quality_at_rarity(id, t);
    return {q && *q >= 1 && *q <= 1000 && catalog.rarity(id, *q) == t, q};
}

/// The rarities a give can ask for, lo..hi: the record's own bounds, narrowed to the tiers choice() allows. def, def without a curve.
std::pair<uint8_t, uint8_t> rarity_range(const ItemDefinitionCatalog& catalog, uint64_t id) {
    const auto& item = catalog.at(id);
    const uint8_t def = catalog.rarity(id, item.default_quality);
    uint8_t lo = 7, hi = 0;
    if (item.quality_thresholds && !reversed(item))  // a reversed range offers only the default (see Choice)
        for (uint8_t t = item.rarity_min; t <= std::min<uint8_t>(6, item.rarity_max); ++t)
            if (choice(catalog, id, t).allowed) { lo = std::min(lo, t); hi = t; }
    return lo > hi ? std::pair<uint8_t, uint8_t>{def, def} : std::pair<uint8_t, uint8_t>{lo, hi};
}

std::string answer(std::string_view request, const ItemDefinitionCatalog& catalog,
                   const std::function<Granted(uint64_t, uint32_t, std::optional<uint32_t>)>& grant) {
    const auto head_rest = split(request);
    const std::string_view verb = head_rest.first, rest = head_rest.second;
    if (verb == "cats") {
        const auto page = aoc::client_mod::page_of(rest);  // the biggest list is a few hundred pages
        if (!page) return error(rest.empty() ? "usage" : "page");
        const auto cats = categories(catalog);
        const auto pages = pages_of(cats.size());
        if (*page >= pages) return error("page");
        std::string out = "gm:cats " + std::to_string(*page) + " " + std::to_string(pages) + " ";
        for (size_t i = *page * kRowsPerPage; i < cats.size() && i < (*page + 1) * kRowsPerPage; ++i)
            out += (i == *page * kRowsPerPage ? "" : ";") + clean(cats[i].first) + "," + std::to_string(cats[i].second);
        return out;
    }
    if (verb == "list" || verb == "search") {
        const auto parts = split(rest);
        const std::string_view page_text = parts.first, argument = parts.second;
        const auto page = aoc::client_mod::page_of(page_text);
        if (page_text.empty() || argument.empty()) return error("usage");
        if (!page) return error("page");
        std::vector<uint64_t> ids;
        size_t total = 0, from = 0;
        std::string head = "gm:" + std::string(verb) + " " + std::to_string(*page) + " ";
        std::string tail;
        if (verb == "list") {
            const auto cats = categories(catalog);
            if (std::none_of(cats.begin(), cats.end(), [&](const auto& c) { return c.first == argument; })) return error("category");
            ids = items_in(catalog, std::string(argument));
            total = ids.size();
            from = *page * kRowsPerPage;
            tail = std::string(argument) + " ";
        } else {
            if (argument.size() > 64) return error("usage");
            total = catalog.count_by_display_name(argument);
            ids = catalog.rank_by_display_name(argument, (*page + 1) * kRowsPerPage);
            from = std::min(*page * kRowsPerPage, ids.size());
        }
        const auto pages = pages_of(total);
        if (*page >= pages) return error("page");
        return head + std::to_string(pages) + " " + tail + rows(catalog, ids, from);
    }
    if (verb == "icons") {
        std::string out = "gm:icons ";
        size_t count = 0;
        for (std::string_view left = rest; !left.empty(); ++count) {
            const auto parts = split(left);
            const auto id = record_id(parts.first);
            if (!id || count == kIconsPerRequest) return error("usage");
            out += (count ? ";" : "") + hex(*id) + "," + std::string(icon_of(catalog, *id));
            left = parts.second;
        }
        return count ? out : error("usage");
    }
    if (verb == "info") {
        const auto id = record_id(rest);
        if (!id || !catalog.all().contains(*id)) return error("item");
        const auto& item = catalog.at(*id);
        const auto range = rarity_range(catalog, *id);
        std::string text(item.description);
        for (auto& c : text) if (is_control(c)) c = ' ';
        return fmt::format("gm:info {} {} {} {} {}", hex(*id), range.first, range.second, catalog.rarity(*id, item.default_quality),
                           cut(std::move(text), kDescriptionBytes));
    }
    if (verb == "give") {
        const auto parts = split(rest);
        const std::string_view id_text = parts.first;
        const auto id = record_id(id_text);
        if (!id || !catalog.all().contains(*id)) return error("item");
        // "<qty>" or "<qty> <t>": the rest after the first space is the rarity, and nothing else (so a trailing space is an empty one).
        const auto space = parts.second.find(' ');
        const auto qty = number(parts.second.substr(0, space));
        if (!qty || *qty < 1 || *qty > 1000) return error("qty");
        std::optional<uint32_t> quality;
        if (space != std::string_view::npos) {
            const auto t_text = parts.second.substr(space + 1);
            if (t_text.size() != 1 || t_text[0] < '0' || t_text[0] > '9') return error("rarity");
            const auto t = static_cast<uint8_t>(t_text[0] - '0');
            const auto chosen = choice(catalog, *id, t);
            if (!chosen.allowed) return error("rarity");  // a tier outside lo..hi of gm:info, or a gap inside it, is never allowed
            quality = chosen.quality;
        }
        Granted granted;
        try {
            granted = grant(*id, static_cast<uint32_t>(*qty), quality);
        } catch (const std::exception& e) {
            return error("grant " + clean(e.what(), 64));
        } catch (...) {
            return error("grant unknown");
        }
        return "gm:ok " + std::to_string(*qty) + " " + clean(granted.container) + " " + std::to_string(granted.slot) + " " + clean(shown_name(catalog.at(*id)));
    }
    return error("usage");
}

}  // namespace

std::string handle(std::string_view request, const ItemDefinitionCatalog& catalog, bool game_master,
                   const std::function<Granted(uint64_t, uint32_t, std::optional<uint32_t>)>& grant) {
    if (!game_master) return error("gm");
    if (!request.starts_with("gm:")) return error("usage");
    try {
        return answer(request.substr(3), catalog, grant);
    } catch (const std::exception& e) {  // nothing above this reaches a catch: the guild-component RPC path would end the server
        spdlog::warn("gm_items: request failed internally: {}", e.what());
        return error("usage");
    } catch (...) {
        spdlog::warn("gm_items: request failed internally: unknown exception");
        return error("usage");
    }
}

}  // namespace aoc::gm_items
