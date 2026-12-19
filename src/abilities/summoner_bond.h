#pragma once

#include "abilities/damage_redirect.h"
#include "world/pet_hate.h"

#include <string>
#include <string_view>

namespace aoc::abilities {

/// Summoner's Bond: a blow on the Summoner gives a share to the pet, a blow on
/// the pet gives a share to the Summoner.
///
/// The data chain: `Summoner_Bond` on the Summoner ticks `Summoner_Bond_Apply`
/// -> `Summoner_Bond_ApplyPet` -> `Summoner_Bond_Pet` on the pet (a Mutual
/// requirement). An OwnerHits reaction on `Summoner_Bond_ApplyPet` (instigator
/// Targets = the pet, targets Instigator = the Summoner,
/// design/effect-reactions.json:10090-10120) lands `Summoner_Bond_ApplyCaster`
/// -> `Summoner_Bond_Caster` on the Summoner with the pet as instigator.
/// design/redirect-records.json: `Summoner_Bond_Caster` and `Summoner_Bond_Pet`
/// are RedirectInstigator redirects of ratio 0.25.
///
/// The server does not run the pet's OwnerHits reaction, so `Summoner_Bond_Caster`
/// is modelled as: the owner holds `Summoner_Bond` and a live pet is out (the
/// record trigger's Pet.Summon count). `Summoner_Bond_Pet` stands on the pet
/// as one of its kit effects, with the owner as its instigator.
///
/// Both records are found by effect name in `RedirectCatalog::find_for_effect_name`;
/// no id or ratio is written here.
inline constexpr std::string_view kSummonerBond = "Summoner_Bond";
inline constexpr std::string_view kSummonerBondCaster = "Summoner_Bond_Caster";
inline constexpr std::string_view kSummonerBondPet = "Summoner_Bond_Pet";

/// The redirect a blow on the Summoner `owner_key` meets: the share goes to
/// the owner's pet, whose hate-map key stands for it in the transfer.
inline StandingRedirectEffect bond_caster_share(const std::string& owner_key) {
    return {0, std::string(kSummonerBondCaster), aoc::world::pet_hate_key(owner_key)};
}

}  // namespace aoc::abilities
