cmake_minimum_required(VERSION 3.16)

if(DEFINED ENV{VITASDK} AND NOT DEFINED CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "VitaSDK toolchain file")
endif()

project(SMBITA VERSION 1.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT VITA)
    message(FATAL_ERROR "Super Vita Ball 2 requires the PS Vita (VitaSDK) toolchain")
endif()

set(SMBITA_PC_DIR "" CACHE PATH "Path to local smb2-pc checkout")
set(SMBITA_DECOMP_DIR "" CACHE PATH "Path to local smb2-decomp checkout")
set(SMBITA_DEPS_DIR "" CACHE PATH "Prefix with Vita headers and libs (vitaShaRK, SceShaccCgExt, math-neon)")
set(SMBITA_VITAGL_PREFIX "" CACHE PATH "Legacy alias for SMBITA_DEPS_DIR")
if(NOT SMBITA_DEPS_DIR AND SMBITA_VITAGL_PREFIX)
    set(SMBITA_DEPS_DIR "${SMBITA_VITAGL_PREFIX}")
endif()

set(SMBITA_SHADER_BANK_DIR "" CACHE PATH "Optional directory of precompiled v5_*.gxp / f5_*.gxp shaders")
set(SMBITA_BOOT_ART_DIR "" CACHE PATH "Optional folder with presented-by-sega.png and created-by-av.png")
option(SMBITA_RELEASE_PROFILE "Package retail title ID (SVBL00001) and hardware-tested settings" OFF)
option(SMBITA_LIVEAREA_REFRESH_ON_BOOT "Register packaged LiveArea assets at launch" OFF)
option(SMBITA_RENDER_CPU_TUNING "Enable Cortex-A9/NEON render tuning while keeping simulation detmath" ON)
set(SMBITA_PGO "OFF" CACHE STRING "Vita PGO mode: OFF, GENERATE, or USE")
set_property(CACHE SMBITA_PGO PROPERTY STRINGS OFF GENERATE USE)

# Match GameCube/smb2-pc float contraction and 32-bit enum expectations.
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra -Wno-unused-parameter -ffp-contract=off -fno-short-enums)
endif()

find_package(Python3 COMPONENTS Interpreter REQUIRED)

set(VITA_APP_NAME "SMBITA")
set(VITA_TITLEID "SMBITA001")
set(VITA_VERSION "01.10")
if(SMBITA_RELEASE_PROFILE)
    set(VITA_APP_NAME "Super Monkey Ball 2")
    set(VITA_TITLEID "SVBL00001")
endif()

add_executable(smbita
    src/vita/vita_main.c
    src/vita/gc_memory.c
    src/vita/vita_game_boot.c
    src/vita/vita_controls.c
    src/vita/vita_gyro.c
    src/vita/vita_touch.c
    src/vita/vita_boot_status.c
    src/vita/vita_boot_art.c
    src/vita/vita_boot_loading.c
    src/vita/vita_disc_preload.c
    src/vita/vita_game_data.c
    src/vita/vita_render_jobs.c
    src/vita/vita_dev_menu.c
    src/vita/vita_cheats.c
    src/vita/abi_check.c
)

set_source_files_properties(src/vita/vita_boot_loading.c src/vita/vita_dev_menu.c src/vita/vita_cheats.c PROPERTIES
    INCLUDE_DIRECTORIES "${SMBITA_DECOMP_DIR}/include")

set(SMBITA_SRC_INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/vita"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/gxm"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/scene"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/audio"
)

target_include_directories(smbita PRIVATE
    ${SMBITA_SRC_INCLUDES}
    "${SMBITA_PC_DIR}/third_party/stb"
    "${SMBITA_PC_DIR}/include"
    "${SMBITA_PC_DIR}/src/render"
    "${SMBITA_DEPS_DIR}/include"
)

target_compile_definitions(smbita PRIVATE SMBITA_BOOT_GAME=1 SMBITA_USE_GXM=1)

include(cmake/UpstreamCore.cmake)
include(cmake/Runtime.cmake)
include(cmake/Audio.cmake)
include(cmake/SDK.cmake)
include(cmake/MainGame.cmake)
include(cmake/Renderer.cmake)

set(_livearea_template "${CMAKE_CURRENT_SOURCE_DIR}/packaging/sce_sys/livearea/contents/template.xml")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_livearea_template}")
file(STRINGS "${_livearea_template}" _livearea_revision_line REGEX "content-rev=\"[0-9]+\"")
string(REGEX MATCH "content-rev=\"([0-9]+)\"" _livearea_revision_match "${_livearea_revision_line}")
if(NOT _livearea_revision_match)
    message(FATAL_ERROR "LiveArea template.xml requires a numeric content-rev")
endif()
if(SMBITA_LIVEAREA_REFRESH_ON_BOOT)
    target_sources(smbita PRIVATE src/vita/vita_livearea.c)
    target_compile_definitions(smbita PRIVATE SMBITA_LIVEAREA_REFRESH_ON_BOOT=1
        SMBITA_LIVEAREA_REVISION="${CMAKE_MATCH_1}" SMBITA_TITLE_ID="${VITA_TITLEID}")
    target_link_libraries(smbita PRIVATE SceSysmodule_stub SceLiveArea_stub_weak)
endif()

