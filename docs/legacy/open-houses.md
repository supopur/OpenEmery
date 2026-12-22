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

## OpenEmery behaviour

- The server uses the first marked entrance for ordinary entry. Door queries
  use child IDs. Independent leaves have group zero. Other groups share the
  average of their door points and operate together. A point starts at the
  child origin and moves along its local X axis before the building transform.
  Front and back use +60 and −60 units. An explicit nonzero offset replaces
  that distance. The approximation does not correct for off-centre hinges.
- The ground access test accepts a local entrance height below 100 units.
  A missing entrance passes this height check but returns ID zero and cannot
  be crossed. Entry from an installed, raised ladder bypasses the ground check.
- Ground crossing checks the approach, lock and space on the far side. The
  walker pauses briefly and walks through before changing membership. A
  firefighter with an axe can force a locked door within reach. The simulation
  tracks door state separately from roof visibility. The viewer swings
  standard upright hinged doors and picks the moving mesh. Other door types
  keep their rest pose. Interior walking does not route around partitions.
- The first active squad member reveals the house. The last leaving requests
  closure. Civilians alone do not reveal it. Occupants are hidden in snapshots
  when the roof is on. All players currently share the same view.
- `IsOpen()` and `IsCeilingOpen()` read the current view. `ShowCeiling(false)`
  forces it open until released with `ShowCeiling(true)`. The second argument
  controls the entrance on a visibility change. A false third argument releases
  the override without immediately closing. `Close()` respects a forced reveal.
  `UpdateOpenCloseState()` requests a fresh check against current occupants.

## Regression coverage

The script tests exercise the base command scripts with mission 9's locked house,
including its placement, prototype and terrain. Set `OE_GAME_DIR` to include
that case. Synthetic tests cover grouped doors, distance, a removed target,
script visibility overrides, ladder entry and civilians remaining inside.
