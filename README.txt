LANTERN BEARER ONLINE - test build (v0.3-online)
================================================
The same game as v0.3, plus "Join by address" for playing from two
different places. It installs next to the normal game, not over it.
Both Bricks need this build.

Two Bricks on the same Wi-Fi find each other and explore a crypt together,
room by room. One carries the lantern, the other the sword.

Every floor is a new layout of 6-9 rooms. Monsters wake when you first step
into their room. Find the stairs and stand on them together to go deeper.
The Lantern has a map of the rooms found so far (top right); the Sword
doesn't. In a room without the lantern, the Sword sees almost nothing -
follow the arrow back to the light.

Hollows shamble out of the dark and raise their arms before they strike.
Skitterers circle just outside the light, then lunge - raise the lantern to
drive them off. If someone falls, the other stands by them and holds X.

INSTALL
-------
Brick Pro (stock TrimUI OS):
  Copy the folder  stock-os/Apps/LanternBearerOnline  into the  Apps  folder on the
  SD card, so you have  SD card/Apps/LanternBearerOnline/launch.sh
  It appears in the Apps menu as "Lantern Bearer Online".

Original Brick (Knulli):
  Copy everything inside  knulli/ports  into  roms/ports  on the Brick
  (LanternBearerOnline.sh and the lanternbearer-online folder). Refresh the game list.

PLAYING
-------
1. Put both Bricks on the same Wi-Fi.
2. On one Brick choose "Host a game". Left/Right picks your role.
3. On the other choose "Join a game", pick the host, press A.

Lantern:  A raise lantern (wider light, more oil, scares skitterers)
          R dim   Y ping the nearest monster   X at the brazier: light / refill
Sword:    A strike   B shield (blocks from the front)   Y call for light
Both:     X next to a fallen partner (hold) to lift them back up
Both:     D-pad or left stick to move.   Select + Start quits.

The lantern sees glowing eyes in the dark. The sword only sees what is lit.

IF THEY CAN'T FIND EACH OTHER
-----------------------------
- Check both show an address on the menu (not "no Wi-Fi").
- Some routers and guest networks stop devices talking to each other.
  Try a phone hotspot with both Bricks connected to it.

IF A BUTTON IS WRONG
--------------------
Open controls.cfg. log.txt (next to the game) lists what the Brick reported.

PLAYING FROM TWO DIFFERENT PLACES (one at home, one away)
---------------------------------------------------------
One-time setup at home:
1. Start the game on the home Brick and choose "Host a game". The screen
   shows this Brick's home address (like 192.168.1.23).
2. In your router's settings:
   a. Reserve that address for the Brick (often called "DHCP reservation"
      or "static lease"), so it never changes.
   b. Add a port forward: UDP port 47474 to that address.
3. Find your home's internet address: at home, search "what is my IP" on a
   phone or computer connected to the home Wi-Fi.
   Check: if your router's own status page shows a different internet
   (WAN) address than that, your provider shares addresses and port
   forwarding won't work - tell Claude and we'll use a relay instead.

Each time you play:
1. At home: "Host a game".
2. Away (work Wi-Fi or phone hotspot): "Join by address", enter the home
   internet address, press A. It remembers the address for next time.

Notes:
- Test it from outside the house (e.g. the phone hotspot). Joining your own
  home address from inside the house often doesn't work on home routers.
- Your home's internet address can change now and then. If joining stops
  working, look it up again.
