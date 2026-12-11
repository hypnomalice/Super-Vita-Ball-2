# Compile real portable services. Do not include upstream stubs_gen/manual or
# desktop launchers/settings/update UIs to disguise unimplemented interfaces.
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(_sdk_names ar_shim endian_fix libc_shim mathutil
    mathutil_tables_gen musyx_fx card_shim
    data_init_gen font_defs_gen pc_font_compose pc_font_ext pc_gci
    video_shim mini_globals pc_party_avail pc_memcard_ui button_prompts pc_quit stb_image_impl)
if(SMBITA_BOOT_GAME)
    list(APPEND _sdk_names stubs_manual stubs_gen)
endif()
set(_sdk_sources "${SMBITA_PC_DIR}/src/platform/pc_text.c")
if(SMBITA_BOOT_GAME)
    list(APPEND _sdk_sources
        "${CMAKE_CURRENT_SOURCE_DIR}/src/vita_game_compat.c")
endif()
foreach(_name IN LISTS _sdk_names)
    list(APPEND _sdk_sources "${SMBITA_PC_DIR}/src/game/shim/${_name}.c")
endforeach()
set(_endian_gma "${CMAKE_BINARY_DIR}/vita-sdk/endian_gma.c")
add_custom_command(OUTPUT "${_endian_gma}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_scene_packets.py"
        "${SMBITA_PC_DIR}/src/game/shim/endian_gma.c" "${_endian_gma}"
    DEPENDS "${SMBITA_PC_DIR}/src/game/shim/endian_gma.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_scene_packets.py" VERBATIM)
list(APPEND _sdk_sources "${_endian_gma}")
set(_dvd "${CMAKE_BINARY_DIR}/vita-sdk/dvd_shim.c")
add_custom_command(OUTPUT "${_dvd}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_dvd_shim.py"
        "${SMBITA_PC_DIR}/src/game/shim/dvd_shim.c" "${_dvd}"
    DEPENDS "${SMBITA_PC_DIR}/src/game/shim/dvd_shim.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_dvd_shim.py" VERBATIM)
set(_os "${CMAKE_BINARY_DIR}/vita-sdk/os_shim.c")
add_custom_command(OUTPUT "${_os}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_os_shim.py"
        "${SMBITA_PC_DIR}/src/game/shim/os_shim.c" "${_os}"
    DEPENDS "${SMBITA_PC_DIR}/src/game/shim/os_shim.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_os_shim.py" VERBATIM)
set(_avdisp "${CMAKE_BINARY_DIR}/vita-sdk/avdisp_shim.c")
add_custom_command(OUTPUT "${_avdisp}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_avdisp_shim.py"
        "${SMBITA_PC_DIR}/src/game/shim/avdisp_shim.c" "${_avdisp}"
    DEPENDS "${SMBITA_PC_DIR}/src/game/shim/avdisp_shim.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_avdisp_shim.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_material_cache.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_particles.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_native_materials.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_prepared_gma.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_dynamic_vertices.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_scene_packets.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/gx_scene_packets.h" VERBATIM)
set(_musyx "${CMAKE_BINARY_DIR}/vita-sdk/musyx_shim.c")
add_custom_command(OUTPUT "${_musyx}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_musyx_shim.py"
        "${SMBITA_PC_DIR}/src/game/shim/musyx_shim.c" "${_musyx}"
    DEPENDS "${SMBITA_PC_DIR}/src/game/shim/musyx_shim.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_musyx_shim.py" VERBATIM)
if(SMBITA_RENDER_CPU_TUNING)
    set(_mathutil "${CMAKE_BINARY_DIR}/vita-sdk/mathutil.c")
    add_custom_command(OUTPUT "${_mathutil}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_mathutil_render.py"
            "${SMBITA_PC_DIR}/src/game/shim/mathutil.c" "${_mathutil}"
        DEPENDS "${SMBITA_PC_DIR}/src/game/shim/mathutil.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_mathutil_render.py" VERBATIM)
    list(REMOVE_ITEM _sdk_sources "${SMBITA_PC_DIR}/src/game/shim/mathutil.c")
    list(APPEND _sdk_sources "${_mathutil}")
endif()
add_library(smbita_sdk STATIC ${_sdk_sources} "${_os}" "${_dvd}" "${_avdisp}" "${_musyx}"
    src/vita_math_context.c)
target_include_directories(smbita_sdk BEFORE PRIVATE
    "${SMBITA_DECOMP_DIR}/include" "${SMBITA_PC_DIR}/include"
    "${SMBITA_PC_DIR}/src/game/shim" "${SMBITA_PC_DIR}/third_party/stb"
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_options(smbita_sdk PRIVATE -fno-builtin -fno-strict-aliasing -mcpu=cortex-a9 -mfpu=neon
    "SHELL:-include \"${SMBITA_PC_DIR}/src/game/shim/gc_intrinsics.h\"")
foreach(_file IN LISTS _sdk_sources ITEMS "${_os}" "${_dvd}" "${_avdisp}" "${_musyx}")
    set(_math_header "${SMBITA_PC_DIR}/include/pc_detmath.h")
    if(SMBITA_RENDER_CPU_TUNING AND _file STREQUAL _avdisp)
        set(_math_header "${CMAKE_CURRENT_SOURCE_DIR}/src/vita_render_math.h")
        set_property(SOURCE "${_file}" APPEND PROPERTY COMPILE_OPTIONS -fbuiltin -fno-math-errno)
    elseif(SMBITA_RENDER_CPU_TUNING AND _file STREQUAL _mathutil)
        # Math helpers keep detmath as the default and use native libm only
        # inside the explicitly bounded render context.
        set_property(SOURCE "${_file}" APPEND PROPERTY COMPILE_OPTIONS -fbuiltin -fno-math-errno)
    endif()
    set_property(SOURCE "${_file}" APPEND PROPERTY COMPILE_OPTIONS -include "${_math_header}")
endforeach()
target_compile_definitions(smbita_sdk PRIVATE _POSIX_C_SOURCE=200809L _GNU_SOURCE=1)
if(SMBITA_BOOT_GAME AND SMBITA_USE_GXM)
    target_compile_definitions(smbita_sdk PRIVATE SMBITA_ASYNC_DISC_QUEUE=1)
endif()
target_link_libraries(smbita_sdk PUBLIC smbita_runtime smbita_detmath)
