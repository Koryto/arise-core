#pragma once
// config/plots-tuning.json: this server's own plot-phase deviations from
// retail, off by default -- a server-owned config file, the same "retail by
// default, our own deviation in our own file" rule gathering_tuning.h follows.
//
// phase_duration_scale: multiplies the duration of every plot phase STARTED
// while it is on (construction_ms / demolition_ms / player_construction_ms of
// the design records, protocol notes "Plot model"); `enabled`
// off is retail, i.e. 1.0. Phases already running keep their stored end time.
//
// contribution_from_backpack: a test path for the construction crates. Retail carries a crate in
// EEquipSlot::CargoHold (53), which this server does not model; while it is on, a delivery to a scaffold
// (features/plots/net/construction_delivery.h) takes a matching crate item from the BACKPACK instead. Off
// by default, and retail's behaviour is then "no crate, nothing delivered".
//
//     { "phase_duration_scale": { "enabled": false, "scale": 1.0 },
//       "contribution_from_backpack": { "enabled": false } }
#include <filesystem>

namespace aoc::world {

struct PlotsTuning {
    bool phase_duration_scale_enabled = false;
    double phase_duration_scale = 1.0;
    bool contribution_from_backpack = false;

    /// The scale NodePlots applies: 1.0 (retail) unless the knob is on.
    double effective_scale() const { return phase_duration_scale_enabled ? phase_duration_scale : 1.0; }

    /// Missing file = retail, silently; unreadable file = retail with one warning.
    static PlotsTuning load(const std::filesystem::path& path);
};

}  // namespace aoc::world
