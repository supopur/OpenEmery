# Open-house compatibility checks

The base game's command scripts distinguish entering a building from moving
around its interior. These checks cover what the scripts ask OpenEmery to do.
The [prototype survey](../formats/e4p.md#unit-data-vehicles-people-open-houses)
describes the available door data.

## Commands

- For ordinary entry, `EnterHouse` checks accessibility, ground access, an
  entrance ID and whether the house is already open. It walks the caller to
  the front of the entrance and turns them toward the inside before entry.
  It handles the ladder basket separately.
- `MoveTo` uses `Commands::CheckMoveConditions` to decide whether to walk
  directly, enter, leave or cross between houses. Check all four routes and
  verify that a rejected crossing leaves the caller on the original side.
- `UseAxe` can target the locked entrance or a particular locked door.
  Check that picking passes the door's child ID through to the command.

## OpenEmery gaps

- The script bridge uses list positions for doors. The simulation chooses
  the nearest marked leaf. Both infer direction from the building centre
  and snap to terrain. Test a rotated house, a paired entrance, two independent
  entrances and an elevated entrance.
- The bridge answers `IsOpen()` from door flags and `IsCeilingOpen()` from
  a script override. The simulation computes the visible roof separately.
  Check what scripts and players see after a scripted reveal, a second squad
  member entering and the last squad member leaving a civilian inside.
- The movement helper ignores the child ID. The crossing actions immediately
  move the person and change membership. Test a door click separately from
  a floor click, a locked door, a blocked doorway and a target removed while
  the caller is walking.
