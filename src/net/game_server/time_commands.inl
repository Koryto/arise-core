// Included in GameServer::gm_commands: same GM authorization as the other commands. The time of day
// (docs/time-of-day.md, docs/chat-commands.md "!time"); world_time.inl does the work.
//
// Without `me` a change is everyone's: it puts every connection on the world clock until the server stops. A jump
// is always forward, to the next time that hour comes round; the client's sky then turns there rather than
// snapping, at about 20 real seconds a game hour (AIntrepidSkyBase's native TimeOfDay24hrsSpeed of 5.0 on a 0-2400
// circle; the sky blueprint's own value is not decoded).
table.add({"!time",
           "[dawn|morning|noon|afternoon|dusk|evening|night|midnight|<h>[:mm] | freeze | unfreeze | "
           "speed <x> [<night x>] | speed default] [me]",
           "shows the time of day, or sets it for everyone (only you with me): an hour, frozen, how fast",
    [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
        namespace tod = aoc::world::time_of_day;
        auto words = in.arguments;
        for (auto& word : words)
            for (auto& c : word) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const bool only_me = !words.empty() && words.back() == "me";
        if (only_me) words.pop_back();
        if (words.empty()) {
            for (const auto& line : world_time_status(cs)) in.reply(line);
            return;
        }
        const auto& verb = words[0];
        if (words.size() == 1 && verb == "freeze")
            return in.reply(rate_world_time(cs, client_key, true, std::nullopt, only_me));
        if (words.size() == 1 && verb == "unfreeze")
            return in.reply(rate_world_time(cs, client_key, false, std::nullopt, only_me));
        if (verb == "speed") {
            if (words.size() == 2 && words[1] == "default")
                return in.reply(rate_world_time(cs, client_key, false, world_time_settings().rates(), only_me));
            const auto scalar = words.size() >= 2 ? aoc::net::parse_decimal(words[1]) : std::nullopt;
            const auto night = words.size() == 3 ? aoc::net::parse_decimal(words[2]) : std::nullopt;
            if (!scalar || *scalar < 0 || *scalar > 1000 || words.size() > 3 ||
                (words.size() == 3 && (!night || !(*night > 0) || *night > 100)))
                return in.reply("Usage: !time speed <0-1000> [<night factor, more than 0 up to 100>] [me]: game "
                                "seconds a real second by day (retail 6), and the night's further factor (retail "
                                "1.5); 0 freezes, !time speed default goes back to config/world-time.json's");
            if (*scalar == 0) return in.reply(rate_world_time(cs, client_key, true, std::nullopt, only_me));
            const auto* clock = only_me ? connection_clock(cs) : nullptr;
            auto rates = clock ? clock->rates() : world_clock().rates();
            rates.scalar = *scalar;
            if (night) rates.night_scalar = *night;
            return in.reply(rate_world_time(cs, client_key, false, rates, only_me));
        }
        const auto hour = words.size() == 1 ? tod::parse_hour(verb) : std::nullopt;
        if (hour) return in.reply(jump_world_time(cs, client_key, *hour, only_me));
        in.reply("Usage: !time [dawn|morning|noon|afternoon|dusk|evening|night|midnight|<h>[:mm] | freeze | "
                 "unfreeze | speed <x> [<night x>] | speed default] [me]. Always day: !time noon; time freeze");
    }});
