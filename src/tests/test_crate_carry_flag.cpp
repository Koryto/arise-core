// bRemovePVPOptInProtection while a crate is on the back
// (protocol/emit/crate_carry_flag_codec.h).
//
// Retail's pickup (docs/trading.md, core_flows.json) sets stats handle 3
// to 1 and adds Player_CrateEquipped_Effect for that Common crate. The other-player layout reads
// that field as 18 stream bits. This is not bInCombat and not bPvPForceFlag.
// The heartbeat call is pinned by reading the source, the same way
// test_class_pass_pins pins a sender that needs a live database.
#include "protocol/emit/crate_carry_flag_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include "tests/source_pins.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::CrateCarryFlagCodec;

namespace {

std::vector<uint8_t> bytes(const BunchWriter& writer) {
    return std::vector<uint8_t>(writer.data(), writer.data() + (writer.bit_pos() + 7) / 8);
}

void expect_properties(bool carrying) {
    const auto body = CrateCarryFlagCodec::properties(carrying);
    assert(body.bit_pos() == 18);
    const auto raw = bytes(body);
    size_t at = 0;
    const uint8_t* data = raw.data();
    const size_t len = raw.size();
    assert(::ue5::read_bits(data, len, at, 1) == 0);  // checksums off
    assert(::ue5::read_sip(data, len, at) == CrateCarryFlagCodec::kRemoveOptInProtection);
    assert(::ue5::read_bits(data, len, at, 1) == (carrying ? 1u : 0u));
    assert(::ue5::read_sip(data, len, at) == 0);
    assert(at == 18);
}

}  // namespace

int main() {
    expect_properties(true);
    expect_properties(false);
    // Handle 3 is one SIP byte, same 18-bit stream the other-player layout
    // counts for this field. A combat-info bool (handle 16 or 14) is a
    // different stream and must not be what a crate sends.
    assert(CrateCarryFlagCodec::kRemoveOptInProtection == 3);
    assert(CrateCarryFlagCodec::kRemoveOptInProtection != 16);
    assert(CrateCarryFlagCodec::kRemoveOptInProtection != 14);
    assert(CrateCarryFlagCodec::kCrateEquippedEffect == 0x5429e87a6919000eULL);

    const auto on = CrateCarryFlagCodec::owner_block(1000 + 19, true);
    const auto off = CrateCarryFlagCodec::owner_block(1000 + 19, false);
    assert(on.bit_pos() > 18);
    assert(off.bit_pos() == on.bit_pos());
    assert(bytes(on) != bytes(off));

    const std::filesystem::path root = AOC_REPO_ROOT;
    using namespace source_pins;
    const auto server = without_comments(read_source(root / "src/net/game_server/game_server.cpp"));
    const auto heartbeat = server.find("step(\"replicate_crate_carry\"");
    pin(heartbeat != std::string::npos, "the heartbeat steps replicate_crate_carry");
    const auto sender = server.find("void GameServer::replicate_crate_carry(");
    pin(sender != std::string::npos, "replicate_crate_carry is defined");
    pin(heartbeat < sender, "the heartbeat step stands before the sender's definition");
    const auto body = between(server, "void GameServer::replicate_crate_carry(", "\nvoid GameServer::", "the crate carry sender");
    pin(has(body, "CrateCarryFlagCodec::owner_block"), "the sender writes the owner block");
    pin(has(body, "cargo_hold"), "the sender reads the cargo hold");
    pin(has(body, "cargo_hold->quality"), "the Encumbered icon reads the carried crate's quality");
    pin(has(body, "has_equipped_effect"), "the icon reads the item's actual equipped effect and rarity gate");
    pin(has(body, "kCrateEquippedEffect"), "the sender sends the Encumbered effect");
    pin(has(body, "effect, 0.0, true)"), "the Encumbered effect is shown with no clock, endless");
    // The icon follows the slot's item and rarity. show_effect marks follows, which the next
    // expire would take off because the engine does not hold this effect.
    pin(has(body, "follows = false"), "the Encumbered icon is not marked follows");
    pin(!has(body, "kInCombat"), "carrying a crate does not touch combat state (kInCombat)");
    pin(!has(body, "bPvPForceFlag"), "carrying a crate does not touch the PvP flag");
    pin(!has(body, "bInCombat"), "carrying a crate does not touch combat state (bInCombat)");

    std::cout << "crate carry: handle 3 is 18 bits on and off, and the heartbeat sends it with the Encumbered effect\n";
    return 0;
}
