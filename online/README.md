# Internet multiplayer

The [game menu](../docs/multiplayer.md#internet-play) starts the adjacent `oe-online`
helper automatically. The command-line launcher can also start `oe-viewer`. One player runs the
game server and up to three guests join it. Players need the same engine protocol,
map and mounted game/mod files as in [LAN play](../docs/multiplayer.md#lan-play).
No player needs a Steam account, router configuration or a separate VPN.
Host and join through **Multiplayer** or use the commands below. Starting the game
unlists a public room under the same ID. Only the original seats can reconnect.
Mod downloads are future work.

## Build and play

Run in the project root. Install Go with toolchain auto-selection enabled (the module
pins Go 1.26.12), then configure CMake again so it finds `go`. The usual C++ viewer
build still works without Go.

```sh
cmake --preset check
cmake --build --preset check --target oe-game oe-online
online=./build/check/apps/oe-viewer/oe-online
game="reference/game/911 - First Responders"
```

Run `./build/check/apps/oe-game/oe-game "$game"` for the graphical browser.
For a community directory set `OE_DIRECTORY=host:port`, optionally `OE_DIRECTORY_CA`
to a PEM file and `OE_STUN=host:port` before starting the game. The menu runs the
helper in `menu` mode over private pipes. Only the lock flag goes to the helper.
Closing the game closes the pipes and releases the registration and routes.

The following command-line examples assume the variables above are set in that terminal. Use the actual path
to your installed game. The options after `--` go to the viewer.

**Host a public game** with an optional room password. Remove `--locked` for open play.

```sh
"$online" host --name "Friday freeplay" --locked -- --player Alex "$game" Maps/freeplay.e4m
```

**Browse and join.** The list shows ID, occupancy, lock, name, map, mod label and game
protocol. Locked games remain visible. Incompatible protocol versions are marked.
Replace `ROOM_ID` with the first column. The launcher prompts for a password when needed.

```sh
"$online" list
"$online" join --room ROOM_ID -- --player Kim "$game" Maps/freeplay.e4m
```

**Host privately.** Share the code shown in the host terminal only with invited players.
Type `rotate` and press Enter there to replace the code. Existing connections survive,
but a disconnected guest needs the new code to rejoin. Close the game to stop hosting.
The private room is absent from both LAN and internet lists. Add `--locked` to require
a password as well. Guests omit `--room` and paste the code at the hidden prompt.

```sh
"$online" host --private -- --player Alex "$game" Maps/freeplay.e4m
"$online" join -- --player Kim "$game" Maps/freeplay.e4m
```

- Use `--mods "Name version"` on the host for the listing when playing a mod. Supply
  the mod directories between the game and map paths on every machine. The label is
  host-supplied. Actual content compatibility is checked by the viewers.
- `--relay` before `--` skips direct connection attempts. Each peer's route appears
  in the terminal. Direct play can expose public and local network addresses to the
  other peer. The directory sees both public IPs, room information, invitations and
  signaling. Even on relay, the host receives the guest IP seen by the directory for
  bans under **F12 → Sim → Sim → LAN**. A ban can include everyone sharing that IP.
- Guests normally trust the selected directory for the host fingerprint. For extra
  assurance compare it privately with the host and use `join --pin HEX` before `--`.
  Room passwords are checked inside the viewer-to-viewer TLS connection. Use a
  session-specific password. Avoid recording the private host terminal. Automation
  can set `OE_JOIN_CODE` and `OE_ROOM_PASSWORD` in the launching environment.
- On Linux, to try multiple guests locally, prefix each additional invocation with a
  different `XDG_DATA_HOME`, for example `XDG_DATA_HOME="$PWD/build/guest2"`. Each profile
  has a separate installation key. The server keeps a disconnected seat briefly.
- For a community service, pass `--directory example.org:8443` on every command.
  Add `--ca /path/to/cert.pem` for a privately distributed trust anchor. The STUN
  host defaults to the directory host and UDP port 3478. Override with `--stun host:port`
  or disable with `--stun ''`. Only use deployments you trust.
- The built-in endpoint is `play.nazev.eu:8443`. The pilot uses a dedicated public
  certificate in [official.pem](internal/wire/official.pem), also valid for
  `82.70.237.49`. A DNS failure on the built-in endpoint uses that IP and still
  verifies the hostname. `--connect host:port` overrides just the TCP destination
  for diagnostics. A failed certificate check always aborts.

## How a connection works

1. The host viewer binds an ephemeral IPv4 loopback port without LAN advertisements.
   A per-launch random key authenticates local bridge connections. The host gives the
   launcher its local port, certificate fingerprint, game protocol and logical map key.
2. The launcher registers a room over outbound TLS 1.3. Heartbeats update occupancy
   (including pending introductions) and keep the room live. A broken connection
   removes the listing, or it expires after 45 seconds. Re-registration uses the same
   credential and ID. The directory stores no persistent player or room database.
3. A guest resolves a public ID or exact private code. The directory sends a unique
   ticket and the observed source IP to the host. The host automatically accepts
   while it has space, presenting the ticket on a second outbound TLS connection
   within four seconds. Until then the directory forwards nothing. One ticket pairs
   exactly two existing sockets. The service never opens a connection on behalf of
   a user to a destination supplied by that user.
4. The launchers exchange a WebRTC offer and answer over the pair. They gather UDP
   candidates, including STUN mappings, and try ICE for three seconds after signaling.
   Both must confirm a reliable ordered data channel before the pair closes. Otherwise
   the same paired TLS sockets carry the stream. This deployment uses a paired TCP
   relay instead of a general TURN service. Once direct, gameplay continues through
   a directory outage. A relayed connection depends on the service.
5. The two viewers establish the existing mutual TLS/WebSocket protocol over the
   selected route. The guest verifies the host pin before password submission.
   Both check map, content and protocol. The host checks a fixed-length password
   field, bans and capacity before admitting the player. The game challenges the
   same installation identity again on reconnect. No game files go to the service.
   A lost link causes fresh introductions for up to a minute. Losing the game host
   ends the session.

## Directory protocol v1

The TLS ALPN is `oe/1`. Each control frame is a four-byte big-endian size followed
by up to 65,536 bytes of UTF-8 JSON. See [wire.go](internal/wire/wire.go) for field
names, validation and ID derivation. The first request selects the operation.

| Request | Response and lifetime |
|---|---|
| `list` with optional `ID` cursor | `rooms` with up to 16 public rooms sorted by ID and an optional next cursor |
| `lookup` with exact `ID` | `room` with public fields including the host fingerprint |
| `host` with `Room` and `Owner` | `registered`, then host sends `alive` with `Players`, service sends `ping` and `invite` with `Ticket` and `IP` |
| `join` with `ID`, matching `accept` with `Ticket` | Both receive `paired`, then exchange framed `offer` and `answer` with SDP, then `direct` or `relay`. Either can request relay immediately. Relay switches to opaque bytes |
| Refusal | `error` with bounded `Error`, then close |

All IDs are 128-bit hex values derived from independent random 192-bit owner credentials.
Private IDs are bearer invitations. Only the owner credential can register that ID.
The service trusts no caller-supplied IP address. Rate limits apply to connections,
lookups, joins, per-room introductions and STUN. Passwords and installation private
keys never appear in the directory protocol.

## Operate your own service

Use a DNS-only A record. Permit stateful ingress from players to destination TCP
8443 and UDP 3478 with unrestricted source ports in the host firewall and cloud rules.
The UDP endpoint answers only IPv4 STUN Binding Requests. TCP can still relay when UDP
is blocked. This is a TLS application protocol and needs a direct endpoint or TCP
passthrough. Do not put an HTTP proxy in front of it.

Build in `online/` with `CGO_ENABLED=0 go build -trimpath -o oe-directory ./cmd/oe-directory`.
For a Linux ARM64 target set `GOOS=linux GOARCH=arm64` too. Install the executable
root-owned at `/usr/local/bin/oe-directory`. Use a locked system account named
`openemery` with its own group and no login shell. Install a certificate for your
hostname and its private key at `/etc/openemery/{cert,key}.pem` readable by that
group only and root. Keep the key off clients and out of Git. A public CA works with
the system roots. For a private CA or self-signed certificate, distribute the public
trust anchor separately and verify it out of band.

Install [openemery.service](deploy/openemery.service) in `/etc/systemd/system/`.
Run `sudo systemctl daemon-reload` and `sudo systemctl enable --now openemery`.
Check `systemctl status openemery` and `journalctl -u openemery`. The service runs
with no capabilities and a writable state directory at `/var/lib/openemery`.
A stop or restart interrupts relayed players. Existing direct games can continue.

The defaults allow 128 rooms, 256 incoming sockets and 48 simultaneous pairs.
One IPv4 address or IPv6 /64 may hold at most 4 rooms, 24 incoming sockets and 6 pairs
as a guest, and may have an eighth of the daily allowance (at least 256 MiB) relayed
as a guest per UTC day (kept in memory, so a restart resets it).
The host's helper lets one address hold two connections younger than 30 seconds and
ignores it for 5 minutes after 8 shorter ones in a row, which also limits password guesses.
Forwarding is limited to 1 MiB/s per direction per pair and 6 MiB/s overall, with a
20 GB decimal daily allowance (`-daily`). Both directions including paired signaling
count. The service reserves 16 MiB blocks in `relay-budget`, logs at 80% and on the
last reservation, and resets at UTC midnight. An exhausted budget blocks new pairs
including direct introductions. This is an application payload allowance. Monitor
provider traffic separately for TLS overhead, control traffic and STUN.

The pilot certificate expires **2029-12-19 UTC**. Distribute a trust bundle containing
the replacement public certificate alongside the old one before switching the server,
then remove the old certificate after the rollout. Never distribute the private key.

## Verification

Run `go test -race ./...` and `go vet ./...` in `online/`. The tests use an independent
TLS service, exercise private visibility, owner and ticket checks, quota persistence,
ordered large transfers, forced relay and automatic fallback with all ICE candidates
removed. A subprocess test covers menu registration, listing, pin mismatch, relay,
unlisting on Start and reconnect lookup. The direct test needs a usable network interface. Build and run the C++
network and server tests as described in [building.md](../docs/building.md).
For an end-to-end check use a locked public room and a hidden room, reject a wrong
password, then join two guests normally and one with `--relay`. Confirm the three
routes, player numbers and listing removal on shutdown. Repeat against a community
endpoint. Use distinct networks when evaluating real NAT behavior.
