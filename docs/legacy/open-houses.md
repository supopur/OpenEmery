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
  A house without an entrance door passes it and returns door ID zero. There is
  nothing to walk through: entering and leaving only change membership, and
  `GetEntrancePosition` returns the house's own position. Entry from an
  installed, raised ladder bypasses the ground check.
- `GetEntrancePosition(front, offset)`: `front` picks the side of the door and a
  positive offset is the distance from it (default 60).
- Ground entry checks the approach, lock and space on the far side. The walker
  pauses briefly and walks through before changing membership. With every spot
  behind the door taken, they wait up to 5 s and then go in anyway.
- Leaving never strands anybody: a locked door lets people out and stays locked;
  without a ground entrance, or far from the door (put inside by a script), the
  person appears outside it at once.
- A firefighter with an axe can force a locked door within reach. Where nothing is
  locked the axe work still succeeds. `OpenDoor` unlocks and opens (**likely**).
  The simulation tracks door state separately from roof visibility. The viewer
  swings standard upright hinged doors and picks the moving mesh. Other door types
  keep their rest pose. When the open house's floor/wall `.v3o` meshes are loaded into `NavMesh`, interior walking routes around partitions at the mesh's height; without interior meshes it falls back to straight lines.
- The first active squad member reveals the house. The last leaving requests
  closure. Civilians alone do not reveal it. All players currently share the same
  view.
- At map load the simulation assigns stationary people to open houses before
  the mission selects residents. **Approximation** using the rotated footprint
  inset by 15 units and the saved height range with 15 units of tolerance for
  floor-only bounds. People with a path or the name `notinhouse` stay outside.
  The first matching house in map order wins.
- With the roof on, snapshots hide residents and people who walked in.
  Casualties remain visible. People a script assigned (`SetEnteredHouseID`, "virtual houses")
  stay visible where they stand.
- `IsOpen()` and `IsCeilingOpen()` read the current view. `ShowCeiling(false)`
  forces it open until released with `ShowCeiling(true)`. The second argument
  controls the entrance on a visibility change. A false third argument closes with
  the next simulation tick instead of at once. Neither a release nor `Close()`
  shuts the roof over squad members. `Close()` respects a forced reveal.
  `UpdateOpenCloseState()` requests a fresh check against current occupants.

## Regression coverage

The script tests exercise the base command scripts with mission 9's locked house,
including its placement, prototype and terrain. Set `OE_GAME_DIR` to include
that case. Synthetic tests cover grouped doors, distance, a removed target,
script visibility overrides, ladder entry and civilians remaining inside.


## Montana police calls

**Confirmed from the mission and command scripts.** The barricaded gunman call
selects a civilian already in a ground-accessible open house. It marks a second
person as fleeing, places them in front of the entrance and orders them inside
to guard the hostage. A gangster's pending entry takes priority over automatic
flight in OpenEmery. The map test manually issues those simulation commands
to check the crossing and roof visibility. It does not start the mod's incident
or verify the script's choice of victim.

The separate burglarized-house call selects an ordinary house with a scripted
entry point. It can choose a suspect who has escaped, a search with suspects
inside, or a search without a suspect. Officers arriving at the scene can
reveal a hidden suspect outdoors. This call does not use a cutaway floor.

For the indoor branch the mod assigns the police search command to the house
and tags each suspect with the search command and the house ID. It places them
at the house origin. OpenEmery treats placement of a healthy gangster
at the exact origin of the closed house referenced by their user data as
staging. This is a heuristic. The server marks the actor unplaced and the
client hides them. The script can still look them up. Moving the actor away
clears the unplaced flag. This check is independent of command names.

The installed command also has a numeric switch label missing its colon before
a local integer constant. This can stop execution even in the preceding case.
The script loader restores the separator for that token pattern. The optional
Montana script test runs the burglary setup on a synthetic closed house and checks
the occupants before and after moving them outside.
