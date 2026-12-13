if(NOT EXISTS "${SMBITA_DECOMP_DIR}/src/main_loop/world.c")
    message(FATAL_ERROR "Set SMBITA_DECOMP_DIR to the local smb2-decomp tree")
endif()
find_package(Python3 COMPONENTS Interpreter REQUIRED)
option(SMBITA_STRICT_DECLARATIONS "Reject the upstream game's legacy implicit declarations" OFF)
set(_modules main_loop main_game sel_stage sel_ngc exoption)
set(_game_sources "")
foreach(_module IN LISTS _modules)
    file(GLOB _sources CONFIGURE_DEPENDS "${SMBITA_DECOMP_DIR}/src/${_module}/*.c")
    if(NOT _sources)
        message(FATAL_ERROR "Missing Main Game module: ${_module}")
    endif()
    list(APPEND _game_sources ${_sources})
endforeach()
file(GLOB_RECURSE _incs CONFIGURE_DEPENDS "${SMBITA_DECOMP_DIR}/include/*.inc")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${SMBITA_PC_DIR}/tools/pc_decomp_text.py"
    --list ${_game_sources} ${_incs}
    OUTPUT_VARIABLE _text_files RESULT_VARIABLE _text_result OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT _text_result EQUAL 0)
    message(FATAL_ERROR "Upstream text conversion inspection failed")
endif()
string(REPLACE "\n" ";" _text_files "${_text_files}")
set(_text_root "${CMAKE_BINARY_DIR}/pctext")
set(_text_incs "")
foreach(_file IN LISTS _text_files)
    file(RELATIVE_PATH _rel "${SMBITA_DECOMP_DIR}" "${_file}")
    set(_out "${_text_root}/${_rel}")
    get_filename_component(_out_dir "${_out}" DIRECTORY)
    add_custom_command(OUTPUT "${_out}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_out_dir}"
        COMMAND "${Python3_EXECUTABLE}" "${SMBITA_PC_DIR}/tools/pc_decomp_text.py" "${_file}" "${_out}"
        DEPENDS "${_file}" "${SMBITA_PC_DIR}/tools/pc_decomp_text.py" VERBATIM)
    if(_rel MATCHES "^include/")
        list(APPEND _text_incs "${_out}")
    else()
        list(REMOVE_ITEM _game_sources "${_file}")
        list(APPEND _game_sources "${_out}")
        get_filename_component(_source_dir "${_file}" DIRECTORY)
        set_source_files_properties("${_out}" PROPERTIES COMPILE_OPTIONS "-iquote;${_source_dir}")
    endif()
endforeach()
foreach(_spec "main_loop/memcard_mkb2:3" "main_loop/perf:1" "main_loop/render:1" "sel_ngc/sel_ngc_option:1")
    string(REPLACE ":" ";" _parts "${_spec}")
    list(GET _parts 0 _rel_stem)
    list(GET _parts 1 _expected)
    get_filename_component(_mod "${_rel_stem}" DIRECTORY)
    foreach(_file IN LISTS _game_sources)
        if(_file MATCHES "/${_rel_stem}\\.c$")
            set(_out "${CMAKE_BINARY_DIR}/vita-src/${_rel_stem}.c")
            add_custom_command(OUTPUT "${_out}"
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_gc_memory_reads.py"
                    "${_file}" "${_out}" --expected ${_expected}
                DEPENDS "${_file}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_gc_memory_reads.py" VERBATIM)
            list(REMOVE_ITEM _game_sources "${_file}")
            list(APPEND _game_sources "${_out}")
            set_source_files_properties("${_out}" PROPERTIES COMPILE_OPTIONS
                "-iquote;${SMBITA_DECOMP_DIR}/src/${_mod}")
        endif()
    endforeach()
endforeach()
set(SMBITA_INPUT_SOURCE "${CMAKE_BINARY_DIR}/vita-src/main_loop/input.c")
add_custom_command(OUTPUT "${SMBITA_INPUT_SOURCE}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_game_input.py"
        "${SMBITA_DECOMP_DIR}/src/main_loop/input.c" "${SMBITA_INPUT_SOURCE}"
    DEPENDS "${SMBITA_DECOMP_DIR}/src/main_loop/input.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_game_input.py" VERBATIM)
