#pragma once
// A deploy preview's life on this server (docs/boats.md 4.2): what a deed's
// or the Rowboat's use, the client's cancel (pawn 151), a 467
// ServerDesummonMount and the five-minute expiry each do with the one
// preview a player may hold. Pure, so test_stabled_vehicles holds the rules;
// boats.inl does what they say (`boat_item_used`, `handle_cancel_deploy`,
// `boat_preview_desummon`, `settle_boats`).
//
// The rule behind all of it: the client stacks every 286
// ClientSpawnDeployableActor it is sent and only a 136
// ClientCleanUpClientDeployPreview takes one down, so a second 286 while one
// stands leaves a preview nothing can remove (the 2026-10-02 session: five
// 286s, the preview "stuck on my screen").
#include "world/boats/boat_settings.h"

#include <chrono>

namespace aoc::world::boats {

/// How long a preview nobody placed stands before `PreviewEvent::Expired` takes it down; settle_boats asks the clock
/// against this and the rule below, so the five minutes are written once.
inline constexpr std::chrono::minutes kPreviewLifetime{5};

enum class PreviewEvent {
    ItemUsed,        // pawn 167 on a deed or the Rowboat
    CancelRequest,   // pawn 151 ServerCancelDeployFromItem (INFERRED: never captured)
    DesummonMount,   // 467 ServerDesummonMount
    Expired,         // nobody placed it in kPreviewLifetime (settle_boats)
};

enum class PreviewStep {
    Offer,      // 286: a new preview
    TakeDown,   // 136 and the preview forgotten
    Keep,       // the one preview stays; nothing sent
    Nothing,    // no preview concerned; nothing sent
};

inline PreviewStep preview_step(PreviewEvent event, bool preview_up, const BoatSettings& settings) {
    switch (event) {
    case PreviewEvent::ItemUsed:
        if (!preview_up) return PreviewStep::Offer;
        return settings.deed_use_again == "cancel" ? PreviewStep::TakeDown : PreviewStep::Keep;
    case PreviewEvent::CancelRequest:
        // The client asked: a 136 even with none offered -- it may hold one
        // this server no longer knows of.
        return settings.preview_cancel ? PreviewStep::TakeDown : PreviewStep::Nothing;
    case PreviewEvent::DesummonMount:
        return preview_up && settings.cancel_preview_on_desummon_mount ? PreviewStep::TakeDown : PreviewStep::Nothing;
    case PreviewEvent::Expired:
        return preview_up ? PreviewStep::TakeDown : PreviewStep::Nothing;
    }
    return PreviewStep::Nothing;
}

}  // namespace aoc::world::boats
