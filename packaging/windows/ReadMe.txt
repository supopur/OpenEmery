OpenEmery | Developer preview, alpha 1
======================================

Start OpenEmery from the Start menu. Setup asks where you installed
Emergency 4 or 911: First Responders. If you move the game later, choose
its new location or its Data folder the next time OpenEmery starts.
You need a Vulkan graphics driver. Game files and mods are supplied by you.
This is an early build. Mission scripts and mods may be incomplete.
Saving and campaign progression are unavailable.

OpenEmery Editor (when included in setup)

Setup selects the editor by default. Choose OpenEmery Editor from the
Start menu to browse assets from the game you selected during setup. Run
setup again to add or remove the editor. Your mods and preferences stay
in place.

Internet play (when oe-online.exe is included)

Load the same game and mod on each PC. Open Multiplayer, then Host Game.
Choose Public internet or Private join code with the arrows. Set an optional
password. Click Create. Guests choose Internet to browse public games or
Join code to enter a code from the host's Copy code button. Guests click
Ready before the host clicks Start. Direct connections expose network
addresses to peers. Choose Relay only to skip direct negotiation. Hosts can
see guest IPs for bans on either route. Use a fresh password for each room.

Playing together on a trusted network (up to four players)

1. Use the same OpenEmery version and identical game data. For a first
   test, leave Original game selected on both PCs. Use different names.
2. On the host, open Multiplayer, select Host Game and click Create.
   Wait for the lobby. Checking game files can take a while.
3. On the other PC, open Multiplayer and click Refresh. Select the host
   and click Join. If the room is missing, switch LAN to Direct IP using
   the arrows. Enter the host's address and port (host-address:42140)
   and select the same map. For host verification, copy the fingerprint
   from Host details on the host and enter it in Pin before joining.
4. Guests click Ready. The host clicks Start. Esc opens the in-game menu.
   Leaving as host ends the session for everyone.

The host listens on TCP 42140 by default. LAN discovery uses UDP 5353.
Allow OpenEmery on your trusted private network if Windows asks. There is
no password. Anyone who can reach the game port can try to join. Keep it
off the public internet. The original game's multiplayer is incompatible.

If you hit a problem, note the map, mod, steps and what happened. After a
crash a window shows a report. Reports are in the crashes folder of
%APPDATA%\OpenEmery\oe-game, beside OpenEmery.log and the logs of the
last starts. Nothing is sent.
Keep %APPDATA%\OpenEmery\lan\identity.pem private.

Uninstall OpenEmery through Windows Settings > Apps. Your game, mods,
preferences and LAN identity stay in place.

OpenEmery is released under GPL-3.0-or-later. See LICENSE.txt and
ThirdParty.txt. Project: https://github.com/supopur/OpenEmery
