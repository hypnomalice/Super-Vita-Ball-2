# Building from source

Use Linux or WSL with VitaSDK, Git, CMake, Ninja and Python 3. The 1.0 release was built with the VitaSDK 2026.08 toolchain. [VitaSDK installation](https://vitasdk.org/)

Check out the matching upstream revisions alongside this repository. The build reads those sources and generates the Vita adaptations in its build directory.

```sh
git clone https://github.com/girlyoulookthebest/smb2-pc ../smb2-pc
git -C ../smb2-pc checkout 00d868834ebbc6916a925f71beaec20f30ffec92
git clone https://github.com/girlyoulookthebest/smb2-decomp ../smb2-decomp
git -C ../smb2-decomp checkout 63d0cfca1edeeefbb08a1b03f8e778a8b4cca6d6
```

Set `VITASDK` to your SDK root. Set `VITA_DEPS` to a prefix with `include/` and `lib/` containing Vita SDL2 headers, [vitaShaRK](https://github.com/Rinnegatamante/vitaShaRK/tree/df24065e65098b2d1ac533760109ad4367573f28), [SceShaccCgExt](https://github.com/bythos14/SceShaccCgExt/tree/102192366c25fe7b8fec073d665494b6172605c3), and [MATH-NEON](https://github.com/Rinnegatamante/math-neon/tree/0faab814782c071ff4015527f1ca955ab1ccc470). For relinking, point `VITA_DEPS` at a prefix containing your replacement libraries and corresponding headers. The build links `libvitashark.a`, `libSceShaccCgExt.a`, and `libmathneon.a` from that prefix.

```sh
bash tools/build_vita.sh build-vita \
  -DSMBITA_PC_DIR="$(realpath ../smb2-pc)" \
  -DSMBITA_DECOMP_DIR="$(realpath ../smb2-decomp)" \
  -DSMBITA_SDL_INCLUDE_DIR="$VITA_DEPS/include" \
  -DSMBITA_VITAGL_PREFIX="$VITA_DEPS" \
  -DSMBITA_BOOT_ART_DIR="$PWD/packaging/boot" \
  -DSMBITA_BUILD_CORE=ON -DSMBITA_COMPILE_GAME=ON \
  -DSMBITA_COMPILE_SDK=ON -DSMBITA_COMPILE_AUDIO=ON \
  -DSMBITA_BOOT_GAME=ON -DSMBITA_PROBE_BACKEND=ON \
  -DSMBITA_USE_GXM=ON -DSMBITA_RELEASE_PROFILE=ON
```

The build writes `build-vita/SMBITA.vpk` with the install name **Super Monkey Ball 2** and title ID `SVBL00001`. Set `SMBITA_RELEASE_PROFILE=OFF` for the developer bubble `SMBITA001`.

The downloadable 1.0 release adds a packaged shader bank and profile-guided optimization. Source builds can compile shaders at runtime using the shader compiler installed on the Vita. To make a profile-guided build, collect a hardware profile with `SMBITA_PGO=GENERATE`, process it with `tools/finish_vita_pgo.py`, and rebuild with `SMBITA_PGO=USE`. To package precompiled shader variants generated locally, set `SMBITA_SHADER_BANK_DIR` to their directory.
