# External source trees are read-only inputs, never copied into the VPK.
if(NOT EXISTS "${SMBITA_PC_DIR}/src/render/gx_core.c")
    message(FATAL_ERROR "Set SMBITA_PC_DIR to the local smb2-pc source tree")
endif()
file(GLOB _detmath CONFIGURE_DEPENDS
    "${SMBITA_PC_DIR}/src/detmath/*.c"
    "${SMBITA_PC_DIR}/src/detmath/fdlibm/*.c")
if(NOT _detmath)
    message(FATAL_ERROR "The upstream deterministic math sources are missing")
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
# strdup, fseeko etc. must have declarations on POSIX/newlib.
target_compile_definitions(smbita_assets PRIVATE _POSIX_C_SOURCE=200809L _GNU_SOURCE=1)

add_library(smbita_asset_manager STATIC "${SMBITA_PC_DIR}/src/assets/assets.c")
target_include_directories(smbita_asset_manager PRIVATE
    "${SMBITA_PC_DIR}/include" "${SMBITA_SDL_INCLUDE_DIR}")
target_compile_definitions(smbita_asset_manager PRIVATE _POSIX_C_SOURCE=200809L _GNU_SOURCE=1)

set(_native_gx_core "${CMAKE_BINARY_DIR}/vita-render/gx_core.c")
set(_gx_dispatch_option "")
if(SMBITA_BOOT_GAME AND SMBITA_USE_GXM AND SMBITA_RENDER_CPU_TUNING)
    set(_gx_dispatch_option --fixed-gxm)
endif()
add_custom_command(OUTPUT "${_native_gx_core}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_gx_core.py"
        "${SMBITA_PC_DIR}/src/render/gx_core.c" "${_native_gx_core}" ${_gx_dispatch_option}
    DEPENDS "${SMBITA_PC_DIR}/src/render/gx_core.c" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_gx_core.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_gx_state_guards.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_native_materials.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_draw_reuse.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_shared_uniforms.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_minimap_depth.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_efb_fallback.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_blank_copy_cache.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_ui_constants.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_dynamic_stream.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_prepared_textures.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_particles.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_ui_vertices.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_scene_packets.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_degenerate_gx.py" VERBATIM)
add_library(smbita_gx_core STATIC "${_native_gx_core}")
target_include_directories(smbita_gx_core PRIVATE
    "${SMBITA_PC_DIR}/include" "${SMBITA_PC_DIR}/src/render" "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_options(smbita_gx_core PRIVATE
    -include "${SMBITA_PC_DIR}/include/pc_detmath.h" -fno-strict-aliasing
    -mcpu=cortex-a9 -mfpu=neon)
# Intentionally no gx_hfr, desktop renderer, platform, updater or party modules.
# gx_core still references its HFR/platform interfaces; these archives are not
# evidence of a linked or playable game. A real 60 Hz adapter is still required.
