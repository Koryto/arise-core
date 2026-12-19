// Holds the bodies moved out of wire_journal.h.
// The header's own file comment explains the thing.
#include "net/connection/wire_journal.h"

#include "config/dev_settings.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <string_view>

namespace aoc::net {

WireJournal::WireJournal() {
    const std::string path = aoc::config::dev_settings::text("AOC_WIRE_JOURNAL");
    if (!path.empty()) file_ = std::fopen(path.c_str(), "w");
}

void WireJournal::record(std::string_view label, const uint8_t* data, size_t bits) {
    if (!file_) return;
    std::lock_guard<std::mutex> held(lock_);
    const auto now = std::chrono::system_clock::now();
    const auto micros = std::chrono::duration_cast<std::chrono::microseconds>(
        now.time_since_epoch()).count();
    std::string hex;
    hex.reserve((bits + 7) / 8 * 2);
    static constexpr char kDigits[] = "0123456789abcdef";
    for (size_t byte = 0; byte < (bits + 7) / 8; ++byte) {
        hex.push_back(kDigits[data[byte] >> 4]);
        hex.push_back(kDigits[data[byte] & 0xF]);
    }
    std::fprintf(file_, "{\"us\":%lld,\"label\":\"%.*s\",\"bits\":%zu,\"hex\":\"%s\"}\n",
                 static_cast<long long>(micros),
                 static_cast<int>(label.size()), label.data(), bits, hex.c_str());
    std::fflush(file_);
}

}  // namespace aoc::net
