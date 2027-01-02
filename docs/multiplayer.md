# Multiplayer: server, clients and the protocol

Single-player is a server on the player's own PC, and the game is a client of it (D-093).
The host uses that same server in [LAN play](#lan-play). Guests run a client only (D-138).
The [M7 design](multiplayer-plan.md) covers discovery, internet connections, hosting,
content matching and migration.

```
oe::server  GameServer: Simulation, scripts, physics, the 20 Hz tick (own thread). Owns all state.
oe::net     messages, encoding, replication, Connection (transport), GameClient
oe-game     menus, LAN discovery, public browser, host and join screens, lobby and settings
oe-online   optional helper for internet discovery, direct channels and relay
oe_gameplay shared client for oe-game and oe-viewer: GameLink (GameClient + its own copy of the map's ground), view, HUD, audio, input
```

Single-player campaign scripts can request a [map change](sim.md#missions-and-triggers).
The integrated server stops ticking at the transition. The client releases
its scene and local connection, then `GameServer::advance_map` loads the next
world. A fresh local client receives a new welcome, object table and full
snapshot before ticking resumes. This path is disabled in multiplayer.

## Internet play

Use matching builds and game files. In [oe-game](game.md), load the same mod on each PC
and open **Multiplayer**. Use the arrows in the first row to switch connection modes.
The four seats include the host. No Steam account, port forwarding or VPN is required.

Before entering a lobby, the native loading screen shows **Checking gameplay files...**
using the game's `Loading/progressbar.dds` texture and completed file count. This uses
the menu's existing mount index and hashes effective gameplay files in parallel across
all CPU cores (parallel disk reads, container unwrapping, text normalization and
per-file SHA-256 combined in sorted order). Reload a mod after installing or removing
files. The directory lookup has a 20-second limit and the subsequent connection attempt
a separate 15-second limit. Disk checks have no fixed timeout. **Cancel** or Escape
returns to the menu.

1. In **Host Game** select **Public internet** or **Private join code**. Set a name,
   map and optional password. Click **Create** and wait for the file check and registration.
2. In **Join Game** select **Internet** for public games. Click **Refresh** if needed.
   The host's **Copy code** button confirms registration. **No public games found**
   means the directory returned an empty list. If the lookup failed, check that
   `oe-online` is next to `oe-game` and retry with **Refresh**.
   Locked rooms remain visible. Select a row to see the mod label and enter the password
   if required. Full rooms, missing maps and incompatible protocols disable selection.
   The game selects the host's map from local files and checks actual content on connection.
3. For an unlisted game, the host clicks **Copy code** in the lobby. Guests select
   **Join code** and paste the 32-character invitation. Share a password separately.
4. Guests click **Join**, then **Ready**. The host can chat, kick, ban through **Host details**
   or press **Start** to lock the roster and load the map. Starting unlists the room.
   Keep the code for reconnecting with the same installation. Leaving as host ends play.

Direct connections share addresses with peers. By default ICE tries UDP with STUN and falls
back to the paired TCP relay. Either player can select **Relay only** before connecting.
Hosts receive the guest IP for bans on either path. Guests see their route in the lobby.
**Host details** shows the last connection. For a second client on Linux, run the same
command with a separate profile, e.g. prefix it with `XDG_DATA_HOME="$PWD/build/guest2"`.

The [helper and service guide](../online/README.md) covers building, the command-line
viewer, trust assumptions, quotas and self-hosting (D-141, D-143). LAN play and
single-player work without the helper or internet access.

The viewer's internal `--online-bridge` mode listens only on loopback with an ephemeral
port and disables discovery. The helper passes a 48-byte random hex key to the game
through a private pipe in menu mode or the child environment in viewer mode. The guest viewer writes that key to the guest
launcher. The host launcher writes its own key followed by the guest's observed IP
as 45 space-padded ASCII bytes to the host viewer. Neither preface joins the peer
stream. Only after this step does the usual game TLS handshake start. The guest
requires the room host's fingerprint, independent of the ephemeral port. After the
usual game compatibility message the guest sends a length byte and 128 password
bytes padded with zeroes. The host answers 1 for acceptance or 0 for refusal. These
extra fields exist only on the internet path. The game protocol is unchanged.

## LAN play

Run the same build with the same game, mod folders in the same order and the same map.
No account, central service or internet access is needed. The host plays as one of up to
four people. Use a trusted network. The listener accepts connections on all interfaces
and there is no password yet. Limit inbound TCP to the intended peers in your firewall.

Open **Multiplayer** in [oe-game](game.md). Choose **Host Game** to select a map,
port, challenge mode and whether to advertise. Guests select a discovered game or choose
**Direct IP** and enter the same map and the host address. Everyone can chat in the lobby.
Each guest clicks **Ready**, then the host clicks **Start**. The host can kick a guest
or open **Host details** to copy the certificate fingerprint and ban an IP for this session.

In the **Unit control** column the host clicks **Solo** to cycle through team
numbers and back to Solo. Players with the same team number can select and
command each other's units. Solo keeps control private. Team changes reset
guest readiness. Guests see their assignment before clicking **Ready** again.
Command-line guests automatically ready up after a change. Start locks the
teams for the game, including reconnects.

The pre-load lobby broadcasts the roster, teams, readiness and up to 24 chat lines.
It accepts one UTF-8 message of up to 256 bytes per client every 400 ms. Only the host
can kick or start, and all joined players must be ready. Leaving the lobby frees a seat.
The normal reconnect rules apply after play starts.

For direct developer runs, the viewer host has a Start button. A command-line guest
joining a menu host automatically signals ready. Start the host first in `apps/oe-viewer`.

```bash
./oe-viewer --lan-host --player Alex "/path/to/911 - First Responders" Maps/freeplay.e4m
```

On each guest PC, list nearby games or automatically join the sole match for this map
and game protocol. The list needs no mounted files or graphics device.

```bash
./oe-viewer --lan-list
./oe-viewer --join auto --player Kim "/path/to/911 - First Responders" Maps/freeplay.e4m
```

The viewer shows the roster before loading the map. Wait for all names to appear,
then click **Start game** on the host. A guest can leave while waiting. Escape
cancels the lobby. Starting ends discovery and locks the seats. A player leaving
during loading aborts startup. Gameplay waits for the last player to load.

For automated runs, the host can use `--lobby-players 2` to start as soon as the
second player joins (valid counts 1–4 including the host). A host without an
interactive window starts alone unless given a count. On the same computer,
`--join 127.0.0.1` also works. Give each additional Linux guest its own
`XDG_DATA_HOME`, for example `XDG_DATA_HOME="$PWD/build/guest2"`.

If several games match, or multicast is blocked, give the address directly. This also
works through an existing TCP tunnel. Hostnames and bracketed IPv6 addresses work too.

```bash
./oe-viewer --join <host address>:42140 --player Kim "/path/to/911 - First Responders" Maps/freeplay.e4m
```

- Hosting and joining imply `--sim`. Use `--port N` on the host to change TCP 42140.
  `--no-discovery` skips the advertisement. Discovery uses IPv4 mDNS on the default
  multicast interface (UDP 5353). A failed advertisement leaves direct join available.
- The host prints its certificate fingerprint. In the lobby, see **Host details**.
  Compare it over a trusted channel and enter it under **Pin** or pass `--pin <64 hex digits>` to
  verify the host. Otherwise the first connection trusts the network. Future joins to
  that address and port require the stored fingerprint. If it changes, check with the
  host before removing the indicated `.pin` file from the OpenEmery `lan` preferences
  folder. Keep `identity.pem` private. Each guest needs a different profile.
- The host can use **Ban IP for session** in that same panel or pass `--ban-ip <address>`
  repeatedly at startup. This closes and blocks connections sharing the observed IP,
  which can include everyone behind a forwarding tunnel.
- After a lost connection the guest retries the same endpoint for up to a minute.
  The old picture stays visible until a new full state arrives. No orders are replayed.
  Restarting with the same profile and the direct address also works. The seat stays reserved.
- A content mismatch only checks effective **gameplay** files: the selected map (`.e4m`,
  `.oemap`, or native map `.toml`/`cells.png`/`height.png` without floor textures),
  `Prototypes/**/*.e4p`, `Units/**/unit.xml`, gameplay `Specs/*.xml` (`materials.xml`,
  `terrain.xml`, `campaign.xml`, `vehicles.xml`, `freeplay*.xml`, `fp_params_*.xml`) and
  `Strings/Command_childs.xml`. Top-most mount wins, so shadowed base files are ignored.
  Textures, models, audio, video, UI layouts, localization (`Lang/`), server-only
  `Scripts/`, saves, tools and OS metadata never cause a mismatch. Compressed containers
  are unwrapped so packed and unpacked installs match; text/XML/TOML files normalize
  UTF-8 BOM, CRLF/CR/LF, trailing spaces and blank lines; paths are NFC-normalized and
  ASCII case-folded so Windows, macOS and Linux match.
- If gameplay files still differ, the host refuses the guest. The host can tick
  **Admit different files** under **Host details** in the lobby (off by default). The guest
  then joins again, sees a notice with an **Accept risk** button (or passes
  `--allow-mismatch` on the CLI) and both must agree. The lobby and the log tell the host who
  was admitted or refused. A viewer host started from the command line cannot admit them yet.
- A host drops the oldest unfinished connection when one address has four, or there are 32
  in all, so idle connections do not lock players out.

For a quick check, replace the map on both machines with `flat` and add `--squad` on the
host. Automated loopback tests use ephemeral TCP ports. Set `OE_TEST_MDNS=1` to include
the multicast scan when running `ctest --preset check -R "^LAN"`.

### AUBMP

On the multiplayer map, anyone can select the small `toggle` vehicle. In Solo
the host presses its power button (`FOXCM_Schicht`, **Start missions**) to start
calls. A player sharing control with the host can use it too. The mod assigns
the separate `FOXAZ` and `FOXAT` dispatch panels to individual players during startup.

The optional two-client server test uses `OE_GAME_DIR` and `OE_AUBMP_DIR` (the mod
root). It checks selection, the command bar and the result of pressing the button
as a guest and as the host.

### Rosenburg (ROBMP)

Wait for vehicle initialization, send a dispatcher for the desired
station and confirm it. Keep it selected for a second. The mod uses
the next command bar refresh to assign shortcuts. Groups 1–4 open
station controls, 5 sets vehicle destinations and 6 starts calls.

The script guards groups 5 and 6 with two global booleans. On a shared
script host the second player used to miss both. When a player's script
puts a single hidden, commandable vehicle in an empty group, the legacy
bridge also checks for other players' copies of that panel. Copies must
match by name, prototype and command names in order, with at most one
match per owner. Only an empty group gets a shortcut, and each player
gets their own controllable copy. This is a compatibility heuristic.
No ownership or control permissions change.

Both Rosenburg and FUBMP sell stationary radio antennas as vehicles.
For a multiplayer dispatch without a target or crew, the server recognizes
a panel by its lack of wheels, collision and a MoveTo command, plus a
nonempty command list. It places the antenna at the land entry destination
without queuing a drive. A pending drive can block the mod's one-second
deletion timer and hold up the next player's order.

The [Rosenburg server test](compatibility.md#rosenburg-dispatch) starts
the multiplayer map with two local clients, dispatches and confirms two
antennas, checks that they expire and verifies group membership and
ownership in both clients' snapshots.

### FUBMP

In the game menu load **Fuchsburg Modifikation** on each PC. Select the multiplayer map
in **Host Game** and use the LAN or internet steps above. Choose stations after Start.

For a command-line LAN test run these in two terminals or on separate machines with
matching builds and data. Wait for the host lobby before starting the guest.
The example opens the guest's fire dispatch purchase panel automatically.

```bash
./build/check/apps/oe-viewer/oe-viewer --lan-host --player Mat \
  "reference/game/911 - First Responders" reference/mods/FUBMP Maps/multiplayer.e4m
./build/check/apps/oe-viewer/oe-viewer --join auto --player Alex --hud-open fire:Leitstelle_FW \
  "reference/game/911 - First Responders" reference/mods/FUBMP Maps/multiplayer.e4m
```

Choose **Start game** when both names appear. The internet launcher passes
the same files after `--`. No map alias is needed.

1. Wait for the mod's vehicles to finish spawning. Confirming too early shows a hint.
2. Open the desired service in the vehicle list. The starting fleet has two
   radio antennas each for fire, police and rescue. In the tested mod the fire
   antenna is **Feuerwehr Disponent**, pictured as a building. Use the left
   **Senden** button to send it from base. It is selected for the caller.
3. Toggle the station buttons on the bottom bar. For example, choose **FF1**
   then press the power symbol (**Auswahl bestaetigen**).
4. The mod creates a hidden dispatch desk and assigns a group. The station
   buttons change to individual vehicles. Recall the desk with its group key.
   The first fire desk normally uses **1**.

The optional server test uses `OE_GAME_DIR` and `OE_FUBMP_DIR` (the mod root).
It exercises fire antennas, separate assignments to stations 01 and 02,
vehicle selection and group recall with two clients.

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
pointers, so nothing can go around the protocol. The LAN adapter implements the same interface.

`net::Lan` owns the listener, TLS context and one Asio I/O thread. The optional mDNS
responder has its own worker. Each side presents a self-signed certificate. Before
`GameServer::connect`, peers exchange a binary WebSocket message containing the session
marker `OpenEmery/1`, game protocol, map key and content digest in `net::wire` encoding.
Only matching peers proceed. Socket handshakes and active connections together have
a limit of 12. The server requires `Hello` within 10 seconds of transport admission.

Each subsequent binary message carries one encoded game message. An empty binary message
acknowledges consumption of one message by the game. The socket worker timestamps received
messages. Incoming requests are limited to 64 KiB, replies to 16 MiB. Each direction has
a 32 MiB / 1024 message queue limit. At 64 outstanding messages, 4 MiB outstanding or one
second without consuming the oldest message the server skips new deltas for that client.
After draining it sends a full state. A peer stalled for 20 seconds is disconnected.
The guest allows 180 seconds for its post-load Hello while the host may still be loading.
The tick thread consumes up to 32 messages per remote peer per pass. LAN guests can submit
selection, group, camera report, UI, buy, sell and light commands. They use `Order` for
scripted orders. Debug logs and local setup notes stay on the host.

## Messages

A message is one byte of type and its fields: integers as varints, floats as their 4 bytes, lists
with their length (`oe/net/wire.hpp`). Decoding is bounds-checked and refuses unknown types,
leftover bytes, out-of-range enums and, from clients, numbers that are not finite.
`kProtocolVersion` must change with any change of the encoded form. See
[`protocol.hpp`](../src/net/include/oe/net/protocol.hpp) for the current version.

Protocol 75 keeps the Winterberg command set and takes protocol 74 of PR #9:
a client report of held mouse buttons for legacy scripts and `SetFireMaterial`
with the owning object. Clients report button changes, not every frame.
The server stores the buttons separately for each player and clears them on disconnect.
The Ctrl modifier for a priority order is read from the order's own key mask.
The exception for scripted equipment pickups is local to the server, not a wire flag.

Protocol 71 adds each player's `interface_parts` (what scripts show of the new interface) and
`cmd::SetInterface`.

Protocol 70 adds who is contaminated, the decontamination vehicles at work with the share of their
time left, and the particle objects a script or the map switched. `SwitchParticles` is game-only.

Protocol 64 adds the mouse wheel directions a script inverted to each player's `ScriptCamera`.
Protocol 63 sends the house in `SetPersonBehaviour::EnteredHouse` as a 32-bit
object ID. This preserves IDs above 16,777,216 in commands and replays.

Protocol 62 adds rotor dust to the numbered effects stream. The aircraft ID,
position and simulation time let clients replace an earlier cloud from the same
aircraft and skip expired effects on joining.
Protocol 61 includes script light and colour settings (`OELook`).
Protocol 60 adds an active flag to the flash command so scripts can end a pulse early.
Protocol 59 includes the person and inheritance flag in message group commands.

Protocol 58 adds the signed path-speed increment and the cutscene camera limit
flag. The mission timer flag selects a clock. Peers must agree on this version.

Protocol 56 includes the object animation name, start time, offset and playback
flag in `ChildStates`. A client can pose scenery even if it loaded the model
after the action ended. The game-only `MoveSound` command now also specifies
whether to preserve, enable or release looping on the existing sound handle.

Protocol 55 distinguishes setting, checking and removing a contamination area.
It adds the game-only `Expose` and `ContaminationByObject` commands and the
corresponding emitter action in completion events. Exposure rolls and DekonP
treatment run on the server.

Protocol 54 appends the game-only `ContaminationArea` command. The server owns
the areas and applies exposure. Clients cannot create sources or request exposure.

Protocol 53 adds `passengers` and `transports` to `CommandBar` for the first selected
vehicle the player controls. If the first selected object is inaccessible or not a
vehicle, both lists are empty. Each list has up to 12 object IDs in seat order, with
zero for an empty seat. The viewer takes health from the displayed snapshot and looks
up icons locally. Seat membership refreshes with the command bar (every 0.3 seconds
or on selection change), including when no command buttons change.

Protocol 52 adds the foreground house door ID to `Click` for hover and orders.
The server checks it against the target prototype before passing it to scripts.
Objects behind the target receive no door ID. The system-only `ShowCeiling`
command also carries its entrance and closing options and operation.

Protocol 48 carries the host's [fire mode](fire.md#fire-simulation-setting) in
`Welcome.original_fire`, including for late joins. The server simulates the selected
rules. Each client resolves the snapshot's one-based effect index against its local
prototype fire children or map fire zones, and uses the large flag to select the stage.
Zero identifies the object's own fire. Agent jets flag handheld extinguishers and
aircraft water drops use the numbered fire event stream. Textures, individual
particles and quality settings stay local. Both peers need the same protocol version.

Protocol 72 carries launch areas with the selected units' command bar. Each area contains
the map centre, click radius and a water target. The client sends an ordinary order with
the selected command and the target. Ownership, command checks and placement stay on the
server. For both hover and execution the server uses the higher of the active liquid
and the selected ground level. A click on a river therefore stays within 3D reach of
a ramp or a pontoon site even when the riverbed is far below the surface.
The shared snapshot carries the sorted indices of inactive liquids, including a
transition to an empty list. Clients use the same map entity order to hide the corresponding
surfaces. Water jets carry optional start and end widths. Movement commands distinguish
map stage IDs from object IDs and can track a moving rescue target.

Version 44 carries control teams in `LobbyRoster` and `Welcome`. The roster and
`LobbyRequest` carry a revision so an old Ready cannot confirm a new team.
Only the local host can call `Lobby::set_team`. Both peers need version 44.
Version 43 carries up to eight independent material video requests per player.
Each report can acknowledge one finished request. Destroying a texture removes
any renderer overrides using it as source or replacement.
Version 42 carries video messages, weather effects, tutorial state and host answers
(including the notice number and completed screen video request). Each client reports drawable mouse coordinates only after
a script requests them. The server records successful vehicle orders. New system commands
toggle named landing stages, set fog and hail and request a flash. Older peers cannot join.
Version 41 adds an up vector to camera reports and the peer poses introduced in
version 40. Both peers need the same version. Eye, forward and up specify position
and full orientation. The viewer interpolates the wireframe cube and arrow between
snapshots as a depth-tested scene instance. The HUD checks visibility before drawing
the name. **Ctrl+End** toggles the markers.

Version 39 hashes only effective gameplay files (selected map, prototypes, unit XMLs and
gameplay specs), unwraps legacy containers, normalizes text/XML line endings across
Windows/macOS/Linux, and adds an opt-in **Accept risk** override in the handshake.
Version 38 changed content fingerprints. Both players must update and restart before
hosting or joining, including when using the internet helper.

Version 37 unifies the earlier version 36 variants. It adds a lobby flag to `Hello`,
`LobbyRequest` actions and the `LobbyRoster` reply with each guest's seat. After content
matching, guests request lobby admission. The host sends names in seat order on
each change and the final roster with the start flag when confirmed. An empty
final roster signals a returning guest. Each loaded client sends a regular
`Hello` on its existing connection. The server withholds state and gameplay
until all those messages have arrived. An automatic reconnect in a running
client skips the lobby and goes directly to the regular `Hello`.

Version 35 adds self-click activation to `OrderDone`. The client checks that the
selection still matches before arming the command and sending `PickCommand`.
Version 34 distinguishes wait, no-op, digging and scouting, preserves unfastening
versus releasing and carries the disappearance delay in a single command.
Version 33 adds relative target rotation, path ID, direction and speed on path commands,
virtual areas and spawn points as command targets, and the area owner for script data.
Clients and servers must use the same version. Earlier additions include articulated
joints and outrigger lift (32), water and hose fields
(31), timed morphs (30), pointer selection and accepted target (29) and path debugging (28).

Earlier protocol changes

- 27 added a task's place and object (`FreeplayTask::position` and `target`).
- 26 added `Snapshot::freeplay`, `freeplay_tasks`, the fleet, `ScriptLog`, `Pointer::label`,
  `CommandButton::possible` and supervisor clips in text messages (`MessageKind::Supervisor`).
- 20 added the shot's hit zone and pierced cover in `ShotFired`, combat events and blood
  (`Snapshot::recent_combat_events`, `Snapshot::blood`), a person's `bleeding` and vest,
  `ObjectState::struggle`, `partner` and `sustained` in the mover fields, `cmd::SetArrestValue`,
  `keep_action` on `MoveTo` / `MoveWithHose` and `fight` on `Arrest`. Combat and police animations
  gained `ObjectState::pose` and `cmd::SwitchAnim::duration`.
- 19 added `RequestTargets` and `Targets` for the target highlight. 18 added `Click::behind`
  for map objects behind a hit. 17 added `cmd::MoveToPoint` and its action. 16 added held keys
  in `RequestCommandBar`. 15 added snow on vehicle roofs and 14 added weather and ground wetness.

| Client → server | Meaning | Who |
|---|---|---|
| `Hello` | join, with the protocol version | anyone |
| `SendCommand` | a `sim::Command`; the server sets the issuer. `as_game`: as the game itself | `as_game`: host |
| `Order` | a command script (or the default action) on what was clicked; `on_self` with a command is a button press, which runs the command on the unit if its `CheckTarget` takes it and otherwise leaves it picked (protocol version 26, [scripts.md](legacy/scripts.md#pressing-a-button)) | units the player may command |
| `RequestCommandBar`, `RequestPointer` | what `CheckPossible` / `CheckTarget` say | same |
| `RequestTargets` | which objects near the view the picked command accepts (the target highlight, below) | same |
| `PickCommand` | the command picked on the bar (scripts ask for it) | anyone |
| `Disembark` | Request an individual crew exit. The server verifies membership and control, rejects airborne exits and checks [diver eligibility](boat-launch.md#fuchsburg) on vessels. `LeaveVehicle` checks again when it runs. Carried patients exit with the carrier on land. Boats use `EmptyBoat` to transfer them ashore. | players controlling both the vehicle and person |
| `CallUnit` | send a unit of the catalogue in, from the entry or to `target` (the purchase panel's send to target, protocol version 25), with the crew chosen in its seats (`crew_chosen`, `crew`, protocol 26), paying its deployment costs; in free play only an owned vehicle at the base ([sim.md](sim.md) "Purchase"); `free` is a debug tool | anyone (`free`: host) |
| `Watch`, `RequestFireParams` | what the client's snapshots should carry (debug drawing) | anyone |
| `Control` | pause, step, time scale | host |
| `SpawnSquad`, `StartCallout`, `RequestDetails` | debug tools | host |
| `RequestPathDebug` | the pathfinding debug view of one unit, answered with `PathDebug` including nearby navigation triangles only when requested (protocol 49) (docs/debug-hud.md "Pathfinding") | host |
| `NavigatorReport` | navigator state and entry jump (protocol 50). The server resolves the selected catalogue vehicle and sends browser changes and jumps to the mission via `cmd::MissionInput`. | applied for the sending player |

| Server → client | Meaning |
|---|---|
| `Welcome` | player id, host or not, tick rate, map, setup notes, callouts, what can burn, host fire mode |
| `LobbyRoster` | player names and whether to load the map |
| `Refused` | incompatible, duplicate, full or closed game |
| `State` | the game's state after a tick (below), pause and time scale, tick statistics |
| `CommandBar`, `Pointer`, `OrderDone`, `SquadSpawned`, `Details`, `Targets` | answers (`Pointer` names the command a click there would run, for the status line; `CommandBar` marks buttons whose `CheckPossible` failed, both protocol version 26) |
| `ScriptLog` | the scripts' newest `System::Log` line, when it changed (the HUD's debug overlay; not game state) |

Messages are handled at the start of a tick (and while paused). A client keeps one command bar
and one pointer question outstanding, and asks again only when the selection or the target
changes, or after 0.3 s (bar) and 0.15 s (pointer). The bar is also asked again after each order
and when Shift or Ctrl changes, and both questions carry the keys held, since scripts read them.
Protocol 29 carries the selection in `RequestPointer` and the accepted object in `Pointer`.
The viewer submits up to 32 ordered ray hits for contextual orders and hover. The
server checks them against the selection and falls back to the ground when appropriate.
The server remembers the last bar it sent each client; a new one that differs is evaluated twice
and the second answer sent (`script::settled_command_bar`, [legacy/scripts.md](legacy/scripts.md#as-openemery-runs-them)).

`CheckPossible`/`CheckTarget` are answered by the server, not by a second script host on the
client: CINT allows one host per process, and scripts keep state that only the server has.

### Target highlight

While the player has picked a command that wants a target, the objects it could be used on pulse
blue (D-131; how it looks: [presentation.md](presentation.md#target-highlight)). The client asks
with `RequestTargets`: a serial, the selection, the picked command, where the view looks (the
camera's pivot) and a radius (as far as the screen's corners reach on the pivot's level, 1000 to
`kMaxTargetRadius` = 12000 units, about 120 m), and the keys held. The server
(`GameServer::Impl::targets`, `script::valid_targets`) takes the first `kMaxTargetUnits` (4) units
the player may command, the `kMaxTargetCandidates` (256) objects nearest the centre within the
radius (`sim::query_nearest`; hidden objects and the units themselves left out), and keeps those
for which `check_target` passes for some unit and the command leaves highlighting on
(`SetHighlightingEnabled(false)` turns it off, as ground commands do). It always answers with
`Targets`: the serial, the command and the objects, nearest first (empty when there is nothing).

When to ask (`net::TargetRequestPacer`, `oe/net/target_requests.hpp`): only while a command is
picked and the highlight is switched on; at once when the command or the selection changes;
again when the view has moved by a quarter of its radius, but not within 0.25 s of the last
request; otherwise every 0.5 s, since the world changes under a still camera. One request is out
at a time (given up after 2 s); a changed command or selection does not wait, and the client keeps
only the answer to its latest request, and only while that command is still picked. Dropping the
command clears the targets at once.

**Cost (expected, not measured).** A request is one `CheckTarget` call per candidate and unit
at most, on the server thread between ticks (it shows as receive time). Candidates of a type the
command does not take (`SetValidTargets`) and units without the command cost no script call, so a
command for persons in a street calls the script for the few dozen persons in view. At an assumed
10–30 µs a call that is well under a millisecond a request, and at most 256 × 4 calls, a few ms to
about 30 ms in the worst case, twice a second. Nothing at all while no command is picked. The
answer is a few hundred bytes at most. Scripts that log in `CheckTarget` (two mission commands of
the base game) log once a candidate; scripts that keep state from `CheckTarget` for `PushActions`
are safe, since an order runs both back to back on the same thread.

## Replication

`State` carries a shared part, encoded once per tick for everyone, and a part for this player.
A joining client gets everything (`full`). For a delta the client merges movers directly
from the previous frame into a recycled buffer and replaces events. Unchanged lists of
spawned units, lights, hoses and child states share storage between frames. A writer
detaches before editing, so interpolation can still read the older frame.

Each frame can carry the following updates.

- the object table (every object's fixed data). The server updates two sorted tables in
  turn from the last 512 edits recorded by `World`. Unchanged writes leave the revision
  alone. If a reader still holds the older table or the journal no longer covers it, the
  server builds a fresh table. The object table encoding is unchanged.
- moving objects field by field (position, heading, flags, health, …). Protocol 47 adds
  `ObjectState::vehicle_type` for grouping player vehicles by their current type, including
  changes made by scripts. Both peers need the same version. A person's pose for animation
  (`ObjectState::pose`, protocol 20: the other person, pose bits, counters of shots, blows, hits,
  throws and animation switches, [legacy/animations.md](legacy/animations.md)) is one field,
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
- free play's fleet ([sim.md](sim.md) "Purchase", protocol 26): owned, deployed and prices per
  vehicle, the base's spaces, whole when it changed,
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
- combat (protocol 20, [presentation.md](presentation.md) "Combat"): the last 128 shots, fist hits, injuries and
  deaths, numbered (`Snapshot::recent_combat_events`, keyed by number, so each event goes once and a view shows it
  once), and every person that bleeds or has a puddle of blood (`Snapshot::blood`, `{id, bleeding, puddle}`, keyed
  by id); `PersonState::bleeding` also travels with the persons. Blood pools, holes and sounds are each client's own,
- the prototype children a script switched on or off (protocol 24, `GameObject::SetChildEnabled`; BFERF's
  doctor / police / obese signs on an ambulance): `Snapshot::child_states`, `{id, on, off}` by child ID, keyed by
  object. Children outside the list keep their prototype or map defaults. Protocol 73
  adds `ChildStates::transforms`, sorted by child ID, with object-space offsets and XYZ
  rotations in degrees. Mesh IDs start at −2 and skip reserved IDs. Clients derive
  linked visibility and emission from the same light switches and clock as the lamps,
- the free play weather and whether a challenge is lost ([sim.md](sim.md) "Freeplay", protocol version 10),
- what scripts ask of the cameras and the music ([sim.md](sim.md) "Script camera and sound", protocol version 11); each client carries it out with its own camera and mixer; the camera is per player (a script's move reaches only its target, D-111) and travels in the per-player part,
- events of the tick,
- per player: selection, groups, messages, camera jumps, the watched object's route and fires,
  and the script interface ([sim.md](sim.md) "Script interface", protocol version 9): the
  player's own panels and everybody's, by element. A click comes back as `cmd::UiInput`.

The client keeps the last few states and plays them out on the server's **tick timeline**, a
little behind the newest ([Smooth movement](#smooth-movement), D-125). A local client with more than 600
unread messages stops getting deltas and gets a full state when it catches up. Numbers are exact
(no quantization yet). Interest management is not built: it would filter the state per client,
with that client's own baseline.

**Player values go to everybody** (E2 of the script extensions). Selection, groups and
messages are sent only to their player; script data of the player scope is in the shared part,
so a HUD or a `CheckPossible` can show what another player is doing, and it is encoded once
for all. It is therefore no secret between players: a value that is one must use a private
key, which then no client gets, not even the player it belongs to.

## Smooth movement

Reported 2026-12-17: in single-player, units move for about a second, then stand for about a
second, again and again. The path from the simulation to the picture has three places where time
can be lost, and before D-125 two of them turned every pause into a visible freeze:

1. **The client drew by arrival time.** `alpha` was the time since the newest state arrived
   divided by one tick period, clamped to 1, between the last two states. A state later than one
   period left the picture standing at `alpha = 1` until it came, and two states taken in one
   frame (a slow frame, or two that arrived together) made it skip one. Whatever the server
   does irregularly, the picture shows one to one.
2. **The server's loop could catch up in bursts.** A tick that ran late was followed by ticks
   without sleeping, up to five periods behind, so a pause was followed by a bunch of states
   sent a millisecond apart: exactly what 1 cannot hide.
3. **Work between ticks is on the tick's thread.** Everything a client asks for that runs a
   command script is answered in `receive()`, before the tick: the command bar of the selection
   (asked again every 0.3 s while something is selected), the pointer check (every 0.15 s while
   the pointer moves over the world, with a unit selected) and orders. On KH these run
   `CheckPossible` and `CheckTarget` of many commands in CINT. The tick's own periodic work also
   lands here: script timers, KH's master loop, the 10-tick LOD refresh
   ([sim.md](sim.md) "Simulation LOD"), the once-a-second cleanup of free play, the fire spread
   passes. Any of them that takes longer than a period is a pause.

**What is built** (the cause of a one-second pattern, a slow tick of something periodic, is
for the measurements below to name; 1 and 2 are fixed whatever it is):

- **Server loop** (`GameServer::Impl::run`): a tick starts at its time; a tick that ran late is
  **not** made up by a burst. The schedule moves on by one period, but never lags more than a
  quarter of a period behind `now`, so an overloaded server plays in slow motion at an even pace
  instead of in jerks. It measures itself (`GameServer::loop_stats()`, `LoopStats`): the tick,
  the snapshot and send, and the receive (script answers) apart, the interval between ticks, how
  late they started, ticks per wake-up and how many took more than a period, over windows of
  one second.
- **Client playout clock** (`GameClient`, `client.cpp`): the states of the last 12 ticks are kept
  by tick number. A clock in ticks runs at the server's pace (`tick_rate * time_scale * game speed`)
  and follows a **target**: the newest tick, advanced by the time since its arrival, minus the
  **playout delay**. The delay is 2 ticks (100 ms) and grows to 6 (never more than 0.35 s) by the
  jitter measured from the server's send times: a state that took longer than the ticks it
  covers adds its lateness (at most 4 ticks), and the peak fades with a half-life of about 7 s.
  The clock changes its speed (0.5 to 1.5 times) to close the gap, so a late tick shows as a short
  slowing and never as a jump or a step back; more than 8 ticks off it jumps (counted). With no
  newer state the picture goes on for half a tick (extrapolation, `alpha` up to 1.5) and then
  holds. `View` gives the two states the clock lies between (`previous`, `latest`), the clock's
  place between them (`alpha`) and `newest`, the newest state to arrive, for what must not lag
  (the player's own selection, tests of replication). Everything else the viewer shows follows the
  picture, about 100 ms behind the simulation, the price of a smooth one. A pause shows the newest
  state; after it the clock slows until the delay is back, so nothing goes backwards. The clock
  changes only in `update()`, so a frame sees one view.
- **Why by tick and not by time of arrival:** the server's send time (the transport stamps it,
  `Delivery::arrived`) tells how regular the ticks were; the tick number tells which state is
  next whatever the arrival. A LAN guest uses its receive times with the same playout code.

**Measuring** (needs `--sim`):

- `OE_VIEWER_VERBOSE=1 oe-viewer --sim <game> <mod> Maps/freeplay.e4m` prints one `net:` line a
  second to stderr: the server's tick, send and receive time (average / maximum), the period, the
  interval between ticks, ticks per wake-up and overruns; and the client's snapshot interval, states
  per frame, playout delay, how far behind the newest state it draws, jitter, how often it ran out of
  states (frames, runs) and clock jumps.
- The debug HUD's **Sim / Net** panel (F12) shows the same live, with a graph of the distance behind
  the newest state.
- Reading it: *tick max* or *receive max* above the period (50 ms) names the pause (receive: a
  command bar or pointer check; tick: the simulation, timers, scripts); *interval max* large with *ticks
  per wake-up* above 1 is a loop that ran behind; *ran out of states* growing means the delay is too
  small for the pauses there are (the pauses themselves are the thing to find); a smooth picture with
  *ran out* at 0 and a big *tick max* means the delay hides it, but the game itself still hitches there.

What the clock cannot hide: a pause longer than the delay (up to 0.35 s) is a hold, and
objects of the **reduced** and **coarse** LOD tiers move in steps of 0.1 s and 0.5 s
([sim.md](sim.md) "Simulation LOD"): in view they would look jerky, so the interest radii must
cover what the camera shows. Not done: smoothing a coarse object's steps on the client.

## Players and control

- The host is `PlayerId` 1 (`kHostPlayer`); 0 is "no player", further clients get 2, 3, …
  (up to 63). The viewer uses four seats. Each guest's TLS certificate fingerprint
  fixes its seat for this game. A second live connection with that identity is refused.
  Disconnecting clears the selection and view. Closed lobbies keep groups for reconnects,
  including hidden dispatch panels. The legacy multiplayer script API numbers the host
  0 and guests 1–3. Unowned objects still read as 0 through `GetPlayerMP`.
- A server without a lobby drops groups and reserves a remote seat for 60 seconds
  after disconnect and longer when it owns script data. On local pipes, only the name in
  `Hello` identifies returning players with script data. When all unused numbers are
  held, the lowest is reassigned and its script data cleared. The four-player limit counts
  current players independently of these player numbers.
- `Game::IsMultiplayer()` reports the server's session mode even when the host is alone.
  See [Free play start](sim.md#free-play-start) for the multiplayer mission scripts.
- Each player has its own selection, control groups and camera. Money is shared.
- A message about an object goes to its owner, to everybody if it has none. General hints are shared.
  Navigator state, tutorial text, notice answers, mouse positions and order history
  belong to the calling player. Changing the owner of a seat clears its interface.
- **Control policy**, checked on the server against the issuer: `Shared` (server default),
  `Owner` (viewer multiplayer), or any rule through `SimSetup::control` / `ServerOptions::control` (roles).
  Orders, command buttons, pointer actions and target highlights all use `Simulation::may_command`.
  It excludes injured and dead people from player orders, even in a mixed selection. They remain
  selectable for inspection and can still be targets of other units. The viewer clears the picked
  command and cached buttons as soon as the last selected responder goes down. A raw player
  command also requires the object to be commandable.

### Placed controls

The [original separates selection from orders](legacy/behaviour.md#selection-and-orders-engine).
In multiplayer OpenEmery gives the host initial control of squad vehicles and
squad members with commands added by the map. Their `kPublicSelection` flag lets
each player select them independently while visible and selectable. A command
on a wreck or civilian alone cannot turn it into a player unit. The rule leaves
script-created units and objects with only prototype commands alone.

An explicit owner assignment ends public selection, even when `SetPlayerMP(0)`
keeps the host as owner. Under Owner control the server then removes the unit from
selections and groups of players who lack control. A script calling `Select()`
does not grant command rights.

Old Hradecko's multiplayer map gives the shift manager a command, distinguishing
him from eight other people with the same prototype. Play observation is that
any player can select him in the original. OpenEmery still uses the prototype
role for all nine ([person placement fields](formats/e4m.md)).

### Team control and seat limits

`ServerOptions::teams` extends the Owner policy for a frozen lobby. It has
one entry per seat, host first. Zero means Solo. Nonzero team numbers grant
mutual control without changing the owner, script identity, messages, selection
or groups of either player. Unowned objects remain outside the grant. The
server checks the current owner for every order. On transfer, players who lose
control also lose that unit from selections and stored groups, including groups
kept across a disconnect. A returning identity receives
the same team even after changing its display name. Open rosters, duplicate or
empty guest identities, a team count different from the seat count and combining
teams with a custom control callback are rejected.

The engine's `net::Lobby` constructors accept an optional final capacity
including the host (1–16, default 4). Set it on both ends. Pass the host's
`capacity()`, `identities()` and `room().teams` to `ServerOptions::max_players`,
`lobby` and `teams` after Start. The LAN listener permits up to 16 connections
including at most 12 simultaneous handshakes. The shipped menus, CLI, legacy
mods and internet listings still target four players. Larger games need
qualification under loss and script load before raising the public limit.

## Not done yet

- A graphical server browser, mod downloads and host
  migration. Losing the host ends the game. A dedicated server remains optional.
- A script API to list the players currently in the game.
- Questions about the original's multiplayer that are open: who may
  command units that scripts create without an owner, and what other players see (messages,
  hints, selection).

## Cost

`oe-sim net-bench <game> [mods...] <map>` runs the server with one client, a squad and a few
fires, and reports the time and bytes per tick (numbers: [performance.md](performance.md)).
