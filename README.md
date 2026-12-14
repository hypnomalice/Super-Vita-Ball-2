<p align="center">
  <img src="docs/cover.png" width="380" alt="Super Monkey Ball 2 fan-made PS Vita cover">
</p>

# Super Vita Ball 2

Unofficial native PS Vita port of the **Super Monkey Ball 2** Main Game from GameCube (`SVBL00001`). Runs directly from your own legal GameCube disc image on a custom `sceGxm` + `vitaShaRK` renderer.

**Upstream credit:** Based on [smb2-decomp](https://github.com/girlyoulookthebest/smb2-decomp) and [smb2-pc](https://github.com/girlyoulookthebest/smb2-pc) by girlyoulookthebest and the SMB2 contributors.

Fully playable at stock **444 MHz** with no overclock plugin. Using [PSVshell](https://github.com/Electry/PSVshell) at **500 MHz** gives extra headroom on the heaviest worlds.

## Installation (v1.0)

1. On a [homebrew-enabled PS Vita](https://vita.hacks.guide/), install `Super.Monkey.Ball.2.vpk` from the [v1.0 Release](https://github.com/hypnomalice/Super-Vita-Ball-2/releases/tag/v1.0) with VitaShell.
2. Make sure `ur0:data/libshacccg.suprx` is installed (use [ShaRKBR33D](https://github.com/Rinnegatamante/ShaRKBR33D) once if missing).
3. Dump your own Super Monkey Ball 2 GameCube disc (for example with [CleanRip](https://wii.hacks.guide/dump-games)) and copy the uncompressed ISO to `ux0:data/SMBITA/game.iso`.
4. Launch **Super Monkey Ball 2** from LiveArea. The VPK includes default Vita settings and 1,084 precompiled GXP shaders (`app0:gxm_bank.bin`).

Saves are stored in `ux0:data/SMBITA/saves/`, control/deadzone settings in `ux0:data/SMBITA/controls.txt`, and boot logs in `ux0:data/SMBITA/boot.log`.

### Verified disc image

| Field | Value |
| --- | --- |
| Game | Super Monkey Ball 2 (GameCube) |
| Region | USA / NTSC-U |
| Disc ID | `GM2E8P` (disc `0`, rev `0` / 1.00) |
| Format | Full, uncompressed ISO |
| Size | 1,459,978,240 bytes |
| SHA-1 | `36902d42ee1ecea8b2144f3aef2c0fc3a62b71da` |
| Vita path | `ux0:data/SMBITA/game.iso` |

Matches [GameTDB GM2E8P](https://www.gametdb.com/Wii/GM2E8P). If `game.iso` is missing or incompatible, the app shows an on-screen setup card instead of crashing.

## Changes in v1.0

- **Vita Options (`Options > Vita Options`):**
  - Stick feel profiles: `Vita`, `Vita Soft`, and `GC 1:1`.
  - Live **Stick Deadzone** screen (`0%-30%`, default `8%`) with raw input and post-deadzone output bars.
  - Optional cheats: `99 Lives`, `99 Continues`, `Moonjump on Square`, and `Gameplay Save State` (`D-pad Left` save / `D-pad Right` restore).
- **Main-Game-only menus:** Removed inaccessible `Party Game` and `Extras` entries from Mode Select, removed `Party Game` from `Options > Ranking`, and removed desktop `Quit` prompts.
- **Precompiled shader bank:** Expanded from 943 to 1,084 GXP shaders in `app0:gxm_bank.bin`.
- **Input and QoL:** Touchscreen menu support, gameplay button remapping, Cross/Circle confirm swap, optional touch steering, `R` Quick Restart, and `L + Start` dev stage picker.
- **Bug fixes since Preview 1 (`v0.1.0-preview.1`):**
  - Fixed `C2-12828-1` crash when opening `Options > Replay` with saved replays (unredirected `0x800000F8` bus-clock read in `sel_ngc_option.c`).
  - Fixed severe Story stage select scroll hitches by moving preview reads and texture cache lookups off the main thread (`~533 ms` down to `~25 ms`).
  - Fixed teleporter, mirror, ripple, and wormhole effect-capture stalls.
  - Fixed stereo DSP music looping and audio queue stability.
  - Rebuilt with fresh hardware PGO + LTO profiles and tested across 198+ Main Game stages, Challenge, Story, Practice, Replays, and Quick-Restart soaks.

## Known issues

- **Heavy stages at stock 444 MHz:** Most stages run at 50-60 FPS, but dense stages in *Electric*, *Boiling Pot / Gear*, and *Lava* can dip into the 40s at 444 MHz. Bounded 60 Hz catch-up keeps physics speed consistent; 500 MHz via PSVshell helps on those stages.
- **Attract mode disabled:** Idle attract playback still triggers an unresolved GPU hang requiring a Vita reboot, so `SMBITA_ENABLE_ATTRACT_PLAYBACK=OFF` stays on in 1.0 (booting straight to Press Start works normally).
- **Rare first-time shader compiles:** Any shader variant not in the 1,084-shader bank compiles once via `libshacccg.suprx` and caches to `ux0:data/SMBITA/gxm_sc/`.
- **Story cutscenes:** Complex multi-character cutscenes can drop frames; press `Start` to skip.
- **Scope:** Main Game only (`Party Game` and `Extras` are out of scope). `Options > Play Points` remains as a read-only vanilla counter.
- **Story saves:** Just like GameCube, Story Mode only saves automatically if Autosave is enabled in `Options > Game Data` (or manually via `Start > Save` on the stage select screen).

## Building and licensing

See [docs/BUILDING.md](docs/BUILDING.md) for pinned upstream revisions and build steps. Bug reports and PRs are welcome (please include mode, stage, clock speed, and release tag).

Original Vita port code is licensed under [MIT](LICENSE). See [THIRD_PARTY.md](THIRD_PARTY.md) and `LICENSES/` for upstream and linked library notices.
