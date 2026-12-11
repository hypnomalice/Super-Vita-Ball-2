if(SMBITA_USE_GXM)
    target_include_directories(smbita PRIVATE "${SMBITA_VITAGL_PREFIX}/include")
    target_compile_definitions(smbita PRIVATE SMBITA_USE_GXM=1)
    if(SMBITA_PROBE_BACKEND)
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/Renderer.cmake")
    endif()
    target_link_libraries(smbita PRIVATE "-Wl,--start-group"
        "${SMBITA_VITAGL_PREFIX}/lib/libvitashark.a"
        "${SMBITA_VITAGL_PREFIX}/lib/libSceShaccCgExt.a"
        "${SMBITA_VITAGL_PREFIX}/lib/libmathneon.a"
        stdc++ m "-Wl,--end-group"
        taihen_stub SceShaccCg_stub SceKernelDmacMgr_stub SceGxm_stub SceDisplay_stub
        SceAppMgr_stub SceAppUtil_stub SceSysmodule_stub SceCommonDialog_stub)
else()
    if(NOT EXISTS "${SMBITA_VITAGL_PREFIX}/lib/libvitaGL.a")
        message(FATAL_ERROR "Set SMBITA_VITAGL_PREFIX to an existing local VitaGL dependency prefix")
    endif()
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(_shader_dir "${CMAKE_BINARY_DIR}/vita-shaders")
    add_custom_command(OUTPUT "${_shader_dir}/gx_shader_strings.h"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_gx_shaders.py"
            "${SMBITA_PC_DIR}/src/render/render_opengl.c" "${_shader_dir}"
        DEPENDS "${SMBITA_PC_DIR}/src/render/render_opengl.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_gx_shaders.py" VERBATIM)
    target_sources(smbita PRIVATE src/gx_shader_probe.c src/gx_program.c "${_shader_dir}/gx_shader_strings.h")
    if(SMBITA_PROBE_GX_DRAWS)
        target_sources(smbita PRIVATE src/gx_draw_probe.c)
        target_compile_definitions(smbita PRIVATE SMBITA_PROBE_GX_DRAWS=1)
    endif()
    target_include_directories(smbita PRIVATE "${_shader_dir}" "${SMBITA_VITAGL_PREFIX}/include")
    target_compile_definitions(smbita PRIVATE SMBITA_PROBE_GX=1)
    if(SMBITA_PROBE_BACKEND)
        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/Renderer.cmake")
    endif()
    target_link_libraries(smbita PRIVATE "-Wl,--start-group"
        "${SMBITA_VITAGL_PREFIX}/lib/libvitaGL.a"
        "${SMBITA_VITAGL_PREFIX}/lib/libvitashark.a"
        "${SMBITA_VITAGL_PREFIX}/lib/libSceShaccCgExt.a"
        "${SMBITA_VITAGL_PREFIX}/lib/libmathneon.a"
        stdc++ m "-Wl,--end-group"
        taihen_stub SceShaccCg_stub SceKernelDmacMgr_stub SceGxm_stub SceDisplay_stub
        SceAppMgr_stub SceAppUtil_stub SceSysmodule_stub SceCommonDialog_stub)
endif()
