LANTERN BEARER - connection test (v0.1)
=======================================

Two Bricks on the same Wi-Fi find each other and both players walk one crypt
room together. One carries the lantern, the other the sword.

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

Lantern:  A raise lantern (wider light, more oil)   R dim   Y ping danger
          X at the brazier: light it / refill oil
Sword:    A strike   Y call for light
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
