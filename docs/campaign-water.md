# Campaign water rescues

Missions 8 and 20 use the rescue boat's PickUp command for people drifting
on paths. The command checks free transport seats. EmptyBoat unloads the
transport list, so storing swimmers as generic carried props stranded them
on board. People holding on to flotsam can also be saved before they start
drowning. Picking them up clears the flotsam flag.

The base Lift command tests IsInjured before checking whether the caller is
a diver. A live drowning person therefore passes IsInjured while still able
to drift. After a successful lift or boat pickup OpenEmery counts that person
as an injured civilian requiring treatment and transport. The Drowning counter
used by missions 12 and 13 falls immediately. This timing is inferred.
