#pragma once
// A JSON file that tools outside the process read while the server writes
// it: the edit inboxes' and the GM command inbox's `.result` files and
// server_status.json. Written to `<file>.tmp` first and renamed over `file`,
// so a reader polling it never sees half a file.
#include <filesystem>
#include <nlohmann/json.hpp>

namespace aoc::util {

// Writes `value` (2-space indent, trailing newline) to `file` through
// `<file>.tmp`. The one failure rule: any failure throws std::runtime_error
// naming `file`, after removing the temporary; `file` is then untouched.
// Callers that cannot let a failure through (a status file a busy server
// should not go down over) catch it where they can log it.
void write_json_file(const std::filesystem::path& file, const nlohmann::json& value);

}
