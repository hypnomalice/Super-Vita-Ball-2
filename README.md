<p align="center">
  <img src="docs/cover.png" width="380" alt="Super Monkey Ball 2 fan-made PS Vita cover">
</p>

# Super Vita Ball 2

Unofficial native PS Vita port of the **Super Monkey Ball 2** Main Game from GameCube. The Vita release uses the original game data from your own disc and runs with a native GXM renderer.

**Upstream credit to girlyoulookthebest and the SMB2 contributors.** The GameCube decompilation provides the game code, and the PC port provides much of the portable runtime we adapted for Vita. [GameCube decompilation](https://github.com/girlyoulookthebest/smb2-decomp) · [SMB2 PC port](https://github.com/girlyoulookthebest/smb2-pc)

**Best performance at a 500 MHz CPU clock. Works at 444 MHz with no overclock plugin.** The game keeps an existing 500 MHz setting. If you already use [PSVshell](https://github.com/Electry/PSVshell), you can set the CPU to 500 MHz for this app. Heavy scenes and some menus can still drop below 60 FPS, and loads can briefly pause.

## Install the prerelease

1. On a [homebrew-enabled PS Vita](https://vita.hacks.guide/), install **Super Monkey Ball 2.vpk** from the [prerelease](https://github.com/hypnomalice/Super-Vita-Ball-2/releases/tag/v0.1.0-preview.1) using VitaShell.
2. The Vita needs its shader compiler at `ur0:data/libshacccg.suprx`. If the file is missing, install it once on your Vita with [ShaRKBR33D](https://github.com/Rinnegatamante/ShaRKBR33D).
3. **Use a legal dump of your own Super Monkey Ball 2 GameCube disc.** Follow the [CleanRip guide](https://wii.hacks.guide/dump-games) and copy the matching, uncompressed ISO to `ux0:data/SMBITA/game.iso`. Create the folder in VitaShell if needed.
4. Launch **Super Monkey Ball 2** from LiveArea. The VPK includes the tested settings and 943 compiled shaders. It warms known shaders during startup and compiles additional variants on the Vita as needed.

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

The [disc metadata](https://www.gametdb.com/Wii/GM2E8P) matches the image tested on hardware. If the app fails to start, check the path, revision and shader compiler. Startup diagnostics are written to `ux0:data/SMBITA/boot.log`.

## Prerelease status

- **Playable on hardware.** Story, Challenge, and Practice in the tested portions of Main Game. SEGA and Amusement Vision play before Press Start. The Vita title screen has no desktop Quit shortcut.
- **Vita Options.** Optional front and rear touch gameplay controls, R quick restart, L+Start stage picker, and left- or right-stick steering. Touch is available in menus by default.
- **Performance.** Automatic 3D resolution keeps the HUD and minimap at 960×544. Gameplay timing catches up when rendering dips below 60 FPS. The release includes the audio queue fix verified on Lava, Park and Whale.
- **Still in progress.** Consistent frame pacing across every stage and scene, smoother loading transitions, and wider Story Mode testing.
- **Unavailable.** Party Games, Extras and the automatic attract demo.

## Source and contributions

See [Building from source](docs/BUILDING.md) for the pinned PC-port and decompilation revisions. Issues and pull requests for fixes, performance work and community modes are welcome. Include the game mode, stage, CPU clock and release version in hardware reports.

Original Vita port code is under the [MIT License](LICENSE). The [third-party notices](THIRD_PARTY.md) record upstream terms and the license for the combined VPK. The release includes launcher and intro artwork. Game data, the disc image, saves, and Sony’s shader compiler are supplied locally by the player.
