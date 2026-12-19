#include "features/dynamic_events/data/event_schedule.h"

#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <limits>
#include <stdexcept>

namespace aoc::dynamic_events {

namespace {

struct Bounds {
    int low, high;
};
constexpr Bounds kBounds[7] = {{0, 59}, {0, 59}, {0, 23}, {1, 31}, {1, 12}, {1, 7}, {1970, 2199}};
constexpr const char* kFieldNames[7] = {"second", "minute", "hour", "day of month", "month", "day of week", "year"};
constexpr const char* kMonths[12] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
constexpr const char* kDays[7] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};

int64_t floor_div(int64_t a, int64_t b) {
    int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
    return q;
}

std::string upper(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

[[noreturn]] void bad(std::string_view cron, int field, std::string_view why) {
    throw std::invalid_argument("cron \"" + std::string(cron) + "\": the " + kFieldNames[field] + " field " +
                                std::string(why));
}

int value_of(std::string_view token, int field, std::string_view cron) {
    if (token.empty()) bad(cron, field, "has an empty value");
    const auto word = upper(token);
    if (field == CronSchedule::Month)
        for (int i = 0; i < 12; ++i)
            if (word == kMonths[i]) return i + 1;
    if (field == CronSchedule::DayOfWeek)
        for (int i = 0; i < 7; ++i)
            if (word == kDays[i]) return i + 1;
    int v = 0;
    const auto [end, ec] = std::from_chars(token.data(), token.data() + token.size(), v);
    if (ec != std::errc{} || end != token.data() + token.size())
        bad(cron, field, "has \"" + std::string(token) + "\", which is not a number this reader takes (L, W and # "
                         "are not built)");
    if (v < kBounds[field].low || v > kBounds[field].high)
        bad(cron, field, "has " + std::to_string(v) + ", outside " + std::to_string(kBounds[field].low) + "-" +
                             std::to_string(kBounds[field].high));
    return v;
}

uint64_t mix(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

}  // namespace

int64_t days_from_civil(int year, int month, int day) {
    const int64_t y = static_cast<int64_t>(year) - (month <= 2 ? 1 : 0);
    const int64_t era = floor_div(y, 400);
    const int64_t yoe = y - era * 400;
    const int64_t mp = (month + 9) % 12;
    const int64_t doy = (153 * mp + 2) / 5 + day - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

CivilTime civil_from_seconds(int64_t civil) {
    const int64_t days = floor_div(civil, 86400);
    const int64_t tod = civil - days * 86400;
    const int64_t z = days + 719468;
    const int64_t era = floor_div(z, 146097);
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t d = doy - (153 * mp + 2) / 5 + 1;
    const int64_t m = mp < 10 ? mp + 3 : mp - 9;
    const int64_t y = yoe + era * 400 + (m <= 2 ? 1 : 0);
    return {static_cast<int>(y), static_cast<int>(m), static_cast<int>(d), static_cast<int>(tod / 3600),
            static_cast<int>(tod % 3600 / 60), static_cast<int>(tod % 60)};
}

int64_t seconds_from_civil(const CivilTime& t) {
    return days_from_civil(t.year, t.month, t.day) * 86400 + t.hour * 3600 + t.minute * 60 + t.second;
}

int day_of_week(int64_t days) {
    // 1970-01-01 was a Thursday: 5 in Quartz's numbering.
    return static_cast<int>(((days + 4) % 7 + 7) % 7) + 1;
}

std::string civil_text(int64_t civil) {
    const auto t = civil_from_seconds(civil);
    char out[40];
    std::snprintf(out, sizeof out, "%04d-%02d-%02d %02d:%02d:%02d", t.year, t.month, t.day, t.hour, t.minute, t.second);
    return out;
}

double local_utc_offset_seconds(double unix_seconds) {
    const auto at = static_cast<std::time_t>(std::floor(unix_seconds));
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &at) != 0) return 0;
#else
    if (!localtime_r(&at, &local)) return 0;
#endif
    const CivilTime civil{local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min,
                          local.tm_sec};
    return static_cast<double>(seconds_from_civil(civil) - static_cast<int64_t>(at));
}

bool CronSchedule::FieldSet::allows(int v, const std::vector<int>& draw) const {
    if (any) return true;
    if (random >= 0) return static_cast<size_t>(random) < draw.size() && draw[static_cast<size_t>(random)] == v;
    if (!years.empty()) return years.count(v) != 0;
    return v >= 0 && v < 64 && ((bits >> v) & 1u);
}

CronSchedule CronSchedule::parse(std::string_view text) {
    CronSchedule out;
    out.text_ = std::string(text);
    std::vector<std::string_view> parts;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        const size_t start = i;
        while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        if (i > start) parts.push_back(text.substr(start, i - start));
    }
    if (parts.size() != 6 && parts.size() != 7)
        throw std::invalid_argument("cron \"" + std::string(text) + "\": " + std::to_string(parts.size()) +
                                    " fields, not Quartz's 6 or 7");
    out.fields_[Year].any = true;
    for (int f = 0; f < static_cast<int>(parts.size()); ++f) {
        auto& set = out.fields_[static_cast<size_t>(f)];
        set.any = false;
        const auto part = parts[static_cast<size_t>(f)];
        if (part == "*" || part == "?") {
            set.any = true;
            continue;
        }
        if (part.size() > 3 && (part[0] == 'R' || part[0] == 'r') && part[1] == '(' && part.back() == ')') {
            if (f == Year) bad(text, f, "is drawn (R), which this reader does not take");
            const auto inner = part.substr(2, part.size() - 3);
            const auto dash = inner.find('-');
            if (dash == std::string_view::npos) bad(text, f, "has an R without a range");
            const int low = value_of(inner.substr(0, dash), f, text), high = value_of(inner.substr(dash + 1), f, text);
            if (low > high) bad(text, f, "has an R whose range runs backwards");
            set.random = static_cast<int>(out.randoms_.size());
            out.randoms_.push_back({static_cast<Field>(f), low, high});
            continue;
        }
        const auto& b = kBounds[f];
        size_t from = 0;
        while (from <= part.size()) {
            auto comma = part.find(',', from);
            if (comma == std::string_view::npos) comma = part.size();
            const auto item = part.substr(from, comma - from);
            from = comma + 1;
            if (item.empty()) bad(text, f, "has an empty list item");
            std::string_view base = item;
            int step = 1;
            const auto slash = item.find('/');
            const bool has_step = slash != std::string_view::npos;
            if (has_step) {
                base = item.substr(0, slash);
                const auto step_text = item.substr(slash + 1);
                const auto [end, ec] = std::from_chars(step_text.data(), step_text.data() + step_text.size(), step);
                if (ec != std::errc{} || end != step_text.data() + step_text.size() || step <= 0)
                    bad(text, f, "has a step that is not a positive number");
            }
            std::vector<int> values;  // the range in its own order; a wrapping range runs past the top to the bottom
            if (base == "*" || base == "?") {
                for (int v = b.low; v <= b.high; ++v) values.push_back(v);
            } else if (const auto dash = base.find('-'); dash != std::string_view::npos) {
                const int low = value_of(base.substr(0, dash), f, text), high = value_of(base.substr(dash + 1), f, text);
                if (low <= high) {
                    for (int v = low; v <= high; ++v) values.push_back(v);
                } else {
                    for (int v = low; v <= b.high; ++v) values.push_back(v);
                    for (int v = b.low; v <= high; ++v) values.push_back(v);
                }
            } else {
                const int v = value_of(base, f, text);
                if (has_step)
                    for (int w = v; w <= b.high; ++w) values.push_back(w);
                else
                    values.push_back(v);
            }
            for (size_t k = 0; k < values.size(); k += static_cast<size_t>(step)) {
                if (f == Year) set.years.insert(values[k]);
                else set.bits |= uint64_t{1} << values[k];
            }
        }
    }
    if (!out.randoms_.empty()) {
        // The coarsest R field sets the period; a day of week counts as coarser than an hour, finer than a month.
        const auto rank = [](Field f) {
            switch (f) {
            case Second: return 0;
            case Minute: return 1;
            case Hour: return 2;
            case DayOfWeek: return 3;
            case DayOfMonth: return 4;
            case Month: return 5;
            default: return 6;
            }
        };
        Field coarsest = out.randoms_.front().field;
        for (const auto& r : out.randoms_)
            if (rank(r.field) > rank(coarsest)) coarsest = r.field;
        switch (coarsest) {
        case Second: out.period_ = Minute; break;
        case Minute: out.period_ = Hour; break;
        case Hour: out.period_ = DayOfMonth; break;
        case DayOfWeek: out.period_ = DayOfWeek; break;
        case DayOfMonth: out.period_ = Month; break;
        default: out.period_ = Year; break;
        }
    }
    return out;
}

