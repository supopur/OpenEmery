# Rules a mod can change

The numbers the simulation plays by: combat, arrests, gangsters, fleeing, hoses, ladders, blue
lights, wounds, the ground's wetness and snow, and vehicle bodies. A mod that changes none of
them plays as before. Fire has its own table (`OEFire::SetFireParam`, docs/fire.md).

Distances are world units (62.5 are about a metre), times are seconds.

## In a file: `OpenEmery/rules.toml`

```toml
[combat]
return_fire = false
zone_damage.head = 6

[combat.weapon.pistol]
effective_range = 1800
magazine = 17

[behaviour]
police_respond_range = 0
```

The file is read when a game starts, before anything runs. With several mods, a later one wins
name by name. An unknown name or a bad value (wrong type, outside the range, not a whole number
where one is needed) is a warning in the log and changes nothing. Switches take `true`, `false`,
`1` or `0`.

## From a script: `OERules`

| Function | What it does |
|---|---|
| `bool Set(const char* name, float value)` | Changes a rule at once. False: unknown name or bad value. |
| `float Get(const char* name)` | The value now (switches: 0 or 1); 0 for an unknown name. |
| `bool Has(const char* name)` | Whether there is such a rule. |
| `bool Reset(const char* name)` | Back to the engine's default plus the mods' files. |
| `void ResetAll()` | The same for every rule that was changed. |
| `int Count()` | How many rules there are. |
| `const char* Name(int index)` | The name of rule `index`; "" outside the list. |

```cpp
#ifdef OPENEMERY
    OERules::Set("combat.weapon.rifle.effective_range", 9000.0f);
    OERules::Set("arrest.resistance", 0.0f);
#endif
```

