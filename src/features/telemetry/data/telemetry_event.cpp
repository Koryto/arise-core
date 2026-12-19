#include "features/telemetry/data/telemetry_event.h"

namespace aoc::telemetry {

Family family_of(Kind kind) {
    switch (kind) {
        case Kind::Kill:
        case Kind::Death:
        case Kind::PvpKill: return Family::Combat;
        case Kind::Xp:
        case Kind::Progress: return Family::Progression;
        case Kind::AbilityUse:
        case Kind::Harvest: return Family::Actions;
        case Kind::Position:
        case Kind::Presence: return Family::Positions;
        case Kind::Suspect: return Family::Suspects;
    }
    return Family::Combat;
}

const char* family_name(Family family) {
    switch (family) {
        case Family::Combat: return "combat";
        case Family::Progression: return "progression";
        case Family::Actions: return "actions";
        case Family::Positions: return "positions";
        case Family::Suspects: return "suspects";
    }
    return "unknown";
}

const char* table_of(Kind kind) {
    switch (kind) {
        case Kind::Kill: return "kills";
        case Kind::Death: return "deaths";
        case Kind::PvpKill: return "pvp_kills";
        case Kind::Xp: return "xp";
        case Kind::Progress: return "progress";
        case Kind::AbilityUse: return "ability_uses";
        case Kind::Harvest: return "harvests";
        case Kind::Position: return "positions";
        case Kind::Presence: return "presence";
        case Kind::Suspect: return "suspects";
    }
    return "unknown";
}

const char* name_of(DeathCause cause) {
    switch (cause) {
        case DeathCause::Creature: return "creature";
        case DeathCause::Player: return "player";
        case DeathCause::Fall: return "fall";
        case DeathCause::Unstuck: return "unstuck";
        case DeathCause::Gm: return "gm";
        case DeathCause::SelfCost: return "self_cost";
    }
    return "unknown";
}

const char* name_of(XpSource source) {
    switch (source) {
        case XpSource::Kill: return "kill";
        case XpSource::Quest: return "quest";
        case XpSource::Gather: return "gather";
        case XpSource::Craft: return "craft";
        case XpSource::Process: return "process";
        case XpSource::Fish: return "fish";
        case XpSource::Commission: return "commission";
        case XpSource::Scroll: return "scroll";
        case XpSource::Station: return "station";
    }
    return "unknown";
}

const char* name_of(Milestone kind) {
    switch (kind) {
        case Milestone::LevelUp: return "level_up";
        case Milestone::Certification: return "certification";
        case Milestone::QuestStart: return "quest_start";
        case Milestone::QuestComplete: return "quest_complete";
        case Milestone::QuestFail: return "quest_fail";
        case Milestone::QuestAbandon: return "quest_abandon";
        case Milestone::CommissionAccept: return "commission_accept";
        case Milestone::CommissionComplete: return "commission_complete";
        case Milestone::CommissionAbandon: return "commission_abandon";
        case Milestone::Destiny: return "destiny";
        case Milestone::Citizenship: return "citizenship";
    }
    return "unknown";
}

const char* name_of(HarvestStage stage) {
    switch (stage) {
        case HarvestStage::Start: return "start";
        case HarvestStage::Finished: return "finished";
        case HarvestStage::Interrupted: return "interrupted";
    }
    return "unknown";
}

}  // namespace aoc::telemetry
