cmake_minimum_required(VERSION 3.16)

if(DEFINED ENV{VITASDK} AND NOT DEFINED CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "VitaSDK toolchain file")
endif()

project(SMBITA VERSION 0.0.1 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Optional local paths to upstream smb2-pc and smb2-decomp checkouts.
set(SMBITA_PC_DIR "" CACHE PATH "Path to local smb2-pc checkout")
set(SMBITA_DECOMP_DIR "" CACHE PATH "Path to local smb2-decomp checkout")
set(SMBITA_SDL_INCLUDE_DIR "" CACHE PATH "Vita SDL2 headers (core asset-manager compilation only)")
option(SMBITA_BUILD_CORE "Compile the upstream deterministic math, assets, stick and GX core" OFF)
option(SMBITA_COMPILE_GAME "Compile Main Game sources; does not yet link the game" OFF)
option(SMBITA_COMPILE_SDK "Compile the real portable SDK services for ARM" OFF)
option(SMBITA_COMPILE_AUDIO "Build the original DSP mixer with native Vita audio output" OFF)
option(SMBITA_PROBE_SHADERS "Compile adapted upstream GX shaders with native VitaGL; diagnostic only" OFF)
option(SMBITA_PROBE_GX_DRAWS "Run experimental GX pixel assertions; currently exposes a first-read failure" OFF)
option(SMBITA_PROBE_BACKEND "Link actual GX core with native VitaGL and run backend fixtures" OFF)
option(SMBITA_PROBE_STAGE "Render original st001 assets with real GMA/avdisp code; no game startup" OFF)
option(SMBITA_BOOT_GAME "Link Main Game (_prolog) and boot into the game loop" OFF)
option(SMBITA_USE_GXM "Use direct native sceGxm + vitaShaRK backend instead of VitaGL" ON)
option(SMBITA_RELEASE_PROFILE "Package hardware-tested play settings for fresh installations" OFF)
option(SMBITA_LIVEAREA_REFRESH_ON_BOOT "Try registering the packaged LiveArea at launch" OFF)
if(SMBITA_BOOT_GAME AND (NOT SMBITA_COMPILE_GAME OR NOT SMBITA_COMPILE_SDK OR NOT SMBITA_PROBE_BACKEND))
    message(FATAL_ERROR "SMBITA_BOOT_GAME requires SMBITA_COMPILE_GAME, SMBITA_COMPILE_SDK, and SMBITA_PROBE_BACKEND")
endif()
if(SMBITA_PROBE_STAGE AND (NOT SMBITA_PROBE_BACKEND OR NOT SMBITA_COMPILE_SDK))
    message(FATAL_ERROR "SMBITA_PROBE_STAGE requires native backend and SDK integration")
endif()
if(SMBITA_PROBE_GX_DRAWS AND NOT SMBITA_PROBE_SHADERS)
    message(FATAL_ERROR "SMBITA_PROBE_GX_DRAWS requires SMBITA_PROBE_SHADERS")
endif()
set(SMBITA_VITAGL_PREFIX "" CACHE PATH "Existing VitaGL dependency prefix")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
option(SMBITA_RENDER_CPU_TUNING "Cortex-A9 game code and native rendering math; preserve simulation detmath" ON)
set(SMBITA_PGO "OFF" CACHE STRING "Vita PGO mode: OFF, GENERATE, or USE")
set_property(CACHE SMBITA_PGO PROPERTY STRINGS OFF GENERATE USE)

# Match GameCube/smb2-pc float contraction and 32-bit enum expectations.
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra -Wno-unused-parameter -ffp-contract=off -fno-short-enums)
endif()

if(SMBITA_COMPILE_SDK)
    if(NOT SMBITA_COMPILE_GAME)
        message(FATAL_ERROR "SMBITA_COMPILE_SDK requires Main Game source integration")
    endif()
    include(cmake/SDK.cmake)
endif()

add_executable(smbita
    src/vita_main.c
)
if(SMBITA_COMPILE_AUDIO)
    if(NOT VITA OR NOT SMBITA_BUILD_CORE)
        message(FATAL_ERROR "Native audio requires the Vita core build")
    endif()
    include(cmake/Audio.cmake)
    target_sources(smbita PRIVATE src/audio_probe.c src/audio_device_probe.c)
    target_compile_definitions(smbita PRIVATE SMBITA_PROBE_AUDIO=1)
    target_link_libraries(smbita PRIVATE smbita_audio)
endif()

