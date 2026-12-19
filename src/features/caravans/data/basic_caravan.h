#pragma once
// ============================================================================
//  features/caravans/data/basic_caravan.h
//
//  The Basic caravan: the vehicle record `Caravan_Basic`, which is what a character is sold at the Caravan Master and
//  the only wagon any capture shows (docs/caravans-rules.md section 1.1). This is what a GM-spawned wagon is made
//  of until a CaravanCatalog reads the vehicle templates out of the client's own data (docs/caravans.md section 4,
//  `data/`): its record, its six base parts and the eleven stats a bystander reads, each with where it comes from.
//
//  Nothing here is chosen by this server but one thing: the Mana of the wagon a GM spawns (`gm_stats`, docs/caravans.md M7.7d). The
//  values are what the three retail wagon opens carry, which test_caravan_open_codec rebuilds bit for bit; a wagon of another template
//  (Oak, Zinc, ...) has other parts and other numbers and is not described here.
// ============================================================================
#include "features/caravans/wire/caravan_open_codec.h"
#include "protocol/wire/stat_int32_delta.h"

#include <array>
#include <cstdint>
#include <vector>

namespace aoc::net {

struct BasicCaravan {
    /// Caravan_Basic, the vehicle template (CacheDB t337): the open's CaravanBaseGuid
    /// (docs/caravans-actor.md 2.4 row 12) and CaravanConstants' DefaultVehicleId
    /// (docs/caravans-rules.md section 1.1).
    static constexpr uint64_t kRecord = 0x5429e4f1fd0e05c0ULL;
    /// EAoCStabledVehicleType::Caravan: 1 in every open (docs/caravans-actor.md 2.4 row 12; the type is two bits,
    /// client type layout).
    static constexpr uint8_t kStabledVehicleType = 1;

    /// One of the six base parts: the slot it sits in and its item record (design/item-definitions.json names
    /// each: Caravan_Chassis_Basic, Caravan_Carriage_Basic, Caravan_Wheels_Basic, Caravan_BeastOfBurden_Harness,
    /// BeastOfBurden_Basic, Caravan_Armor_Basic). `bIsBaseComponent` is 1 on all six.
    struct Part {
        aoc::protocol::emit::CaravanSlot slot;
        uint64_t record;
    };
    /// The six parts in retail's order, which is not the slots' order: Harness (46) comes before BeastOfBurden (45).
    /// docs/caravans-actor.md 2.4 row 12; the template's own list is caravans-rules.md section 1.1 and the
    /// purchase's 235 shows the same six (caravans-rules.md section 1.3).
    static constexpr std::array<Part, 6> kParts = {{
        {aoc::protocol::emit::CaravanSlot::Chassis, 0x5429e4f1fd6d05c1ULL},
        {aoc::protocol::emit::CaravanSlot::Carriage, 0x5429e4f218c8009cULL},
        {aoc::protocol::emit::CaravanSlot::Wheels, 0x5429e4f217980099ULL},
        {aoc::protocol::emit::CaravanSlot::Harness, 0x5429e807cb3a0007ULL},
        {aoc::protocol::emit::CaravanSlot::BeastOfBurden, 0x5429e4f21961009fULL},
        {aoc::protocol::emit::CaravanSlot::Armor, 0x5429e4f219fb00a2ULL},
    }};
    /// Quantity and quality of every part's item instance: 1 and 1 in all three opens (the decode of each
    /// CaravanComponents entry, docs/caravans-actor.md 2.4 row 12), and the items' own `default_quality` is 1
    /// (design/item-definitions.json). Enchantment, tempering and durability are 0.
    static constexpr uint32_t kPartQuantity = 1, kPartQuality = 1;

    /// The crate store of a Basic caravan: three crates in one row (docs/caravans-rules.md 2.3, docs/caravans.md M7.3). The rule is the
    /// chassis' Caravan_CapacityWidth times the carriage's Caravan_CapacityHeight, 3 x 1 for Caravan_Basic, and the container proves it: the
    /// vehicle's FItemStorageData is MaximumItems 3 with Dimension 3.0 x 1.0 in the window of L__Equip_Crate_onto_Wagon pkt56
    /// (design generator), in the purchase (pkt305) and in the turn-in (pkt841). The sheet's own
    /// 4 x 2 below (`kOwnerStats`) is the part's value plus the stat's base 1, and does not say how big the store is.
    static constexpr uint16_t kCrateStoreWidth = 3, kCrateStoreHeight = 1;

