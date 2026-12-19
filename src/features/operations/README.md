# operations

What the operator does to the running server from the game's chat, as GM commands (docs/chat-commands.md "!announce", "!restart").

- net/restart_schedule.h — `RestartSchedule`, pure: schedule/cancel, which warning is due (marks at 10, 5, 2, 1 minutes and 30, 10 seconds, only those below the requested time), and the shutdown at zero. The clock is passed in. `kRestartExitCode` (75) is what the process exits with; deploy/game/arise-game.service restarts on it.
- net/announce_restart.inl — included inside GameServer: `send_gm_callout` (a callout with bIsMessageSentByGM set, protocol/emit/callout_codec.h), `announce_to_world`, the two commands, and `tick_restart_schedule` (the combat tick's step). The shutdown goes through `GameServerConfig::request_shutdown`, which src/main.cpp binds to the SIGTERM path (same watcher thread, same `GameServer::stop`), so a restart saves exactly what a stop saves.

Tests: test_restart_schedule, test_callout_codec (the GM flag).
