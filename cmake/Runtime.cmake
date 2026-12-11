add_library(smbita_runtime STATIC
    src/vita_input.c src/gx_hfr_60.c src/gc_clock.c src/vita_services.c)
target_include_directories(smbita_runtime PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${SMBITA_PC_DIR}/include" "${SMBITA_PC_DIR}/src/render")
target_compile_definitions(smbita_runtime PRIVATE _POSIX_C_SOURCE=200809L)
target_link_libraries(smbita_runtime PUBLIC smbita_stick smbita_assets m)
if(VITA)
    target_link_libraries(smbita_runtime PUBLIC SceCtrl_stub SceLibKernel_stub)
endif()
