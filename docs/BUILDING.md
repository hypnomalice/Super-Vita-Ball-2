# Building from source

Requires Linux or WSL with [VitaSDK](https://vitasdk.org/), Git, CMake, Ninja, and Python 3. The 1.0 release was built with the VitaSDK 2026.08 toolchain.

## 1. Upstream checkouts

Check out the pinned `smb2-pc` and `smb2-decomp` revisions alongside this repository. At build time, `tools/apply_patches.py` applies `patches/smb2-pc.patch` and `patches/smb2-decomp.patch` into the build directory without modifying your upstream checkouts.

```sh
git clone https://github.com/girlyoulookthebest/smb2-pc ../smb2-pc
git -C ../smb2-pc checkout 00d868834ebbc6916a925f71beaec20f30ffec92
git clone https://github.com/girlyoulookthebest/smb2-decomp ../smb2-decomp
git -C ../smb2-decomp checkout 63d0cfca1edeeefbb08a1b03f8e778a8b4cca6d6
```

## 2. Vita dependencies

Set `VITASDK` to your SDK root, and set `VITA_DEPS` to a prefix (`include/` and `lib/`) containing:

- [vitaShaRK](https://github.com/Rinnegatamante/vitaShaRK/tree/df24065e65098b2d1ac533760109ad4367573f28) (`libvitashark.a`)
- [SceShaccCgExt](https://github.com/bythos14/SceShaccCgExt/tree/102192366c25fe7b8fec073d665494b6172605c3) (`libSceShaccCgExt.a`)
- [MATH-NEON](https://github.com/Rinnegatamante/math-neon/tree/0faab814782c071ff4015527f1ca955ab1ccc470) (`libmathneon.a`)

To relink against replacement archives, point `SMBITA_DEPS_DIR` at a prefix with your replacement `.a` libraries and headers.

## 3. Build

```sh
bash tools/build_vita.sh build-vita \
  -DSMBITA_PC_DIR="$(realpath ../smb2-pc)" \
  -DSMBITA_DECOMP_DIR="$(realpath ../smb2-decomp)" \
  -DSMBITA_DEPS_DIR="$VITA_DEPS" \
  -DSMBITA_BOOT_ART_DIR="$PWD/packaging/boot" \
  -DSMBITA_RELEASE_PROFILE=ON
```

This writes `build-vita/SMBITA.vpk` with title ID `SVBL00001` (**Super Monkey Ball 2**). Pass `-DSMBITA_RELEASE_PROFILE=OFF` to build the `SMBITA001` dev bubble instead.

## Optional: shader bank and PGO

- **Shader bank:** Source builds compile shaders on first sight via `libshacccg.suprx` and cache them under `ux0:data/SMBITA/gxm_sc/`. To bundle precompiled `v5_*.gxp` / `f5_*.gxp` shaders into `app0:gxm_bank.bin`, pass `-DSMBITA_SHADER_BANK_DIR=/path/to/shaders`.
- **PGO:** Build with `-DSMBITA_PGO=GENERATE`, run a hardware session to collect profile snapshots, finalize them with `tools/finish_vita_pgo.py`, and rebuild with `-DSMBITA_PGO=USE`.
