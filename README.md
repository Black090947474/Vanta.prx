# Kyas RDR

Story mode menu for Red Dead Redemption 2 on PS4, as a GoldHEN plugin (`kyas_rdr.sprx`).
Title IDs: `CUSA08519` (Europe), `CUSA03041` (America). It does nothing in other games.

**Story mode only.** Every feature is locked unless the console reports that it is signed out of PSN.
Signing in while playing switches everything off.

## Install

1. Copy `kyas_rdr.sprx` to `/data/GoldHEN/plugins/`.
2. Add to `/data/GoldHEN/plugins.ini`:

       [CUSA08519]
       /data/GoldHEN/plugins/kyas_rdr.sprx

3. Sign out of PSN, start the game, press **L3+R3**.

## Tabs

- **Finder**: finds a number you can see in the game (money, ammo) and sets or freezes it. No addresses are built in.
- **Recover**: adds money, XP (health, stamina, Dead Eye), cigarette cards, talismans and trinkets with one press.
  It calls the game's own script functions and also refuses to run while the game reports an online session.
- **Values**: the frozen values. They have to be found again after every start of the game.
- **Control**: rapid fire, run and gallop by holding X, auto walk, anti AFK (default controls).
- **Screen**: crosshair, frame rate, list of active features, menu color.
- **Export**: writes the running game program to `/data/KyasHub/rdr2/`, to look up addresses for more features.
- **Status**: also written to `/data/KyasHub/rdr_status.txt`.

## Where the addresses come from

The Recover tab needs the game's script function table. Its position and the three functions used to recognise the game
version were read from "Tuberculosis Mods" by Dreddsy (`rdr2_menu.sprx`); none of that menu's code is included. On any
other game version the tab says so and changes nothing. Function names and hashes: alloc8or's RDR3 native database.
Do not run both menus at once.

## Build

`make test` runs on a PC. `make` needs clang, lld, `OO_PS4_TOOLCHAIN` (OpenOrbis v0.5.2) and `GOLDHEN_SDK`
(built GoldHEN_Plugins_SDK). GitHub Actions does both on every push; the file is under Artifacts.
