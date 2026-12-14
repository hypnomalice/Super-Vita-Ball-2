set(_texture_version "${CMAKE_BINARY_DIR}/vita-render/gx_texture_cache_version.h")
add_custom_command(OUTPUT "${_texture_version}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/texture_cache_codec.py"
        "${SMBITA_PC_DIR}" "${_texture_version}"
    DEPENDS src/gx_gxm.c src/gx_alpha.c src/gx_texture_mips.c
        "${SMBITA_PC_DIR}/src/render/gx_core.c" tools/texture_cache_codec.py VERBATIM)

if(EXISTS "${SMBITA_SHADER_BANK_DIR}/fragment_prewarm.inc")
    configure_file("${SMBITA_SHADER_BANK_DIR}/fragment_prewarm.inc"
        "${CMAKE_BINARY_DIR}/vita-render/gx_fragment_prewarm.inc" COPYONLY)
else()
    file(WRITE "${CMAKE_BINARY_DIR}/vita-render/gx_fragment_prewarm.inc"
        "static const unsigned startup_fragment_count=0;\nstatic const unsigned char startup_fragment_keys[1][sizeof(GxFragKey)]={{0}};\n")
endif()

add_library(smbita_gxm STATIC
    src/gx_gxm.c
    src/gx_cg_gen.c
    src/gx_alpha.c
    src/gx_texture_mips.c
    src/gx_texture_cache.c
    "${_texture_version}"
    src/gx_bounds.c
    src/vita_render_services.c
    src/vita_load_prof.c
    "${SMBITA_PC_DIR}/src/game/shim/pace_log.c")

target_compile_definitions(smbita_gxm PRIVATE SMBITA_USE_GXM=1)
target_include_directories(smbita_gxm PRIVATE
    "${CMAKE_BINARY_DIR}/vita-render"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${SMBITA_PC_DIR}/include"
    "${SMBITA_PC_DIR}/src/render"
    "${SMBITA_DEPS_DIR}/include")
target_compile_options(smbita_gxm PRIVATE -mcpu=cortex-a9 -mfpu=neon -ffast-math)

if(SMBITA_RENDER_CPU_TUNING AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
    # Optimize across the GMA emitter, GX state owner, and native GXM submission path.
    # Keep wrapped game functions and deterministic simulation outside LTO.
    set_property(SOURCE "${_avdisp}" "${_native_gx_core}"
        src/gx_gxm.c src/gx_cg_gen.c src/gx_alpha.c src/gx_bounds.c src/gx_hfr_60.c
        APPEND PROPERTY COMPILE_OPTIONS -flto -ffat-lto-objects)
    target_link_options(smbita PRIVATE -O3 -flto=1 -mcpu=cortex-a9 -mfpu=neon)
endif()

target_link_libraries(smbita PRIVATE
    -Wl,--start-group
        "${SMBITA_DEPS_DIR}/lib/libvitashark.a"
        "${SMBITA_DEPS_DIR}/lib/libSceShaccCgExt.a"
        "${SMBITA_DEPS_DIR}/lib/libmathneon.a"
        stdc++ m
    -Wl,--end-group
    taihen_stub SceShaccCg_stub SceKernelDmacMgr_stub SceGxm_stub
    SceAppMgr_stub SceAppUtil_stub SceSysmodule_stub SceCommonDialog_stub)
