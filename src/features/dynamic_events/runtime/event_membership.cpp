#include "features/dynamic_events/runtime/event_membership.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace aoc::dynamic_events {

bool EventArea::inside(double x, double y, double grow, std::optional<double> z) const {
    if (kind == Kind::Everyone) return true;
    if (has_z && z.has_value()) {
        const double hz = (max_z - min_z) / 2 * grow;
        const double mz = (max_z + min_z) / 2;
        if (std::abs(*z - mz) > hz) return false;
    }
    const auto in_circle = [&] {
        const double r = radius_cm * grow;
        const double dx = x - cx, dy = y - cy;
        return dx * dx + dy * dy <= r * r;
    };
    switch (kind) {
    case Kind::Everyone: return true;
    case Kind::Extents: {
        const double hx = (max_x - min_x) / 2 * grow, hy = (max_y - min_y) / 2 * grow;
        const double mx = (max_x + min_x) / 2, my = (max_y + min_y) / 2;
        return (std::abs(x - mx) <= hx && std::abs(y - my) <= hy) || in_circle();
    }
    case Kind::Radius: return in_circle();
    case Kind::Shapes:
        for (const auto& shape : shapes) {
            const double dx = x - shape.cx, dy = y - shape.cy;
            if (!shape.box) {
                const double r = shape.radius_cm * grow;
                if (dx * dx + dy * dy <= r * r) return true;
                continue;
            }
            const double a = shape.yaw_deg * std::numbers::pi / 180.0;
            const double along = dx * std::cos(a) + dy * std::sin(a), across = -dx * std::sin(a) + dy * std::cos(a);
            if (std::abs(along) <= shape.half_x * grow && std::abs(across) <= shape.half_y * grow) return true;
        }
        return false;
    }
    return false;
}

EventArea EventArea::of_trackers(const std::vector<WorldTracker>& trackers, const Vec3& origin) {
    EventArea area;
    area.kind = Kind::Shapes;
    area.cx = origin.x;
    area.cy = origin.y;
    for (const auto& t : trackers) {
        if (t.type == "Boundless") return everyone();
        Shape shape;
        shape.box = t.type == "BoxArea";
        shape.cx = origin.x + t.offset_cm.x;
        shape.cy = origin.y + t.offset_cm.y;
        shape.radius_cm = t.radius_cm;
        shape.half_x = t.extents_cm.x;
        shape.half_y = t.extents_cm.y;
        shape.yaw_deg = t.yaw_deg;
        area.shapes.push_back(shape);
    }
    return area;
}

EventArea EventArea::of(const WorldLocation* location, const Vec3& centre, double radius_cm) {
    EventArea area;
    area.cx = centre.x;
    area.cy = centre.y;
    area.radius_cm = radius_cm;
    if (location && location->extents) {
        area.kind = Kind::Extents;
        area.min_x = location->extents->min.x;
        area.max_x = location->extents->max.x;
        area.min_y = location->extents->min.y;
        area.max_y = location->extents->max.y;
    }
    return area;
}

EventArea EventArea::with_z(double min_z_cm, double max_z_cm) const {
    EventArea out = *this;
    out.has_z = true;
    out.min_z = std::min(min_z_cm, max_z_cm);
    out.max_z = std::max(min_z_cm, max_z_cm);
    return out;
}

EventArea EventArea::moved(double dx, double dy, double dz) const {
    EventArea out = *this;
    out.min_x += dx;
    out.max_x += dx;
    out.min_y += dy;
    out.max_y += dy;
    out.cx += dx;
    out.cy += dy;
    for (auto& shape : out.shapes) {
        shape.cx += dx;
        shape.cy += dy;
    }
    if (out.has_z) {
        out.min_z += dz;
        out.max_z += dz;
    }
    return out;
}

const char* leave_reason_name(LeaveReason reason) {
    switch (reason) {
    case LeaveReason::WalkedOut: return "walked out";
    case LeaveReason::Respawned: return "respawned outside";
    case LeaveReason::LeaveButton: return "Leave Event";
    case LeaveReason::Ended: return "the event ended";
    case LeaveReason::Disconnected: return "disconnected";
    }
    return "left";
}

void EventMembership::open(uint64_t run, const EventArea& area) { runs_[run].area = area; }

