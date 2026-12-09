LANTERN BEARER - the first floor (v0.3)
=======================================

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
  Copy the folder  stock-os/Apps/LanternBearer  into the  Apps  folder on the
  SD card, so you have  SD card/Apps/LanternBearer/launch.sh
  It appears in the Apps menu as "Lantern Bearer".

Original Brick (Knulli):
  Copy everything inside  knulli/ports  into  roms/ports  on the Brick
  (LanternBearer.sh and the lanternbearer folder). Refresh the game list.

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
