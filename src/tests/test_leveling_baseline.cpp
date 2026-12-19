// `ClientState::seed_leveling_baseline`: the level and the leveling experience the heartbeat's two refreshes
// (`GameServer::refresh_automatic_skills`, `refresh_weapon_levels`) compare against, seeded once per connection
// from the character as it stands. A player's is seeded by `send_stored_skills` at login. A bot never gets the
// stored skills, and once bots passed the refreshes' guard (t_aaf877da) a level-25 bot's first refresh compared
// itself against 0: it played "Adventuring level 25 (from 0)" to everyone in range, filled its pools and replayed
// every weapon level from 0, on every join (MR 14 review). The call sites are pinned by
// test_login_refresh_pins.cpp; this pins the state underneath them, without a GameServer.
#undef NDEBUG
#include "net/connection/client_state.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <map>

int main() {
    const std::map<uint64_t, int64_t> experience{{0x1234, 5000}, {0x5678, 120}};
    {
        // A fresh connection has none: the first look seeds it and says so, and the refresh then plays nothing.
        ClientState cs;
        assert(!cs.leveling_baseline_set);
        assert(cs.seed_leveling_baseline(25, experience));
        assert(cs.leveling_baseline_set && cs.skills_granted_at_level == 25 && cs.leveling_seen == experience);
        // Every later look finds it seeded and leaves it alone: a level gained since is a level-up against 25.
        assert(!cs.seed_leveling_baseline(26, {{0x1234, 9000}}));
        assert(cs.skills_granted_at_level == 25 && cs.leveling_seen == experience);
    }
    {
        // A new session on the same endpoint (init_sequences resets it) seeds again.
        ClientState cs;
        assert(cs.seed_leveling_baseline(25, experience));
        cs.init_sequences(0, 0);
        assert(!cs.leveling_baseline_set && cs.skills_granted_at_level == 0 && cs.leveling_seen.empty());
        assert(cs.seed_leveling_baseline(10, {}));
        assert(cs.skills_granted_at_level == 10 && cs.leveling_seen.empty());
    }
    std::puts("test_leveling_baseline ok");
    return 0;
}
