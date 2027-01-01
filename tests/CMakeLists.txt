add_executable(c_smoke c_smoke.c)
target_link_libraries(c_smoke PRIVATE gemu_lib)
add_test(NAME abi.c11 COMMAND c_smoke)

# Keep the original unit clients on the legacy headers as compatibility coverage.
add_library(gemu_unit_objects OBJECT unit.cpp)
target_link_libraries(gemu_unit_objects PRIVATE gemu_lib)
foreach(name IN ITEMS gemu gpuemu)
    add_executable(${name}_unit $<TARGET_OBJECTS:gemu_unit_objects>)
    target_link_libraries(${name}_unit PRIVATE ${name}_lib)
endforeach()
add_executable(api_compat api_compat.cpp)
target_link_libraries(api_compat PRIVATE gemu::gemu)
add_test(NAME abi.compat COMMAND api_compat)

foreach(case arguments memory mappings overflow bad_code faults control mask repeat)
    add_test(NAME unit.${case} COMMAND gemu_unit ${case})
endforeach()

foreach(example vector_add vector_mul reduce_sum)
    foreach(n 1 15 16 17 255 256 257 100003)
        add_test(NAME cli.${example}.${n}
                 COMMAND gemu run examples/${example} --size ${n}
                 WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
        set_tests_properties(cli.${example}.${n} PROPERTIES PASS_REGULAR_EXPRESSION "cpu_match=yes")
    endforeach()
    add_test(NAME cli.${example}.default COMMAND gemu run examples/${example}
             WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
endforeach()
set_tests_properties(cli.vector_add.default PROPERTIES PASS_REGULAR_EXPRESSION
    "n=1003 SIMD=16 passes=1 groups=63 steps=378 outputs=1003 checksum=1511521 cpu_match=yes")
set_tests_properties(cli.vector_mul.default PROPERTIES PASS_REGULAR_EXPRESSION
    "n=1003 SIMD=16 passes=1 groups=63 steps=378 outputs=1003 checksum=674194534 cpu_match=yes")
set_tests_properties(cli.reduce_sum.default PROPERTIES PASS_REGULAR_EXPRESSION
    "n=1003 SIMD=16 passes=3 groups=68 steps=680 outputs=1 checksum=503506 cpu_match=yes")

# A different path must work. The same basename with ADD changed to MUL must fail.
set(add_file "${PROJECT_SOURCE_DIR}/examples/vector_add")
configure_file("${add_file}" renamed COPYONLY)
file(READ "${add_file}" add_code)
string(REPLACE "02010310" "02010311" changed "${add_code}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/vector_add" "${changed}")
add_test(NAME cli.renamed COMMAND gemu run renamed)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/bad_word" "GPUEMU-V1 elements add\n00000000000000ff\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/malformed" "GPUEMU-V1 elements add\n0000x\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/wrong_isa" "KVD7\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/loop" "GPUEMU-V1 elements add\n0000000000000031\n")

function(expect_error case expected)
    add_test(NAME cli.error.${case} COMMAND "${CMAKE_COMMAND}"
             "-DCLI=$<TARGET_FILE:gemu>" "-DARGS=${ARGN}" "-DEXPECTED=${expected}"
             -P "${CMAKE_CURRENT_SOURCE_DIR}/expect_error.cmake")
endfunction()
expect_error(changed "reference mismatch index=0 expected=4 actual=3" run vector_add)
expect_error(unknown "pc=0.*unknown opcode" run bad_word)
expect_error(malformed "malformed:2: expected" run malformed)
expect_error(isa "expected GPUEMU-V1" run wrong_isa)
expect_error(limit "group=0 pc=0: step limit 10" run loop --max-steps 10)
expect_error(pass_limit "step limit reached before pass=2" run
             "${PROJECT_SOURCE_DIR}/examples/reduce_sum" --size 17 --max-steps 20)
expect_error(zero "positive integer" run renamed --size 0)
expect_error(huge "exceeds" run renamed --size 4294967296)
expect_error(missing "cannot open" run no-such-file)
expect_error(usage "gemu: usage: gemu run" help)
add_test(NAME cli.help COMMAND "${CMAKE_COMMAND}" "-DCLI=$<TARGET_FILE:gemu>"
         -P "${CMAKE_CURRENT_SOURCE_DIR}/check_help.cmake")
add_test(NAME cli.compat COMMAND "${CMAKE_COMMAND}" "-DCLI=$<TARGET_FILE:gemu>"
         "-DLEGACY=$<TARGET_FILE:gpuemu>" -P "${CMAKE_CURRENT_SOURCE_DIR}/check_compat.cmake"
         WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")

add_executable(compute_unit compute.cpp)
target_link_libraries(compute_unit PRIVATE gemu::gemu)
set(compute_dir "${PROJECT_SOURCE_DIR}/examples/compute")
add_executable(compute_crosscheck "${compute_dir}/crosscheck.cpp")
target_link_libraries(compute_crosscheck PRIVATE gemu::gemu)
add_test(NAME compute.same_source COMMAND compute_crosscheck "${PROJECT_SOURCE_DIR}/examples")
add_test(NAME compute.adapters COMMAND compute_unit v3d "${PROJECT_SOURCE_DIR}/examples/v3d/kernels.v3d")
add_test(NAME compute.ptx COMMAND compute_unit ptx "${compute_dir}/kernels.ptx" "${compute_dir}/packed.ptx")
foreach(arch gfx900 gfx1030)
    add_test(NAME compute.${arch} COMMAND compute_unit ${arch} "${compute_dir}/${arch}.elf"
             "${compute_dir}/packed-${arch}.elf")
endforeach()

add_executable(v3d_unit v3d.cpp)
add_executable(timing_unit timing.cpp)
target_link_libraries(timing_unit PRIVATE gemu_lib)
add_test(NAME v3d.timing COMMAND timing_unit)
target_link_libraries(v3d_unit PRIVATE gemu_lib)
foreach(case alu predicates control memory faults barriers atomics)
    add_test(NAME v3d.${case} COMMAND v3d_unit ${case})
endforeach()
set(v3d_dir "${PROJECT_SOURCE_DIR}/examples/v3d")
set(kernels "${v3d_dir}/kernels.v3d")
add_executable(pair_add "${v3d_dir}/pair_add.cpp")
target_link_libraries(pair_add PRIVATE gemu_lib)
add_test(NAME v3d.cpp_example COMMAND pair_add "${kernels}")
add_test(NAME v3d.image COMMAND v3d_unit image "${kernels}")
add_test(NAME v3d.offset COMMAND v3d_unit offset "${kernels}" pair_add)
add_test(NAME v3d.raw COMMAND gemu v3d run "${v3d_dir}/lanes.bin"
         --uniform 0x1000 --buffer 0x1000:16)
set_tests_properties(v3d.raw PROPERTIES PASS_REGULAR_EXPRESSION
    "0x0 0x1 0x2 0x3 0x4 0x5 0x6 0x7 0x8 0x9 0xa 0xb 0xc 0xd 0xe 0xf")
add_test(NAME v3d.trace COMMAND gemu v3d run "${v3d_dir}/lanes.hex" --hex
         --uniform 0x1000 --buffer 0x1000:16 --trace)
set_tests_properties(v3d.trace PROPERTIES PASS_REGULAR_EXPRESSION
    "pc=2 word=0x3800318c3803f146 add tmua, rf5, rf6")
add_test(NAME v3d.disasm COMMAND gemu v3d disasm "${kernels}" --entry chunk_sum)
set_tests_properties(v3d.disasm PROPERTIES PASS_REGULAR_EXPRESSION
    "pc=47 word=0x07f0010505101157 fadd.ifa rf5, rf5, rf23 . add.ifa rf4, rf4, 0x1")
expect_error(v3d_wrong_check "CPU mismatch" v3d run "${kernels}" --entry pair_add --check mul)
expect_error(v3d_fault "pc=2 word=0x3800318c3803f146.*lane=15" v3d run
             "${v3d_dir}/lanes.bin" --uniform 0x1000 --buffer 0x1000:15)
expect_error(v3d_limit "pc=3 word=.*step limit" v3d run "${kernels}" --entry chunk_sum
             --check sum --max-steps 3)
expect_error(v3d_bad_entry "kernel not found" v3d disasm "${kernels}" --entry vec_add)

function(v3d_check suite image entry mode)
    foreach(n IN LISTS ARGN)
        add_test(NAME ${suite}.${entry}.${n} COMMAND gemu v3d run "${image}"
                 --entry ${entry} --check ${mode} --size ${n})
    endforeach()
endfunction()
foreach(mode add mul sum)
    if(mode STREQUAL sum)
        set(entry chunk_sum)
    else()
        set(entry pair_${mode})
    endif()
    v3d_check(v3d "${kernels}" ${entry} ${mode} 1 15 16 17 127 128 129 1003 4097)
endforeach()
v3d_check(v3d "${kernels}" matrix_bias gemm 3 17 4097)

# Optional, read-only integration against locally supplied EwokOS builds.
gemu_setting(EWOKOS_IMAGE FILEPATH "" "55-kernel EwokOS ops.v3d")
gemu_setting(EWOKOS_LEGACY_IMAGE FILEPATH "" "39-kernel EwokOS ops.v3d")
foreach(suite ewokos legacy)
    if(suite STREQUAL ewokos)
        set(image "${GEMU_EWOKOS_IMAGE}")
    else()
        set(image "${GEMU_EWOKOS_LEGACY_IMAGE}")
    endif()
    if(image)
        add_test(NAME ${suite}.offset COMMAND v3d_unit offset "${image}" vec_add)
        v3d_check(${suite} "${image}" vec_add add 1 4 17 128 4097 16384)
        v3d_check(${suite} "${image}" vec_mul mul 1 4 17 128 4097 16384)
    endif()
endforeach()
if(GEMU_EWOKOS_IMAGE)
    v3d_check(ewokos "${GEMU_EWOKOS_IMAGE}" argmax_f32_parts argmax 17 4097)
    v3d_check(ewokos "${GEMU_EWOKOS_IMAGE}" scale_f32 scale 4097)
    foreach(mode gemm gemv silu silu_mul sigmoid_mul gelu gelu_mul)
        v3d_check(ewokos "${GEMU_EWOKOS_IMAGE}" ${mode} ${mode} 4097)
    endforeach()
endif()

set(pi_trace "${PROJECT_SOURCE_DIR}/examples/p2/pi.gemutrace")
add_executable(mmio_c11 "${PROJECT_SOURCE_DIR}/examples/p3/lanes.c")
target_link_libraries(mmio_c11 PRIVATE gemu_lib)
add_test(NAME abi.mmio COMMAND mmio_c11 "${v3d_dir}/lanes.bin")
add_test(NAME abi.timing COMMAND mmio_c11 "${v3d_dir}/lanes.bin" --timing)
add_executable(mmio_unit mmio.cpp)
target_link_libraries(mmio_unit PRIVATE gemu_lib)
foreach(case registers pair_add irq reset pages dma timing packets)
    add_test(NAME v3d.mmio.${case} COMMAND mmio_unit ${case} "${pi_trace}")
endforeach()
add_executable(device_c11 device.c)
target_link_libraries(device_c11 PRIVATE gemu_lib)
add_test(NAME abi.device COMMAND device_c11 "${v3d_dir}/lanes.bin")
add_executable(trace_unit trace.cpp)
target_link_libraries(trace_unit PRIVATE gemu_lib)
add_test(NAME v3d.trace_format COMMAND trace_unit "${pi_trace}")
add_test(NAME cli.replay COMMAND gemu replay "${pi_trace}" --trace)
set_tests_properties(cli.replay PROPERTIES PASS_REGULAR_EXPRESSION
    "group=7 wave=6 lane=5 pc=25 word=0x3808318c3803f00c store address=0x40004f94")
add_test(NAME cli.diff COMMAND gemu diff "${pi_trace}")
set_tests_properties(cli.diff PROPERTIES PASS_REGULAR_EXPRESSION "output_words=1024 bitwise=yes")
expect_error(trace_bad_magic "invalid gemutrace" replay "${kernels}")
find_package(Python3 3.8 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME cli.compute COMMAND "${Python3_EXECUTABLE}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/compute.py" "$<TARGET_FILE:gemu>")
    add_test(NAME v3d.profile COMMAND "${Python3_EXECUTABLE}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/profile.py" "$<TARGET_FILE:gemu>")
    add_test(NAME cli.timing COMMAND "${Python3_EXECUTABLE}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/timing.py" "$<TARGET_FILE:gemu>")
    add_test(NAME cli.timing_sync COMMAND "${Python3_EXECUTABLE}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/sync.py" "$<TARGET_FILE:gemu>")
    add_test(NAME v3d.timing_stages COMMAND "${Python3_EXECUTABLE}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/stages.py" "$<TARGET_FILE:gemu>")
    add_test(NAME cli.batch_policy COMMAND "${Python3_EXECUTABLE}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/batch.py")
    add_test(NAME cli.pi_reference COMMAND "${Python3_EXECUTABLE}"
             "${PROJECT_SOURCE_DIR}/examples/p2/verify.py" "$<TARGET_FILE:gemu>" "${pi_trace}")
endif()

set(p23 "${PROJECT_SOURCE_DIR}/examples/p23")
add_test(NAME v3d.workgroups COMMAND trace_unit "${p23}/exchange.gemutrace"
         "${p23}/tickets.gemutrace" "${p23}/coords.gemutrace")
add_test(NAME cli.barriers COMMAND gemu diff "${p23}/exchange.gemutrace" --reverse --trace)
set_tests_properties(cli.barriers PROPERTIES PASS_REGULAR_EXPRESSION
    "group=2 wave=7 pc=31 barrier-release round=1")
add_test(NAME cli.atomic COMMAND gemu replay "${p23}/tickets.gemutrace" --trace)
set_tests_properties(cli.atomic PROPERTIES PASS_REGULAR_EXPRESSION
    "group=0 wave=0 lane=0 pc=16 word=.* atomic-old address=0x40000004 value=0xb")
add_test(NAME cli.grid COMMAND gemu v3d run "${v3d_dir}/lanes.bin" --local 15
         --groups 2:2:2 --reverse --uniform 0x1000 --shared 0x1000:15)
set_tests_properties(cli.grid PROPERTIES PASS_REGULAR_EXPRESSION "groups=8 waves=8 steps=88")
expect_error(grid "zero dispatch dimension" v3d run "${v3d_dir}/lanes.bin" --groups 2:0:1)
expect_error(extent "manual image binding" v3d run "${kernels}" --entry pair_add
             --extent 17:2:1 --size 17)
expect_error(shared "shared memory size" v3d run "${v3d_dir}/lanes.bin" --shared 0x4000:0)
if(GEMU_EWOKOS_IMAGE)
    add_test(NAME ewokos.probes COMMAND v3d_unit probes "${GEMU_EWOKOS_IMAGE}")
endif()
if(Python3_Interpreter_FOUND)
    add_test(NAME cli.waves_reference COMMAND "${Python3_EXECUTABLE}" -B "${p23}/verify.py"
             --gemu "$<TARGET_FILE:gemu>" "${p23}/exchange.gemutrace"
             "${p23}/tickets.gemutrace" "${p23}/coords.gemutrace")
    if(GEMU_EWOKOS_IMAGE)
        set(restored "${CMAKE_CURRENT_BINARY_DIR}/p23")
        add_test(NAME ewokos.restore COMMAND "${Python3_EXECUTABLE}" "${p23}/prepare.py"
                 "${restored}" "${GEMU_EWOKOS_IMAGE}")
        set_tests_properties(ewokos.restore PROPERTIES FIXTURES_SETUP pi_probes)
        add_test(NAME ewokos.pi_probes COMMAND "${Python3_EXECUTABLE}" -B "${p23}/verify.py"
                 --gemu "$<TARGET_FILE:gemu>" "${restored}/fence_probe.gemutrace"
                 "${restored}/atomic_hist.gemutrace")
        set_tests_properties(ewokos.pi_probes PROPERTIES FIXTURES_REQUIRED pi_probes)
    endif()
endif()
