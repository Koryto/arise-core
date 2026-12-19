#pragma once
// What the batch writers (the drop log, the telemetry) ask of a database error: its first line for the log, and whether the database refused the batch for what is in it.
#include <algorithm>
#include <string>

namespace aoc::storage::pg {

/// A database error's text starts with the server's message and goes on with the whole statement; the log wants the first line.
inline std::string first_line(const char* text) {
    std::string out(text);
    out.resize(std::min(out.find('\n'), out.size()));
    return out;
}

/// Whether a SQLSTATE says the batch itself is wrong: class 22 (data exception) or 23 (integrity constraint violation). Anything else -- 08 and 57P01
/// (the connection, a restart), 57014 (a timeout), 40001 (serialization), 53300 (too many connections), 25006 (read-only), none at all -- is the
/// database's or the network's state and passes.
inline bool refused_for_its_content(const std::string& sqlstate) {
    return sqlstate.size() == 5 && (sqlstate.compare(0, 2, "22") == 0 || sqlstate.compare(0, 2, "23") == 0);
}

}  // namespace aoc::storage::pg
