// pg::with_network_bounds (storage/postgres/connection.h): every connection's libpq network bounds are added once, in
// either URL form, where the URL does not name them, so a round trip on a dropped link fails in seconds (#1128). No
// database: the URL is all it changes.
#undef NDEBUG
#include <cassert>
#include <iostream>
#include <string>

#include "storage/postgres/connection.h"

using aoc::storage::pg::with_network_bounds;

namespace {
bool has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }
size_t count(const std::string& text, const char* part) {
    size_t n = 0;
    for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) ++n;
    return n;
}
}  // namespace

int main() {
    const auto keyword = with_network_bounds("host=db dbname=arise");
    assert(keyword.rfind("host=db dbname=arise connect_timeout=5 ", 0) == 0 && has(keyword, " tcp_user_timeout=10000") &&
           has(keyword, " keepalives=1") && has(keyword, " keepalives_count=3"));
    const auto uri = with_network_bounds("postgresql://aoc:pw@127.0.0.1:5432/arise");
    assert(uri.rfind("postgresql://aoc:pw@127.0.0.1:5432/arise?connect_timeout=5&tcp_user_timeout=10000&", 0) == 0);
    const auto query = with_network_bounds("postgres://aoc@db/arise?sslmode=require");
    assert(has(query, "?sslmode=require&connect_timeout=5") && count(query, "?") == 1);
    // A bound the operator set stays theirs, and a key inside another value is not a bound.
    const auto own = with_network_bounds("postgresql://db/arise?tcp_user_timeout=2000&connect_timeout=30");
    assert(count(own, "tcp_user_timeout=") == 1 && has(own, "tcp_user_timeout=2000") && count(own, "connect_timeout=") == 1);
    const auto inner = with_network_bounds("host=db options='-c my_connect_timeout=9'");
    assert(has(inner, " connect_timeout=5"));
    // Applied twice (a Database built from a bounded URL), nothing doubles.
    assert(with_network_bounds(uri) == uri && with_network_bounds(keyword) == keyword);

    // ReconnectCooldown fast-fails repeated reconnects during a brief slow outage (#2031),
    // ignores fast server-side rejections (e.g. datallowconn = false), and resets on recovery.
    {
        using std::chrono::milliseconds;
        using std::chrono::seconds;
        using std::chrono::steady_clock;
        aoc::storage::pg::ReconnectCooldown cd(seconds(2), milliseconds(250));
        const auto t0 = steady_clock::now();
        assert(!cd.cooling_down(t0));
        assert(!cd.note_failure(t0, milliseconds(5), "database is not currently accepting connections"));
        assert(!cd.cooling_down(t0));
        assert(cd.note_failure(t0, milliseconds(300), "No route to host"));
        assert(cd.cooling_down(t0));
        assert(cd.cooling_down(t0 + milliseconds(1999)));
        assert(cd.last_error() == "No route to host");
        assert(!cd.cooling_down(t0 + seconds(2)));
        assert(cd.note_failure(t0 + seconds(3), milliseconds(250), "timeout"));
        assert(cd.cooling_down(t0 + seconds(4)));
        cd.clear();
        assert(!cd.cooling_down(t0 + seconds(4)));
        assert(cd.last_error().empty());
    }

    std::cout << "test_postgres_network_bounds: ok\n";
    return 0;
}
