# M7 multiplayer design

**Proposal.** One player hosts the authoritative game. Each guest connects to that player,
preferably directly. Start with **four players including the host**, then qualify 16.
No account, Steam client, router setup or VPN should be required for ordinary internet play.
[Phase 1](multiplayer.md#lan-play) is available in `oe-viewer` through the command line.
It uses Boost.Beast for LAN play (D-138). The graphical browser, interface selection
and internet services below remain proposals.

## What players see

| Join via | What the host enables | How the guest connects |
|---|---|---|
| LAN | Advertise on selected local interfaces | Pick a discovered game |
| Direct | Listen on a chosen port | Enter IPv4, bracketed IPv6 or hostname and port, including a tunnel address |
| Public | List the room, optionally set a password | Pick it in the internet browser. Locked rooms stay visible with a lock icon |
| Private | Create an unlisted room | Enter a revocable random join code. The host can also require a password |

Keep private rooms out of both browsers. Disable manual entry for a private room unless the
host explicitly enables it and the same invitation is checked. Never let a second entry
point bypass a password or ban. List room name, map, mod names and versions, slots, game
protocol, joinability and lock status. Show incompatibilities before connecting. Show each
guest's actual route (direct or relayed) and ping in the lobby.

## One game server, two optional internet services

```text
 Host PC                                           Guests
 local GameClient ── in-process ── GameServer
                                     ├── direct ─── Alice
                                     ├── direct ─── Bob
                                     └── TURN ───── Carol

 Host and internet guests ── HTTPS/WSS ── directory and signaling
```

Only Carol's traffic uses the relay. The host still sends one copy per guest. The directory
introduces peers and the relay forwards encrypted packets. Neither loads game data, runs
scripts or resolves orders. Guests need no connections to one another for normal play.

**LAN and manual IP first.** Advertise a [DNS-SD](https://www.rfc-editor.org/rfc/rfc6763.html)
service over [multicast DNS](https://www.rfc-editor.org/rfc/rfc6762.html) on the local link.
Treat advertisements as hints and expire stale entries. Both paths use the same direct
listener. Start with binary WebSockets over TLS on one TCP port so even tunnels that only
forward TCP work. Pin the host certificate on first use, offer out-of-band fingerprint
comparison before trusting it and warn on changes. First contact without comparison trusts
the network. A manual internet join needs a reachable address and port.

**Internet directory.** Run a small standalone service with an in-memory room registry.
The host opens an outbound authenticated TLS connection, registers the room and renews its
listing periodically. For example, heartbeat every 15 seconds and expire after 45 seconds.
Authenticate updates with a per-room owner credential. Keep the stable room ID separate
from that credential and the invitation. Serve paginated public listings and exact private
code lookups. Generate codes with a secure random source, throttle guesses, rotate on demand
and keep codes out of logs. Scope codes to the selected directory. A shareable invite can
include its address. Confirm unfamiliar services before contacting them.

**Internet connection.** Exchange connection offers, fingerprints and network candidates
through the directory only for the joining pair. Use a reliable ordered
[WebRTC data channel](https://www.rfc-editor.org/rfc/rfc8831.html) for the game.

1. Try [ICE](https://datatracker.ietf.org/doc/html/rfc8445) with direct candidates first.
   STUN helps peers learn their public endpoints. ICE checks which paths actually work,
   including IPv6 and UDP hole punching. UPnP can be off at both ends.
2. If checks fail or exceed a short connection budget, automatically retry that pair with
   [TURN](https://www.rfc-editor.org/rfc/rfc8656.html) available. Test TURN over TLS/TCP
   for networks blocking UDP before promising support. If all paths fail, explain whether
   the service was unavailable, at capacity or unable to establish a route.
3. On path loss, stop transfers, reconnect that guest, recheck admission and send a fresh
   full state. A lost guest link alone must never trigger a change of host.

Evaluate [libdatachannel](https://github.com/paullouisageneau/libdatachannel) for the internet
adapter and [coturn](https://github.com/coturn/coturn) for STUN/TURN. Before choosing,
check Windows, Linux and macOS builds, certificate pinning, selected route reporting,
message limits and the ICE backend's TURN transports. With no independent peer identity,
online players trust the signaling service to deliver the correct fingerprints
([WebRTC security model](https://www.rfc-editor.org/rfc/rfc8827.html#section-4.3)).
Explain that a direct connection reveals network addresses to the other endpoint.

### If OpenEmery shuts down

LAN and manual IP must start with **zero requests to official services**, even on a fresh
install. No central login, certificate issuer specific to OpenEmery or online version check.
Publish the directory source, versioned protocol, sample deployment with coturn and endpoint
settings together. A community can run the entire stack on its own domain without rebuilding
the game. Keep relay secrets on that deployment.

An established direct game continues if the directory disappears. Hosts re-register after
a restart. Listings, code resolution and new introductions need a working directory.
Relayed paths depend on the relay and credential renewal. If it disappears, retry direct
where possible. Two unreachable peers still need a working intermediary. Test a replacement
deployment with all official domains blocked.

## Joining safely without accounts

- Give each installation a locally generated key pair. Prove possession on each fresh
  connection using an established authentication library. Bind admission to this room,
  host generation and transport. Reserve a disconnected seat briefly for that key. Display
  names are editable labels. Today `guest_number` can return script data by name alone.
- The host validates the invitation, password if set, bans, capacity, protocol and content
  before admitting a player. Check the room password only over the protected peer channel,
  [throttle failures](https://cheatsheetseries.owasp.org/cheatsheets/Authentication_Cheat_Sheet.html#login-throttling)
  and never send it to the directory. Limit pending joins and their cost.
  Recheck capacity after any download. Never grant host privileges to a remote `Hello`.
- Let hosts kick and ban by IP and optionally by installation key. For direct sockets use
  the observed peer address. For internet joins also check the source address observed by
  the directory over its authenticated signaling connection, bound to that join attempt.
  Use this address for relayed joins. Never ban a shared TURN endpoint or trust an address
  supplied by a guest. Clearly label what was observed. VPNs, shared addresses and changing
  keys make bans imperfect. Keep personal ban lists local and session bans out of public metadata.
- The directory checks for an active room and host acceptance of the signaling request
  before issuing time-limited relay credentials. This can happen automatically, before the
  encrypted game connection exists to check a password. Limit issuance by IP and room, block relay
  access to private and infrastructure addresses, cap allocations and bandwidth, and alert
  on total egress. [coturn settings](https://github.com/coturn/coturn/blob/master/examples/etc/turnserver.conf)
  cover credential expiry and quotas. Test renewal during long games.

### Matching content and optional downloads

Compare an ordered manifest of the mounted game version, map, required mods and file
digests. Show the exact mismatch. Everyone supplies their own game. Only offer mod content
the host has permission to share, from an explicit package list. Never serve arbitrary VFS
paths, base game files, local settings or logs.

**Off by default.** The current host must enable sharing and the guest must accept the
package and size. Require an active direct game connection and a separate, rate-limited
direct transfer connection bound to the same peers. Exclude TURN on both ends of that
transfer, reject relay candidates and refuse unknown routes. Cancel on route loss, relay
fallback or host change. Never queue mod bytes on a channel that can switch to TURN.
Relayed guests can install the required version themselves and retry.

Stage files in a [bounded isolated cache](https://cheatsheetseries.owasp.org/cheatsheets/File_Upload_Cheat_Sheet.html).
Reject path escapes, links, duplicate normalized names and excessive expanded sizes.
Verify sizes and digests before activating the package.
A matching digest only establishes which bytes arrived. Legacy CINT scripts are
[unsandboxed](decisions.md#d-022--2026-12-14--legacy-script-host-one-cint-per-process-original-preprocessing-contained-errors).
Never auto-run downloaded scripts or implicitly authorize a guest to run them as a new host.

## Engine boundaries

- Keep `make_local_connection()` for single-player and the host's own client. Add the remote
  adapters behind `net::Connection`. Run discovery, signaling, I/O and transfers off the
  tick thread. Hand an admitted connection and verified identity to `GameServer::connect`.
  Preserve the existing `Hello`, `Welcome`, full state, then delta sequence. Version the
  session handshake independently and bump `kProtocolVersion` for game wire changes.
- Preserve reliable message order. Current deltas depend on the preceding state. Chunk
  large messages, including full joins, below negotiated limits and bound reassembly bytes,
  counts and time. Start with at most [16 KiB per chunk](https://www.rfc-editor.org/rfc/rfc8831.html#section-6.6).
  Replace reliance on exact remote `unread()` with receiver progress acknowledgements,
  queue bytes and age. When behind, skip **new** deltas for that peer, drain, then send
  a full baseline. Disconnect persistently stalled peers. Never block the simulation.
- Keep game changes on the command path. Audit guest commands, script arguments, debug
  messages, logs and expensive requests before opening public rooms. Report multiplayer to
  `Game::IsMultiplayer()` from session mode, including while the host waits alone.
- Make the first lobby cap four total even though `ServerOptions::max_players` currently
  defaults to 32. Keep the limit configurable. Separate the current host role from
  `PlayerId` 1, including script fallbacks, navigator reports and permissions. Preserve
  player IDs, ownership and control policies across reconnects and migration.

## Host migration

Build lobby handoff first. **A full client snapshot cannot restart a game.** It omits
private script data, full timers and pending work. Replaying inputs across machines also
depends on determinism the engine does not guarantee (D-007).

1. Choose a willing, trusted backup with matching content and a reachable route. Explicitly
   authorize it to receive private server state and run the installed scripts. Pre-share
   reconnect details with the other players so LAN recovery can work without a directory.
2. Build a versioned server checkpoint at a tick boundary. Include object IDs, world and
   physics state, RNG streams, pending commands and actions, mission and script state,
   timers, event subscriptions, player seats and session rules. Exclude machine credentials
   and raw pointers. Validate before restore. First prove save, stop and restore in a fresh
   process, especially CINT globals, object references and callbacks. Advertise migration
   support per game and mod only after this works.
3. **Planned exit.** Pause at a tick, transfer the final checkpoint and wait for successful
   restore. Hand off authority once, update the listing or LAN announcement, reconnect by
   identity and send everyone a full state. Keep the old host available if preparation fails.
4. **Crash.** Periodically send checkpoints to the backup and track the last one acknowledged.
   Show its age. Recover automatically from that tick when safe. Recent progress may be lost.
   Discard stale commands and old replication baselines. Never silently replay an order.
5. To avoid two hosts after a network partition, require a majority of the agreed voters
   for automatic takeover. Use a tested consensus implementation for authority leases and
   membership changes. The old host must pause before its lease expires. A successor waits
   for release or expiry, then acquires a higher generation. Reject stale generations.
   The backup needs a way to contact voters independently of the old host.

With four players, [three votes suffice](https://etcd.io/docs/v3.5/faq/#why-an-odd-number-of-cluster-members).
For two players online, offer a third vote from an optional witness on the directory
machine. Its vote must survive restarts independently
of the in-memory room list. Both players together can continue if the witness vanishes.
With only two players offline, a lone survivor cannot safely distinguish a crash from a
partition. Offer explicit recovery as a new private session if a valid backup exists.

Keep session bans and the password verifier up to date privately on the trusted backup.
For online games, register its key with the directory in advance. Require proof of the
handoff or election to update the same room and preserve its code. Rotate owner credentials
and revalidate reconnects. Keep sharing disabled until the new host opts in. If the checkpoint,
trust or connectivity requirements fail, explain why recovery is unavailable in the lobby.

## Bandwidth and rollout

[Recorded base freeplay traffic](performance.md#replication-server-and-client-d-093)
averaged 5.5 KB per tick per guest at 20 Hz. Using decimal units, that is 0.88 Mbit/s
and 0.396 GB per guest-hour. These are planning estimates for downstream game payload only.

| Total players | Host upload | Relay egress if all guests use TURN | Egress per such hour |
|---|---:|---:|---:|
| 4 | 2.64 Mbit/s | 2.64 Mbit/s | 1.19 GB |
| 16 | 13.2 Mbit/s | 13.2 Mbit/s | 5.94 GB |

Count only relayed guests for relay costs. Budget separately for headers, retransmissions,
guest commands, join bursts and checkpoints. Start with a private pilot on the 100 Mbit/s
uplink if publicly reachable. For public rooms use a VPS with a transfer cap and monitoring.
Track relayed guest-hours, bytes, connection failures, join time and queue age before scaling.

| Step | Exit check |
|---|---|
| 1. Direct play | Four players on LAN with internet unplugged. Discover, join through a TCP tunnel, reject mismatches, ban, reconnect and resync a slow guest |
| 2. Internet | Public, locked and private rooms. Two direct guests plus one forced relay with UPnP off. Repeat against a community deployment |
| 3. Sharing | Transfer a permitted mod directly. Force failover mid-transfer and verify zero mod payload reaches TURN |
| 4. Migration | Start checkpoint experiments alongside step 1. Prove graceful handoff, crash rollback, partition safety and unsupported-mod behavior |
| 5. Scale | Qualify 16 players under loss, concurrent joins, heavy script load and backup transfers |

A dedicated `oe-server` is optional. Only add it if it is straightforward and **under 1,000
lines** of dedicated-only code including startup, configuration and shutdown. It would mount
the same files, create the same server and reuse the listener and lobby without a local
player. Skip it if it needs another simulation path or substantial special cases.
