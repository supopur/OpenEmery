# Writable mission action parameters

The installed scripts write through `ActionCallback::Parameters[i].pValue`
in `OnPreAction`. Passing an object ID or equipment number in the union
instead can cause an invalid memory access.

| Action | Slot | Type | Observed use |
|---|---:|---|---|
| Use | 2 | float | Switches in missions 8 and 17, fuel vehicles in mission 18 and the tutorial panel set a duration |
| ThrowStone | 4 | char | The blackout looter sets activation to 1 |
| LiftWithRope | 1 | int | Mission 15 sets the ignore-house flag to 1 |
| FistFight | 1 | float | Mission 17 sets the polar bear's self-damage factor to 0 |

The bridge supplies temporary writable storage for each of these calls.
A script must not retain these pointers beyond the call. Stones are
always active and attackers take no automatic self-damage. Other settings
for those two fields are unsupported.

For LiftWithRope, the house override starts at zero. Setting it to a
nonzero value permits this pickup even if the patient is assigned to a
building. This lets Mission 15 rescue casualties from its summit building.

For Use, the simulation copies the requested duration to the same action
after the callback, checking the action serial in case the script replaced
it. The clock starts on reaching the switch or other target. Durations up
to a day are accepted. Missing, invalid and nonpositive values preserve
immediate use on arrival.
