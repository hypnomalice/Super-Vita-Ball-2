<p align="center">
  <img src="docs/cover.png" width="380" alt="Super Monkey Ball 2 fan-made PS Vita cover">
</p>

# Super Vita Ball 2

Unofficial native PS Vita port of the **Super Monkey Ball 2** Main Game from GameCube (`SVBL00001`). Runs directly from your own legal GameCube disc image on a custom `sceGxm` + `vitaShaRK` renderer.

**Upstream credit:** Based on [smb2-decomp](https://github.com/girlyoulookthebest/smb2-decomp) and [smb2-pc](https://github.com/girlyoulookthebest/smb2-pc) by girlyoulookthebest and the SMB2 contributors.

Fully playable at stock **444 MHz** with no overclock plugin (with an optional **Performance Mode** in `Vita Options` that locks most heavy stages to 60 FPS even at 444 MHz). Using [PSVshell](https://github.com/Electry/PSVshell) at **500 MHz** gives extra headroom across the remaining densest stages.

## Installation (v1.1)

1. On a [homebrew-enabled PS Vita](https://vita.hacks.guide/), install `Super.Monkey.Ball.2.vpk` from the [v1.1 Release](https://github.com/hypnomalice/Super-Vita-Ball-2/releases/tag/v1.1) with VitaShell (safe to install directly over `v1.0`; saves and settings in `ux0:data/SMBITA/` are preserved).
2. Make sure `ur0:data/libshacccg.suprx` is installed (use [ShaRKBR33D](https://github.com/Rinnegatamante/ShaRKBR33D) once if missing).
3. Dump your own Super Monkey Ball 2 GameCube disc (for example with [CleanRip](https://wii.hacks.guide/dump-games)) and copy the uncompressed ISO to `ux0:data/SMBITA/game.iso`.
4. Launch **Super Monkey Ball 2** from LiveArea. The VPK includes default Vita settings and 1,084 precompiled GXP shaders (`app0:gxm_bank.bin`).

Saves are stored in `ux0:data/SMBITA/saves/`, control/gyro/performance settings in `ux0:data/SMBITA/controls.txt`, and boot logs in `ux0:data/SMBITA/boot.log`.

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

## Changes in v1.1

- **Gyroscope Steering (`SceMotion`, Off by default):**
  - Enable in `Options > Vita Options > Gyro Steering` with 5 sensitivity presets: `Very Low (40°)`, `Low (32°)`, `Medium (24°)`, `High (17°)`, and `Very High (12°)`.
  - Uses yaw-free gravity-frame tilt so turning in your chair or shifting yaw does not corrupt left/right steering.
  - Press **`Select`** during gameplay to toggle between Stick and Gyro on the fly, and **`L`** to recenter your neutral tilt angle (`L + Start` dev stage picker stays intact).
  - Live **`Gyro: <Sensitivity>`** row added to the in-game **Pause Menu** (shown whenever Gyro is enabled) so you can tune tilt sensitivity mid-stage without returning to the main menu.
- **Optional `Performance Mode` (`Options > Vita Options > Performance Mode`, Off by default):**
  - Pushes the heaviest worlds to locked/near-60 FPS at stock 444 MHz (and locked 60 FPS across all tested heavy stages at 500 MHz) while keeping the monkey ball shadow, full-res `960×544` HUD & minimap, and gameplay physics 100% intact.
  - Steps 3D gameplay scene resolution to `544×312`, runs the minimap at `10 Hz` without item icons, skips decorative water floor caustics (`world_theme.drawFunc`), uses simplified water surface shading (`SMBITA_CHEAP_LIQUID`), skips secondary non-ball shadows (item/goal/background), and culls small distant static backdrop props (`< 40 px`).
- **Lossless Core 0 & Renderer Optimizations (always active, zero visual cuts):**
  - Skipped three previously unpatched blank-EFB `GXCopyTex` offscreen passes in *Space Colony* (`bg_spa2.c` shadow + dome specular), *Boiling Pot* (`bg_pot.c` cloud pass), and *Clock Tower / Gear* (`bg_gear.c` river reflection), reusing a single blank texture like *Whale* / mirror / wormhole stages.
  - Added lossless Space Colony projected-shadow shape-0 Zero-GX replay, world-specular first-shape replay (`core0_next=1830633`), minimap Zero-GX unlock, `rt_record_constants` serial fast-skip (eliminating redundant ~600 B `memcmp` scans on >99% of draws), and a 4-entry MRU + shape-pointer pre-filter on Zero-GX lookup.
  - Fixed slow `READY` stage zoom-in animations on heavy stages via bounded 60 Hz catch-up during `SMD_GAME_READY_MAIN` and a higher `READY` Zero-GX capture budget (`24 → 128`/frame).
  - Rebuilt with fresh 2-run Vita hardware PGO + LTO profiles (`193` compilation units trained across both Lossless and Performance Mode sweeps), cutting VPK size by `218 KB` and shaving an additional `1.1–1.7 ms` per frame.
- **Codebase Refactor:** Reorganized Vita port sources cleanly under `src/{audio,gxm,scene,vita}/` and split the monolithic GXM renderer into modular C translation units.

### Measured heavy-stage improvements (`v1.0` → `v1.1`)

| Heavy Stage | v1.0 (PGO) | v1.1 Lossless (Perf OFF) | v1.1 Performance Mode (Perf ON) |
| --- | ---: | ---: | ---: |
| **Stg 218** (Space Colony) | 24.6 ms (40.7 FPS) | 19.05 ms (52.5 FPS) | **16.70 ms (59.9 FPS locked)** |
| **Stg 320** (Space Colony) | 24.1 ms (41.5 FPS) | 18.10 ms (55.2 FPS) | **16.65 ms (60.0 FPS locked)** |
| **Stg 234** (Heavy Water) | 25.6 ms (39.1 FPS) | 21.96 ms (45.5 FPS) | **16.69 ms (59.9 FPS locked)** |
| **Stg 231** (Water) | 21.4 ms (46.7 FPS) | 18.79 ms (53.2 FPS) | **16.69 ms (59.9 FPS locked)** |
| **Stg 316** (Space / Electric) | 20.4 ms (49.0 FPS) | 17.39 ms (57.5 FPS) | **16.68 ms (59.9 FPS locked)** |
| **Stg 279** (Boiling Pot) | 26.4 ms (37.9 FPS) | 18.35 ms (54.5 FPS) | **16.1–18.1 ms (55–60 FPS)** |
| **Stg 46** (Clock Tower / Gear) | 26.0 ms (38.5 FPS) | 19.16 ms (52.2 FPS) | **16.5–18.0 ms (55–60 FPS)** |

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

- **Densest item-heavy stages at stock 444 MHz:** Even with `Performance Mode` enabled, extreme banana/gear-heavy stages (*Boiling Pot* `279`, *Clock Tower* `46`) can still hover in the mid-50s at stock 444 MHz (`500 MHz` via PSVshell locks them to 60 FPS). Bounded 60 Hz catch-up keeps physics speed consistent.
- **Attract mode disabled:** Idle attract playback still triggers an unresolved GPU hang requiring a Vita reboot, so `SMBITA_ENABLE_ATTRACT_PLAYBACK=OFF` stays on in 1.1 (booting straight to Press Start works normally).
- **Rare first-time shader compiles:** Any shader variant not in the 1,084-shader bank compiles once via `libshacccg.suprx` and caches to `ux0:data/SMBITA/gxm_sc/`.
- **Story cutscenes:** Complex multi-character cutscenes can drop frames; press `Start` to skip.
- **Scope:** Currently Main Game only (`Party Game` and `Extras` are planned for a future release). `Options > Play Points` remains as a read-only vanilla counter.
- **Story saves:** Just like GameCube, Story Mode only saves automatically if Autosave is enabled in `Options > Game Data` (or manually via `Start > Save` on the stage select screen).

## Planned Features (Roadmap)

- **Locked 60 FPS everywhere in Performance Mode:** Close the final `~1–1.5 ms` Core 0 gap on the densest item/gear-heavy stages (*Boiling Pot* `279`, *Clock Tower* `46`) so every stage locks to 60 FPS even at stock 444 MHz.
- **Party Games & Extras:** Rebase onto newer upstream `smb2-decomp` / `smb2-pc` revisions to bring back `Extras` and the decompiled Party Games (*Monkey Race 2*, *Target 2*, *Bowling 2*, *Boat*, *Dogfight*, *Baseball*, *Golf 2*, *Fight 2*, and *Billiards 2*; *Shot*, *Soccer*, and *Tennis* remain dependent on upstream decompilation).
- **Online Live Ghost Racing:** Stream real-time ghost monkeys over PS Vita Wi-Fi so players can race Main Game stages together at full 60 FPS with zero input delay, alongside deterministic replay ghost sharing.

## Credits, building, and licensing

See [docs/BUILDING.md](docs/BUILDING.md) for pinned upstream revisions and build steps. Bug reports and PRs are welcome (please include mode, stage, clock speed, and release tag).

- **GameCube decompilation & PC runtime:** [smb2-decomp](https://github.com/girlyoulookthebest/smb2-decomp) and [smb2-pc](https://github.com/girlyoulookthebest/smb2-pc) by [girlyoulookthebest](https://github.com/girlyoulookthebest) and the SMB2 contributors (`CC0-1.0`).
- **PS Vita shader & math libraries:** [vitaShaRK](https://github.com/Rinnegatamante/vitaShaRK) (`LGPL-3.0`) and [math-neon](https://github.com/Rinnegatamante/math-neon) by [Rinnegatamante](https://x.com/Rinnegatamante), and [SceShaccCgExt](https://github.com/bythos14/SceShaccCgExt) (`GPL-3.0`) by [bythos14](https://github.com/bythos14).
- **Toolchain & system stubs:** [VitaSDK](https://vitasdk.org/).

All original PS Vita port source code in this repository is licensed under the **[MIT License](LICENSE)** — you are free to use, modify, fork, remix, and build upon it however you want, as long as you follow the license agreements of the upstream dependencies you include or link against. Because the distributed VPK statically links `SceShaccCgExt` (`GPL-3.0`) and `vitaShaRK` (`LGPL-3.0`), the combined VPK binary is distributed under [GPL-3.0](LICENSES/GPL-3.0.txt) terms. See [THIRD_PARTY.md](THIRD_PARTY.md) and [LICENSES/](LICENSES/) for full pinned commits and license notices.
