set(core "${GEMU_KUDA_SDK}/kuda/libs/kuda")
set(bsp "${GEMU_KUDA_SDK}/raspi5/system/libs/kuda")
set(g2d "${GEMU_KUDA_SDK}/system/gui/libs/g2dclient/include")
set(sources api module launch mem graph stream occupancy kfatbin fatbin cubin)
list(TRANSFORM sources PREPEND "${core}/src/")
list(TRANSFORM sources APPEND ".c")
list(APPEND sources "${bsp}/src/backend.c" "${bsp}/src/image.c")
set_source_files_properties("${core}/src/api.c" PROPERTIES COMPILE_DEFINITIONS kuInit=kuda_native_init)
set_source_files_properties("${bsp}/src/backend.c" PROPERTIES
    COMPILE_DEFINITIONS kuda_backend_bsp=kuda_raspi5_bsp)
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    set_source_files_properties(${sources} "${bsp}/test/graph.c" PROPERTIES
        COMPILE_OPTIONS "-Wno-conversion;-Wno-pedantic;-Wno-shadow")
endif()

add_library(gemu_kuda STATIC select.c transport.cpp ${sources})
target_include_directories(gemu_kuda PUBLIC "${core}/include" PRIVATE
    "${core}/src" "${bsp}/include" host "${PROJECT_SOURCE_DIR}/src")
target_include_directories(gemu_kuda SYSTEM PRIVATE "${g2d}")
target_compile_definitions(gemu_kuda PRIVATE _POSIX_C_SOURCE=200809L)
target_link_libraries(gemu_kuda PRIVATE gemu_lib)
add_library(gemu::kuda ALIAS gemu_kuda)

add_executable(kuda_graph "${bsp}/test/graph.c")
target_include_directories(kuda_graph PRIVATE host)
target_link_libraries(kuda_graph PRIVATE gemu_kuda)

add_executable(kuda_check "${PROJECT_SOURCE_DIR}/examples/p24/check.c")
target_link_libraries(kuda_check PRIVATE gemu_kuda)

add_executable(kuda_batch "${PROJECT_SOURCE_DIR}/examples/p24/check.c")
target_compile_definitions(kuda_batch PRIVATE GEMU_BATCH)
target_link_libraries(kuda_batch PRIVATE gemu_kuda)

if(BUILD_TESTING)
    add_executable(kuda_test "${PROJECT_SOURCE_DIR}/tests/kuda.c")
    target_link_libraries(kuda_test PRIVATE gemu_kuda)
    add_test(NAME kuda.invalid_device COMMAND kuda_test invalid)
    set_tests_properties(kuda.invalid_device PROPERTIES ENVIRONMENT "KUDA_DEVICE=unknown")
    add_test(NAME kuda.disabled COMMAND kuda_test disabled)
    set_tests_properties(kuda.disabled PROPERTIES ENVIRONMENT "KUDA_DEVICE=gemu;V3D_ENABLE=0")
    if(GEMU_EWOKOS_LEGACY_IMAGE)
        add_test(NAME kuda.graph COMMAND kuda_graph "${GEMU_EWOKOS_LEGACY_IMAGE}")
        set_tests_properties(kuda.graph PROPERTIES ENVIRONMENT "KUDA_DEVICE=gemu;V3D_ENABLE=1"
                            PASS_REGULAR_EXPRESSION "RASPI5_V3D_GRAPH_OK")
    endif()
    find_package(Python3 3.8 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        set(driver "${Python3_EXECUTABLE}" -B "${PROJECT_SOURCE_DIR}/tests/kuda.py")
        add_test(NAME kuda.runtime COMMAND ${driver} "$<TARGET_FILE:kuda_test>")
        set_tests_properties(kuda.runtime PROPERTIES ENVIRONMENT "V3D_ENABLE=1")
        set(GEMU_KUDA_WAVES "" CACHE FILEPATH "Optional kudacc waves.v3d for P2.4")
        if(GEMU_EWOKOS_IMAGE AND GEMU_EWOKOS_LEGACY_IMAGE AND GEMU_KUDA_WAVES)
            add_test(NAME kuda.full COMMAND ${driver} "$<TARGET_FILE:kuda_check>"
                     "${GEMU_EWOKOS_LEGACY_IMAGE}" "${GEMU_EWOKOS_IMAGE}" "${GEMU_KUDA_WAVES}")
            set_tests_properties(kuda.full PROPERTIES ENVIRONMENT "V3D_ENABLE=1")
            add_test(NAME kuda.batch COMMAND "${Python3_EXECUTABLE}" -B
                     "${PROJECT_SOURCE_DIR}/tests/batch.py" "$<TARGET_FILE:gemu>"
                     "${GEMU_EWOKOS_LEGACY_IMAGE}" "${GEMU_EWOKOS_IMAGE}" "${GEMU_KUDA_WAVES}")
        endif()
    endif()
endif()
