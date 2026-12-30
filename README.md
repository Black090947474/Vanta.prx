# Kyas MC

GoldHEN plugin for Minecraft (Bedrock) on PS4: a drawn menu in the style of Kyas Hub.

## Status

Loads on a console, and the menu and activation run there. ESP is **not confirmed on a console yet**: the
first tester's game reported no type names, which 1.1.0 is meant to work without. `make test` checks both
ways of searching against a fake game.

| Tab | Features |
|---|---|
| Combat | autoclicker (1 to 20 per second), fast place, criticals |
| ESP | players, chests, barrels/shulkers/hoppers, mobs, animals, items, 3D boxes, tracers, labels |
| Move | auto sprint, sneak, jump and walk, anti AFK |
| Extra | coordinates, player warning, CPS counter, crosshair, breadcrumb trail |
| Key | activation |
| Status | what works and what is missing |

Combat and Move only press buttons and expect the default controls. ESP, coordinates, player warning
and trail need game data.

## How ESP finds its data

No offsets are hardcoded. `src/world.cpp` looks for C++ type names in the running game, follows them
to the vtables and finds the objects on the heap. The hitbox field is recognised by the size of a
standing player, the view by following the right stick. The game's memory is only read.

Without type names (`src/plain.inc`) hitboxes are recognised by the width and height stored behind them,
the own one by walking, the view by looking around. A chest is learned once: ESP tab, Learn chest.

## Install

Copy `kyas_mc.sprx` to `/data/GoldHEN/plugins/` and add it to `/data/GoldHEN/plugins.ini` under the
title ID of your Minecraft (OPTIONS, Information). Remove or comment out Vanta.prx.

```ini
[CUSA00265]
/data/GoldHEN/plugins/kyas_mc.sprx
```

L3+R3 opens the menu. `/data/KyasHub/mc_status.txt` holds the diagnosis; it stays on the console.

## Activation

Free. The code needs membership of the KyasHub Discord, works on one console and lasts 7 days.
`cloudflare/activate.js` is the page; its key is in the page's database and in the build, never here.

## Build

Needs clang, lld, OpenOrbis v0.5.2 and a built GoldHEN_Plugins_SDK.

```bash
export OO_PS4_TOOLCHAIN=... GOLDHEN_SDK=... KYAS_MC_KEY=<64 hex digits>
make test && node tests/run.mjs && make
```
