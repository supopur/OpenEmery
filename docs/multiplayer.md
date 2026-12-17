# Multiplayer: server, clients and the protocol

Single-player is a server on the player's own PC, and the game is a client of it (D-093).
There is one code path: no mode bypasses the server. What exists is the split, the protocol and
an in-process connection. Sockets, lobbies and remote players come later.

```
oe::server  GameServer: Simulation, scripts, physics, the 20 Hz tick (own thread). Owns all state.
oe::net     messages, encoding, replication, Connection (transport), GameClient
oe-viewer   a client: GameLink (GameClient + its own copy of the map's ground), view, HUD, audio, input
```

## Writing multiplayer-ready code

- **The client has no `Simulation`.** `apps/oe-viewer` reads the replicated state
  (`GameLink::view()`, `GameClient`) and changes the game only by sending messages. It must not
  include script or server internals (it only creates, connects, starts and stops the integrated
  server).
- **A change of the game** is a `sim::Command` (`commands.hpp`): `GameLink::command()` for what a
  player may do, `submit()` for debug tools and cheats (the host's run as the game itself).
  Something that is not a command (a request that needs an answer, the server's clock) is a
  message in `oe/net/protocol.hpp`, handled in `src/server/src/server.cpp`.
- **State a client must see** goes into the `Snapshot`, and **every new `Snapshot` field must be
  added to `write_shared`/`write_player` and `read_state`** in `src/net/src/replication.cpp`.
  Nothing checks this for you: a field left out is simply empty on the client. Put it in
  `write_player` if it differs from player to player (then fill it in `Simulation::write_player`).
  New struct fields of a replicated type go into `src/net/src/fields.hpp` and need `operator==`.
- **Fixed things about an object** (name, prototype, model, where scenery stands) travel in the
  object table (`net::WorldObject`), not in the per-tick state.
- **State that only one client has** (camera, overlays, what a panel shows) stays on the client.
- **Per player, not global:** selection, groups and camera belong to a `PlayerId`. Do not assume
  there is one player, or that the player is number 1.
- **Scripts run on the server.** What a script asks about "the player" must be answered for the
  player on whose behalf it runs (`Simulation::script_player()`), set by the server.
- Never hand the client a pointer into server state, and never assume the answer to a request
  arrives in the same frame.

## Transport

`net::Connection` carries whole messages (byte strings) in order: `send`, `receive`, `unread`,
`close`. `make_local_connection()` is the in-process pair. It passes encoded bytes only, never
pointers, so nothing can go around the protocol. A socket transport implements the same interface.

## Messages

A message is one byte of type and its fields: integers as varints, floats as their 4 bytes, lists
with their length (`oe/net/wire.hpp`). Decoding is bounds-checked and refuses unknown types,
leftover bytes, out-of-range enums and, from clients, numbers that are not finite.
`kProtocolVersion` must change with any change of the encoded form. It is 15 now (snow on vehicle roofs, after the weather and the ground's wetness at 14): the script camera, mission and weather state (written as protocol 11) and the script interface, mod settings and callouts (12) were built on separate branches, so the "protocol version" numbers named below are the numbers those branches used, not steps of one line.

| Client → server | Meaning | Who |
|---|---|---|
| `Hello` | join, with the protocol version | anyone |
| `SendCommand` | a `sim::Command`; the server sets the issuer. `as_game`: as the game itself | `as_game`: host |
| `Order` | a command script (or the default action) on what was clicked | units the player may command |
| `RequestCommandBar`, `RequestPointer` | what `CheckPossible` / `CheckTarget` say | same |
| `PickCommand` | the command picked on the bar (scripts ask for it) | anyone |
| `CallUnit` | buy a unit of the catalogue and bring it in; `free` is a debug tool | anyone (`free`: host) |
| `Watch`, `RequestFireParams` | what the client's snapshots should carry (debug drawing) | anyone |
| `Control` | pause, step, time scale | host |
| `SpawnSquad`, `StartCallout`, `RequestDetails` | debug tools | host |
| `NavigatorReport` | state of the interface that scripts read | taken from the host only |

| Server → client | Meaning |
|---|---|
| `Welcome` | player id, host or not, tick rate, map, setup notes, callouts, what can burn |
| `Refused` | wrong protocol or the server is full |
| `State` | the game's state after a tick (below), pause and time scale, tick statistics |
| `CommandBar`, `Pointer`, `OrderDone`, `SquadSpawned`, `Details` | answers |

Messages are handled at the start of a tick (and while paused). A client keeps one command bar
and one pointer question outstanding, and asks again only when the selection or the target
changes, or after 0.3 s (bar) and 0.15 s (pointer).

`CheckPossible`/`CheckTarget` are answered by the server, not by a second script host on the
client: CINT allows one host per process, and scripts keep state that only the server has.

## Replication

`State` carries a shared part, encoded once per tick for everyone, and a part for this player.
A joining client gets everything (`full`); after that, only changes:

- the object table (every object's fixed data; rebuilt when `World::static_revision()` changes),
- moving objects field by field (position, heading, flags, health, …),
- keyed lists (lights, fire emitters, hoses, sounds, …) by entry, small lists whole when changed,
- mod settings with the host's values ([sim.md](sim.md) "Mod settings", protocol version 10);
  they are locked once the game runs, so they go with the first state,
- script data ([sim.md](sim.md) "Script data") by owner and key, with its key names: values
  on objects, global values and **every player's values**; keys a script marked private never
  leave the server,
- tags of objects ([sim.md](sim.md) "Tags") as (object, tag) pairs; their names are the script
  data's key names, and a private name hides its tag,
- script timers ([sim.md](sim.md) "Timers") run on the server only; clients get the first 128
  (owner, callback, due tick, interval, paused) and the total, for the debug HUD,
- script events ([sim.md](sim.md) "Events") run on the server only; clients get the first 128
  subscriptions and last 32 recent events (`EventView`, protocol version 6), for the debug HUD,
- the campaign mission's status (result, cut-scene, black bars, texts), objectives and
  countdown ([sim.md](sim.md) "Missions and triggers", protocol version 9),
- the weather ([sim.md](sim.md) "Weather", protocol 14): the values now and their targets (whole when
  one changed, so a blend sends 40 bytes a tick), and the ground's wetness and snow grids, one byte
  per cell, renewed by the server every 2 s when a byte changed. A grid goes as the difference from
  the one the client has, cell by cell, as runs of equal differences: rain building up all over the
  map is a few runs, a splash of hose water a few more (a grid of another shape, a new map, goes
  from zeros). The server only reads the weather through commands (`cmd::SetWeatherTarget`, game
  only), the client never writes it,
- snow on vehicle roofs ([sim.md](sim.md) "Snow on vehicles", protocol 15): the vehicles that carry
  some, with the amount in 255 steps (`Snapshot::vehicle_snow`, a keyed list, so a change is one
  entry). The slush map (where traffic drove in snow) is **not** replicated: it is looks only and
  each client makes its own from the vehicle positions it already has,
- the free play weather and whether a challenge is lost ([sim.md](sim.md) "Freeplay", protocol version 10),
- what scripts ask of the cameras and the music ([sim.md](sim.md) "Script camera and sound", protocol version 11); each client carries it out with its own camera and mixer; the camera is per player (a script's move reaches only its target, D-111) and travels in the per-player part,
- events of the tick,
- per player: selection, groups, messages, camera jumps, the watched object's route and fires,
  and the script interface ([sim.md](sim.md) "Script interface", protocol version 9): the
  player's own panels and everybody's, by element. A click comes back as `cmd::UiInput`.

The client keeps the last two states and interpolates between them by the time they arrived, as
the viewer did before. A client with more than 600 unread messages stops getting deltas and gets a
full state when it catches up. Numbers are exact (no quantization yet). Interest management is not
built: it would filter the state per client, with that client's own baseline.

**Player values go to everybody** (E2 of the script extensions). Selection, groups and
messages are sent only to their player; script data of the player scope is in the shared part,
so a HUD or a `CheckPossible` can show what another player is doing, and it is encoded once
for all. It is therefore no secret between players: a value that is one must use a private
key, which then no client gets, not even the player it belongs to.

## Players and control

- The host is `PlayerId` 1 (`kHostPlayer`); 0 is "no player", further clients get 2, 3, …
  (up to 63). A leaving player's selection and groups are dropped and the number is reused.
- A player's script data (`OEData` player scope) is kept when they leave, until the session
  ends. While a number holds values, it is kept for the name that left it: that name gets the
  number back on rejoin, and others get another one. Only when every free number is kept is
  the lowest of them given away, and its data dropped. The name is what the client sends in
  `Hello`; it is not checked, so it identifies nobody until there are accounts or a lobby.
- Each player has its own selection, control groups and camera. Money is shared.
- A message about an object goes to its owner, to everybody if it has none. Hint windows and
  the navigator state are not yet per player.
- **Control policy**, checked on the server against the issuer: `Shared` (default), `Owner` (the
  original's rule), or any rule through `SimSetup::control` / `ServerOptions::control` (roles).
  Orders, the command bar and the pointer check the policy (`Simulation::may_command`); a raw
  command of a player also needs the object to be commandable.

## Not done yet

- Sockets, lobby, a dedicated `oe-server` program, saves for late joiners over a network.
- `Game::IsMultiplayer()` still says false. Scripts have per-player values
  (`OEData::GetLocalPlayer()`, `SetPlayerInt`, …) and selection, but no list of the players who
  are in the game.
- `GameLink` joins as `"player"`; names must differ for a rejoin to find the right data.
- The client builds terrain, roads and drawing from its own copy of the game and mod files;
  nothing checks that they match the server's.
- Questions about the original's multiplayer that are open: how players are numbered, who may
  command units that scripts create without an owner, and what other players see (messages,
  hints, selection).

## Cost

`oe-sim net-bench <game> [mods...] <map>` runs the server with one client, a squad and a few
fires, and reports the time and bytes per tick (numbers: [performance.md](performance.md)).
