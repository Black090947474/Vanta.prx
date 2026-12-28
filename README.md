# Vanta.prx

GoldHEN plugin for Minecraft Bedrock Edition (PS4). Prebuilt binary: `release/Vanta.prx`.

## Status

Builds with OpenOrbis + GoldHEN SDK. **Not yet tested on a console.**

| Part | State |
|---|---|
| Menu (R3, D-Pad up/down, X) as system notification | implemented |
| Player / Hostile / Passive / Chest / Item ESP, coordinates | unavailable: game offsets unknown, and drawing needs a working overlay |
| No Fall Damage, Force Day | unavailable: game offsets unknown |

A feature whose offsets are missing shows `UNAVAILABLE` and cannot be switched on.
Offsets live in `include/config.h`, with a recipe for finding each one. They
belong to one exact game version, so one set does not fit every CUSA/update.

The menu only reads the pad, it does not block input: the game still receives R3, D-Pad and X.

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
