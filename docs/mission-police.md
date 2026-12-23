# Police mission callbacks

## Following a suspect by helicopter (mission 5)

The station raid script checks the target name and searchlight in
`OnHeliHasReachedFollowTarget`. When the light is already on, this is how it
starts the escape and disables the area timer. Turning on the light later
is handled separately by the script's command hook.

OpenEmery delivers the callback once per follow order, at the first tick
within the existing 400-unit horizontal follow radius. The helicopter keeps
following after arrival. The original radius and repeat behaviour are
**unknown**. The script test `script: water and air bridge` checks the two
actors, timing, continued follow and absence of duplicate notifications.