    /// The eleven values of StatRepInt32EveryoneProxy, in the order retail sends them (docs/caravans-actor.md 2.4
    /// row 8): Health and MaxHealth 220681, Mana and MaxMana 1, MoveSpeedMult 1, PhysicalPenetration 1,
    /// MagicalPenetration 1, StealthLevel 1, Caravan_MoveSpeed 200.4, Caravan_MoveSpeedWater 200.2 and CharacterType
    /// 3. The same in all three captures (docs/caravans-rules.md section 2.2, "Retail values for a Basic caravan",
    /// which also derives the speeds from the parts: 240 x 0.835 and 120 x 0.835 + 80 x 1.25). MaxHealth is one
    /// more than the parts' health floors add up to (102600 + 66780 + 51300 = 220680), and the 1 is INFERRED, not
    /// proven: MaxHealth's own `value_min` floor of 1, added to the parts' (caravans-rules.md section 2.2,
    /// docs/caravans-kill.md section 7).
    static constexpr aoc::protocol::emit::CaravanStats stats() {
        aoc::protocol::emit::CaravanStats out;
        out.health = 220681.0f;
        out.max_health = 220681.0f;
        out.mana = 1.0f;
        out.max_mana = 1.0f;
        out.move_speed_mult = 1.0f;
        out.physical_penetration = 1.0f;
        out.magical_penetration = 1.0f;
        out.stealth_level = 1.0f;
        out.caravan_move_speed = kMoveSpeed;
        out.caravan_move_speed_water = 200.2f;
        out.character_type = 3.0f;
        return out;
    }

    /// The sheet of a wagon a GM puts into the world (`!caravan`, CaravanService::spawn): retail's Basic sheet above with ONE departure -- Mana and
    /// MaxMana, items 22 and 6 of the open's public array, are the boost's cost (`kBoostManaCost`, 50) where retail's are 1 and 1. A GM convenience
    /// (docs/caravans.md M7.7d, the probe of "I'm not seeing that in the UI"): the boost costs 50 Mana and a wagon with 1 of them could not pay it,
    /// so the client has a reason to hide, dim or refuse its slot; with 50 it has none. It is NOT retail's: retail's wagon holds 1 of 1 because
    /// MaxMana's stat has a floor of 1 and a base read from Mentality, which a wagon has none of (design/stat-definitions.json), and where a wagon that
    /// can boost gets its mana in retail -- the utility components, which are not built -- is not in any file here. `stats()` and the open codec
    /// stay retail's, so that the three retail opens are rebuilt bit for bit. The boost deducts its cost from this Mana; nothing refills it while the
    /// wagon stands (Mana's `on_spawn` is `set_max`: a wagon that stands again holds 50 again).
    static constexpr aoc::protocol::emit::CaravanStats gm_stats() {
        auto out = stats();
        out.mana = static_cast<float>(kBoostManaCost);
        out.max_mana = static_cast<float>(kBoostManaCost);
        return out;
    }

    // ---- driving (docs/caravans.md, "M7.2 as built"; docs/caravans-driving.md sections 6 and 7) -------------------------

    /// What the wagon does while a driver holds its keys, in the units the client predicts with and the server's heading
    /// model (CaravanDrive) integrates: the stats Caravan_MoveSpeed (above, 240 x Caravan_MoveSpeedBase 0.835 off road),
    /// Caravan_TurnRate (25 x Caravan_TurnRateBase 1.0) and Caravan_Acceleration (100 x Caravan_AccelerationBase 1.0).
    /// Measured on the wire and equal to them (caravans-driving.md 7.4): 200.4 cm/s forward and half that backward (Caravan_MoveSpeedBackwards = 0.5 x Caravan_MoveSpeed,
    /// stat-definitions.json:18066: the server applies neither speed, the client predicts with them), 25.0
    /// degrees a second whenever an input to the side is held at any speed, 100 cm/s^2 -- the formulas are in 7.2.
    static constexpr float kMoveSpeed = 200.4f;        // cm/s forward
    static constexpr float kTurnRate = 25.0f;          // degrees/s
    static constexpr float kAcceleration = 100.0f;     // cm/s^2

