# Gameplay compatibility checks

These are **likely** behaviours to verify on 911. Use independent mission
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
