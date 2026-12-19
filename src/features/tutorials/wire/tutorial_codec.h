#pragma once
// UFTUEComponent: docs/tutorials.md, the client registration probe and the live 550-bit report.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::tutorials {

// Our storage/input budget, not a retail limit. A completed tutorial is a positive FirstTimeEvent id.
inline constexpr size_t kMaxCompleted = 1024;

class TutorialCodec {
public:
    // CL439850 class_registration.py: CompletedFTUEs handle 3; Server_RemoveLocaleFTUEs field 4, bound 6.
    static constexpr uint32_t kCompletedHandle = 3, kRemoveField = 4, kFieldBound = 6;
    // fixtures/reference trace: name at bit 355660, checksum at bit 355780; docs/subobject-block-header.md.
    static constexpr const char* kPath = "FTUE Component";
    static constexpr uint32_t kChecksum = 0x32ccd811;
    struct Call {
        bool addressed = false;
        bool by_path = false;
        std::optional<std::vector<int64_t>> completed;
    };
    // pos is just after the content block's two flags. Both physical and declared bit bounds are checked.
    static Call read_call(const uint8_t* data, size_t bytes, size_t pos, size_t end,
                         const aoc::protocol::emit::FIntrepidNetworkGUID& component,
                         const aoc::protocol::emit::FIntrepidNetworkGUID& controller);
    static aoc::protocol::emit::BunchWriter properties(const std::vector<int64_t>& ids);
    static aoc::protocol::emit::BunchWriter block(const aoc::protocol::emit::FIntrepidNetworkGUID& component,
                                                 const std::vector<int64_t>& ids);
    static aoc::protocol::emit::BunchWriter exports(const aoc::protocol::emit::FIntrepidNetworkGUID& component,
                                                   const aoc::protocol::emit::FIntrepidNetworkGUID& controller);
};
}