int64_t CronSchedule::period_of(int64_t civil) const {
    if (!period_) return 0;
    switch (*period_) {
    case Minute: return floor_div(civil, 60);
    case Hour: return floor_div(civil, 3600);
    case DayOfMonth: return floor_div(civil, 86400);
    case DayOfWeek: return floor_div(floor_div(civil, 86400) + 4, 7);
    case Month: {
        const auto t = civil_from_seconds(civil);
        return (static_cast<int64_t>(t.year) - 1970) * 12 + (t.month - 1);
    }
    default: return civil_from_seconds(civil).year;
    }
}

int64_t CronSchedule::period_start(int64_t period) const {
    if (!period_) return std::numeric_limits<int64_t>::min() / 4;
    switch (*period_) {
    case Minute: return period * 60;
    case Hour: return period * 3600;
    case DayOfMonth: return period * 86400;
    case DayOfWeek: return (period * 7 - 4) * 86400;
    case Month: {
        const int64_t year = 1970 + floor_div(period, 12);
        const int month = static_cast<int>(period - floor_div(period, 12) * 12) + 1;
        return days_from_civil(static_cast<int>(year), month, 1) * 86400;
    }
    default: return days_from_civil(static_cast<int>(period), 1, 1) * 86400;
    }
}

bool CronSchedule::day_matches(int64_t days, const std::vector<int>& draw) const {
    const auto t = civil_from_seconds(days * 86400);
    // Both day fields restricted (Quartz refuses that): both must hold.
    return fields_[Year].allows(t.year, draw) && fields_[Month].allows(t.month, draw) &&
           fields_[DayOfMonth].allows(t.day, draw) && fields_[DayOfWeek].allows(day_of_week(days), draw);
}

