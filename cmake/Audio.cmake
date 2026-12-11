find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(_mixer "${CMAKE_BINARY_DIR}/vita-audio/mixer.c")
add_custom_command(OUTPUT "${_mixer}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_audio_mixer.py"
        "${SMBITA_PC_DIR}/src/audio/audio_miniaudio.c" "${_mixer}"
    DEPENDS "${SMBITA_PC_DIR}/src/audio/audio_miniaudio.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/adapt_audio_mixer.py" VERBATIM)
add_library(smbita_audio STATIC "${_mixer}" src/audio_vita.c)
target_compile_options(smbita_audio PRIVATE -mcpu=cortex-a9 -mfpu=neon)
target_include_directories(smbita_audio PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src" "${SMBITA_PC_DIR}/include")
target_link_libraries(smbita_audio PUBLIC SceAudio_stub SceLibKernel_stub m)