Rules hold for the whole game, not per unit, and last until the map ends. A value copied when
something is made (a vest, a vehicle body, a running action's timer) keeps the old number for
that thing.

## Left out

These cannot safely change while a game runs, or the picture assumes them:
`arrest.hold_forward` and `hold_side` (the view draws the held person there),
`combat.throw_time` (the throw animation lands then), and the weather grid's `cell_units`,
`max_cells` and `update_seconds` (fixed when the map loads).

## combat

Shots, fists and thrown things (docs/sim.md "Violence"). A unit's own stats (prototype, `SetShootRange` and the like) still win over the defaults here.

| Name | Default | Unit | Range | Meaning |
|---|---|---|---|---|
| `combat.instant_hits` | 0 | 0/1 | 0 or 1 | The original's shots: instant, always hit, nothing blocks them. |
| `combat.return_fire` | 1 | 0/1 | 0 or 1 | An idle armed person that is shot at shoots back; also lets idle police take on shooters. |
| `combat.continuous_fire` | 1 | 0/1 | 0 or 1 | A shoot action goes on until the target is down; 0: one shot per action. |
| `combat.object_burst` | 3 | shots | 1 to 1000 (whole) | Shots fired at a vehicle or object per action. |
| `combat.bullet_speed` | 40000 | units/s | 0 to 1e+06 | Speed of a shot; 0: it lands at once. |
| `combat.range` | 2500 | units | 0 to 100000 | Default range under instant hits. |
| `combat.sight_range` | 20000 | units | 0 to 100000 | How far a ballistic shooter engages what it sees. |
| `combat.power` | 100 | health | 0 to 100000 | Default damage of a hit. |
| `combat.interval` | 1.5 | s | 0.05 to 600 | Default time between shots or bursts. |
| `combat.accuracy` | 0.8 | share | 0 to 1 | Default accuracy. |
| `combat.max_spread` | 0.2 | rad | 0 to 1.2 | Largest aim error, at accuracy 0. |
| `combat.body_radius` | 30 | units | 1 to 500 | Hit circle of a person. |
| `combat.block_radius` | 40 | units | 0 to 2000 | Smaller objects let shots pass untouched. |
| `combat.aim_time` | 0.6 | s | 0 to 60 | Time to take aim before the first shot. |
| `combat.rifle_range_factor` | 2 | factor | 0 to 20 | Under instant hits a rifle reaches this many times the range. |
| `combat.person_height` | 111 | units | 1 to 1000 | Height of a standing person for hits. |
| `combat.head_height` | 94 | units | 0 to 1000 | Hits above it are head hits. |
| `combat.legs_height` | 52 | units | 0 to 1000 | Hits below it are leg hits. |
| `combat.arm_band` | 0.6 | share | 0 to 1 | Torso-high hits farther out than this share of the body radius hit an arm. |
| `combat.muzzle_height` | 85 | units | 0 to 1000 | Height of a person's gun above the ground. |
| `combat.car_muzzle_height` | 90 | units | 0 to 1000 | Height of a gun fired from a car. |
| `combat.aim_height` | 72 | units | 20 to 1000 | Height a shooter aims at on a standing person. |
| `combat.lying_height` | 25 | units | 1 to 500 | Height of a lying person. |
| `combat.zone_damage.none` | 1 | factor | 0 to 100 | Damage factor of a hit without a zone. |
| `combat.zone_damage.head` | 4 | factor | 0 to 100 | Damage factor of a hit in zone head. |
| `combat.zone_damage.torso` | 1.5 | factor | 0 to 100 | Damage factor of a hit in zone torso. |
| `combat.zone_damage.arms` | 0.6 | factor | 0 to 100 | Damage factor of a hit in zone arms. |
| `combat.zone_damage.legs` | 0.8 | factor | 0 to 100 | Damage factor of a hit in zone legs. |
| `combat.zone_bleeding.none` | 0 | health/s | 0 to 10000 | Bleeding a hit without a zone starts. |
| `combat.zone_bleeding.head` | 15 | health/s | 0 to 10000 | Bleeding a hit in zone head starts. |
| `combat.zone_bleeding.torso` | 6 | health/s | 0 to 10000 | Bleeding a hit in zone torso starts. |
| `combat.zone_bleeding.arms` | 2 | health/s | 0 to 10000 | Bleeding a hit in zone arms starts. |
| `combat.zone_bleeding.legs` | 3 | health/s | 0 to 10000 | Bleeding a hit in zone legs starts. |
| `combat.max_bleeding` | 40 | health/s | 0 to 10000 | Most a person can bleed. |
| `combat.bleed_life_factor` | 0.5 | factor | 0 to 100 | Share of their bleeding the injured lose as life. |
| `combat.vest_protection` | 0.85 | share | 0 to 1 | Protection of a police vest; for persons added afterwards. |
| `combat.vest_resistance` | 100 | health | 0 to 100000 | Shot resistance from which squad police wear a vest (0: never); for persons added afterwards. |
| `combat.vest_stop` | 0.5 | share | 0 to 1 | A torso hit with at least this protection is stopped and does not bleed. |
| `combat.big_object_radius` | 300 | units | 0 to 100000 | Objects at least this wide stop a shot. |
| `combat.vehicle_pass` | 0 | share | 0 to 1 | Above 0 vehicles are thin cover: share of power that goes through. |
| `combat.object_pass` | 0.6 | share | 0 to 1 | Share of power that goes through a thin object. |
| `combat.min_power_share` | 0.2 | share | 0 to 1 | A shot weaker than this share of its power stops. |
| `combat.vehicle_damage` | 0.02 | energy/power | 0 to 100 | Vehicle energy a unit of power takes. |
| `combat.fist_power` | 40 | health | 0 to 100000 | Damage of a fist hit. |
| `combat.fist_interval` | 0.8 | s | 0.05 to 60 | Time between fist hits. |
| `combat.fist_reach` | 90 | units | 1 to 2000 | How near a fist fighter must be. |
| `combat.fist_rounds` | 3 | hits | 1 to 1000 (whole) | Hits of a fight that does not go to the end. |
| `combat.throw_range` | 2000 | units | 0 to 100000 | How far things are thrown. |
| `combat.stone_power` | 20 | health | 0 to 100000 | Damage of a stone. |
| `combat.stone_radius` | 40 | units | 0 to 5000 | How near a stone must land to hit. |
| `combat.molotov_radius` | 250 | units | 0 to 10000 | Radius of a molotov when the script gives none. |
| `combat.flash_radius` | 500 | units | 0 to 10000 | Radius of a flash grenade. |
| `combat.scan_interval` | 0.25 | s | 0.05 to 60 | How often units that shoot by themselves look for targets. |

## combat.weapon

One table per weapon: `pistol`, `rifle`, `car_rifle` (a getaway car's), `gangster` (untrained pistol), `smg`.

| Name | Default | Unit | Range | Meaning |
|---|---|---|---|---|
| `combat.weapon.pistol.effective_range` | 1500 | units | 1 to 100000 | Beyond this the aim error grows. |
| `combat.weapon.pistol.falloff` | 1 | factor | 0 to 100 | How fast the aim error grows beyond the effective range. |
| `combat.weapon.pistol.power_factor` | 1 | factor | 0 to 100 | Times `combat.power` where no unit value is set. |
| `combat.weapon.pistol.accuracy_bonus` | 0 | share | -1 to 1 | Added to `combat.accuracy` where no unit value is set. |
| `combat.weapon.pistol.vest_piercing` | 0 | share | 0 to 1 | Share of a vest's protection the round defeats. |
| `combat.weapon.pistol.burst` | 2 | rounds | 1 to 1000 (whole) | Rounds in a burst. |
| `combat.weapon.pistol.burst_gap` | 0.3 | s | 0 to 60 | Time between the rounds of a burst. |
| `combat.weapon.pistol.magazine` | 15 | rounds | 0 to 100000 (whole) | Rounds until a reload (0: never reloads). |
| `combat.weapon.pistol.reload` | 2.2 | s | 0 to 600 | Time to reload. |
| `combat.weapon.rifle.effective_range` | 12000 | units | 1 to 100000 | Beyond this the aim error grows. |
| `combat.weapon.rifle.falloff` | 0.5 | factor | 0 to 100 | How fast the aim error grows beyond the effective range. |
| `combat.weapon.rifle.power_factor` | 2 | factor | 0 to 100 | Times `combat.power` where no unit value is set. |
| `combat.weapon.rifle.accuracy_bonus` | 0.15 | share | -1 to 1 | Added to `combat.accuracy` where no unit value is set. |
| `combat.weapon.rifle.vest_piercing` | 0.7 | share | 0 to 1 | Share of a vest's protection the round defeats. |
| `combat.weapon.rifle.burst` | 3 | rounds | 1 to 1000 (whole) | Rounds in a burst. |
| `combat.weapon.rifle.burst_gap` | 0.15 | s | 0 to 60 | Time between the rounds of a burst. |
| `combat.weapon.rifle.magazine` | 30 | rounds | 0 to 100000 (whole) | Rounds until a reload (0: never reloads). |
| `combat.weapon.rifle.reload` | 3 | s | 0 to 600 | Time to reload. |
| `combat.weapon.car_rifle.effective_range` | 2000 | units | 1 to 100000 | Beyond this the aim error grows. |
| `combat.weapon.car_rifle.falloff` | 1.5 | factor | 0 to 100 | How fast the aim error grows beyond the effective range. |
| `combat.weapon.car_rifle.power_factor` | 2 | factor | 0 to 100 | Times `combat.power` where no unit value is set. |
| `combat.weapon.car_rifle.accuracy_bonus` | -0.2 | share | -1 to 1 | Added to `combat.accuracy` where no unit value is set. |
| `combat.weapon.car_rifle.vest_piercing` | 0.7 | share | 0 to 1 | Share of a vest's protection the round defeats. |
| `combat.weapon.car_rifle.burst` | 4 | rounds | 1 to 1000 (whole) | Rounds in a burst. |
| `combat.weapon.car_rifle.burst_gap` | 0.12 | s | 0 to 60 | Time between the rounds of a burst. |
| `combat.weapon.car_rifle.magazine` | 30 | rounds | 0 to 100000 (whole) | Rounds until a reload (0: never reloads). |
| `combat.weapon.car_rifle.reload` | 3.5 | s | 0 to 600 | Time to reload. |
| `combat.weapon.gangster.effective_range` | 1000 | units | 1 to 100000 | Beyond this the aim error grows. |
| `combat.weapon.gangster.falloff` | 1.5 | factor | 0 to 100 | How fast the aim error grows beyond the effective range. |
| `combat.weapon.gangster.power_factor` | 1 | factor | 0 to 100 | Times `combat.power` where no unit value is set. |
| `combat.weapon.gangster.accuracy_bonus` | -0.1 | share | -1 to 1 | Added to `combat.accuracy` where no unit value is set. |
| `combat.weapon.gangster.vest_piercing` | 0 | share | 0 to 1 | Share of a vest's protection the round defeats. |
| `combat.weapon.gangster.burst` | 3 | rounds | 1 to 1000 (whole) | Rounds in a burst. |
| `combat.weapon.gangster.burst_gap` | 0.25 | s | 0 to 60 | Time between the rounds of a burst. |
| `combat.weapon.gangster.magazine` | 8 | rounds | 0 to 100000 (whole) | Rounds until a reload (0: never reloads). |
| `combat.weapon.gangster.reload` | 3 | s | 0 to 600 | Time to reload. |
| `combat.weapon.smg.effective_range` | 4500 | units | 1 to 100000 | Beyond this the aim error grows. |
| `combat.weapon.smg.falloff` | 0.8 | factor | 0 to 100 | How fast the aim error grows beyond the effective range. |
| `combat.weapon.smg.power_factor` | 1.2 | factor | 0 to 100 | Times `combat.power` where no unit value is set. |
| `combat.weapon.smg.accuracy_bonus` | 0.1 | share | -1 to 1 | Added to `combat.accuracy` where no unit value is set. |
| `combat.weapon.smg.vest_piercing` | 0 | share | 0 to 1 | Share of a vest's protection the round defeats. |
| `combat.weapon.smg.burst` | 4 | rounds | 1 to 1000 (whole) | Rounds in a burst. |
| `combat.weapon.smg.burst_gap` | 0.08 | s | 0 to 60 | Time between the rounds of a burst. |
| `combat.weapon.smg.magazine` | 30 | rounds | 0 to 100000 (whole) | Rounds until a reload (0: never reloads). |
| `combat.weapon.smg.reload` | 2.8 | s | 0 to 600 | Time to reload. |

## arrest

Arrests, resisting and fist fights (docs/sim.md "Arrests and fights").

| Name | Default | Unit | Range | Meaning |
|---|---|---|---|---|
| `arrest.take_hold_time` | 1 | s | 0 to 60 | Time the officer takes to take hold (the animation keeps its own length). |
| `arrest.reach` | 150 | units | 1 to 5000 | The officer takes hold from at most this far. |
| `arrest.resistance` | 1 | 0/1 | 0 or 1 | Suspects may resist; 0: every arrest succeeds. |
| `arrest.fight_flag_resists` | 0 | 0/1 | 0 or 1 | A legacy arrest with the fight flag makes the suspect fight. |
| `arrest.resist_decay` | 0.5 | factor | 0 to 1 | Each further resistance against one arrest is this much less likely. |
| `arrest.shove_time` | 0.8 | s | 0 to 60 | How long both stagger after a shove. |
| `arrest.shove_distance` | 120 | units | 0 to 5000 | How far the officer is pushed back. |
| `arrest.flee_range` | 2500 | units | 0 to 100000 | How far a suspect that runs goes. |
| `arrest.max_tries` | 4 | times | 0 to 1000 (whole) | How often an officer goes after a suspect that got out of reach. |
| `arrest.chase_run_factor` | 2.4 | factor | 0.1 to 10 | The chasing officer runs at this many times its walking speed. |
| `arrest.lose_range` | 3500 | units | 0 to 100000 | A chased suspect is lost this far away. |
| `arrest.flee_head_start` | 1 | s | 0 to 60 | Head start of a suspect that breaks free. |
| `arrest.give_up_share` | 0.5 | share | 0 to 1 | Below this share of health a non-squad fighter gives up. |
| `arrest.give_up_time` | 10 | s | 0 to 3600 | How long it stands with its hands up. |
| `arrest.strike_time` | 0.4 | s | 0 to 10 | How long a strike shows after a hit. |
| `arrest.fight_back` | 1 | 0/1 | 0 or 1 | An attacked gangster or squad member with nothing to do fights back. |
| `arrest.chase_time` | 8 | s | 0 to 3600 | A fight follows a person that walks off for this long. |

## gangsters

Gangsters, crowds and the active shooter (docs/sim.md "Gangsters and crowds").

| Name | Default | Unit | Range | Meaning |
|---|---|---|---|---|
| `gangsters.enabled` | 1 | 0/1 | 0 or 1 | Gangster behaviours act by themselves; 0: scripts do everything. |
| `gangsters.scan_interval` | 0.25 | s | 0.05 to 60 | How often a gangster looks for a target. |
| `gangsters.sight_range` | 8000 | units | 0 to 100000 | How far an attacking gangster sees. |
| `gangsters.melee_range` | 1500 | units | 0 to 100000 | How far fist fighters and stone throwers look for the squad. |
| `gangsters.molotov_range` | 2500 | units | 0 to 100000 | Range of a molotov thrower. |
| `gangsters.guard_range` | 2000 | units | 0 to 100000 | A guard shoots intruders this near its post. |
| `gangsters.guard_leash` | 400 | units | 0 to 100000 | A guard farther from its post walks back. |
| `gangsters.stone_interval` | 10.5 | s | 0.1 to 3600 | Time between two stones of one thrower. |
| `gangsters.molotov_interval` | 20 | s | 0.1 to 3600 | Time between two molotovs of one thrower. |
| `gangsters.smart_backoff_health` | 0.5 | share | 0 to 1 | The smart attacker backs off below this share of health. |
| `gangsters.civils_flee_attackers` | 1 | 0/1 | 0 or 1 | Civilians flee from an attacking gangster. |
| `gangsters.shot_panic_range` | 2000 | units | 0 to 100000 | Civilians this near a shot flee (0: off). |
| `gangsters.brawl_range` | 800 | units | 0 to 100000 | How far a brawler looks for another to hit. |
| `gangsters.crowd_arrest_anger` | 0.1 | mood | 0 to 1 | Mood a crowd gains when a member is arrested. |
| `gangsters.crowd_hurt_anger` | 0.2 | mood | 0 to 1 | Mood a crowd gains when the squad hurts a member. |
| `gangsters.crowd_gather_radius` | 300 | units | 0 to 100000 | Recruits walk to within this of the centre. |
| `gangsters.shooter_threat_range` | 1200 | units | 0 to 100000 | A squad member this near is shot before any civilian. |
| `gangsters.shooter_outnumbered` | 3 | persons | 1 to 1000 (whole) | Squad members it sees that make an active shooter give up or hold. |
| `gangsters.shooter_surrender_health` | 0.5 | share | 0 to 1 | A shooter that surrenders does so below this share of health. |
| `gangsters.shooter_hold_time` | 45 | s | 0 to 3600 | How long a cornered shooter holds its cover. |
| `gangsters.shooter_roam_step` | 1500 | units | 0 to 100000 | How far it walks on when it sees nobody. |

## behaviour

Fleeing, running and police response (docs/sim.md "Behaviour and fleeing").

| Name | Default | Unit | Range | Meaning |
|---|---|---|---|---|
| `behaviour.legacy_escape_paths` | 0 | 0/1 | 0 or 1 | Fleeing civilians follow the script's escape path. |
| `behaviour.flee_range` | 1500 | units | 0 to 100000 | How far a person flees when nothing says. |
| `behaviour.safe_margin` | 150 | units | 0 to 100000 | Extra distance before a fleeing person counts as safe. |
| `behaviour.alert_running` | 1 | 0/1 | 0 or 1 | People run instead of walk after fights and near danger. |
| `behaviour.squad_always_run` | 1 | 0/1 | 0 or 1 | Squad persons run unless carrying, leading, injured or shooting. A mod's file overrides the player's option. |
| `behaviour.run_factor` | 2 | factor | 1 to 10 | Running speed over ordinary walking speed. |
| `behaviour.fight_memory` | 60 | s | 0 to 3600 | A person who fought keeps running this long. |
| `behaviour.shot_alert_range` | 2000 | units | 0 to 100000 | A shot this near alerts. |
| `behaviour.shot_alert_time` | 10 | s | 0 to 3600 | How long a shot alerts. |
| `behaviour.low_health` | 0.4 | share | 0 to 1 | Below this share of health people run. |
| `behaviour.danger_range` | 1500 | units | 0 to 100000 | An armed hostile this near makes people run. |
| `behaviour.police_respond_range` | 3000 | units | 0 to 100000 | Idle armed police this near a shooter take it on (0: off). |

## hose

Equipment and hoses (docs/legacy/behaviour.md).

| Name | Default | Unit | Range | Meaning |
|---|---|---|---|---|
| `hose.hose_length` | 3000 | units | 100 to 100000 | How far a person can take a hose from its source. |
| `hose.hose_stops_walk` | 1 | 0/1 | 0 or 1 | At the end of the hose the walk stops; 0: the hose comes off. |
| `hose.hose_pull_off` | 1.05 | hose lengths | 1 to 10 | A standing holder loses the hose when its source is farther. |
| `hose.keep_hose_after_disconnect` | 1 | 0/1 | 0 or 1 | The person still holds the hose after taking it off. |
| `hose.extinguisher_seconds` | 0 | s | 0 to 100000 | Spraying time of a hand extinguisher (0: never empty). |
| `hose.vehicle_stock` | 0 | items | 0 to 100000 (whole) | Items of each kind one object hands out (0: unlimited). |
| `hose.cool_seconds` | 0 | s | 0 to 100000 | Cooling stops by itself after this long (0: never). |
| `hose.enter_vehicle_with_equipment` | 1 | 0/1 | 0 or 1 | A person with equipment may get into a vehicle. |
| `hose.vehicle_drives_with_hoses` | 0 | 0/1 | 0 or 1 | A vehicle with connected hoses can drive. |
| `hose.point_spacing` | 120 | units | 20 to 1000 | Distance between the recorded points of a hose: smaller follows the walk more closely. |
| `hose.max_points` | 64 | points | 4 to 512 (whole) | Recorded points of a hose at most. |
| `hose.smoothing` | 0 | share | 0 to 1 | How far each new point draws the one before it straight. |
| `hose.width` | 9 | units | 1 to 60 | Width of a legacy hose or native C line; B and D lines in proportion. |
| `hose.draw_spacing` | 25 | units | 4 to 200 | Distance between the rings of the drawn hose near the camera: smaller is smoother. |
| `hose.draw_samples` | 128 | rings | 8 to 256 (whole) | Rings at most in each part (about 1500 units) of a drawn hose. |
| `hose.tube_sides` | 8 | sides | 3 to 32 (whole) | Sides of the drawn tube near the camera. |
| `hose.curve` | 1 | share | 0 to 1 | 0: straight from point to point; 1: a smooth curve. |
| `hose.flat_height` | 0.3 | share | 0.05 to 1 | Height of an empty hose as a share of a full one. |
| `hose.round_bar` | 3 | bar | 0.1 to 50 | Pressure at which a hose is fully round. |
| `hose.pressure` | 0 | 0/1 | 0 or 1 | Water runs along the hose with pressure; 0: a connected hose is full at once. |
| `hose.source_bar` | 8 | bar | 0 to 50 | Pressure of hydrants and vehicles without native water. |
| `hose.fill_speed` | 1500 | units/s | 10 to 100000 | How fast water runs into an empty hose. |
| `hose.drain_seconds` | 5 | s | 0 to 3600 | A hose without supply empties in this time. |
| `hose.friction` | 1 | factor | 0 to 100 | Friction loss along the hose against the real one. |
| `hose.kink_angle` | 0 | degrees | 0 to 180 | A bend sharper than this is a kink (0: never). |
| `hose.kink_loss` | 1 | bar | 0 to 50 | Pressure lost in a kink. |
| `hose.nozzle_bar` | 1 | bar | 0 to 50 | No water comes out below this pressure. |
| `hose.surge` | 0 | 0/1 | 0 or 1 | Water rushing in jerks the hose and pulls it straighter; needs `hose.pressure`. |
| `hose.surge_straighten` | 0.5 | share | 0 to 1 | How hard the filling hose pulls its bends open. |
| `hose.surge_jerk` | 12 | units | 0 to 200 | How far the water throws the hose sideways at 8 bar. |
| `hose.surge_seconds` | 1 | s | 0 to 60 | Time until the hose lies still behind the front of the water. |
| `hose.collide` | 0 | 0/1 | 0 or 1 | Hoses lie round buildings and solid objects. |
| `hose.collide_vehicles` | 1 | 0/1 | 0 or 1 | With `hose.collide`: also round standing vehicles. |
| `hose.collide_margin` | 8 | units | 0 to 100 | Distance a hose keeps from obstacles. |
| `hose.collide_height` | 60 | units | 0 to 1000 | Hoses pass under things that begin higher above them. |

The rules from `point_spacing` on can also be set for one hose (`OEHose::Set`) and, in part, for a
piece of it (`OEHose::SetSegment`): [OEHose](openemery-api.md#oehose-shape-pressure-and-points-of-hoses).

## ladder

Ladders, baskets, outriggers and buckets.

| Name | Default | Unit | Range | Meaning |
|---|---|---|---|---|
| `ladder.install_time` | 4 | s | 0 to 600 | Time to set up or take in the outriggers. |
| `ladder.basket_time` | 6 | s | 0.05 to 600 | Time to raise or lower the basket. |
| `ladder.bucket_time` | 2 | s | 0 to 600 | Time to raise or lower a bucket. |
| `ladder.enter_reach` | 450 | units | 0 to 10000 | A person gets into the basket from at most this far. |
| `ladder.enter_wait` | 30 | s | 0 to 3600 | How long entering waits for the ladder to be ready. |
| `ladder.install_reach` | 1500 | units | 0 to 10000 | A ladder installs at a house at most this far. |
| `ladder.basket_height` | 900 | units | 0 to 10000 | Height of the basket at a house. |
| `ladder.turn_speed` | 0.6 | rad/s | 0.01 to 100 | How fast a turntable ladder turns. |

## response

Vehicles driving with blue lights (a vehicle's own `oe.response.approach` value wins over the distance).

| Name | Default | Unit | Range | Meaning |
|---|---|---|---|---|
| `response.siren_off_distance` | 2500 | units | 0 to 100000 | This near the destination the siren goes off. |
| `response.approach_speed` | 0.6 | share | 0.05 to 1 | Share of top speed from there on. |

## driving_lights

Brake lights and blinkers the driving switches by itself.

| Name | Default | Unit | Range | Meaning |
|---|---|---|---|---|
| `driving_lights.brake_share` | 0.25 | share | 0 to 1 | Slowing by more than this share of the braking power lights the brake lights. |
| `driving_lights.brake_hold` | 0.4 | s | 0 to 60 | They stay on this long after. |
| `driving_lights.blinker_distance` | 1500 | units | 0 to 20000 | The blinker goes on this far before a turn. |
| `driving_lights.blinker_turn` | 0.95 | rad | 0.1 to 3.15 | A turn this sharp within the span blinks. |
| `driving_lights.blinker_span` | 500 | units | 0 to 10000 | Stretch over which a turn is added up. |
| `driving_lights.blinker_hold` | 1.5 | s | 0 to 60 | The blinker stays on this long after the turn. |

## wounds

Dying and treatment. Bleeding and vests are under `combat`.

| Name | Default | Unit | Range | Meaning |
|---|---|---|---|---|
| `wounds.revival_reserve` | 30 | life | 1 to 100000 | Life below zero before death. |
| `wounds.coma_drain` | 1 | life/s | 0 to 10000 | Life lost per second in coma. |
| `wounds.treatment_delay` | 3.5 | s | 0 to 600 | Treatment before it helps. |

## weather

Wetness and snow on the ground (docs/sim.md "Weather").

| Name | Default | Unit | Range | Meaning |
|---|---|---|---|---|
| `weather.rain_wet_seconds` | 120 | s | 1 to 1e+06 | Heavy rain wets dry ground in this long. |
| `weather.rain_wet_base` | 0.5 | share | 0 to 1 | Rain wets the ground up to this plus its intensity. |
| `weather.dry_seconds` | 900 | s | 1 to 1e+06 | Wet ground dries in this long. |
| `weather.snow_build_seconds` | 300 | s | 1 to 1e+06 | Heavy snow covers bare ground in this long. |
| `weather.snow_melt_below` | 0.05 | share | 0 to 1 | Cover melts while snowfall is below this. |
| `weather.snow_melt_seconds` | 1200 | s | 1 to 1e+06 | Full cover melts in this long. |
| `weather.snow_melt_rain` | 6 | factor | 0 to 100 | Rain speeds the melting by 1 + this times its intensity. |
| `weather.water_wet_litres` | 300 | L | 1 to 1e+06 | Firefighting water that wets one cell. |
| `weather.splash_radius` | 200 | units | 0 to 10000 | Radius of a water splash. |
| `weather.view_seconds` | 2 | s | 0.1 to 60 | How often players' pictures of the ground are renewed. |
| `weather.vehicle_still_seconds` | 20 | s | 0 to 100000 | A vehicle standing this long collects snow. |
| `weather.vehicle_still_speed` | 10 | units/s | 0 to 10000 | Slower than this counts as standing. |
| `weather.vehicle_snow_seconds` | 150 | s | 1 to 1e+06 | Heavy snow whitens a roof in this long. |
| `weather.vehicle_melt_distance` | 6250 | units | 1 to 1e+06 | Driving this far melts a full roof. |
| `weather.vehicle_burn_seconds` | 10 | s | 0.1 to 1e+06 | A burning vehicle melts its roof in this long. |
| `weather.vehicle_update_seconds` | 0.5 | s | 0.05 to 60 | How often vehicles are looked at. |

## vehicle_body

Vehicles with a rigid body (`OEPhysics`). Size, mass, friction and default grip are taken when a body is made or changes state.

| Name | Default | Unit | Range | Meaning |
|---|---|---|---|---|
| `vehicle_body.max_speed` | 2500 | units/s | 0 to 20000 | A faster launch is refused. |
| `vehicle_body.launch_timeout` | 10 | s | 0.1 to 3600 | A launched vehicle that meets nothing is let go. |
| `vehicle_body.dynamic_timeout` | 12 | s | 0.1 to 3600 | A body still moving is stopped. |
| `vehicle_body.still_speed` | 10 | units/s | 0 to 1000 | Slower than this counts as standing. |
| `vehicle_body.still_seconds` | 0.75 | s | 0 to 60 | Standing this long lets a body go. |
| `vehicle_body.together` | 1000 | units | 0 to 20000 | Bodies this near are let go only when all stand. |
| `vehicle_body.car_length` | 180 | units | 1 to 5000 | Length of the usual car (for density). |
| `vehicle_body.car_width` | 83 | units | 1 to 2000 | Width of the usual car. |
| `vehicle_body.car_height` | 62 | units | 1 to 2000 | Height of the usual car. |
| `vehicle_body.car_mass` | 1400 | kg | 1 to 100000 | Mass of the usual car. |
| `vehicle_body.car_centre_height` | 22 | units | 0 to 2000 | Height of its centre of mass. |
| `vehicle_body.min_mass` | 600 | kg | 1 to 3000 | Least mass that is worked out. |
| `vehicle_body.max_mass` | 20000 | kg | 3000 to 1e+06 | Most mass that is worked out. |
| `vehicle_body.min_height` | 40 | units | 1 to 150 | Least height that is worked out. |
| `vehicle_body.max_height` | 250 | units | 150 to 2000 | Most height that is worked out. |
| `vehicle_body.max_crumple` | 45 | units | 0 to 1000 | Most crumple zone. |
| `vehicle_body.friction` | 0.01 | factor | 0 to 2 | Friction of the body while on its wheels. |
| `vehicle_body.roof_friction` | 0.4 | factor | 0 to 2 | Friction on its side or roof. |
| `vehicle_body.grip_across` | 1000 | units/s2 | 0 to 100000 | Default tyre grip sideways. |
| `vehicle_body.grip_along` | 640 | units/s2 | 0 to 100000 | Default tyre grip along the wheels. |
| `vehicle_body.max_grip` | 100000 | units/s2 | 0 to 1e+06 | Most grip a script can set. |
| `vehicle_body.scenery_radius` | 1900 | units | 0 to 5000 | Obstacles this near a new body become solid. |
| `vehicle_body.kerb` | 25 | units | 0 to 1000 | Lower obstacles are driven over. |
| `vehicle_body.impact_delta_v` | 60 | units/s | 0 to 100000 | Softer blows are not reported. |
| `vehicle_body.struck_speed` | 120 | units/s | 0 to 100000 | Traffic met more gently keeps its orders. |
| `vehicle_body.rail_drop` | 60 | units | 0 to 10000 | A bridge deck this far above its side has a rail (set before the first body). |
| `vehicle_body.rail_height` | 50 | units | 0 to 1000 | Height of that rail (set before the first body). |

