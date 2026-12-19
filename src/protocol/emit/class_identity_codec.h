#pragma once
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "world/character.h"
#include <array>
#include <optional>
#include <string_view>

namespace aoc::protocol::emit {
// CL439850 protocol adapter: login archetype IDs are not design-record GUIDs.
// Values come from the client's AoCRecordConstants.DefaultClasses table;
// handles come from the active PlayerCombatInfo RepLayout. See docs/class-identity-replication.md.
class ClassIdentityCodec {
public:
    static std::optional<uint64_t> record_guid(std::string_view name) {
        static constexpr std::array<std::pair<std::string_view, uint64_t>, 8> records{{
            {"Ranger", 0x62cec1ed5678ULL}, {"Bard", 0x62cec20f5679ULL},
            {"Cleric", 0x62cec23a567aULL}, {"Fighter", 0x62cec256567bULL},
            {"Rogue", 0x62cec312567cULL}, {"Summoner", 0x62cec3a3567dULL},
            {"Tank", 0x62cec4a1567eULL}, {"Mage", 0x62cec52c567fULL},
        }};
        for (const auto& [key, guid] : records) if (key == name) return guid;
        return std::nullopt; // Unsupported metadata must not silently select Mage.
    }
    // Live PlayerCombatInfo RepLayout: PrimaryClassId occupies 23-25 and
    // SecondaryClassId 26-28, so bIsUsingRangedWeapon is handle 29.
    static constexpr uint32_t kPrimaryClassId = 23, kUsingRangedWeapon = 29;
    static BunchWriter component(const world::CharacterIdentity& identity, uint64_t guid,
                                 std::optional<bool> using_ranged_weapon = std::nullopt) {
        const auto record = record_guid(identity.class_name);
        if (!record) return BunchWriter{};
        BunchWriter body;
        body.write_bit(0);
        body.write_sip(kPrimaryClassId); body.write_uint64(*record);
        body.write_sip(24); body.write_uint64(0x2b2122875fcee9faULL);
        // Name is an optional design-record lookup hint. Retain the CDO's None;
        // Guid and TypeId identify the record, as verified in GetPrimaryClass.
        if (using_ranged_weapon) { body.write_sip(kUsingRangedWeapon); body.write_bit(*using_ranged_weapon); }
        body.write_sip(0);
        return write_subobject_rep_layout_block({guid, 0, 0}, body);
    }
};
}
