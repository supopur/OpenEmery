# Gameplay compatibility checks

The first sections list open gameplay checks. [Campaign results](#campaign-results-for-911) cover isolated operations. Use independent mission
scripts and compare observations by simulation tick with the server tests.

See the [behaviour register](../assumptions.md) for current OpenEmery results to compare,
additional checks by subsystem and links to the implementation.

## Campaign

- Log Update, GetMissionState, trigger, action and timer callbacks in the same tick.
  Count state checks over ten unpaused ticks.
- Start two timers with the same deadline in reverse name order. Have the first
  callback cancel the second. Repeat with a self-restarting timer.
- Mission 1 schedules its end timer inside a cutscene. Mission 10 schedules timers
  both before and during a cutscene. Check the remaining interval of a running
  timer across both boundaries and keep an explicitly paused timer as a control.
- The tutorial polls IsCommentPlaying. Compare individual and queued clips.

## Casualties and vehicles

- Check health and life assignments separately from damage. Read the value,
  injury and death flags immediately and again after one tick.
- Record life during uninterrupted treatment, after interruption and during
  transport. Vary injury drain and repeat on both sides of zero.
- Compare setting energy to zero, damage and explicit destruction. Check the
  destroyed flag, event count and values above maximum energy.
- Read a newly created actor's position before and after placement.

## Freeplay clock and budget

The installed endless settings specify 07:30, a budget of 75,000 and earnings
of 30,000. A reported Deluxe session reached noon after 675 game seconds and
paid 30,000. [Isolated 911 checks](freeplay.md#noon-income-in-911) cover
two crossings and six budget configurations. Verify pause, scripted clock
changes and mode differences during play.

## Campaign results for 911

These results use the [same 911 build and isolation limits](behaviour.md#911-compatibility-measurements).
The campaign check supplied a running mission with both script callbacks
available, an inactive countdown and no pending entries. Recording entry
to the timer pass and substituting logging callbacks gave this order.

1. Process named timers.
2. Call `Update`.
3. Query `GetMissionState` on the non-tutorial campaign path.

The enclosing simulation step visits active triggers for a running mission
before this sequence. The mission update handles countdown expiry before
named timers. The state query can reuse an already terminal result. End-to-end
ordering with queued actions, a mission ending inside a callback and map
condition cadence still need a scenario trace.

### Named timers

Both start calls start immediately. The third argument selects the clock.
False accumulates game time in milliseconds. True measures elapsed time
against a starting sample of the physics clock. Explicit pause is separate.
With a start sample of 2,000 ms, feeding 2,100 and 2,250 to the timer
gave 250 ms on the physics clock and 4,350 ms when interpreted as successive
game deltas. A paused third input changed neither result. These artificial
inputs distinguish absolute samples from deltas. They do not measure clock
resolution or catch-up after resuming.

A separate check varied the completed physics step at simulated rates of 20,
25 and 60 Hz. At each rate the start sample was 0 ms just before the first
second, 1000 ms from the first whole second through the last step before
the second, then 2000 ms. The timer samples elapsed physics time in **whole
seconds**. `Game::GetPhysicsStep` reported the supplied step in all 21 cases.

Starting a 750 ms interval at step 15 and advancing through step 65 at
20 Hz gave these callback steps. The paused cases held steps 18 through 41.

| Clock | Continuous | With pause |
|---|---|---|
| Game delta | 30, 45, 60 | 54 |
| Physics sample | 20, 40, 60 | 42, 42, 60 |

The game clock truncates each delta and duration to integer milliseconds.
A physics timer retains its baseline while paused. After processing all due
callbacks it samples a fresh baseline, so the next update discards the
fractional remainder. This distinguishes the clocks at a fixed tick rate.

With a 75 ms duration on the game clock, logging each callback gave the
following cumulative counts. Every callback received the configured duration
in seconds and saw the timer still started.

| Input delta (ms) | Total (ms) | Single | Interval |
|---:|---:|---:|---:|
| 50 | 50 | 0 | 0 |
| 50 | 100 | 1 | 1 |
| 50 | 150 | 1 | 2 |
| 200 | 350 | 1 | 4 |

The single timer stops after the callback. Intervals retain excess elapsed
time and can fire repeatedly within one update. Timers created during the
pass are staged separately. Test replacement and cancellation in a live
callback before depending on same-name ordering.

`ModifyTimeOut` changes and returns the configured duration. With 4 s elapsed
on a 10 s timer, adding 5 gave a duration of 15 s and left elapsed time at
4 s. Subtracting 20 then clamped the duration to zero. A missing name returns
−1. The script wrapper for `StopTimer` reports success even for a missing name.

Cutscene entry saves speed and pauses started timers, remembering their
names. Exit resumes paused timers with those names. This includes a risk
of resuming a previously paused timer or a replacement under the same name.
A new name created inside the scene escapes the entry pause. The camera
height limits temporarily become 100 and 100000 with `StartCutScene(false)`.
True retains the existing limits. Exit restores the saved limits after a
temporary change. Check the exact frame during transitions separately.

### Objectives

With the lookup reporting a missing key, `IsObjectiveAccomplished` returned
true. `HasObjective` tests membership. With an empty collection,
`AllObjectivesAccomplished` also returned true. These queries alone do
not establish when the mission succeeds.

### Trigger filters and overlap

Across 3,072 synthetic cases, each accepted occupant triggered a callback
on both of two consecutive scans. The inputs combined all 64 low-bit filter
masks, 12 actor classifications and four independent combinations of matching
the trigger name and the target name.

| Filter | Observed selection |
|---|---|
| 0 | Nobody |
| 1, 2, 4 | Objects, vehicles and people respectively |
| 8 alone | Match the trigger's own name |
| 8 with type bits | Require the target name as well as a matching type |
| 16 | Squad vehicles, excluding types 0 and 25 through 29 in the tested set |
| 32 | Squad people, role 2 |

Type alternatives combine by union. For a square spanning 0 through 10
on each axis, nine supplied actor boxes distinguished overlap from contact.
An interior box, partial corner overlap and a strip crossing the square
matched. A box above, a lateral miss and boxes touching only the top,
bottom or one side did not. A box enclosing the entire square in XY also
missed. A larger actor therefore need not trigger a smaller area.

### Civilian and squad queries

Both queries refresh the first matching trigger using the supplied actor
mask. The following checks supplied a single overlap after that refresh.
They do not test visibility or how occupants enter the candidate list.

- Across 48 combinations of three roles, four patient states, both final
  argument values and an exclusion flag, `IsCivilianInTrigger` with false
  accepted every eligible civilian. **True required an injured civilian**,
  including coma and death. Squad and gangster roles failed both ways.
  `IsSquadInTrigger` accepted squad people regardless of health. A separate
  exclusion flag blocked both person queries. Its gameplay meaning is open.
- Across 32 combinations of vehicle type, final argument and transport
  count, types 0 and 25–29 passed the civilian check. Types 24 and 30
  passed the squad check and also passed the civilian check with a positive
  transport count. The final boolean had no effect on these vehicle results.
  The supplied counts were zero and one. No passenger identities were needed.

### Path speed and arrival

In the [911 build](behaviour.md#911-compatibility-measurements), setting speed
8 immediately, then requesting 0 with step −3, gave **5, 2, 0, 0** on four
successive path updates. The final change stops at the target. This checks
the speed update in isolation. Update frequency in a live session remains open.

### Path queries

In 32 checks on the 911 build, the four modes, two directions and two lane
ends were each tested at radius 10 and one unit outside, with a height
difference of 2000. `HasArrived` checks XY inclusively on the first matching
name, regardless of the current route. Mode 0 going forward and mode 1
going backward use the forward lane's last point. All other combinations
use the reverse lane's last point. Of four start queries, only mode 1
started at the reverse lane's first point. The timing of direction changes
at a live turn remains open.

For a straight segment from (0, 0) to (50, 0), querying (20, 15) gave
(20, 0) and index 0. The position projects onto the centre line while
the index picks the nearest vertex. An open one-point path has no segment
and reports distance 1e30. The default path speed is 5. A direct speed
assignment persists off the path. `IsPathPaused` reads the pause flag.

### Mission result comments and conditions

The 911 result-comment check supplied scores of 1, 0.9, 0.899, 0.7,
0.699, 0.5, 0.499, 0.3, 0.299 and 0. For each score it forced each
variant with either no previous key or the candidate key as the previous
one. All 40 decisions followed the same rule. Bands 01–04 start at
0.9, 0.7, 0.5 and 0.3 inclusive. Lower scores use 05. A repeated key
switches to the other variant in the same band. This isolates selection,
without measuring how long a previous key persists between missions.

The default positive query requires every positive condition, including
the empty set. The negative query requires at least one matching negative
condition. Objective membership is a separate question.

### Questioning people

Sixteen isolated combinations varied inheritance, personal name length,
lookup success and reply count. `HasMsgGroup` was true for inheritance or a
nonempty personal name. `GetMessageGroup` always read the personal field.
On refresh, `CanBeAsked` became true only if the selected group existed and
had replies. It reads a cached flag. The personal setters refresh this flag.
Changing only the map default did not request a refresh in the setter.
The [campaign survey](../formats/e4m.md#reply-groups-section-13) identifies
the stored groups. Check whether a later gameplay event refreshes existing
people after the default changes.

### Weather controls

The 911 checks applied −1, 0, 0.009, 0.01, 0.011, 0.5, 1 and 1.3 to
each of rain, snow, fog, storm and flash. All 40 readings followed the
same rule. Intensity clamps to [0, 1] and visibility switches on strictly
above 0.01. Hiding a channel retains its intensity. A forced flash enables
the channel and starts a 250 ms pulse. Hiding it ends the pulse.
OpenEmery measures this interval in simulation time for reproducible
playback. The original uses elapsed time, so pauses can differ.

### Parking and pause flags

The four combinations of parking and path pause returned independent
values. A newly spawned vehicle starts with parking clear, even at rest.
A map vehicle starts with the [saved parking flag](../formats/e4m.md).
`SetParking` overrides either default until the simulation is unbound.
**Likely**, not measured: a vehicle made at run time counts as parked once it has stood for a
second without a driver, orders, a path or an owner. Callouts of Rosenburg and other mods make
their wrecks with `CreateVehicle` at full energy and never call `SetParking`, and the towing
commands refuse intact vehicles that are not parked. Wheels do not tell a wreck apart: six of
Rosenburg's have them. To check in 911: read `IsParking` of a created car after some seconds.
The crane and towing commands check this flag for intact vehicles.
Other effects of switching parking on traffic behaviour
remain unverified.

### Person value setters

Thirty checks on a living person assigned −10, 0, 0.5, 1000 and 1250
to each of six fields. Health, life and both maxima retained the supplied
values independently. Medical life gain and injured life drain floored
negative input at zero. These were immediate reads before the next update.
OpenEmery keeps the guard against restoring life after death. The HUD
shows an empty bar for a nonpositive maximum.
