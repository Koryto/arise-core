#pragma once
// config/lawless.json: server-owned lawless-zone tuning overrides (never hand-edited into design/, following
// plots_tuning.h and items_tuning.h).
//
// Retail's ZOI voxel map (design/creature-zones.json, Verra_World_Master_ZOIs) stops Verra_Lawless_Ocean
// (0x5429e80635190000) hard at X = -2,133,504 cm and Y = +1,533,952 cm, even though playable ocean water
// volumes (design/water-volumes.json: 82 ownerless kind="sea" && !inland_body boxes, sea_surface_z = 3800)
// and 25 of 42 Deep_Sea_Fishing_* spots extend west to X = -2,406,427 cm and south to Y = +1,637,531 cm.
//
// When `extend_open_ocean` is true, positions with no painted ZOI (painted_zoi_id == 0) that lie over an
// ownerless open-ocean sea volume within [sea - max_depth_below_sea_cm, sea + max_height_above_sea_cm]
// resolve to `open_ocean_zoi_id`. Every painted ZOI (safe harbours, Trading Post, inland zones, islands)
// keeps its retail ZOI untouched. Setting `extend_open_ocean` to false -- or omitting config/lawless.json --
// restores strict retail behaviour.
#include <cstdint>
#include <filesystem>

#include <nlohmann/json_fwd.hpp>

namespace aoc::lawless {

struct LawlessTuning {
    /// File name resolved under config/ via aoc::util::resolve_config_file.
    static constexpr const char* kFile = "lawless.json";
    /// Retail Verra_Lawless_Ocean ZOI record id (design/zoi-entry-rules.json, docs/lawless-zones.md section 1).
    static constexpr uint64_t kDefaultOpenOceanZoiId = 0x5429e80635190000ULL;

    /// Server-owned deviation; defaults to false (strict retail) when config/lawless.json is absent or unreadable.
    /// The shipped config/lawless.json sets this to true.
    bool extend_open_ocean = false;
    /// ZOI record id returned for unpainted open-ocean water when `extend_open_ocean` is true.
    uint64_t open_ocean_zoi_id = kDefaultOpenOceanZoiId;
    /// Maximum height (cm) above the sea surface (`WaterWindow::below_cm`) that still counts as open ocean.
    double max_height_above_sea_cm = 20000.0;
    /// Maximum depth (cm) below the sea surface (`WaterWindow::above_cm`) that still counts as open ocean.
    double max_depth_below_sea_cm = 135000.0;

    /// Parses a JSON object representing config/lawless.json. Missing keys keep their strict-retail defaults
    /// (`extend_open_ocean = false`, `open_ocean_zoi_id = Verra_Lawless_Ocean`, 20000 cm above / 135000 cm below).
    /// `open_ocean_zoi_id` accepts either a nonzero `"0x..."` hex string (matching design/*.json) or a nonzero
    /// unsigned 64-bit integer. Throws std::runtime_error on wrong types, zero/unparseable ZOI id, or
    /// non-finite/negative vertical bounds.
    static LawlessTuning from_json(const nlohmann::json& document);

    /// Loads config/lawless.json from `path`. Missing file returns strict retail defaults silently; unreadable or
    /// malformed JSON logs one warning and returns strict retail defaults.
    static LawlessTuning load(const std::filesystem::path& path);

    /// Pure ZOI resolution keeping aoc_lawless decoupled from WaterVolumes:
    /// - any nonzero `painted_zoi_id` is returned unchanged (painted zones, harbours, islands always win);
    /// - when `painted_zoi_id == 0`, returns `open_ocean_zoi_id` iff `extend_open_ocean && is_open_ocean`, else 0.
    uint64_t resolve_zoi(uint64_t painted_zoi_id, bool is_open_ocean) const;
};

}  // namespace aoc::lawless
