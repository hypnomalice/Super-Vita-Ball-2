if(NOT EXISTS "${SMBITA_PC_DIR}/src/render/gx_core.c")
    message(FATAL_ERROR "Set SMBITA_PC_DIR to the local smb2-pc checkout")
endif()

file(GLOB _detmath CONFIGURE_DEPENDS
    "${SMBITA_PC_DIR}/src/detmath/*.c"
    "${SMBITA_PC_DIR}/src/detmath/fdlibm/*.c")
if(NOT _detmath)
    message(FATAL_ERROR "Upstream deterministic math sources are missing")
endif()
add_library(smbita_detmath STATIC ${_detmath})
target_include_directories(smbita_detmath PUBLIC "${SMBITA_PC_DIR}/include")
target_compile_options(smbita_detmath PRIVATE -fno-builtin -fno-math-errno -mcpu=cortex-a9 -mfpu=vfpv3)

add_library(smbita_stick STATIC "${SMBITA_PC_DIR}/src/input/gc_stick.c")
target_include_directories(smbita_stick PUBLIC "${SMBITA_PC_DIR}/include")

add_library(smbita_assets STATIC
    "${SMBITA_PC_DIR}/src/assets/iso.c"
    "${SMBITA_PC_DIR}/src/assets/gamedata.c"
    "${SMBITA_PC_DIR}/src/assets/disc_icon.c")
target_include_directories(smbita_assets PUBLIC "${SMBITA_PC_DIR}/include")
target_compile_definitions(smbita_assets PRIVATE _POSIX_C_SOURCE=200809L _GNU_SOURCE=1)

set(_pc_patch "${CMAKE_CURRENT_SOURCE_DIR}/patches/smb2-pc.patch")
set(_patch_tool "${CMAKE_CURRENT_SOURCE_DIR}/tools/apply_patches.py")
set(_native_gx_core "${CMAKE_BINARY_DIR}/patched/pc/src/render/gx_core.c")
add_custom_command(OUTPUT "${_native_gx_core}"
    COMMAND "${Python3_EXECUTABLE}" "${_patch_tool}"
        --patch "${_pc_patch}" --src-dir "${SMBITA_PC_DIR}"
        --file "src/render/gx_core.c" --out "${_native_gx_core}"
    DEPENDS "${SMBITA_PC_DIR}/src/render/gx_core.c" "${_pc_patch}" "${_patch_tool}" VERBATIM)

add_library(smbita_gx_core STATIC "${_native_gx_core}")
target_include_directories(smbita_gx_core PRIVATE
    "${SMBITA_PC_DIR}/include" "${SMBITA_PC_DIR}/src/render" "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_options(smbita_gx_core PRIVATE
    -include "${SMBITA_PC_DIR}/include/pc_detmath.h" -fno-strict-aliasing
    -mcpu=cortex-a9 -mfpu=neon)
