# Vanta.prx

GoldHEN plugin for Minecraft Bedrock Edition (PS4). Prebuilt binary: `release/Vanta.prx`.

## Status

Builds with OpenOrbis + GoldHEN SDK. **Not yet tested on a console.**

| Part | State |
|---|---|
| Menu (R3, D-Pad, X) as system notification | implemented |
| Autoclick on held R2 / L2, 1-20 CPS | implemented, needs no game offsets |
| Player / Mob / Item / Chest ESP, hitboxes, tracers, coordinates | code present, unavailable: offsets unknown and no working overlay |
| Through Walls off (visible targets only) | code present, unavailable: needs a visibility flag from the game |
| Reach 3.0-7.0, No Fall Damage, Force Day | code present, unavailable: offsets unknown |

CPS is limited by how often the game reads the pad: at 30 reads per second the
practical ceiling is 15. A multiplayer server may reject extended reach.

A feature whose offsets are missing shows `N/A` and cannot be switched on.
Offsets live in `include/config.h`, with a recipe for finding each one. They
belong to one exact game version, so one set does not fit every CUSA/update.

Input is filtered by redirecting the game's own imports of `scePadRead` and
`scePadReadState`. "Vanta: autoclicker ready" confirms it worked. From then on
the game no longer sees R3, nor X and D-Pad while the menu is open. Without that
message the menu still opens, but the autoclicker shows `N/A`.

## Install

Copy `release/Vanta.prx` to `/data/GoldHEN/plugins/` and add to `/data/GoldHEN/plugins.ini`
under your game's title ID:

```ini
[CUSAxxxxx]
/data/GoldHEN/plugins/Vanta.prx
```

Restart the game. The notification appears about 10 seconds after launch.

## Build (Linux)

Needs clang, lld, the OpenOrbis toolchain and a built GoldHEN_Plugins_SDK.

```bash
export OO_PS4_TOOLCHAIN=/path/to/OpenOrbis/PS4Toolchain
export GOLDHEN_SDK=/path/to/GoldHEN_Plugins_SDK
make
```

`make OVERLAY=1` adds experimental libSceVideoOut hooks that draw into the
framebuffer. They only draw when the game uses linear buffers; the buffer format
is written to the kernel log. Games that use tiled buffers or flip through
libSceGnmDriver need a GPU-side renderer instead, which does not exist here yet.
