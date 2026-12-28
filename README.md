# Vanta.prx

GoldHEN plugin for Minecraft Bedrock Edition (PS4).

## Features

| Feature         | Hotkey / Toggle |
|-----------------|-----------------|
| Player ESP      | Menu toggle     |
| Hostile Mob ESP | Menu toggle     |
| Passive Mob ESP | Menu toggle     |
| Chest ESP       | Menu toggle     |
| Item ESP        | Menu toggle     |
| XYZ Coordinates | Menu toggle     |
| No Fall Damage  | Menu toggle     |
| Force Daytime   | Menu toggle     |

**R3** opens/closes the menu. **D-Pad Up/Down** navigates, **Cross (X)** toggles.

## Build Requirements

1. **OpenOrbis PS4 Toolchain** — [github.com/OpenOrbis/OpenOrbis-PS4-Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain)
2. **GoldHEN Plugins SDK** — [github.com/GoldHEN/GoldHEN_Plugins_Repository](https://github.com/GoldHEN/GoldHEN_Plugins_Repository)

```bash
export OO_PS4_TOOLCHAIN=/path/to/OpenOrbis
export GOLDHEN_SDK=/path/to/GoldHEN_SDK
make
```

Output: `Vanta.prx`

## Installation

1. Copy `Vanta.prx` to `/data/GoldHEN/plugins/` on PS4 via FTP
2. Add to `/data/GoldHEN/plugins.ini`:

```ini
[default]
/data/GoldHEN/plugins/Vanta.prx
```

Or for a specific CUSA:

```ini
[CUSA00744]
/data/GoldHEN/plugins/Vanta.prx
```

3. Reboot game

## Important: Offsets

**All game-dependent offsets are currently UNKNOWN.** The plugin will load and show its menu, but ESP features require finding the actual memory offsets from the Minecraft eboot.bin.

See `include/config.h` for detailed RE recipes — each offset has instructions for how to locate it in IDA/Ghidra from string xrefs and call patterns.

### Quick Start for RE

1. Dump eboot.bin from your Minecraft installation
2. Load in IDA Pro or Ghidra (x86-64, FreeBSD)
3. Follow the recipes in `config.h` to find each offset
4. Fill in the values in `vanta_offsets_default()` or add AOB patterns to the scanner init in `main.c`

### Key Offsets Needed

- `entity_list_ptr` — pointer to the entity list (xref "EntityList" or "ActorList")
- `local_player_ptr` — pointer to local player (xref "LocalPlayer" or trace from input handler)
- `view_matrix_ptr` — view-projection matrix (xref near `glUniformMatrix4fv` equivalent or GNM draw calls)
- `entity_pos` — offset of position vec3 within entity struct (ReClass the entity, look for 3 floats that match player XYZ)
- See `config.h` for the full list and detailed instructions

## Project Structure

```
Vanta.prx/
├── include/
│   ├── config.h      # All game offsets + RE recipes
│   ├── types.h       # Math types, entity classification
│   └── vanta.h       # Central state, forward declarations
├── source/
│   ├── main.c        # Plugin entry, hooks, lifecycle
│   ├── scanner.c     # AOB pattern scanner
│   ├── game.c        # Game memory reader
│   ├── render.c      # Framebuffer drawing + bitmap font
│   ├── esp.c         # ESP rendering logic
│   └── menu.c        # Toggle menu system
├── Makefile
└── README.md
```

## Architecture

- **Rendering**: Direct framebuffer write via `sceVideoOutSubmitFlip` hook (no ImGui dependency, no D3D — works with PS4's GNM/GNMX)
- **Input**: `scePadReadState` hook for DualShock 4 / DualSense
- **Memory**: Safe reads with module bounds checking, null/NaN rejection, partial-read = failure
- **Config**: All build-dependent values in `config.h`, annotated with provenance

## License

For personal/educational use only.