list(REMOVE_ITEM _game_sources "${SMBITA_DECOMP_DIR}/src/main_loop/input.c")
list(APPEND _game_sources "${SMBITA_INPUT_SOURCE}")
foreach(_file IN LISTS _game_sources)
    if(_file MATCHES "/sel_ngc/sel_ngc_bg\\.c$")
        set(_out "${CMAKE_BINARY_DIR}/vita-src/sel_ngc/sel_ngc_bg.c")
        add_custom_command(OUTPUT "${_out}"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_sel_ngc_bg.py"
                "${_file}" "${_out}"
            DEPENDS "${_file}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_sel_ngc_bg.py" VERBATIM)
        list(REMOVE_ITEM _game_sources "${_file}")
        list(APPEND _game_sources "${_out}")
        set_source_files_properties("${_out}" PROPERTIES COMPILE_OPTIONS
            "-iquote;${SMBITA_DECOMP_DIR}/src/sel_ngc")
    endif()
endforeach()
foreach(_file IN LISTS _game_sources)
    if(_file MATCHES "/main_loop/(polydisp|stage_draw|bg_whale|shadow_tex|event|stage|stcoli|ape|item|avdisp_wrap|scnplay|scnplay_draw)\\.c$")
        get_filename_component(_unit "${_file}" NAME)
        set(_out "${CMAKE_BINARY_DIR}/vita-src/main_loop/${_unit}")
        add_custom_command(OUTPUT "${_out}"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_render_profile.py"
                "${_file}" "${_out}"
            DEPENDS "${_file}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_render_profile.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_gx_state_guards.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/src/vita_stage_pose.inc" VERBATIM)
        list(REMOVE_ITEM _game_sources "${_file}")
        list(APPEND _game_sources "${_out}")
        set_source_files_properties("${_out}" PROPERTIES COMPILE_OPTIONS
            "-iquote;${SMBITA_DECOMP_DIR}/src/main_loop")
    endif()
endforeach()
foreach(_file IN LISTS _game_sources)
    if(_file MATCHES "/main_loop/(sprite|textdraw|bitmap)\\.c$")
        get_filename_component(_unit "${_file}" NAME)
        set(_out "${CMAKE_BINARY_DIR}/vita-src/ui/${_unit}")
        add_custom_command(OUTPUT "${_out}"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_ui_vertices.py" "${_file}" "${_out}"
            DEPENDS "${_file}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_ui_vertices.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_gx_state_guards.py" VERBATIM)
        list(REMOVE_ITEM _game_sources "${_file}")
        list(APPEND _game_sources "${_out}")
        set_source_files_properties("${_out}" PROPERTIES COMPILE_OPTIONS "-iquote;${SMBITA_DECOMP_DIR}/src/main_loop")
    endif()
endforeach()
add_custom_target(smbita_text_incs DEPENDS ${_text_incs})
foreach(_file IN LISTS _game_sources)
    if(_file MATCHES "/main_loop/(rend_efc_(wormhole|mirror|ripple))\\.c$")
        get_filename_component(_unit "${_file}" NAME)
        set(_out "${CMAKE_BINARY_DIR}/vita-src/effect-capture/${_unit}")
        add_custom_command(OUTPUT "${_out}"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_effect_capture.py"
                "${_file}" "${_out}"
            DEPENDS "${_file}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_effect_capture.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_gx_state_guards.py" VERBATIM)
        list(REMOVE_ITEM _game_sources "${_file}")
        list(APPEND _game_sources "${_out}")
        set_source_files_properties("${_out}" PROPERTIES COMPILE_OPTIONS
            "-iquote;${SMBITA_DECOMP_DIR}/src/main_loop")
    endif()
endforeach()
foreach(_file IN LISTS _game_sources)
    if(_file MATCHES "/(main_loop/(pause_menu|hud|memcard_mkb2)|main_game/(scen_disp|scen_stage)|sel_ngc/(sel_ngc_option|sel_ngc|sel_ngc_sprite))\\.c$")
        get_filename_component(_unit "${_file}" NAME)
        get_filename_component(_source_dir "${_file}" DIRECTORY)
        set(_out "${CMAKE_BINARY_DIR}/vita-src/frontend/${_unit}")
        add_custom_command(OUTPUT "${_out}"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_vita_frontend.py" "${_file}" "${_out}"
            DEPENDS "${_file}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_vita_frontend.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_gx_state_guards.py" VERBATIM)
        list(REMOVE_ITEM _game_sources "${_file}")
        list(APPEND _game_sources "${_out}")
        set_source_files_properties("${_out}" PROPERTIES COMPILE_OPTIONS "-iquote;${_source_dir}")
    endif()