target_include_directories(smbita PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if(SMBITA_BUILD_CORE)
    include(cmake/UpstreamCore.cmake)
    include(cmake/Runtime.cmake)
    target_sources(smbita PRIVATE src/core_probe.c src/gc_memory.c src/runtime_probe.c)
    target_compile_definitions(smbita PRIVATE SMBITA_BUILD_CORE=1)
    target_link_libraries(smbita PRIVATE smbita_detmath smbita_stick smbita_assets smbita_runtime m)
endif()

if(SMBITA_COMPILE_GAME)
    if(NOT VITA)
        message(FATAL_ERROR "The Main Game ABI check currently requires the 32-bit Vita toolchain")
    endif()
    if(NOT SMBITA_BUILD_CORE)
        message(FATAL_ERROR "SMBITA_COMPILE_GAME requires SMBITA_BUILD_CORE")
    endif()
    include(cmake/MainGame.cmake)
    if(NOT SMBITA_BOOT_GAME)
        add_library(smbita_input_fixture OBJECT tools/input_game_probe.c "${SMBITA_INPUT_SOURCE}")
        target_include_directories(smbita_input_fixture BEFORE PRIVATE
            "${SMBITA_DECOMP_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_sources(smbita PRIVATE $<TARGET_OBJECTS:smbita_input_fixture>)
        target_compile_definitions(smbita PRIVATE SMBITA_PROBE_GAME_INPUT=1)
    endif()
endif()

if(VITA)
    set(VITA_APP_NAME "SMBITA")
    set(VITA_TITLEID "SMBITA001")
    set(VITA_VERSION "00.01")
    if(SMBITA_RELEASE_PROFILE)
        set(VITA_APP_NAME "Super Monkey Ball 2")
        set(VITA_TITLEID "SVBL00001")
    endif()
    if(SMBITA_PROBE_SHADERS OR SMBITA_PROBE_BACKEND)
        include(cmake/ShaderProbe.cmake)
    endif()
    if(SMBITA_COMPILE_SDK)
        target_sources(smbita PRIVATE src/sdk_probe.c)
        target_compile_definitions(smbita PRIVATE SMBITA_PROBE_SDK=1)
        target_link_libraries(smbita PRIVATE smbita_sdk)
    endif()
    if(SMBITA_BOOT_GAME)
        target_sources(smbita PRIVATE src/vita_game_boot.c src/vita_controls.c src/vita_touch.c src/vita_boot_status.c)
        target_link_libraries(smbita PRIVATE SceTouch_stub SceDisplay_stub SceCtrl_stub)
        if(SMBITA_USE_GXM)
            target_sources(smbita PRIVATE src/vita_boot_art.c src/vita_boot_loading.c)
            set_source_files_properties(src/vita_boot_loading.c PROPERTIES
                INCLUDE_DIRECTORIES "${SMBITA_DECOMP_DIR}/include")
            target_include_directories(smbita PRIVATE "${SMBITA_PC_DIR}/third_party/stb" "${SMBITA_PC_DIR}/include")
        endif()
        set(_livearea_template "${CMAKE_CURRENT_SOURCE_DIR}/packaging/sce_sys/livearea/contents/template.xml")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_livearea_template}")
        file(STRINGS "${_livearea_template}" _livearea_revision_line REGEX "content-rev=\"[0-9]+\"")
        string(REGEX MATCH "content-rev=\"([0-9]+)\"" _livearea_revision_match "${_livearea_revision_line}")
        if(NOT _livearea_revision_match)
            message(FATAL_ERROR "SMBITA LiveArea template requires a numeric content-rev")
        endif()
        if(SMBITA_LIVEAREA_REFRESH_ON_BOOT)
            target_sources(smbita PRIVATE src/vita_livearea.c)
            target_compile_definitions(smbita PRIVATE SMBITA_LIVEAREA_REFRESH_ON_BOOT=1
                SMBITA_LIVEAREA_REVISION="${CMAKE_MATCH_1}" SMBITA_TITLE_ID="${VITA_TITLEID}")
            target_link_libraries(smbita PRIVATE SceSysmodule_stub SceLiveArea_stub_weak)
        endif()
        target_compile_definitions(smbita PRIVATE SMBITA_BOOT_GAME=1)
        target_link_libraries(smbita PRIVATE
            -Wl,--start-group smbita_game smbita_sdk smbita_gx_core smbita_gx_vitagl smbita_audio smbita_runtime smbita_detmath smbita_stick smbita_assets -Wl,--end-group
            ScePower_stub)
        target_link_options(smbita PRIVATE -Wl,--gc-sections)
        target_link_options(smbita PRIVATE -Wl,--wrap=draw_ui)
        target_link_options(smbita PRIVATE
            "-Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/cmake/VitaMetadataGap.ld")
        set_property(TARGET smbita APPEND PROPERTY LINK_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/VitaMetadataGap.ld")
        if(SMBITA_USE_GXM)
            target_sources(smbita PRIVATE src/vita_disc_preload.c src/vita_game_data.c src/vita_render_jobs.c src/vita_dev_menu.c src/vita_cheats.c)
            set_source_files_properties(src/vita_dev_menu.c src/vita_cheats.c PROPERTIES
                INCLUDE_DIRECTORIES "${SMBITA_DECOMP_DIR}/include")
            target_link_options(smbita PRIVATE
                -Wl,--wrap=iso_file_read_at -Wl,--wrap=iso_extract_file -Wl,--wrap=decompress_lz -Wl,--wrap=pc_srand
                -Wl,--wrap=load_disc_queue -Wl,--wrap=load_stage -Wl,--wrap=smd_game_ready_init
                -Wl,--wrap=smd_sel_ngc_init -Wl,--wrap=smd_author_play_init
                -Wl,--wrap=smd_game_scenario_init
                -Wl,--wrap=g_call_maybe_sets_number_of_starting_monkeys
                -Wl,--wrap=g_maybe_sets_number_of_starting_monkeys -Wl,--wrap=fn_1_16D3E0
                -Wl,--wrap=mode_tick -Wl,--wrap=polydisp_main
                -Wl,--wrap=g_draw_bg -Wl,--wrap=g_draw_minimap
                -Wl,--wrap=g_draw_ball_and_ape
                -Wl,--wrap=pool_tick -Wl,--wrap=tick_events -Wl,--wrap=fn_1_D27E4)
        endif()
    endif()
    if(NOT SMBITA_PGO STREQUAL "OFF")
        include(cmake/VitaPGO.cmake)
    endif()
    target_sources(smbita PRIVATE src/abi_check.c)
    include("${VITASDK}/share/vita.cmake" REQUIRED)

    target_link_libraries(smbita PRIVATE
        SceIofilemgr_stub
        SceLibKernel_stub
    )

    set(SMBITA_SHADER_BANK_DIR "" CACHE PATH "Optional directory of precompiled v5_*.gxp / f5_*.gxp shaders")
    set(_vpk_extra_files "")
    if(SMBITA_RELEASE_PROFILE)
        if(NOT SMBITA_BOOT_GAME OR NOT SMBITA_USE_GXM)
            message(FATAL_ERROR "SMBITA_RELEASE_PROFILE requires the native GXM Main Game build")
        endif()
        foreach(_setting IN ITEMS render_thread=4 core0_fast=1 core0_next=1797865
                minimap_hz=20 play_catchup=1 scene_resolution=auto load_prof=0 gxm_diag=no-menu-dim)
            string(REPLACE "=" ";" _setting "${_setting}")
            list(GET _setting 0 _name)
            list(GET _setting 1 _value)
            set(_path "${CMAKE_CURRENT_BINARY_DIR}/release-settings/${_name}.txt")
            file(GENERATE OUTPUT "${_path}" CONTENT "${_value}\n")
            list(APPEND _vpk_extra_files FILE "${_path}" "settings/${_name}.txt")
        endforeach()
    endif()
    set(SMBITA_BOOT_ART_DIR "" CACHE PATH "Optional folder with presented-by-sega.png and created-by-av.png")
    if(SMBITA_BOOT_ART_DIR)
        foreach(_card IN ITEMS presented-by-sega.png created-by-av.png)
            # VitaSDK's pack command emits its -a filenames without shell quotes.
            configure_file("${SMBITA_BOOT_ART_DIR}/${_card}" "${CMAKE_CURRENT_BINARY_DIR}/${_card}" COPYONLY)
            list(APPEND _vpk_extra_files FILE "${CMAKE_CURRENT_BINARY_DIR}/${_card}" "boot/${_card}")
        endforeach()
    endif()
    if(SMBITA_USE_GXM)
        list(APPEND _vpk_extra_files FILE "${CMAKE_CURRENT_SOURCE_DIR}/packaging/character-select-vita.png" "boot/character-select-vita.png")
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/vita-options-icon.png")
            list(APPEND _vpk_extra_files FILE "${CMAKE_CURRENT_SOURCE_DIR}/packaging/vita-options-icon.png" "boot/vita-options-icon.png")
        endif()
    endif()
    if(SMBITA_SHADER_BANK_DIR AND EXISTS "${SMBITA_SHADER_BANK_DIR}")
        file(GLOB _gxp_files CONFIGURE_DEPENDS
            "${SMBITA_SHADER_BANK_DIR}/v5_*.gxp"
            "${SMBITA_SHADER_BANK_DIR}/f5_*.gxp"
        )
        if(_gxp_files)
            find_package(Python3 COMPONENTS Interpreter REQUIRED)
            set(_gxp_bank "${CMAKE_BINARY_DIR}/gxm_bank.bin")
            add_custom_command(OUTPUT "${_gxp_bank}"
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_shader_bank.py"
                    "${_gxp_bank}" ${_gxp_files}
                DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_shader_bank.py" ${_gxp_files}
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
endif()
