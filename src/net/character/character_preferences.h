#pragma once
// Per-character preferences that must survive a server restart
// (docs/gm-mode.md): what the player chose, not what the account grants.
// Stored by aoc::storage::pg::PreferenceStore (docs/persistence.md).
#include <optional>

namespace aoc::net {

struct CharacterPreferences {
    // Whether a game master wants the nameplate tag. Hidden and no-clip are
    // deliberately not persisted, because coming back invisible after a
    // restart would be a trap.
    bool gm_tag = true;
    // The "Hide/Show Helmet on Char" and cape toggles of the character menu
    // (ServerSetCharacterHelmetVisibility / ...CapeVisibility). Both default
    // to visible, which is what a character that never touched them wears.
    bool helmet_visible = true;
    bool cape_visible = true;
    // Which weapon set the character had drawn when it last swapped
    // (ServerSetUseRangedWeapon), so a relog finds the same weapon in hand.
    // Nothing until the first swap: until then the server draws the set
    // that holds a weapon (docs/held-items-wire.md).
    std::optional<bool> ranged_weapon;
    // Whether a developer wants the <DEV> nameplate tag (mutually exclusive
    // with gm_tag; gated on commands.dev at login raise).
    bool dev_tag = false;
};
}