    /// The ArrayReplicationKeys the driver's two owner-only stat arrays carry at the first mount-up, each whole against
    /// base 0: 154 for StatRepInt32Owner and 145 for StatRepInt32OwnerProxy in both retail sessions (L__Wagon_Mount
    /// pkt430, A__ RIDE pkt470). The server sends the first array only (the ride's wagon sheet); the second's 145 is the captures' alone, held by test_caravan_ride_codec.
    static constexpr uint32_t kOwnerStatsArrayKey = 154;

    /// The Caravan stats of StatRepInt32Owner the driver's client predicts with -- the first live probe sends these and NOT
    /// retail's whole sheet of 122 items (nor the 96 of StatRepInt32OwnerProxy): the eighteen caravan items that sheet
    /// ends with, each with its ReplicationID and record as retail's pkt430 carries them (decoded with
    /// design generator; names from design/stat-definitions.json), in retail's order. The values are
    /// the same wagon's: the ratings 100 are what the Basic parts add up to (Caravan_Wheels_Basic 50 + BeastOfBurden_Basic
    /// 50, Caravan_MoveSpeedRoadRating 100 from the wheels, AccelerationBaseRating 100 from the beast;
    /// design/item-definitions.json), the bases follow from them (caravans-driving.md 7.2: 1.67 x 100 / 200 = 0.835, the
    /// water 2.5 x 100 / 200 = 1.25, the acceleration and turn bases 2 x 100 / 200 = 1) and the three results are what the
    /// client moves with: Caravan_Acceleration 100, Caravan_TurnRate 25 (Caravan_MoveSpeed is in the open's own array).
    /// Capacity and utility are retail's too -- 4 x 2 and 2 slots -- though the crate store of that wagon is 3 x 1
    /// (purchase pkt305, caravans-rules.md 2.3): the stat is the part's value plus the stat's own base 1, and it does not
    /// say how big the store is. caravans.md M7.3 sets the store from the container, not from these.
    ///
    /// What a missing stat costs is what the probe is for: adding one is a line here.
    static constexpr std::array<aoc::wire::StatArrayItem, 18> kOwnerStats = {{
        {140, 0x637276b7569eULL, 0.835f},        // Caravan_MoveSpeedBase
        {117, 0x5429e5034fdf0102ULL, 1.0f},      // Caravan_MoveSpeedBaseMod
        {142, 0x5429e579e269004bULL, 0.835f},    // Caravan_MoveSpeedRoad
        {244, 0x5429e579e253004aULL, 0.0f},      // Caravan_MoveSpeedRoadMod (0.0 with no road under the wagon)
        {150, 0x5429e4d4c9c6000eULL, 1.0f},      // Caravan_AccelerationBase
        {147, 0x5429e4d4ca250013ULL, 1.0f},      // Caravan_TurnRateBase
        {123, 0x5429e4d4e6080001ULL, 4.0f},      // Caravan_CapacityWidth
        {125, 0x5429e4d4e5e90000ULL, 2.0f},      // Caravan_CapacityHeight
        {127, 0x5429e4d4da3f0004ULL, 2.0f},      // Caravan_UtilitySlots
        {141, 0x5429e6f2d8ff1201ULL, 100.0f},    // Caravan_MoveSpeedBaseRating
        {143, 0x5429e6f303335172ULL, 100.0f},    // Caravan_MoveSpeedRoadRating
        {151, 0x5429e6f2d9181246ULL, 100.0f},    // Caravan_AccelerationBaseRating
        {148, 0x5429e6f2d926126bULL, 100.0f},    // Caravan_TurnRateBaseRating
        {144, 0x5429e6f430a36ca6ULL, 1.25f},     // Caravan_MoveSpeedWaterBase
        {145, 0x5429e6f430ce6ca7ULL, 100.0f},    // Caravan_MoveSpeedWaterBaseRating
        {135, 0x5429e6f44c1d05deULL, 1.0f},      // Caravan_MoveSpeedWaterMod
        {149, 0x5429e6f459a00688ULL, kAcceleration},  // Caravan_Acceleration
        {146, 0x5429e6f457250610ULL, kTurnRate},      // Caravan_TurnRate
    }};
    static std::vector<aoc::wire::StatArrayItem> owner_stats() {
        return std::vector<aoc::wire::StatArrayItem>(kOwnerStats.begin(), kOwnerStats.end());
    }

    // ---- the speed boost (docs/caravans.md, "M7.7d as built"; docs/caravans-rules.md 2.2) ----------------------------------------------