EventMembership::Change EventMembership::leave(uint64_t run, Run& r, const std::string& key, LeaveReason reason) {
    Change change;
    change.run = run;
    change.key = key;
    change.reason = reason;
    if (const auto it = r.members.find(key); it != r.members.end()) {
        change.sent = std::move(it->second.sent);
        r.members.erase(it);
    }
    return change;
}

std::vector<EventMembership::Change> EventMembership::close(uint64_t run) {
    std::vector<Change> out;
    const auto it = runs_.find(run);
    if (it == runs_.end()) return out;
    std::vector<std::string> keys;
    for (const auto& [key, m] : it->second.members) keys.push_back(key);
    for (const auto& key : keys) out.push_back(leave(run, it->second, key, LeaveReason::Ended));
    runs_.erase(it);
    return out;
}

std::vector<EventMembership::Change> EventMembership::settle(const std::string& key, double x, double y, bool alive,
                                                             std::optional<double> z) {
    std::vector<Change> out;
    const bool was_dead = dead_.count(key) != 0;
    for (auto& [run, r] : runs_) {
        const bool in = r.members.count(key) != 0;
        if (r.area.kind == EventArea::Kind::Everyone) {
            if (!in && !r.ignored.count(key)) {
                r.members[key];
                out.push_back({run, key, true});
            }
            continue;
        }
        if (in) {
            if (alive && !r.area.inside(x, y, kLeaveGrow, z))
                out.push_back(leave(run, r, key, was_dead ? LeaveReason::Respawned : LeaveReason::WalkedOut));
        } else if (alive && !r.ignored.count(key) && r.area.inside(x, y, 1.0, z)) {
            r.members[key];
            out.push_back({run, key, true});
        }
    }
    if (alive) dead_.erase(key);
    else dead_.insert(key);
    return out;
}

std::optional<EventMembership::Change> EventMembership::leave_request(const std::string& key, uint64_t run) {
    const auto it = runs_.find(run);
    if (it == runs_.end() || !it->second.members.count(key)) return std::nullopt;
    it->second.ignored.insert(key);
    return leave(run, it->second, key, LeaveReason::LeaveButton);
}

std::vector<uint64_t> EventMembership::disconnect(const std::string& key) {
    std::vector<uint64_t> out;
    for (auto& [run, r] : runs_)
        if (r.members.erase(key)) out.push_back(run);
    dead_.erase(key);
    return out;
}

bool EventMembership::member(uint64_t run, const std::string& key) const {
    const auto it = runs_.find(run);
    return it != runs_.end() && it->second.members.count(key) != 0;
}

bool EventMembership::ignored(uint64_t run, const std::string& key) const {
    const auto it = runs_.find(run);
    return it != runs_.end() && it->second.ignored.count(key) != 0;
}

size_t EventMembership::count(uint64_t run) const {
    const auto it = runs_.find(run);
    return it == runs_.end() ? 0 : it->second.members.size();
}

std::vector<std::string> EventMembership::members(uint64_t run) const {
    std::vector<std::string> out;
    if (const auto it = runs_.find(run); it != runs_.end())
        for (const auto& [key, m] : it->second.members) out.push_back(key);
    return out;
}

std::vector<uint64_t> EventMembership::runs_of(const std::string& key) const {
    std::vector<uint64_t> out;
    for (const auto& [run, r] : runs_)
        if (r.members.count(key)) out.push_back(run);
    return out;
}

const EventArea* EventMembership::area(uint64_t run) const {
    const auto it = runs_.find(run);
    return it == runs_.end() ? nullptr : &it->second.area;
}

void EventMembership::remember_sent(uint64_t run, const std::string& key, std::vector<uint32_t> ids) {
    const auto it = runs_.find(run);
    if (it == runs_.end()) return;
    const auto m = it->second.members.find(key);
    if (m != it->second.members.end()) m->second.sent = std::move(ids);
}

std::vector<uint32_t> EventMembership::sent(uint64_t run, const std::string& key) const {
    const auto it = runs_.find(run);
    if (it == runs_.end()) return {};
    const auto m = it->second.members.find(key);
    return m == it->second.members.end() ? std::vector<uint32_t>{} : m->second.sent;
}

}  // namespace aoc::dynamic_events