bool CronSchedule::matches(int64_t civil, const std::vector<int>& draw) const {
    const auto t = civil_from_seconds(civil);
    return day_matches(floor_div(civil, 86400), draw) && fields_[Hour].allows(t.hour, draw) &&
           fields_[Minute].allows(t.minute, draw) && fields_[Second].allows(t.second, draw);
}

std::optional<int64_t> CronSchedule::next(int64_t after, int64_t before, const std::vector<int>& draw) const {
    const int64_t t = after + 1;
    if (t >= before) return std::nullopt;
    const int64_t last_day = floor_div(before - 1, 86400);
    for (int64_t day = floor_div(t, 86400); day <= last_day; ++day) {
        if (!day_matches(day, draw)) continue;
        const int64_t base = day * 86400;
        int low_h = 0, low_m = 0, low_s = 0;
        if (base < t) {
            const int64_t tod = t - base;
            low_h = static_cast<int>(tod / 3600);
            low_m = static_cast<int>(tod % 3600 / 60);
            low_s = static_cast<int>(tod % 60);
        }
        for (int h = low_h; h < 24; ++h) {
            if (!fields_[Hour].allows(h, draw)) continue;
            for (int m = h == low_h ? low_m : 0; m < 60; ++m) {
                if (!fields_[Minute].allows(m, draw)) continue;
                for (int s = (h == low_h && m == low_m) ? low_s : 0; s < 60; ++s) {
                    if (!fields_[Second].allows(s, draw)) continue;
                    const int64_t at = base + h * 3600 + m * 60 + s;
                    if (at >= before) return std::nullopt;
                    return at;
                }
            }
        }
    }
    return std::nullopt;
}

std::vector<int> draw_randoms(const CronSchedule& cron, uint64_t seed, std::string_view slot, int64_t period) {
    uint64_t h = mix(seed);
    for (const char c : slot) h = mix(h ^ static_cast<uint8_t>(c));
    h = mix(h ^ static_cast<uint64_t>(period));
    std::vector<int> out;
    for (size_t i = 0; i < cron.randoms().size(); ++i) {
        const auto& r = cron.randoms()[i];
        const uint64_t span = static_cast<uint64_t>(r.high - r.low) + 1;
        out.push_back(r.low + static_cast<int>(mix(h + (i + 1) * 0x632be59bd9b4e019ULL) % span));
    }
    return out;
}

}  // namespace aoc::dynamic_events
