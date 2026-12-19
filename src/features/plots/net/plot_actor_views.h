#pragma once
// The plot actors (stations, scaffolds, lights) open on this connection
// (features/plots/net/plot_actors.h, docs/plot-actors.md).
#include "net/npc/population_delivery.h"

#include <chrono>
#include <cstdint>
#include <map>
#include <set>
#include <string>

struct PlotActorViews {
    // One plot actor's open, keyed by the actor's ObjectId -- GatherableView's
    // shape without the harvest fields: a Dormancy close after the open
    // settles, closed and released for good (never left dormant) once the
    // actor is retired or its viewer walks away.
    struct View {
        aoc::net::PopulationDelivery delivery;
        bool dormant = false;
        // A crate delivery holds the scaffold awake (PlotActors::wake / release): no Dormancy close and no
        // relevancy close while it is set (ConstructionDelivery's channel is running on this channel).
        bool interacting = false;
        // The viewer's crate changed (PlotActors::refresh_scaffolds): reopened with the current maps once
        // dormant, the dormancy wake retail sends after a pick-up.
        bool refresh = false;
        std::chrono::steady_clock::time_point close_at{};
    };
    std::map<uint64_t, View> views;
    // Light classes whose export this connection already got: a later light
    // of the class opens without an export section (docs/plot-actors.md, f1046).
    std::set<std::string> light_classes_exported;

    // A reset connection is a fresh package map: it has no class exported,
    // so the next light of every class must carry its export again (the
    // loot-pile equivalent is cleared the same way).
    void reset() {
        views.clear();
        light_classes_exported.clear();
    }
};
