# Checking the base campaign

For the player-facing flow see [Campaign in oe-game](game.md#mission-briefings).
The numbered missions use installed maps and scripts. Campaign order comes
from the mission's `order` field. The unit list uses its `index`, so for
example the fifth operation is Mission 13 and uses Mission 13's roster.

## Playing a mission on Linux

From a configured check build, launch the campaign list directly with

```bash
cmake --build --preset check --target oe-game
./build/check/apps/oe-game/oe-game --page campaign "$PWD/reference/game/911 - First Responders"
```

Choose the operation, select **Briefing**, then **Start** after reading the orders.
Missions 17 and 18 have a [deployment planner](game.md#overseas-deployment).
Use **Next mission** on the results screen to continue in campaign order.

## Checking rescue objectives

When a rescue task stays open, check the script's [mission counters](sim.md#missions-and-triggers).
`Injured Persons` includes patients in an ambulance and bodies awaiting removal.
`Dead Persons` counts bodies still in the world. Adding the two gives a useful
zero test for a cleared scene, but counts some people twice. `Person deaths`
is cumulative and can still fail an objective after the bodies have left.

## Checking command availability

`SetPossibleExists` tests the mission counters shared with the corresponding
`Game::Exists…` queries. One positive match enables a combined mask. Zero
matches nothing. A script can change a live counter until the next census.

- `Accessible Houses` counts visible open-house actors with the accessible
  flag and the roof still on. `Locked Houses` checks the entrance. A locked
  interior door by itself does not enable the forced-entry command.
- `Free DLKs` counts visible working ladder trucks except an installed truck
  moving its basket. Whether someone is in the basket is a separate target
  check. `Free hose connections` counts each free hydrant and each GTF with
  a spare connection once. OpenEmery uses the configured connector count.
- `Cutable Objects` counts the flag, even on a hidden object. `Cutable nb Objects`
  excludes hidden and burnt-out objects. `Cutable_Objects` is the command count
  and excludes hidden and actively burning objects. The general `Coolable Objects`
  and `Coolable nb Objects` counters each start at one, while `Coolable_Objects`
  counts actual cooling targets.
- `ExistsObjectWithFlagSet` and `ExistsNormalObjectWithFlagSet` each accept one
  supported flag. `GetNrObjectsWithFlagSet` scans for any bit in the mask and
  counts each match once, independently of counter overrides.

## Running the scenarios

From the repository root with the game installed under `reference/game`:

```bash
cmake --preset check
cmake --build --preset check --target oe_tests_server
export OE_GAME_DIR="$PWD/reference/game/911 - First Responders"
ctest --preset check -j 6 -R 'campaign: Mission [0-9][0-9]' --output-on-failure
```

Without the environment variable the scenarios skip. Match a single number
such as `-R 'campaign: Mission 17'` to investigate one map. Each case runs
in its own process with a local client and an integrated server. The mission
script must report success. The first mission also checks a failure route.
The separate [startup check](sim.md#campaign-checks) runs without orders.

## What the scenarios cover

These are accelerated gameplay tests. They exercise selected command scripts
and simulation actions, skip journeys and sometimes supply extra responders
or move casualties to a clear pickup point. Several use direct water drops
or load patients straight into ambulances, and they teleport units and, in
some missions, civilians. They show that the script's objective logic can be
satisfied under those conditions. They do not show that a mission is playable,
measure its difficulty or prove that every action is reachable with the mouse.

The forced steps are named as such in the test code: `force_spawn` (free units next to
the work), `Scene::teleport` (skipped journeys), `force_release`, `force_transport`
(no treatment or stretchers), `force_air_drops` and `force_extinguish`. The last two
fail if an outdoor fire is left while the mission is still running, and a forced-setup
switch use fails unless the script switches the object's light off.

| Mission | Route checked |
|---|---|
| 01 | Guided dispatch, first aid, lifting, pulling the plank, collapse and evacuation |
| 02 | [Tyre yard](mission02.md), locked office, suppression, treatment and transport |
| 03 | Shortened stakeout, exchange, arrests and medical evacuation |
| 04 | [Stadium](mission04.md), shears, crane and ambulance crews |
| 05 | Helicopter searchlight, pursuit and arrests at the station |
| 06 | Thirty seconds under cover, both sniper arrests and informant escort to base. Other casualties and fires are forced away |
| 07 | Mine switches, submerged truck recovery, wrecks and casualties |
| 08 | Boat pickups, underwater searches and helicopter rescues |
| 09 | Blackout collisions, towing, hacker, looters and bank fire |
| 10 | Fireworks factory owner, resistance and arrest |
| 11 | Airport switches, pilot extraction, ladder access, indoor debris and firefighting |
| 12 | Oil shutoff, worker rescues and suppression |
| 13 | Bridge installation, wreck recovery and swimmers during the collapse |
| 14 | Jump pad, train wreck recovery, passenger rescue and all three falling carriage cutscene phases |
| 15 | Summit fires, police response and transport |
| 16 | Stage rescue, jump pad and crowd arrests |
| 17 | Generator, lab access, documents, decontamination and evacuation aircraft |
| 18 | Fuel supply, negotiation, boarding and capture of the hijackers |
| 19 | Ventilation panel. The tunnel entry order is only checked as queued, then cancelled; civilians are teleported out |
| 20 | Ladder rescues, earthquake casualties, second briefing, flood dives and transports |

More details are in [police missions](mission-police.md),
[disaster rescues](mission-rescue-checks.md), [water rescues](campaign-water.md)
and [campaign actions](campaign-actions.md).

## Outstanding manual checks

- Drive from entry points and back, especially after roads or bridges change.
- Check command availability, targeting and visibility from the normal camera,
  including window, roof and underwater rescues.
- Play through delayed hazards, timed failures and alternative branches.
- Check the film, camera, speech, objective text, result and efficiency against
  each operation. Results are collected from the terminal server snapshot.
- Test back-to-back play in campaign order. The menu records base best scores.
  It does not simulate city management between operations.
