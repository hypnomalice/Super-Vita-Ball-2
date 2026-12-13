<p align="center">
  <img src="docs/cover.png" width="380" alt="Super Monkey Ball 2 fan-made PS Vita cover">
</p>

# Super Vita Ball 2

Unofficial native PS Vita port of the **Super Monkey Ball 2** Main Game from GameCube (`SVBL00001`). Runs directly from your own legal GameCube disc image with a custom native **sceGxm + vitaShaRK** renderer.

**Upstream credit to girlyoulookthebest and the SMB2 contributors.** The GameCube decompilation provides the game code, and the PC port provides much of the portable runtime adapted for Vita. [GameCube decompilation](https://github.com/girlyoulookthebest/smb2-decomp) · [SMB2 PC port](https://github.com/girlyoulookthebest/smb2-pc)

**Best performance at a 500 MHz CPU clock. Fully playable at stock 444 MHz with no overclock plugin.** If you use [PSVshell](https://github.com/Electry/PSVshell), setting CPU to 500 MHz gives extra headroom on the heaviest worlds.

## Installation (v1.0)

1. On a [homebrew-enabled PS Vita](https://vita.hacks.guide/), install **Super.Monkey.Ball.2.vpk** from the [v1.0 Release](https://github.com/hypnomalice/Super-Vita-Ball-2/releases/tag/v1.0) using VitaShell.
2. The Vita requires its shader compiler at `ur0:data/libshacccg.suprx`. If it is missing, install it once with [ShaRKBR33D](https://github.com/Rinnegatamante/ShaRKBR33D).
3. **Use a legal dump of your own Super Monkey Ball 2 GameCube disc.** Follow the [CleanRip guide](https://wii.hacks.guide/dump-games) and copy the matching, uncompressed ISO to `ux0:data/SMBITA/game.iso`. Create the folder in VitaShell if needed.
4. Launch **Super Monkey Ball 2** from LiveArea. The VPK bundles hardware-tested settings and **1,084 precompiled GXP shaders** (`app0:gxm_bank.bin`).

Saves are stored in `ux0:data/SMBITA/saves/`, and Vita control/deadzone settings are stored in `ux0:data/SMBITA/controls.txt`.

### Required disc image

| Field | Value |
| --- | --- |
| Game | Super Monkey Ball 2, Nintendo GameCube |
| Region | USA / NTSC-U |
| Disc ID | `GM2E8P` |
| Disc number | `0` |
| Revision | `0` (1.00) |
| Format | Full, uncompressed ISO |
| Size | 1,459,978,240 bytes |
| SHA-1 | `36902d42ee1ecea8b2144f3aef2c0fc3a62b71da` |
| Vita path | `ux0:data/SMBITA/game.iso` |

The [disc metadata](https://www.gametdb.com/Wii/GM2E8P) matches the image verified on hardware. If the ISO is missing or does not match, the app displays an on-screen setup card instead of crashing. Startup diagnostics are written to `ux0:data/SMBITA/boot.log`.

## What's New in 1.0

- **Stick Feel Profiles & Live Stick Deadzone Screen (`Options → Vita Options`):**
  - Choose between **`Vita`**, **`Vita Soft`**, and **`GC 1:1`** analog response curves.
  - Dedicated **Stick Deadzone** tuning screen (`0%–30%`, default `8%`) with a live raw-stick drift bar and processed output meter so you can dial out analog stick drift in real time.
- **Optional Gameplay Cheats (`Options → Vita Options → Cheats`):**
  - Toggle `99 Lives`, `99 Continues`, `Moonjump on Square`, and `Gameplay Save State` (`D-pad Left` to save, `D-pad Right` to restore).
- **Streamlined Main-Game-Only Menus:**
  - Removed inaccessible `Party Game` and `Extras` buttons from Mode Select, removed the Mode Select Play Points banner, removed `Party Game` from `Options → Ranking`, and removed desktop `Quit` prompts.
- **Expanded Precompiled Shader Bank (`1,084` Shaders):**
  - Expanded from `943` in Preview 1 to **`1,084`** precompiled GXP shaders packaged in `app0:gxm_bank.bin` (+141 variants covering stages, menus, effects, and cutscenes).
- **Missing-ISO Setup Card & Refined Controls:**
  - Friendly on-screen ISO setup prompt when `game.iso` is missing or wrong, full touchscreen menu support, gameplay button remapping, Cross/Circle confirm swap, optional front/rear touch steering, `R` Quick Restart, and `L + Start` developer stage picker.

## What Got Fixed Since Preview 1 (`v0.1.0-preview.1`)

- **Fixed `Options → Replay` Crash (`C2-12828-1`):** Patched an unredirected GameCube low-memory bus-clock read (`0x800000F8`) in `sel_ngc_option.c` that crashed whenever opening `Options → Replay` with a saved replay on the memory card. Saving replays (Goal Replay pause menu) and watching them back (`Options → Replay`) are now verified end-to-end on Vita hardware.
- **Fixed Story Stage Select Ball-Scroll Freezes:** Moved preview stage streaming and texture-cache lookups off the synchronous `ux0:` main-thread hot path, cutting Story world scroll hitches by `10×–21×` (e.g., `533 ms → 25 ms`, smooth ~52–55 FPS while browsing stages).
- **Fixed Teleporter & Effect-Capture Stalls:** Reworked wormhole, mirror, and ripple effect capture paths and blank capture reuse to eliminate severe hitches on teleporter stages and heavy effect themes (*Whale*, *Water*, *Electric*).
- **Audio Looping & Queue Stability:** Seamless stereo DSP music looping and verified low-latency audio queue behavior across themes.
- **Refreshed PGO + LTO Optimization:** Rebuilt with fresh physical-hardware PGO profiles across menus and heavier stages (*Electric*, *Whale*, *Park*, *Lava*) and verified across Challenge, Story, Practice, Replays, Quick-Restart soak, and 198+ unique Main Game stages with zero GXM/display errors and zero buffer overflows.

## Known Issues & Limitations (What Still Might Be a Problem)

- **CPU-bound dips on the heaviest stages (at stock 444 MHz):** Most Main Game stages run at **50–60 FPS**, but dense stages in heavier themes — such as *Electric* (`218 Quick Turn` ~43 FPS), *Boiling Pot / Gear* (*Switch Inferno* ~40 FPS), and *Lava* (*Inchworms* ~46 FPS) — can still dip below 60 FPS at stock clocks. Bounded 60 Hz gameplay catch-up keeps physics/game speed consistent, and running at **500 MHz via PSVshell** helps close the gap.
- **Automatic Attract Mode remains disabled:** Letting the title screen idle into automatic attract playback still triggers an unresolved GPU hard lockup requiring a Vita reboot, so `SMBITA_ENABLE_ATTRACT_PLAYBACK=OFF` remains enforced in 1.0 (direct boot to Press Start works normally).
- **Occasional first-time shader compiles in rare scenes:** While `1,084` shaders are pre-packaged, any uncommon cutscene or effect shader variant not yet in the bank will compile once on the Vita via `libshacccg.suprx` (brief one-time pause, then cached locally under `ux0:data/SMBITA/gxm_sc/`).
- **Heavy Story Mode cutscenes:** Multi-character Story cutscenes (e.g., World 1 intro) can drop in frame rate during complex shots; press `Start` to skip.
- **Main Game scope only:** Party Games and Extras are permanently out of scope and excluded from Mode Select and Rankings. The `Options → Play Points` status screen still appears inside Options as a read-only vanilla counter.
- **Story Mode saving:** As in the original GameCube release, Story Mode does not auto-save after individual stages unless Autosave is enabled in `Options → Game Data` or you save from `Start → Save` on the Story stage select screen.

## Source and Contributions

See [Building from source](docs/BUILDING.md) for the pinned `smb2-pc` and `smb2-decomp` revisions and build commands. Bug reports and PRs are welcome — please include the game mode, stage name/number, CPU clock (`444` or `500 MHz`), and release version (`v1.0`).

Original Vita port code is under the [MIT License](LICENSE). See [THIRD_PARTY.md](THIRD_PARTY.md) and `LICENSES/` for upstream terms and combined VPK notices. Game data, the disc image, saves, and Sony's shader compiler are supplied locally by the player.
