if(NOT EXISTS "${SMBITA_DECOMP_DIR}/src/main_loop/world.c")
    message(FATAL_ERROR "Set SMBITA_DECOMP_DIR to the local smb2-decomp checkout")
endif()

option(SMBITA_STRICT_DECLARATIONS "Reject upstream legacy implicit declarations" OFF)
option(SMBITA_ENABLE_ATTRACT_PLAYBACK "Enable automatic attract playback (triggers unresolved GPU hang)" OFF)
option(SMBITA_DIRECT_PRESS_START "Go from boot logos straight to Press Start without attract movie" ON)

set(_modules main_loop main_game sel_stage sel_ngc exoption)
set(_game_sources "")
foreach(_module IN LISTS _modules)
    file(GLOB _sources CONFIGURE_DEPENDS "${SMBITA_DECOMP_DIR}/src/${_module}/*.c")
    if(NOT _sources)
        message(FATAL_ERROR "Missing Main Game module: ${_module}")
    endif()
    list(APPEND _game_sources ${_sources})
endforeach()

# Upstream Shift-JIS text conversion for decomp sources and .inc tables.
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
add_custom_target(smbita_text_incs DEPENDS ${_text_incs})

# Apply unified Vita patch to upstream smb2-decomp sources.
set(_decomp_patch "${CMAKE_CURRENT_SOURCE_DIR}/patches/smb2-decomp.patch")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_decomp_patch}")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${_patch_tool}"
    --patch "${_decomp_patch}" --list
    OUTPUT_VARIABLE _patched_rels RESULT_VARIABLE _patch_list_rc OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT _patch_list_rc EQUAL 0)
    message(FATAL_ERROR "Failed to read patches/smb2-decomp.patch")
endif()
string(REPLACE "\n" ";" _patched_rels "${_patched_rels}")

foreach(_rel IN LISTS _patched_rels)
    set(_orig "${SMBITA_DECOMP_DIR}/${_rel}")
    set(_pctext "${_text_root}/${_rel}")
    if("${_pctext}" IN_LIST _game_sources)
        set(_src_in "${_pctext}")
    else()
        set(_src_in "${_orig}")
    endif()
    set(_out "${CMAKE_BINARY_DIR}/patched/decomp/${_rel}")
    get_filename_component(_orig_dir "${_orig}" DIRECTORY)
    add_custom_command(OUTPUT "${_out}"
        COMMAND "${Python3_EXECUTABLE}" "${_patch_tool}"
            --patch "${_decomp_patch}" --src-dir "${SMBITA_DECOMP_DIR}"
            --overlay-dir "${_text_root}" --file "${_rel}" --out "${_out}"
        DEPENDS "${_src_in}" "${_decomp_patch}" "${_patch_tool}" VERBATIM)
    list(REMOVE_ITEM _game_sources "${_src_in}")
    list(APPEND _game_sources "${_out}")
    set_source_files_properties("${_out}" PROPERTIES COMPILE_OPTIONS "-iquote;${_orig_dir}")
    if(_rel STREQUAL "src/main_loop/adv.c")
        set_source_files_properties("${_out}" PROPERTIES COMPILE_DEFINITIONS
            "SMBITA_DIRECT_PRESS_START=$<BOOL:${SMBITA_DIRECT_PRESS_START}>")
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
    target_compile_options(smbita_game PRIVATE -Wno-error=implicit-function-declaration)
endif()

foreach(_file IN LISTS _game_sources)
    get_filename_component(_unit "${_file}" NAME_WE)
    # Keep deterministic math by default; switch only audited visual translation units.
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