    /// What `Caravan_SpeedBoost` (0x5429e50b29e10500, the sixth ability of the vehicle bar, which every beast of burden grants:
    /// design/weapon-attack-abilities.json) does: a buff, effect 0x5429e50b29e10502, `duration` 15 and two stat mods
    /// (design/ability-effects.json:1113-1130, design/effect-records.json:6173 and the magnitudes at :91643 and :94694) --
    ///
    ///   +1.5 on Caravan_MoveSpeedBaseMod (0x5429e5034fdf0102, the magnitude `Caravan_SpeedBoost`), and
    ///   +500 on Caravan_AccelerationBase (0x5429e4d4c9c6000e, the magnitude `Caravan_Acceleration` -- named for the stat it is meant to
    ///        change, but its `stat` is Caravan_AccelerationBase: design/effect-records.json:94939, and the ability's own stat_mod lists the
    ///        record 0x5429e4d4c9c6000e, which is the base in this sheet's id 150 and not Caravan_Acceleration, 0x5429e6f459a00688).
    ///
    /// Both stats have `multiply_stat_mods` false (design/stat-definitions.json:18130 and :17821), so a mod ADDS to the stat. That is what the
    /// data says; that the client's own sheet adds it the same way is an inference (no capture holds a boost).
    static constexpr double kBoostSeconds = 15.0;
    static constexpr double kBoostMoveSpeedBaseMod = 1.5, kBoostAccelerationBase = 500.0;
    /// The ability's one cost, 50 Mana (design/ability-definitions.json:5799-5806, Mana 0x634d48455678). CHARGED: the boost is refused when the wagon's
    /// public Mana is below it, and deducts it from that Mana when it starts (CaravanService::start_boost). The Mana the client checks the cost against
    /// is that same public Mana: retail's Basic wagon holds 1 of 1 in all three opens, which could not pay it, and a wagon a GM spawns holds 50 of 50
    /// (`gm_stats`) so that it can.
    static constexpr double kBoostManaCost = 50.0;

    /// The inputs of the speed formulas, as the sheet above holds them at rest: Caravan_MoveSpeedBase 0.835, Caravan_MoveSpeedRoad 0.835,
    /// Caravan_MoveSpeedRoadMod 0 (no road under the wagon), Caravan_MoveSpeedWaterBase 1.25, Caravan_MoveSpeedWaterMod 1, and the two the boost
    /// adds to: Caravan_MoveSpeedBaseMod 1 and Caravan_AccelerationBase 1.
    static constexpr double kMoveSpeedBase = 0.835, kMoveSpeedRoad = 0.835, kMoveSpeedRoadMod = 0.0, kMoveSpeedWaterBase = 1.25,
                            kMoveSpeedWaterMod = 1.0, kMoveSpeedBaseMod = 1.0, kAccelerationBase = 1.0;

    /// The values the formulas of design/stat-definitions.json give for a wagon not in combat -- Caravan_MoveSpeed (:18032) is 240 x Base x BaseMod
    /// + 160 x Road x RoadMod, Caravan_MoveSpeedWater (:18260) 120 x Base x BaseMod + 80 x WaterBase x WaterMod, Caravan_Acceleration (:17785)
    /// 100 x AccelerationBase -- and the two inputs the boost changes.
    struct Speeds {
        float move_speed = 0;           // Caravan_MoveSpeed: the open's public array, item 19
        float move_speed_water = 0;     // Caravan_MoveSpeedWater: the open's public array, item 20
        float move_speed_base_mod = 0;  // Caravan_MoveSpeedBaseMod: the driver's owner array, item 117
        float acceleration_base = 0;    // Caravan_AccelerationBase: the driver's owner array, item 150
        float acceleration = 0;         // Caravan_Acceleration: the driver's owner array, item 149
        float move_speed_road_mod = 0;  // Caravan_MoveSpeedRoadMod: captured owner item 244
        bool operator==(const Speeds&) const = default;
    };
    /// The speeds with `base_mod_added` on Caravan_MoveSpeedBaseMod and `acceleration_base_added` on Caravan_AccelerationBase, each added to the
    /// sheet's own value. At rest (0, 0) they are the sheet's 200.4, 200.2, 1, 1 and 100, to the bit (test_caravan_boost_codec); boosted, 501,
    /// 350.5, 2.5, 501 and 50100.
    static constexpr Speeds speeds(double base_mod_added = 0.0, double acceleration_base_added = 0.0, double road_mod = kMoveSpeedRoadMod) {
        const double base_mod = kMoveSpeedBaseMod + base_mod_added;
        const double acceleration_base = kAccelerationBase + acceleration_base_added;
        Speeds out;
        out.move_speed = static_cast<float>(240.0 * kMoveSpeedBase * base_mod + 160.0 * kMoveSpeedRoad * road_mod);
        out.move_speed_water = static_cast<float>(120.0 * kMoveSpeedBase * base_mod + 80.0 * kMoveSpeedWaterBase * kMoveSpeedWaterMod);
        out.move_speed_base_mod = static_cast<float>(base_mod);
        out.acceleration_base = static_cast<float>(acceleration_base);
        out.acceleration = static_cast<float>(100.0 * acceleration_base);
        out.move_speed_road_mod = static_cast<float>(road_mod);
        return out;
    }
    static constexpr Speeds boosted(double road_mod = kMoveSpeedRoadMod) { return speeds(kBoostMoveSpeedBaseMod, kBoostAccelerationBase, road_mod); }

