# Campaign action targets

Mission 17 uses the first parameter of the crane drop callbacks to update
debris recovery flags. Mission 19 uses the same slot after unloading a
vehicle to restore its smoke timer. Both commands can be queued before
the load is aboard. OpenEmery resolves the cargo when the action reaches
the front and keeps its ID through the callback after detachment.
