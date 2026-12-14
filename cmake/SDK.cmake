set(_sdk_names
    ar_shim endian_fix libc_shim mathutil_tables_gen musyx_fx card_shim
    data_init_gen font_defs_gen pc_font_compose pc_font_ext pc_gci
    video_shim mini_globals pc_party_avail pc_memcard_ui button_prompts
    pc_quit stb_image_impl stubs_manual stubs_gen)

set(_sdk_sources
    "${SMBITA_PC_DIR}/src/platform/pc_text.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/vita/vita_game_compat.c")
foreach(_name IN LISTS _sdk_names)
    list(APPEND _sdk_sources "${SMBITA_PC_DIR}/src/game/shim/${_name}.c")
endforeach()

foreach(_shim IN ITEMS endian_gma dvd_shim os_shim avdisp_shim musyx_shim)
    set(_rel "src/game/shim/${_shim}.c")
    set(_out "${CMAKE_BINARY_DIR}/patched/pc/${_rel}")
    add_custom_command(OUTPUT "${_out}"
        COMMAND "${Python3_EXECUTABLE}" "${_patch_tool}"
            --patch "${_pc_patch}" --src-dir "${SMBITA_PC_DIR}"
            --file "${_rel}" --out "${_out}"
        DEPENDS "${SMBITA_PC_DIR}/${_rel}" "${_pc_patch}" "${_patch_tool}" VERBATIM)
    set(_sdk_${_shim} "${_out}")
endforeach()
set(_avdisp "${_sdk_avdisp_shim}")
list(APPEND _sdk_sources "${_sdk_endian_gma}")

if(SMBITA_RENDER_CPU_TUNING)
    set(_mathutil "${CMAKE_BINARY_DIR}/patched/pc/src/game/shim/mathutil.c")
    add_custom_command(OUTPUT "${_mathutil}"
        COMMAND "${Python3_EXECUTABLE}" "${_patch_tool}"
            --patch "${_pc_patch}" --src-dir "${SMBITA_PC_DIR}"
            --file "src/game/shim/mathutil.c" --out "${_mathutil}"
        DEPENDS "${SMBITA_PC_DIR}/src/game/shim/mathutil.c" "${_pc_patch}" "${_patch_tool}" VERBATIM)
    list(APPEND _sdk_sources "${_mathutil}")
else()
    set(_mathutil "${SMBITA_PC_DIR}/src/game/shim/mathutil.c")
    list(APPEND _sdk_sources "${_mathutil}")
endif()

add_library(smbita_sdk STATIC
    ${_sdk_sources}
    "${_sdk_os_shim}" "${_sdk_dvd_shim}" "${_avdisp}" "${_sdk_musyx_shim}"
    src/vita/vita_math_context.c)

target_include_directories(smbita_sdk BEFORE PRIVATE
    "${SMBITA_DECOMP_DIR}/include" "${SMBITA_PC_DIR}/include"
    "${SMBITA_PC_DIR}/src/game/shim" "${SMBITA_PC_DIR}/third_party/stb"
    ${SMBITA_SRC_INCLUDES})
target_compile_options(smbita_sdk PRIVATE
    -fno-builtin -fno-strict-aliasing -mcpu=cortex-a9 -mfpu=neon
    "SHELL:-include \"${SMBITA_PC_DIR}/src/game/shim/gc_intrinsics.h\"")

foreach(_file IN LISTS _sdk_sources ITEMS "${_sdk_os_shim}" "${_sdk_dvd_shim}" "${_avdisp}" "${_sdk_musyx_shim}")
    set(_math_header "${SMBITA_PC_DIR}/include/pc_detmath.h")
    if(SMBITA_RENDER_CPU_TUNING AND _file STREQUAL _avdisp)
        set(_math_header "${CMAKE_CURRENT_SOURCE_DIR}/src/vita/vita_render_math.h")
        set_property(SOURCE "${_file}" APPEND PROPERTY COMPILE_OPTIONS -fbuiltin -fno-math-errno)
    elseif(SMBITA_RENDER_CPU_TUNING AND _file STREQUAL _mathutil)
        # Keep detmath as the default and use native libm only inside render contexts.
        set_property(SOURCE "${_file}" APPEND PROPERTY COMPILE_OPTIONS -fbuiltin -fno-math-errno)
    endif()
    set_property(SOURCE "${_file}" APPEND PROPERTY COMPILE_OPTIONS -include "${_math_header}")
endforeach()

target_compile_definitions(smbita_sdk PRIVATE _POSIX_C_SOURCE=200809L _GNU_SOURCE=1 SMBITA_ASYNC_DISC_QUEUE=1)
target_link_libraries(smbita_sdk PUBLIC smbita_runtime smbita_detmath)