    // The captured sheet's ReplicationID, not its ordinal row number. See kOwnerStats above.
    static constexpr uint32_t kMoveSpeedRoadModItem = 244;
    static aoc::wire::StatArrayItem road_speed_item(float value) {
        for (const auto& row : kOwnerStats)
            if (row.replication_id == kMoveSpeedRoadModItem) return {row.replication_id, row.record, value};
        return {};
    }
    static std::vector<aoc::wire::StatArrayItem> owner_stats(const Speeds& values) {
        auto out = owner_stats();
        for (auto& row : out) {
            if (row.replication_id == kMoveSpeedRoadModItem) row.value = values.move_speed_road_mod;
            else if (row.replication_id == kMoveSpeedBaseModItem) row.value = values.move_speed_base_mod;
            else if (row.replication_id == kAccelerationBaseItem) row.value = values.acceleration_base;
            else if (row.replication_id == kAccelerationItem) row.value = values.acceleration;
        }
        return out;
    }

    /// The ReplicationIDs, in kOwnerStats, of the three owner-only items the boost changes.
    static constexpr uint32_t kMoveSpeedBaseModItem = 117, kAccelerationBaseItem = 150, kAccelerationItem = 149;

    /// The items of the open's public array (StatRepInt32EveryoneProxy) that `speeds` changes: Caravan_MoveSpeed and Caravan_MoveSpeedWater, each
    /// with the ReplicationID and record the open writes it with (CaravanOpenCodec::kMoveSpeedStat, kMoveSpeedWaterStat).
    static std::vector<aoc::wire::StatArrayItem> public_speed_items(const Speeds& speeds) {
        using Open = aoc::protocol::emit::CaravanOpenCodec;
        return {{Open::kMoveSpeedStat.replication_id, Open::kMoveSpeedStat.record, speeds.move_speed},
                {Open::kMoveSpeedWaterStat.replication_id, Open::kMoveSpeedWaterStat.record, speeds.move_speed_water}};
    }
    /// The open's public Mana item (CaravanOpenCodec::kManaStat) holding `mana`: what the boost's charge changes.
    static aoc::wire::StatArrayItem mana_item(float mana) { return {aoc::protocol::emit::CaravanOpenCodec::kManaStat.replication_id, aoc::protocol::emit::CaravanOpenCodec::kManaStat.record, mana}; }

    /// The items of the driver's owner array (StatRepInt32Owner) that `speeds` changes, each with the ReplicationID and record of its row in
    /// kOwnerStats, in that table's order: Caravan_MoveSpeedBaseMod (117), Caravan_AccelerationBase (150) and Caravan_Acceleration (149).
    static std::vector<aoc::wire::StatArrayItem> owner_speed_items(const Speeds& speeds) {
        std::vector<aoc::wire::StatArrayItem> out;
        for (const auto& row : kOwnerStats) {
            if (row.replication_id == kMoveSpeedBaseModItem) out.push_back({row.replication_id, row.record, speeds.move_speed_base_mod});
            else if (row.replication_id == kAccelerationBaseItem) out.push_back({row.replication_id, row.record, speeds.acceleration_base});
            else if (row.replication_id == kAccelerationItem) out.push_back({row.replication_id, row.record, speeds.acceleration});
        }
        return out;
    }
};

}  // namespace aoc::net
