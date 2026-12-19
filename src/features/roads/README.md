# roads

The speed a road gives: a summoned mount on a road gets the road's Road_Tn_Speed_Mount effect and its speed bonus, and
a caravan wagon gets Road_Tn_Speed_Caravan and Caravan_MoveSpeedRoadMod (0.5 / 0.75 / 1.0 / 1.25 / 1.5 for T0..T4).
Which roads exist, where they run and what tier they are at their node's level is world/road_network.h's (RoadNetwork,
from design/roads.json and design/road-presets.json; config/roads.json switches it off). Docs: docs/mounts.md,
"Roads" and "Roads: caravans".

- caravan_road.{h,cpp} — the road under a wagon: the highest Caravan_MoveSpeedRoadMod of the roads at a point. Pure;
  CaravanService::refresh_road (features/caravans) holds the wagon's state and does the sends
- net/game_server_roads.inl — GameServer's road-buff members, included inside the GameServer class body
- net/game_server_roads.cpp — their definitions: when a mount is judged (its own moves, each heartbeat while it stands,
  every summoned mount when a node levels), the effect held in the mount's own effects, the speed sent

Tests: test_road_network, test_caravan_roads.