target_link_libraries(smbita PRIVATE
    -Wl,--start-group
        smbita_game smbita_sdk smbita_gx_core smbita_gxm smbita_audio
        smbita_runtime smbita_detmath smbita_stick smbita_assets
    -Wl,--end-group
    ScePower_stub SceTouch_stub SceDisplay_stub SceCtrl_stub SceMotion_stub
    SceIofilemgr_stub SceLibKernel_stub
)

target_link_options(smbita PRIVATE
    -Wl,--gc-sections
    "-Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/cmake/VitaMetadataGap.ld"
    -Wl,--wrap=draw_ui
    -Wl,--wrap=iso_file_read_at -Wl,--wrap=iso_extract_file -Wl,--wrap=decompress_lz -Wl,--wrap=pc_srand
    -Wl,--wrap=load_disc_queue -Wl,--wrap=load_stage -Wl,--wrap=smd_game_ready_init
    -Wl,--wrap=smd_sel_ngc_init -Wl,--wrap=smd_author_play_init
    -Wl,--wrap=smd_game_scenario_init
    -Wl,--wrap=g_call_maybe_sets_number_of_starting_monkeys
    -Wl,--wrap=g_maybe_sets_number_of_starting_monkeys -Wl,--wrap=fn_1_16D3E0
    -Wl,--wrap=mode_tick -Wl,--wrap=polydisp_main
    -Wl,--wrap=g_draw_bg -Wl,--wrap=g_draw_minimap
    -Wl,--wrap=g_draw_ball_and_ape
    -Wl,--wrap=pool_tick -Wl,--wrap=tick_events -Wl,--wrap=fn_1_D27E4
)
set_property(TARGET smbita APPEND PROPERTY LINK_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/VitaMetadataGap.ld")

if(NOT SMBITA_PGO STREQUAL "OFF")
    include(cmake/VitaPGO.cmake)
endif()

include("${VITASDK}/share/vita.cmake" REQUIRED)

set(_vpk_extra_files "")
if(SMBITA_RELEASE_PROFILE)
    foreach(_setting IN ITEMS render_thread=4 core0_fast=1 core0_next=1830633
            minimap_hz=20 play_catchup=1 scene_resolution=auto load_prof=0 gxm_diag=no-menu-dim)
        string(REPLACE "=" ";" _setting "${_setting}")
        list(GET _setting 0 _name)
        list(GET _setting 1 _value)
        set(_path "${CMAKE_CURRENT_BINARY_DIR}/release-settings/${_name}.txt")
        file(GENERATE OUTPUT "${_path}" CONTENT "${_value}\n")
        list(APPEND _vpk_extra_files FILE "${_path}" "settings/${_name}.txt")
    endforeach()
endif()
if(SMBITA_BOOT_ART_DIR)
    foreach(_card IN ITEMS presented-by-sega.png created-by-av.png)
        # VitaSDK's pack command emits -a filenames without shell quotes.
        configure_file("${SMBITA_BOOT_ART_DIR}/${_card}" "${CMAKE_CURRENT_BINARY_DIR}/${_card}" COPYONLY)
        list(APPEND _vpk_extra_files FILE "${CMAKE_CURRENT_BINARY_DIR}/${_card}" "boot/${_card}")
    endforeach()
endif()
list(APPEND _vpk_extra_files FILE "${CMAKE_CURRENT_SOURCE_DIR}/packaging/character-select-vita.png" "boot/character-select-vita.png")
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/vita-options-icon.png")
    list(APPEND _vpk_extra_files FILE "${CMAKE_CURRENT_SOURCE_DIR}/packaging/vita-options-icon.png" "boot/vita-options-icon.png")
endif()
if(SMBITA_SHADER_BANK_DIR AND EXISTS "${SMBITA_SHADER_BANK_DIR}")
    file(GLOB _gxp_files CONFIGURE_DEPENDS
        "${SMBITA_SHADER_BANK_DIR}/v5_*.gxp"
        "${SMBITA_SHADER_BANK_DIR}/f5_*.gxp"
    )
    if(_gxp_files)
        set(_gxp_bank "${CMAKE_BINARY_DIR}/gxm_bank.bin")
        add_custom_command(OUTPUT "${_gxp_bank}"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_shader_bank.py"
                "${_gxp_bank}" ${_gxp_files}
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack_shader_bank.py" ${_gxp_files}
            VERBATIM)
        list(APPEND _vpk_extra_files FILE "${_gxp_bank}" "gxm_bank.bin")
        list(LENGTH _gxp_files _gxp_count)
        message(STATUS "Packing ${_gxp_count} precompiled GXP shaders into app0:gxm_bank.bin")
    endif()
endif()

vita_create_self(smbita.self smbita UNSAFE)
foreach(_art IN ITEMS icon0.png pic0.png livearea/contents/template.xml
        livearea/contents/startup.png livearea/contents/bg0.png)
    list(APPEND _vpk_extra_files FILE "${CMAKE_CURRENT_SOURCE_DIR}/packaging/sce_sys/${_art}" "sce_sys/${_art}")
endforeach()
vita_create_vpk(SMBITA.vpk ${VITA_TITLEID} smbita.self
    VERSION ${VITA_VERSION}
    NAME ${VITA_APP_NAME}
    ${_vpk_extra_files}
)
