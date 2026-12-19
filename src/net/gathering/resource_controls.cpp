// Out-of-line bodies for net/gathering/resource_controls.h -- see that header
// for what this is.
#include "net/gathering/resource_controls.h"

#include "net/character/character_position.h"

#include "world/terrain_heights.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <map>

#include <fmt/format.h>
#include <spdlog/spdlog.h>

namespace aoc::net {

namespace {

std::string lower(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

template <class T>
std::optional<T> number(std::string_view word) {
    T value{};
    const auto* end = word.data() + word.size();
    const auto parsed = std::from_chars(word.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end) return std::nullopt;
    return value;
}

// "<name>#<n>" -> (name, n): the cell and component halves of a foliage id.
std::optional<std::pair<std::string, int32_t>> named_number(std::string_view text) {
    const auto hash = text.rfind('#');
    if (hash == std::string_view::npos || hash == 0) return std::nullopt;
    const auto n = number<int32_t>(text.substr(hash + 1));
    if (!n) return std::nullopt;
    return std::make_pair(std::string(text.substr(0, hash)), *n);
}

const char* kind_word(ResourceNodeKind kind) {
    switch (kind) {
    case ResourceNodeKind::Foliage: return "foliage";
    case ResourceNodeKind::Actor: return "node";
    case ResourceNodeKind::Rare: return "rare";
    }
    return "?";
}

double distance_cm(const ResourceNode& node, double x_cm, double y_cm) {
    return std::hypot(node.x_cm - x_cm, node.y_cm - y_cm);
}

// The words after a command's own: `at <x> <y> [<z>]`, `type <text>`,
// `tier <n>`, `count <n>`, `spread <m>`, and bare words left over.
struct Options {
    std::optional<std::array<double, 2>> at;
    std::optional<double> at_z;
    std::string type;
    std::optional<int> tier, count;
    std::optional<double> spread_m;
    std::vector<std::string> rest;
    std::string error;
};

Options parse_options(const std::vector<std::string>& words, size_t from) {
    Options o;
    for (size_t i = from; i < words.size(); ++i) {
        const auto w = lower(words[i]);
        if (w == "at") {
            const auto x = i + 1 < words.size() ? number<double>(words[i + 1]) : std::nullopt;
            const auto y = i + 2 < words.size() ? number<double>(words[i + 2]) : std::nullopt;
            if (!x || !y) { o.error = "\"at\" takes x and y in centimetres (and a z if you have one)"; return o; }
            o.at = std::array<double, 2>{*x, *y};
            i += 2;
            if (i + 1 < words.size())
                if (const auto z = number<double>(words[i + 1])) { o.at_z = *z; ++i; }
        } else if (w == "type") {
            if (i + 1 >= words.size()) { o.error = "\"type\" takes a name, or part of one (Copper, Oak, Stone)"; return o; }
            o.type = lower(words[++i]);
        } else if (w == "tier" || w == "count") {
            const auto n = i + 1 < words.size() ? number<int>(words[i + 1]) : std::nullopt;
            if (!n) { o.error = "\"" + w + "\" takes a whole number"; return o; }
            (w == "tier" ? o.tier : o.count) = *n;
            ++i;
        } else if (w == "spread") {
            const auto m = i + 1 < words.size() ? number<double>(words[i + 1]) : std::nullopt;
            if (!m || *m < 0) { o.error = "\"spread\" takes metres"; return o; }
            o.spread_m = *m;
            ++i;
        } else {
            o.rest.push_back(words[i]);
        }
    }
    return o;
}

}  // namespace

std::string format_node_id(const ResourceNodeId& id) {
    switch (id.kind) {
    case ResourceNodeKind::Actor: return fmt::format("a{:x}", id.id);
    case ResourceNodeKind::Rare: return fmt::format("r{}", id.id);
    case ResourceNodeKind::Foliage:
        return fmt::format("f:{}#{}/{}#{}:{}", id.component.foliage_name, id.component.foliage_name_number,
                           id.component.uuid_name, id.component.uuid_number, id.key);
    }
    return {};
}

std::optional<ResourceNodeId> parse_node_id(std::string_view text) {
    ResourceNodeId id;
    if (text.size() > 2 && text.substr(0, 2) == "f:") {
        // f:<foliage>#<n>/<uuid>#<n>:<key>
        const auto body = text.substr(2);
        const auto slash = body.find('/');
        const auto colon = body.rfind(':');
        if (slash == std::string_view::npos || colon == std::string_view::npos || colon < slash) return std::nullopt;
        const auto cell = named_number(body.substr(0, slash));
        const auto comp = named_number(body.substr(slash + 1, colon - slash - 1));
        const auto key = number<int32_t>(body.substr(colon + 1));
        if (!cell || !comp || !key) return std::nullopt;
        id.kind = ResourceNodeKind::Foliage;
        id.component = {cell->first, cell->second, comp->first, comp->second};
        id.key = *key;
        return id;
    }
    if (text.size() > 1 && (text[0] == 'a' || text[0] == 'A')) {
        uint64_t value = 0;
        const auto* end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data() + 1, end, value, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != end) return std::nullopt;
        id.kind = ResourceNodeKind::Actor;
        id.id = value;
        return id;
    }
    if (text.size() > 1 && (text[0] == 'r' || text[0] == 'R')) {
        const auto value = number<uint64_t>(text.substr(1));
        if (!value) return std::nullopt;
        id.kind = ResourceNodeKind::Rare;
        id.id = *value;
        return id;
    }
    return std::nullopt;
}

std::string ResourceControls::state_of(const ResourceNode& node) const {
    if (node.suppressed) return hidden_by_gm(node.id) ? "hidden" : "under a rare";
    return node.harvested ? "harvested" : "full";
}

// "back in 4 min", "never respawns" (harvested with no running timer), or
// nothing (full, hidden, under a rare, or a rare's own node: no per-node
// timer tracked for one of those -- see ResourceNode::respawn_in_seconds).
std::optional<std::string> ResourceControls::respawn_text(const ResourceNode& node) const {
    if (!node.harvested || node.suppressed) return std::nullopt;
    if (!node.respawn_in_seconds) return "never respawns";
    const double s = *node.respawn_in_seconds;
    if (s <= 0) return "due now";
    if (s < 60) return fmt::format("back in {:.0f} s", s);
    if (s < 3600) return fmt::format("back in {:.0f} min", s / 60.0);
    return fmt::format("back in {:.1f} h", s / 3600.0);
}

nlohmann::json ResourceControls::node_json(const ResourceNode& node) const {
    nlohmann::json j{{"id", format_node_id(node.id)}, {"kind", kind_word(node.id.kind)}, {"type", node.type},
                     {"tier", node.rarity}, {"x", std::round(node.x_cm)}, {"y", std::round(node.y_cm)},
                     {"z", std::round(node.z_cm)}, {"state", state_of(node)}};
    if (node.respawn_in_seconds) j["respawn_in"] = std::round(*node.respawn_in_seconds);
    if (const auto text = respawn_text(node)) j["respawn_text"] = *text;
    return j;
}

std::string ResourceControls::describe(const ResourceNode& node, const std::optional<std::array<double, 3>>& from) const {
    std::string text = fmt::format("{} {}", format_node_id(node.id), node.type);
    if (node.id.kind != ResourceNodeKind::Foliage) text += fmt::format(" tier {}", static_cast<unsigned>(node.rarity));
    text += fmt::format(" ({:.0f}, {:.0f}, {:.0f}) {}", node.x_cm, node.y_cm, node.z_cm, state_of(node));
    if (const auto rt = respawn_text(node)) text += ", " + *rt;
    if (from) text += fmt::format(", {:.0f} m", distance_cm(node, (*from)[0], (*from)[1]) / 100.0);
    return text;
}

std::string ResourceControls::act(Action action, const ResourceNode& node) {
    const bool foliage = node.id.kind == ResourceNodeKind::Foliage;
    switch (action) {
    case Action::Respawn:
        if (node.suppressed) {
            if (!hidden_by_gm(node.id)) return "a rare stands on this spot; respawn the rare (its r<id>) instead";
            auto refused = sink_.unhide(node.id);
            if (refused.empty()) hidden_.erase(node.id);
            return refused;
        }
        if (!node.harvested) return "already full";
        return sink_.respawn(node.id);
    case Action::Harvest:
        if (node.suppressed) return "hidden, nothing to harvest";
        if (node.harvested) return "already harvested";
        return sink_.harvest(node.id);
    case Action::Despawn:
        if (node.suppressed) return hidden_by_gm(node.id) ? "already hidden" : "a rare stands on this spot";
        if (auto refused = sink_.despawn(node.id); !refused.empty()) return refused;
        if (foliage) hidden_.insert(node.id);
        return {};
    }
    return "unknown action";
}

CommandAnswer ResourceControls::command(const std::vector<std::string>& words,
                                        const std::optional<std::array<double, 3>>& here, const Reply& reply) {
    CommandAnswer out;
    status_cache_.reset();   // a GM's change shows on the console's next status, not 30 s later
    run(words, here, out);
    for (const auto& line : out.lines) reply(line);
    return out;
}

void ResourceControls::run(const std::vector<std::string>& words, const std::optional<std::array<double, 3>>& here,
                           CommandAnswer& out) {
    const auto verb = words.empty() ? std::string() : lower(words[0]);
    if (verb.empty() || verb == "help") {
        out.say("!res kinds <text> | spawn <kind> [tier 0-6] [at x y [z]] [count n] [spread m]");
        out.say("!res info|respawn|despawn|harvested <id> | set <id> full|harvested|gone");
        out.say("!res near [radius m] [at x y] [type t] | area respawn|harvested|despawn <radius m|world> "
                "[at x y] [type t] | reset");
        out.say("!res times [radius m] [at x y] [type t] -- harvested/hidden nodes only, with a countdown");
        return;
    }
    if (verb == "times") return list_around(words, here, true, out);
    if (verb == "kinds") {
        std::string text;
        for (size_t i = 1; i < words.size(); ++i) text += (text.empty() ? "" : " ") + words[i];
        const auto kinds = sink_.kinds(text);
        if (kinds.empty()) return out.refuse("not_found", "No spawnable kind matches \"" + text + "\"");
        constexpr size_t kMaxListed = 15;
        for (size_t i = 0; i < kinds.size() && i < kMaxListed; ++i)
            out.say(fmt::format("  {}  ({:#x})", kinds[i].name, kinds[i].def_id));
        if (kinds.size() > kMaxListed) out.say(fmt::format("{} kinds match, {} shown", kinds.size(), kMaxListed));
        return;
    }
    if (verb == "spawn") return spawn(words, here, out);
    if (verb == "near") return list_around(words, here, false, out);
    if (verb == "reset") return reset(out);
    if (verb == "area") {
        const auto what = words.size() > 1 ? lower(words[1]) : std::string();
        const auto action = what == "respawn" ? std::optional<Action>(Action::Respawn)
                            : what == "harvested" || what == "harvest" ? std::optional<Action>(Action::Harvest)
                            : what == "despawn" ? std::optional<Action>(Action::Despawn)
                                                : std::nullopt;
        if (!action) return out.refuse("bad_params", "Usage: !res area respawn|harvested|despawn <radius m|world> [at x y] [type t]");
        return area(*action, words, 2, here, out);
    }
    // One node by id: info, respawn, despawn, harvested, set.
    std::optional<Action> action;
    if (verb == "respawn") action = Action::Respawn;
    else if (verb == "harvested" || verb == "harvest") action = Action::Harvest;
    else if (verb == "despawn") action = Action::Despawn;
    else if (verb == "set") {
        const auto state = words.size() > 2 ? lower(words[2]) : std::string();
        if (state == "full") action = Action::Respawn;
        else if (state == "harvested") action = Action::Harvest;
        else if (state == "gone" || state == "despawned" || state == "hidden") action = Action::Despawn;
        else return out.refuse("bad_params", "Usage: !res set <id> full|harvested|gone");
    } else if (verb != "info") {
        return out.refuse("bad_params", "Unknown !res command \"" + words[0] + "\" -- !res help");
    }
    if (words.size() < 2) return out.refuse("bad_params", "Which node? Give its id (f:..., a<hex>, r<n>), from !res near or the map");
    const auto id = parse_node_id(words[1]);
    if (!id) return out.refuse("bad_params", "\"" + words[1] + "\" is not a node id (f:<cell>#<n>/<component>#<n>:<key>, a<hex>, r<n>)");
    const auto node = sink_.node(*id);
    if (!node) return out.refuse("not_found", "No node " + words[1]);
    out.data["node"] = node_json(*node);
    if (!action) return out.say(describe(*node, here));
    const auto refused = act(*action, *node);
    const char* done = *action == Action::Respawn ? "Respawned" : *action == Action::Harvest ? "Harvested" : "Despawned";
    if (!refused.empty()) return out.refuse("refused", format_node_id(*id) + ": " + refused);
    spdlog::info("[Resources] {} {} ({})", done, format_node_id(*id), node->type);
    out.say(fmt::format("{} {} {}", done, format_node_id(*id), node->type));
    if (const auto now = sink_.node(*id)) out.data["node"] = node_json(*now);
}

CommandAnswer ResourceControls::spawn_at(const std::string& kind, int tier, const std::array<double, 3>& floor) {
    status_cache_.reset();   // as `command`: the placed node shows at once
    CommandAnswer out;
    if (!valid_character_position(floor))
        return CommandAnswer::refused("bad_params", "The reviewed floor is outside the world");
    spawn({"spawn", kind, "tier", std::to_string(tier), "at", fmt::format("{}", floor[0]),
           fmt::format("{}", floor[1]), fmt::format("{}", floor[2])}, std::nullopt, out, true);
    return out;
}

void ResourceControls::spawn(const std::vector<std::string>& words, const std::optional<std::array<double, 3>>& here,
                             CommandAnswer& out, bool exact_floor) {
    if (words.size() < 2)
        return out.refuse("bad_params", "Usage: !res spawn <kind> [tier 0-6] [at x y [z]] [count n] [spread m] -- kinds: !res kinds <text>");
    auto opts = parse_options(words, 2);
    if (!opts.error.empty()) return out.refuse("bad_params", opts.error);
    // A bare 0-6 right after the kind is the tier too, as !gatherable reads it.
    if (!opts.tier && !opts.rest.empty())
        if (const auto n = number<int>(opts.rest.front())) { opts.tier = *n; opts.rest.erase(opts.rest.begin()); }
    if (!opts.rest.empty()) return out.refuse("bad_params", "Did not understand \"" + opts.rest.front() + "\" -- !res help");
    const int tier = opts.tier.value_or(0);
    if (tier < 0 || tier > 6) return out.refuse("bad_params", "The tier is 0 (Common) to 6 (Legendary)");
    const int count = opts.count.value_or(1);
    if (count < 1 || static_cast<size_t>(count) > kMaxSpawnCount)
        return out.refuse("bad_params", fmt::format("count is 1 to {}", kMaxSpawnCount));
    if (exact_floor && (count != 1 || !opts.at || !opts.at_z))
        return out.refuse("bad_params", "A reviewed map point places one resource at its exact floor");

    const auto kinds = sink_.kinds(words[1]);
    if (kinds.empty()) return out.refuse("not_found", "No spawnable kind matches \"" + words[1] + "\" -- !res kinds <text>");
    const auto& kind = kinds.front();

    // The centre: `at x y`, else 3 m beside the caller -- the offset
    // !gatherable uses. The height to look for a floor near: the given z,
    // else the caller's feet (a character's z is its capsule middle).
    std::array<double, 2> centre{};
    std::optional<double> near_z = opts.at_z;
    if (opts.at) {
        centre = *opts.at;
    } else {
        if (!here) return out.refuse("bad_params", "The server does not know where you are standing yet; give \"at x y\"");
        centre = {(*here)[0] + 300.0, (*here)[1]};
        near_z = (*here)[2] - aoc::world::TerrainHeights::kCapsuleMiddleAboveGroundCm;
    }
    // Several nodes stand on a sunflower spiral inside `spread` metres, so
    // they never stack and need no random numbers.
    const double spread_cm = opts.spread_m.value_or(count > 1 ? 5.0 : 0.0) * 100.0;
    constexpr double kGoldenAngle = 2.399963229728653;
    std::vector<std::string> placed;
    std::string last_error;
    for (int i = 0; i < count; ++i) {
        const double r = count > 1 ? spread_cm * std::sqrt((i + 0.5) / count) : 0.0;
        const double x = centre[0] + r * std::cos(i * kGoldenAngle);
        const double y = centre[1] + r * std::sin(i * kGoldenAngle);
        const auto z = exact_floor ? near_z : sink_.floor_z(x, y, near_z);
        if (!z) { last_error = fmt::format("no ground known at ({:.0f}, {:.0f}); give a z", x, y); continue; }
        std::string error;
        if (const auto id = sink_.spawn(kind.def_id, static_cast<uint8_t>(tier), x, y, *z, error))
            placed.push_back(format_node_id(*id));
        else
            last_error = error;
    }
    if (placed.empty()) return out.refuse("failed", "Could not spawn " + kind.name + ": " + last_error);
    std::string ids;
    for (const auto& id : placed) ids += (ids.empty() ? "" : " ") + id;
    spdlog::info("[Resources] spawned {} x{} tier {} around ({:.0f}, {:.0f}): {}", kind.name, placed.size(), tier,
                 centre[0], centre[1], ids);
    out.say(fmt::format("Spawned {} x{} tier {} around ({:.0f}, {:.0f}){}: {}", kind.name, placed.size(), tier, centre[0],
                        centre[1], kinds.size() > 1 ? fmt::format(" ({} kinds matched, first taken)", kinds.size()) : "",
                        ids));
    if (placed.size() < static_cast<size_t>(count))
        out.say(fmt::format("{} of {} not placed: {}", count - placed.size(), count, last_error));
    out.data = {{"kind", kind.name}, {"tier", tier}, {"ids", placed}, {"asked", count}};
}

// `!res near` lists every node round a point; `!res times` (`respawning_only`) only those a countdown means
// something for: harvested or GM-hidden, never a rare (no per-node timer is tracked --
// ResourceNode::respawn_in_seconds).
void ResourceControls::list_around(const std::vector<std::string>& words,
                                   const std::optional<std::array<double, 3>>& here, bool respawning_only,
                                   CommandAnswer& out) {
    const char* verb = respawning_only ? "times" : "near";
    auto opts = parse_options(words, 1);
    if (!opts.error.empty()) return out.refuse("bad_params", opts.error);
    double radius_m = 30.0;
    if (!opts.rest.empty()) {
        const auto r = number<double>(opts.rest.front());
        if (!r || *r <= 0) return out.refuse("bad_params", fmt::format("Usage: !res {} [radius m] [at x y] [type t]", verb));
        radius_m = *r;
    }
    if (radius_m * 100.0 > kMaxWideActionRadiusCm)
        return out.refuse("bad_params", fmt::format("{} lists at most 1000 m around", verb));
    if (!opts.at && !here) return out.refuse("bad_params", "The server does not know where you are standing yet; give \"at x y\"");
    const double x = opts.at ? (*opts.at)[0] : (*here)[0], y = opts.at ? (*opts.at)[1] : (*here)[1];
    auto nodes = sink_.nodes_in(x, y, radius_m * 100.0,
                                respawning_only ? IResourceNodeSink::kHarvestedFoliage | IResourceNodeSink::kActors
                                                : IResourceNodeSink::kEveryFoliage | IResourceNodeSink::kActors |
                                                      IResourceNodeSink::kRares);
    if (respawning_only)
        for (const auto& id : hidden_)
            if (const auto node = sink_.node(id); node && distance_cm(*node, x, y) <= radius_m * 100.0)
                nodes.push_back(*node);
    std::erase_if(nodes, [&](const auto& n) {
        if (!opts.type.empty() && lower(n.type).find(opts.type) == std::string::npos) return true;
        return respawning_only && (n.id.kind == ResourceNodeKind::Rare || (!n.harvested && !n.suppressed));
    });
    std::sort(nodes.begin(), nodes.end(),
              [&](const auto& a, const auto& b) { return distance_cm(a, x, y) < distance_cm(b, x, y); });
    if (nodes.empty())
        return out.say(fmt::format("No {}node within {:.0f} m", respawning_only ? "harvested or hidden " : "", radius_m));
    constexpr size_t kMaxListed = 15;
    const std::array<double, 3> from{x, y, 0.0};
    for (size_t i = 0; i < nodes.size() && i < kMaxListed; ++i) out.say("  " + describe(nodes[i], from));
    out.say(fmt::format("{} node(s) within {:.0f} m{}", nodes.size(), radius_m,
                        nodes.size() > kMaxListed ? fmt::format(", nearest {} shown", kMaxListed) : ""));
}

void ResourceControls::area(Action action, const std::vector<std::string>& words, size_t at,
                            const std::optional<std::array<double, 3>>& here, CommandAnswer& out) {
    if (words.size() <= at) return out.refuse("bad_params", "Give a radius in metres, or \"world\"");
    double radius_cm = -1.0;
    if (lower(words[at]) != "world") {
        const auto r = number<double>(words[at]);
        if (!r || *r <= 0) return out.refuse("bad_params", "Give a radius in metres, or \"world\"");
        radius_cm = *r * 100.0;
    }
    auto opts = parse_options(words, at + 1);
    if (!opts.error.empty()) return out.refuse("bad_params", opts.error);
    if (!opts.rest.empty()) return out.refuse("bad_params", "Did not understand \"" + opts.rest.front() + "\" -- !res help");
    if (action != Action::Respawn && (radius_cm < 0 || radius_cm > kMaxWideActionRadiusCm))
        return out.refuse("bad_params", fmt::format("harvested and despawn act on at most {:.0f} m around", kMaxWideActionRadiusCm / 100.0));
    if (!opts.at && !here && radius_cm >= 0)
        return out.refuse("bad_params", "The server does not know where you are standing yet; give \"at x y\"");
    const double x = opts.at ? (*opts.at)[0] : here ? (*here)[0] : 0.0;
    const double y = opts.at ? (*opts.at)[1] : here ? (*here)[1] : 0.0;

    const unsigned which = IResourceNodeSink::kActors | IResourceNodeSink::kRares |
                           (action == Action::Respawn ? IResourceNodeSink::kHarvestedFoliage
                                                      : IResourceNodeSink::kEveryFoliage);
    auto nodes = sink_.nodes_in(x, y, radius_cm, which);
    // The spots a GM hid are suppressed foliage, which a respawn's own
    // listing (harvested foliage only) does not hold: add them by id.
    if (action == Action::Respawn)
        for (const auto& id : hidden_)
            if (const auto node = sink_.node(id); node && (radius_cm < 0 || distance_cm(*node, x, y) <= radius_cm))
                nodes.push_back(*node);
    size_t matched = 0, done = 0;
    std::map<std::string, size_t> refusals;
    for (const auto& node : nodes) {
        if (!opts.type.empty() && lower(node.type).find(opts.type) == std::string::npos) continue;
        // Only the nodes the action changes: a respawn skips the full ones,
        // harvested and despawn skip the ones already so, and none of them
        // touches a spot a rare stands on (the rare itself is listed).
        const bool full = !node.harvested && !node.suppressed;
        if (action == Action::Respawn && full) continue;
        if (action != Action::Respawn && !full) continue;
        ++matched;
        const auto refused = act(action, node);
        if (refused.empty()) ++done;
        else ++refusals[refused];
    }
    const char* done_word = action == Action::Respawn ? "Respawned" : action == Action::Harvest ? "Harvested" : "Despawned";
    const auto where = radius_cm < 0 ? std::string("in the world") : fmt::format("within {:.0f} m of ({:.0f}, {:.0f})",
                                                                                 radius_cm / 100.0, x, y);
    std::string why;
    for (const auto& [reason, n] : refusals) why += fmt::format("{}{} x{}", why.empty() ? "; refused: " : ", ", reason, n);
    spdlog::info("[Resources] area {}: {} of {} node(s) {}{}{}", done_word, done, matched, where,
                 opts.type.empty() ? "" : " type " + opts.type, why);
    out.say(fmt::format("{} {} of {} node(s) {}{}{}", done_word, done, matched, where,
                        opts.type.empty() ? "" : " of type \"" + opts.type + "\"", why));
    out.data = {{"done", done}, {"matched", matched}, {"refused", refusals}};
}

void ResourceControls::reset(CommandAnswer& out) {
    // Every harvested foliage spot and rare stands again, every spot a GM
    // hid comes back, every GM-placed node goes, and every rare row re-rolls.
    auto nodes = sink_.nodes_in(0, 0, -1.0,
                                IResourceNodeSink::kHarvestedFoliage | IResourceNodeSink::kActors | IResourceNodeSink::kRares);
    size_t refilled = 0, removed = 0, unhidden = 0, failed = 0;
    for (const auto& node : nodes) {
        if (node.id.kind == ResourceNodeKind::Actor) {
            if (sink_.despawn(node.id).empty()) ++removed;
            else ++failed;
        } else if (node.harvested) {
            if (sink_.respawn(node.id).empty()) ++refilled;
            else ++failed;
        }
    }
    for (auto it = hidden_.begin(); it != hidden_.end();) {
        if (sink_.unhide(*it).empty()) ++unhidden;
        else ++failed;
        it = hidden_.erase(it);
    }
    sink_.reroll_rares();
    spdlog::info("[Resources] reset: {} refilled, {} unhidden, {} GM node(s) removed, {} refused; rares re-rolled",
                 refilled, unhidden, removed, failed);
    out.say(fmt::format("Reset: {} harvested node(s) full again, {} hidden spot(s) back, {} GM node(s) removed{}; "
                        "every rare row re-rolls",
                        refilled, unhidden, removed, failed ? fmt::format(", {} refused", failed) : ""));
    out.data = {{"refilled", refilled}, {"unhidden", unhidden}, {"removed", removed}, {"refused", failed}};
}

std::shared_ptr<const nlohmann::json> ResourceControls::status_json_shared() {
    // Rebuilt at most every 30 s (or immediately after a GM command/spawn invalidates `status_cache_`) and shared as
    // an immutable pointer so the 1 Hz live status tick never deep-copies or destroys up to 5,000 JSON node objects
    // under client_mu_ on the combat loop thread (live prod metrics 2026-12-15: 84.4 s of slow ticks in devtools).
    constexpr auto kKeptFor = std::chrono::seconds(30);
    const auto now = std::chrono::steady_clock::now();
    if (status_cache_ && now - status_built_ < kKeptFor) return status_cache_;
    status_built_ = now;
    constexpr size_t kMaxListed = 5000;
    auto nodes = sink_.nodes_in(0, 0, -1.0, IResourceNodeSink::kHarvestedFoliage | IResourceNodeSink::kActors);
    for (const auto& id : hidden_)
        if (const auto node = sink_.node(id)) nodes.push_back(*node);
    nlohmann::json list = nlohmann::json::array();
    for (const auto& node : nodes) {
        if (list.size() >= kMaxListed) break;
        list.push_back(node_json(node));
    }
    status_cache_ = std::make_shared<const nlohmann::json>(
        nlohmann::json{{"nodes", std::move(list)}, {"total", nodes.size()}, {"truncated", nodes.size() > kMaxListed}});
    return status_cache_;
}

nlohmann::json ResourceControls::status_json() {
    return *status_json_shared();
}

}  // namespace aoc::net