endforeach()
foreach(_file IN LISTS _game_sources)
    if(_file MATCHES "/main_loop/(bg_jun2|bg_lava|bg_pot|bg_wat2|quad_draw)\\.c$")
        get_filename_component(_unit "${_file}" NAME)
        set(_out "${CMAKE_BINARY_DIR}/vita-src/gx-latch/${_unit}")
        add_custom_command(OUTPUT "${_out}"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_degenerate_gx.py"
                "${_file}" "${_out}"
            DEPENDS "${_file}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_degenerate_gx.py"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_gx_state_guards.py"
            VERBATIM)
        list(REMOVE_ITEM _game_sources "${_file}")
        list(APPEND _game_sources "${_out}")
        set_source_files_properties("${_out}" PROPERTIES COMPILE_OPTIONS
            "-iquote;${SMBITA_DECOMP_DIR}/src/main_loop")
    endif()
endforeach()
if(SMBITA_USE_GXM)
    set(_main_loop "${CMAKE_BINARY_DIR}/vita-src/main_loop/main_loop.c")
    add_custom_command(OUTPUT "${_main_loop}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_play_timestep.py"
            "${SMBITA_DECOMP_DIR}/src/main_loop/main_loop.c" "${_main_loop}"
        DEPENDS "${SMBITA_DECOMP_DIR}/src/main_loop/main_loop.c"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_play_timestep.py" VERBATIM)
    list(REMOVE_ITEM _game_sources "${SMBITA_DECOMP_DIR}/src/main_loop/main_loop.c")
    list(APPEND _game_sources "${_main_loop}")
    set_source_files_properties("${_main_loop}" PROPERTIES COMPILE_OPTIONS
        "-iquote;${SMBITA_DECOMP_DIR}/src/main_loop")
endif()
set(_minimap "${CMAKE_BINARY_DIR}/vita-src/main_loop/minimap.c")
add_custom_command(OUTPUT "${_minimap}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_minimap_depth.py"
        "${SMBITA_DECOMP_DIR}/src/main_loop/minimap.c" "${_minimap}"
    DEPENDS "${SMBITA_DECOMP_DIR}/src/main_loop/minimap.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_minimap_depth.py" VERBATIM)
list(REMOVE_ITEM _game_sources "${SMBITA_DECOMP_DIR}/src/main_loop/minimap.c")
list(APPEND _game_sources "${_minimap}")
set_source_files_properties("${_minimap}" PROPERTIES COMPILE_OPTIONS
    "-iquote;${SMBITA_DECOMP_DIR}/src/main_loop")
set(_effects "${CMAKE_BINARY_DIR}/vita-src/main_loop/effect.c")
foreach(_file IN LISTS _game_sources)
if(_file MATCHES "/main_loop/effect\\.c$")
add_custom_command(OUTPUT "${_effects}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_particles.py"
        "${_file}" "${_effects}"
    DEPENDS "${_file}" tools/adapt_particles.py VERBATIM)
list(REMOVE_ITEM _game_sources "${_file}")
list(APPEND _game_sources "${_effects}")
set_source_files_properties("${_effects}" PROPERTIES COMPILE_OPTIONS "-iquote;${SMBITA_DECOMP_DIR}/src/main_loop")
endif()
endforeach()
option(SMBITA_ENABLE_ATTRACT_PLAYBACK "Enable automatic attract playback with unresolved GPU hard crash" OFF)
foreach(_file IN LISTS _game_sources)
    if(_file MATCHES "/main_loop/ord_tbl\\.c$")
        set(_out "${CMAKE_BINARY_DIR}/vita-src/main_loop/ord_tbl.c")
        add_custom_command(OUTPUT "${_out}"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_order_table.py" "${_file}" "${_out}"
            DEPENDS "${_file}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_order_table.py" VERBATIM)
        list(REMOVE_ITEM _game_sources "${_file}")
        list(APPEND _game_sources "${_out}")
        set_source_files_properties("${_out}" PROPERTIES COMPILE_OPTIONS "-iquote;${SMBITA_DECOMP_DIR}/src/main_loop")
    endif()
endforeach()
option(SMBITA_DIRECT_PRESS_START "Go from the original logo timing to Press Start without the attract movie" ON)
foreach(_file IN LISTS _game_sources)
    if(_file MATCHES "/main_loop/adv\\.c$")
        set(_out "${CMAKE_BINARY_DIR}/vita-src/main_loop/adv.c")
        add_custom_command(OUTPUT "${_out}"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_attract_guard.py"
                "${_file}" "${_out}"
            DEPENDS "${_file}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_attract_guard.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_gx_state_guards.py" VERBATIM)
        list(REMOVE_ITEM _game_sources "${_file}")
        list(APPEND _game_sources "${_out}")
        set_source_files_properties("${_out}" PROPERTIES COMPILE_OPTIONS
            "-iquote;${SMBITA_DECOMP_DIR}/src/main_loop")
        set_source_files_properties("${_out}" PROPERTIES COMPILE_DEFINITIONS
            "SMBITA_DIRECT_PRESS_START=$<BOOL:${SMBITA_DIRECT_PRESS_START}>")
    endif()
endforeach()
foreach(_file IN LISTS _game_sources)
    if(_file MATCHES "/(main_loop/(background|stage)|main_game/game_mode)\\.c$")
        set(_rel "${CMAKE_MATCH_1}.c")
        set(_out "${CMAKE_BINARY_DIR}/vita-src/detail/${_rel}")
        get_filename_component(_rel_dir "${_rel}" DIRECTORY)
        add_custom_command(OUTPUT "${_out}"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_scene_detail.py"
                "${_file}" "${_out}"
            DEPENDS "${_file}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_scene_detail.py" VERBATIM)
        list(REMOVE_ITEM _game_sources "${_file}")
        list(APPEND _game_sources "${_out}")
        set_source_files_properties("${_out}" PROPERTIES COMPILE_OPTIONS
            "-iquote;${SMBITA_DECOMP_DIR}/src/${_rel_dir}")
    endif()
endforeach()
add_library(smbita_game STATIC ${_game_sources})
target_compile_definitions(smbita_game PRIVATE SMBITA_ENABLE_ATTRACT_PLAYBACK=$<BOOL:${SMBITA_ENABLE_ATTRACT_PLAYBACK}>)
add_dependencies(smbita_game smbita_text_incs)
target_include_directories(smbita_game BEFORE PRIVATE
    "${_text_root}/include" "${SMBITA_DECOMP_DIR}/include" "${SMBITA_PC_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(SMBITA_RENDER_CPU_TUNING)
    set(_game_cpu_flags -mcpu=cortex-a9 -mfpu=neon)
else()
    set(_game_cpu_flags -fno-builtin)
endif()
target_compile_options(smbita_game PRIVATE
    -std=gnu99 ${_game_cpu_flags} -fcommon -fno-strict-aliasing -fwrapv
    -Wno-unknown-pragmas -Wno-unused-variable -Wno-unused-function
    "SHELL:-include \"${SMBITA_PC_DIR}/src/game/shim/gc_intrinsics.h\"")
if(SMBITA_STRICT_DECLARATIONS)
    target_compile_options(smbita_game PRIVATE -Werror=implicit-function-declaration)
else()
    # Upstream uses legacy declarations and suppresses all game warnings. Keep
    # those diagnostics visible in this compile-only archive. They must be
    # audited before linking/running; this is not a correctness pass.
    target_compile_options(smbita_game PRIVATE -Wno-error=implicit-function-declaration)
endif()
foreach(_file IN LISTS _game_sources)
    get_filename_component(_unit "${_file}" NAME_WE)
    # Stage/camera/shared event files can drive collision or simulation. Keep
    # deterministic math by default; switch only audited visual translation units.
    set(_math_header "${SMBITA_PC_DIR}/include/pc_detmath.h")
    if(SMBITA_RENDER_CPU_TUNING AND
       (_unit MATCHES "^bg_" OR _unit MATCHES "^(polydisp|ball_draw|light|fog|frustum|rend_efc|bitmap|textdraw|textbox)$"))
        set(_math_header "${CMAKE_CURRENT_SOURCE_DIR}/src/vita_render_math.h")
        set_property(SOURCE "${_file}" APPEND PROPERTY COMPILE_OPTIONS -fno-math-errno)
    endif()
    set_property(SOURCE "${_file}" APPEND PROPERTY COMPILE_OPTIONS -include "${_math_header}")
    if(_file MATCHES "/(dialog|textdraw|textbox|sprite)\\.c$")
        set_property(SOURCE "${_file}" APPEND PROPERTY COMPILE_OPTIONS -funsigned-char)
    endif()
    foreach(_pair main_game/mainGame sel_stage/selStage sel_ngc/selNgc exoption/exOption)
        string(REPLACE "/" ";" _parts "${_pair}")
        list(GET _parts 0 _module)
        list(GET _parts 1 _prefix)
        if(_file MATCHES "/${_module}/")
            set_property(SOURCE "${_file}" APPEND PROPERTY COMPILE_DEFINITIONS
                "_prolog=${_prefix}Prologue" "_epilog=${_prefix}Epilogue" "_unresolved=${_prefix}Unresolved")
        endif()
    endforeach()
endforeach()
# This is a compile/ABI checkpoint only. Deliberately not linked into smbita
# until real Vita graphics, audio, SDK and memory adapters exist.
