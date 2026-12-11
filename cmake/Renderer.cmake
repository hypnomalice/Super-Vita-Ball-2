if(SMBITA_USE_GXM)
    set(_texture_version "${CMAKE_BINARY_DIR}/vita-render/gx_texture_cache_version.h")
    add_custom_command(OUTPUT "${_texture_version}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/texture_cache_codec.py" "${SMBITA_PC_DIR}" "${_texture_version}"
        DEPENDS src/gx_gxm.c src/gx_alpha.c src/gx_texture_mips.c
            "${SMBITA_PC_DIR}/src/render/gx_core.c" tools/texture_cache_codec.py VERBATIM)
    add_library(smbita_gx_vitagl STATIC src/gx_gxm.c src/gx_cg_gen.c src/gx_alpha.c src/gx_texture_mips.c src/gx_texture_cache.c "${_texture_version}" src/gx_bounds.c src/vita_render_services.c
        src/vita_load_prof.c
        "${SMBITA_PC_DIR}/src/game/shim/pace_log.c")
    target_compile_definitions(smbita_gx_vitagl PRIVATE SMBITA_USE_GXM=1)
    if(SMBITA_BOOT_GAME AND SMBITA_RENDER_CPU_TUNING AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
        # The retail renderer always uses the fixed-60 GXM backend. Optimize
        # across the GMA emitter, GX state owner and native submission path.
        # Keep wrapped game functions and deterministic simulation outside LTO.
        set_property(SOURCE "${_avdisp}" "${_native_gx_core}" src/gx_gxm.c
            src/gx_cg_gen.c src/gx_alpha.c src/gx_bounds.c src/gx_hfr_60.c
            APPEND PROPERTY COMPILE_OPTIONS -flto -ffat-lto-objects)
        target_link_options(smbita PRIVATE -O3 -flto=1 -mcpu=cortex-a9 -mfpu=neon)
    endif()
    target_include_directories(smbita_gx_vitagl PRIVATE "${CMAKE_BINARY_DIR}/vita-render")
    if(EXISTS "${SMBITA_SHADER_BANK_DIR}/fragment_prewarm.inc")
        configure_file("${SMBITA_SHADER_BANK_DIR}/fragment_prewarm.inc" "${CMAKE_BINARY_DIR}/vita-render/gx_fragment_prewarm.inc" COPYONLY)
    else()
        file(WRITE "${CMAKE_BINARY_DIR}/vita-render/gx_fragment_prewarm.inc" "static const unsigned startup_fragment_count=0;\nstatic const unsigned char startup_fragment_keys[1][sizeof(GxFragKey)]={{0}};\n")
    endif()
else()
    add_library(smbita_gx_vitagl STATIC src/gx_vitagl.c src/vita_render_services.c
        "${SMBITA_PC_DIR}/src/game/shim/pace_log.c")
endif()
target_include_directories(smbita_gx_vitagl PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${SMBITA_PC_DIR}/include" "${SMBITA_PC_DIR}/src/render" "${SMBITA_VITAGL_PREFIX}/include")
target_compile_options(smbita_gx_vitagl PRIVATE -mcpu=cortex-a9 -mfpu=neon -ffast-math)
if(SMBITA_PROBE_STAGE)
    add_library(smbita_stage_sdk OBJECT src/stage_asset.c
        "${SMBITA_PC_DIR}/src/game/shim/endian_gma.c"
        "${SMBITA_PC_DIR}/src/game/shim/endian_fix.c"
        "${SMBITA_PC_DIR}/src/game/shim/avdisp_shim.c")
    target_include_directories(smbita_stage_sdk BEFORE PRIVATE
        "${SMBITA_DECOMP_DIR}/include" "${SMBITA_PC_DIR}/include"
        "${SMBITA_PC_DIR}/src/game/shim" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_options(smbita_stage_sdk PRIVATE -ffunction-sections -fdata-sections -fno-builtin -fno-strict-aliasing
        "SHELL:-include \"${SMBITA_PC_DIR}/src/game/shim/gc_intrinsics.h\""
        "SHELL:-include \"${SMBITA_PC_DIR}/include/pc_detmath.h\"")
    target_sources(smbita PRIVATE src/stage_probe.c $<TARGET_OBJECTS:smbita_stage_sdk>)
    target_compile_definitions(smbita PRIVATE SMBITA_PROBE_STAGE=1)
    target_link_options(smbita PRIVATE -Wl,--gc-sections)
else()
    target_sources(smbita PRIVATE src/backend_probe.c)
endif()
target_include_directories(smbita PRIVATE "${SMBITA_PC_DIR}/src/render")
target_compile_definitions(smbita PRIVATE SMBITA_PROBE_BACKEND=1)
target_link_libraries(smbita PRIVATE "-Wl,--start-group" smbita_gx_core smbita_gx_vitagl
    smbita_runtime smbita_detmath m "-Wl,--end-group")
