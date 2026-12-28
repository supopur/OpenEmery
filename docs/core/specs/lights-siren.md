# OECore spec: lights and siren

Module 3 of [core-bundle-plan.md](../../core-bundle-plan.md). Written 2026-12-28 from KH's scripts
(read, not run). It describes what the player gets, not how KH implements it.

The module **already exists** in the `OpenEmery-Core` repository (`core/lights/`, read at commit
`52251a3`; read, not run). This spec records KH's behaviour and where the module differs, so the
differences can be decided before KH switches to it. KH does not use OECore yet.

## Controls in KH

| Control | What it does | Offered on |
|---|---|---|
| Blue lights | On: blue lights and the vehicle's emergency speed. Off: lights and siren off, civil speed back | vehicles in service |
| Siren | On: blue lights on, the vehicle's siren loops and follows it. Off: loop stops, radio status 4 is set | vehicles in service, and vehicles whose name starts `AB_` |
| Hazard lights | Both blinkers on or off | vehicles in service |
| Scene lights | Special lights on or off | vehicles in service |
| Automatic siren | Turns the automatic response of move orders on or off | every vehicle |
| Traffic redirect on / off | See "Traffic redirect" | every vehicle that lists it |

## Behaviour

**Siren**
- The siren ends by itself, at latest about 2 s after the vehicle stops moving, is destroyed or
  hidden, has its blue lights switched off, or the sound stops. So a manually started siren does
  not keep playing on a parked vehicle.
- Ending it sets radio status 4.

**Move orders with automatic response on** (a right Ctrl on the order suppresses it)

| Distance to target | Effect |
|---|---|
| over 600 units | emergency speed, siren and blue lights |
| 600 units or less | speed 6, no lights |

A move order with right Ctrl while blue lights are on switches them off. Every move order switches
scene lights off.

**Extending light bars.** Vehicles `PP_10_09`, `PP_10_12` and `PP_10_13` play `BLUELIGHT_OUT` when
blue lights go on and `BLUELIGHT_IN` when they go off.

**Other commands that touch lights:** boarding a vehicle switches its blue lights off; loading onto
a carrier switches them on.

**Traffic redirect**
- Refused, with a hint, on a vehicle standing in the area named `AUTOBAHN`.
- Switches blue lights on, toggles the hazards, and makes passing traffic steer around a zone
  behind the vehicle (about 100 to 250 units back).
- A vehicle with a patrol path (`patrolpath01` to `03`) starts patrolling.
- Ends on the off button, or when the vehicle drives off, smokes or is destroyed. Ending removes
  the traffic zone and switches scene lights off.

## Interface facts (must match KH data)

- Siren sample: `mod:Audio/FX/Sirens/<prototype name>.wav`.
- Emergency and civil speeds come from KH's game strings (per prototype, plus `civilspeed`).
- Animations `BLUELIGHT_OUT`, `BLUELIGHT_IN`; paths `patrolpath01`-`03`; area `AUTOBAHN`.
- KH's prototypes and maps list its old command names. Switching them is
  `tools/rename_commands.py` (core-bundle-plan.md "Project decisions").

## Apparent bugs in KH (from reading, not reproduced)

| Behaviour | Suggested decision |
|---|---|
| With automatic response off, the blue lights button does not switch them on | fix: the button always works |
| `PP_10_13` extends its light bar and never retracts it | fix |
| Redirect toggles hazards, so hazards already on go off | fix: set them on |
| Ending a redirect leaves the hazards on | fix: restore the earlier state |

## OECore compared with KH

State on 2026-12-28, uncommitted in `OpenEmery-Core`. Scripts load and their callbacks run
(`tests/run.sh smoke`); the behaviour below was not played.

| Item | OECore | State |
|---|---|---|
| Blue lights, hazards, scene lights, siren, automatic mode | present | covered |
| Headlight button, air horn, attention signal for blocked traffic | present | new in OECore |
| Automatic response distance and short-move speed | 600 units, speed 6 | matches KH. The siren still stops within 400 of the target, which KH does not do |
| Manual siren on a parked or hidden vehicle | stops within about 2 s | matches KH |
| Extending light bars | `lightbar_out`, `lightbar_in` settings | KH's table still to be written |
| Traffic advisor and redirect | one button: off, left, split, right, close road (rear bar only; no blue or hazard lights, unlike KH) | covers KH's redirect. No patrol start |
| Radio status 4 when the siren ends | absent (module 7, stations and FMS) | needs a hook or event |
| Siren sample and speeds | from `oetables.toml` | KH's tables still to be written |

## Unknown

- Whether automatic response is on or off by default for each KH vehicle (it follows the
  prototype's command list).
- Why the siren also goes to `AB_` vehicles that are not in service.
- How the redirect zone diverts traffic in play.

## Decided (2026-12-28)

Match KH's 600 units and speed 6, stop a parked siren, add the light bars and redirect. Traffic
control is one **advisor button** cycling off, left, split, right, close road.
