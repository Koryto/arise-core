#pragma once
// Where the server finds a runtime directory it was configured with by name,
// and optional config overlay directories (--config-overlay / AOC_CONFIG_OVERLAYS)
// that override base config/ files without modifying the public core tree.
//
// Both runtime directories — the design records it reads and the character
// data it writes — are given as plain names ("design", "data"). A developer
// starts the server from the repository root, where those names resolve
// against the working directory; a deployment starts it from wherever the
// launcher happens to sit, and there the directories live beside the binary
// (dist/Release/design, copied there by the build). Resolving against both
// keeps one configuration working in both places, instead of a server that
// silently runs without its design data because it was started from the
// wrong directory (docs/design-data-deployment.md).
#include <filesystem>
#include <string_view>
#include <vector>
#ifdef _WIN32
// Guarded the way platform/win_sock_compat.h is: <windows.h>'s `min`/`max`
// macros break every `std::max(...)` included after it (world/npc_walk.h in
// test_npc_emitter), and a target that does not set NOMINMAX itself must not
// have to know that.
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <climits>
#  include <unistd.h>
#endif

namespace aoc::util {

// The directory the running executable sits in; empty when it cannot be read.
std::filesystem::path executable_directory();

// `name` as given when it is absolute or already names a directory, otherwise
// the same name beside the executable when that one does. Neither means the
// name is returned unchanged, so the caller's own error message names the
// directory it was actually configured with.
std::filesystem::path resolve_runtime_directory(const std::filesystem::path& name);

// Parses AOC_CONFIG_OVERLAYS (':'-separated on POSIX, ';'-separated on Windows),
// ignoring empty segments.
std::vector<std::filesystem::path> parse_config_overlay_env(std::string_view raw);

// Registers the ordered config overlay directories for this process (last wins).
// Each relative directory is resolved through resolve_runtime_directory().
void set_config_overlays(std::vector<std::filesystem::path> directories);

// Returns a snapshot of the currently registered config overlay directories (base-to-top order).
std::vector<std::filesystem::path> config_overlays();

// Resolves a file under config/ against registered overlays (highest priority first) and then
// falls back to `base_config_dir` (or resolve_runtime_directory("config") when empty).
//
// - Absolute `relative_path` is returned unchanged (explicit operator override wins).
// - A leading "config" path component (e.g. "config/story-quests.json" or "config/world/foo.json")
//   is stripped so both "story-quests.json" and "config/story-quests.json" match overlays uniformly.
std::filesystem::path resolve_config_file(const std::filesystem::path& relative_path,
                                          const std::filesystem::path& base_config_dir = {});

// Returns every existing regular file matching `relative_path` in base-to-top order
// ([base, overlay_0, overlay_1, ...], deduplicated). Useful for additive/layered configs.
std::vector<std::filesystem::path> resolve_config_files(const std::filesystem::path& relative_path,
                                                        const std::filesystem::path& base_config_dir = {});

}  // namespace aoc::util
