#pragma once
// Everything the server puts on the ability component's wire, kept so it can
// be read back with the same decoders the captures are read with.
//
// Four protocol faults were found in one evening by holding this server's
// code against a protocol observations -- a montage group name, an RPC parameter's
// presence bit, a field index off by two, an array that only ever grew. Each
// was found separately, cost a restart, and was believed to be the last one.
// What was never done was the obvious thing: read back what this server
// actually sends and lay it beside what retail sends.
//
// That is all this is. Blocks go in as bits, and `wire_journal.py` decodes
// them into the same timeline `attack_timing.py` prints for a capture, so
// the two can be compared line for line instead of field by field.
//
// Off unless `AOC_WIRE_JOURNAL` names a file, because it writes every block
// it is handed and nothing else should pay for that.
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string_view>

namespace aoc::net {

class WireJournal {
public:
    static WireJournal& instance() {
        static WireJournal journal;
        return journal;
    }

    bool enabled() const { return file_ != nullptr; }

    /// One block, as the bits that go on the wire. `label` says what the
    /// server thought it was sending, which is the half a capture cannot say.
    void record(std::string_view label, const uint8_t* data, size_t bits);

private:
    WireJournal();
    ~WireJournal() { if (file_) std::fclose(file_); }
    WireJournal(const WireJournal&) = delete;
    WireJournal& operator=(const WireJournal&) = delete;

    std::FILE* file_ = nullptr;
    std::mutex lock_;
};
}
