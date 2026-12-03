#include "rts/play_result.h"

namespace kingdom_fight::rts {

const char* to_string(PlayResult result) {
    switch (result) {
        case PlayResult::Ok:                 return "ok";
        case PlayResult::NotPlaying:         return "not_playing";
        case PlayResult::BadSlot:            return "bad_slot";
        case PlayResult::NotEnoughResources: return "not_enough_resources";
        case PlayResult::BadPlacement:       return "bad_placement";
        case PlayResult::TooManyUnits:       return "too_many_units";
        case PlayResult::TooManyBuildings:   return "too_many_buildings";
        case PlayResult::UnknownCard:        return "unknown_card";
        case PlayResult::Locked:             return "locked";
        case PlayResult::Cooldown:           return "cooldown";
        case PlayResult::SquadDeployed:      return "squad_deployed";
        case PlayResult::SquadUnavailable:   return "squad_unavailable";
        case PlayResult::NoVision:           return "no_vision";
        case PlayResult::TruceUnavailable:   return "truce_unavailable";
        case PlayResult::NotYourTurn:        return "not_your_turn";
        case PlayResult::NoSquad:            return "no_squad";
        case PlayResult::BadTarget:          return "bad_target";
        case PlayResult::TowerLimit:         return "tower_limit";
        case PlayResult::EvolutionUnavailable: return "evolution_unavailable";
        case PlayResult::MatchOver:          return "match_over";
        case PlayResult::BadCommand:         return "bad_command";
    }
    return "unknown";
}

}  // namespace kingdom_fight::rts
