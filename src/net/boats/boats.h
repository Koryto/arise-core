#pragma once
// Everything net/game_server/boats.inl uses (docs/boats.md), included once at
// the top of game_server.h: an .inl is read inside the GameServer class and
// cannot include a header of its own there.
#include "net/boats/boat_state.h"
#include "net/boats/rowboat_item.h"
#include "net/boats/parked_ships.h"
#include "net/boats/ship_layout.h"
#include "net/boats/ship_open.h"
#include "net/npc/mount_channels.h"
#include "protocol/emit/boats/deployable_codec.h"
#include "protocol/emit/boats/fish_tank_codec.h"
#include "protocol/emit/boats/ship_open_codec.h"
#include "protocol/emit/boats/stabled_vehicle_codec.h"
#include "protocol/emit/item_durability_codec.h"
#include "protocol/emit/stabled_vehicle_window_codec.h"
#include "storage/postgres/stabled_ship_store.h"
#include "world/boats/boat_catalog.h"
#include "world/boats/boat_settings.h"
#include "world/boats/stabled_vehicles.h"
