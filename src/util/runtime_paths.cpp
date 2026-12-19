// Holds the bodies moved out of runtime_paths.h plus process-wide config-overlay resolution.
// The header's own file comment explains the thing.
#include "util/runtime_paths.h"

#include <mutex>
#include <string>

namespace aoc::util {

namespace {

std::mutex& overlay_mutex() {
    static std::mutex m;
    return m;
}

std::vector<std::filesystem::path>& overlay_storage() {
    static std::vector<std::filesystem::path> dirs;
    return dirs;
}

std::filesystem::path strip_leading_config_prefix(const std::filesystem::path& path) {
    auto it = path.begin();
    if (it != path.end() && *it == "config") {
        std::filesystem::path stripped;
        ++it;
        for (; it != path.end(); ++it) stripped /= *it;
        if (!stripped.empty()) return stripped;
    }
    return path;
}

}  // namespace

std::filesystem::path executable_directory() {
#ifdef _WIN32
    char buffer[MAX_PATH]{};
    if (::GetModuleFileNameA(nullptr, buffer, MAX_PATH) == 0) return {};
#else
    char buffer[PATH_MAX]{};
    const auto length = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (length <= 0) return {};
    buffer[length] = '\0';
#endif
    return std::filesystem::path(buffer).parent_path();
}

std::filesystem::path resolve_runtime_directory(const std::filesystem::path& name) {
    std::error_code error;
    if (name.is_absolute() || std::filesystem::is_directory(name, error)) return name;
    const auto beside_executable = executable_directory() / name;
    if (std::filesystem::is_directory(beside_executable, error)) return beside_executable;
    return name;
}

std::vector<std::filesystem::path> parse_config_overlay_env(std::string_view raw) {
#ifdef _WIN32
    constexpr char kSep = ';';
#else
    constexpr char kSep = ':';
#endif
    std::vector<std::filesystem::path> out;
    size_t start = 0;
    while (start <= raw.size()) {
        const size_t sep = raw.find(kSep, start);
        const std::string_view part =
            (sep == std::string_view::npos) ? raw.substr(start) : raw.substr(start, sep - start);
        if (!part.empty()) out.emplace_back(std::string(part));
        if (sep == std::string_view::npos) break;
        start = sep + 1;
    }
    return out;
}

void set_config_overlays(std::vector<std::filesystem::path> directories) {
    std::vector<std::filesystem::path> resolved;
    resolved.reserve(directories.size());
    for (auto& dir : directories) {
        if (dir.empty()) continue;
        resolved.push_back(resolve_runtime_directory(dir));
    }
    std::lock_guard<std::mutex> lock(overlay_mutex());
    overlay_storage() = std::move(resolved);
}

std::vector<std::filesystem::path> config_overlays() {
    std::lock_guard<std::mutex> lock(overlay_mutex());
    return overlay_storage();
}

std::filesystem::path resolve_config_file(const std::filesystem::path& relative_path,
                                          const std::filesystem::path& base_config_dir) {
    if (relative_path.empty() || relative_path.is_absolute()) return relative_path;
    const auto normalized = strip_leading_config_prefix(relative_path);
    const auto overlays = config_overlays();
    std::error_code ec;
    for (auto it = overlays.rbegin(); it != overlays.rend(); ++it) {
        const auto candidate = *it / normalized;
        if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
    }
    const auto base = base_config_dir.empty() ? resolve_runtime_directory("config") : base_config_dir;
    return base / normalized;
}

std::vector<std::filesystem::path> resolve_config_files(const std::filesystem::path& relative_path,
                                                        const std::filesystem::path& base_config_dir) {
    std::vector<std::filesystem::path> result;
    if (relative_path.empty()) return result;
    std::error_code ec;
    if (relative_path.is_absolute()) {
        if (std::filesystem::is_regular_file(relative_path, ec)) result.push_back(relative_path);
        return result;
    }
    const auto normalized = strip_leading_config_prefix(relative_path);
    const auto append_if_present = [&](const std::filesystem::path& candidate) {
        if (!std::filesystem::is_regular_file(candidate, ec)) return;
        const auto norm = candidate.lexically_normal();
        for (const auto& existing : result)
            if (existing.lexically_normal() == norm) return;
        result.push_back(candidate);
    };
    const auto base = base_config_dir.empty() ? resolve_runtime_directory("config") : base_config_dir;
    append_if_present(base / normalized);
    for (const auto& overlay : config_overlays()) append_if_present(overlay / normalized);
    return result;
}

}  // namespace aoc::util
