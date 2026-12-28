# Vanta.prx

GoldHEN plugin for Minecraft Bedrock Edition (PS4) with a drawn panel menu.
Prebuilt binary: `release/Vanta.prx`.

![PC simulation of the menu](release/menu-preview.png)

*The picture is a PC simulation of the drawing code, not a console capture.*

## Status

Confirmed on a console (2.x): the plugin loads, R3 and the notification menu work.
The drawn menu did not appear there up to 2.5 ("GPU driver not found"). 2.6 changes
how the driver is found and has only been tested against a simulated console so far.

| Group | State |
|---|---|
| Panel menu, colors, panel visibility, Status HUD | implemented |
| Autoclick R2, CPS, Fast Place, Criticals, Sprint, Sneak | implemented through controller input, no game data needed |
| Kill Aura, Click Aimbot, Bow Aimbot, ESP, Hitboxes, Tracer, Nametags, Breadcrumb, Coordinates, Reach, NoFall, Force Day | logic implemented, locked until offsets are in `vanta.ini` |
| Everything else in the menu | menu entry only; can be driven by a byte patch in `vanta.ini`. Features such as Nuker, Auto Farm or Chest Stealer will also need real code once the game functions are known |

Locked features are grey and cannot be switched on.

## Controls

R3 opens and closes the menu. Move the crosshair with either stick and click
with X or R2. Hold the click on a slider to drag it. D-Pad and L1/R1 also work.
While the menu is open the game only receives OPTIONS; it never sees R3.
Sprint and Sneak press the default buttons L3 and O.

If the menu cannot be drawn it appears as notifications. They show the reason and a
short code, and `/data/GoldHEN/vanta.log` has the details.

## Install

Copy `release/Vanta.prx` to `/data/GoldHEN/plugins/` and add to `/data/GoldHEN/plugins.ini`:

```ini
[default]
/data/GoldHEN/plugins/Vanta.prx
```

This works for every title ID: the plugin looks for Minecraft's own strings in the
running game and stays inactive in everything else.

## /data/GoldHEN/vanta.ini (optional)

```ini
; numbers are hexadecimal
; size = eboot image size, must match the running game exactly
size=0x0
offset.local_player_ptr=0x0
; RVA : expected bytes : new bytes
patch.Flight=0x0:7405:9090
```

The values above are placeholders, not real data. Offset names are the fields in
`include/config.h`, which also explains how to find each one. A patch is ignored
unless its expected bytes are found in the running game.

## How drawing works

The display buffers are read from the game's own registration at boot, or from its
render commands when that was missed. While something is on screen, the plugin waits
for the GPU to finish the frame, draws into it, then lets the game show it. This
costs some frame rate. With nothing to draw, calls are forwarded unchanged. After
three GPU waits of 250 ms without an answer, drawing stays off until a restart.

References: shadPS4 and PS4-Ambilight (display tiling, flip packet), libpsrender (idea
of finding the render target in the command stream). No code was copied from them.

## Build (Linux)

Needs clang, lld, the OpenOrbis toolchain and a built GoldHEN_Plugins_SDK.

```bash
export OO_PS4_TOOLCHAIN=/path/to/OpenOrbis/PS4Toolchain
export GOLDHEN_SDK=/path/to/GoldHEN_Plugins_SDK
make
```
