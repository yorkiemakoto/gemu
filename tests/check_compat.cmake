function(compare_cli expected)
    execute_process(COMMAND "${CLI}" ${ARGN} RESULT_VARIABLE result
                    OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 10)
    execute_process(COMMAND "${LEGACY}" ${ARGN} RESULT_VARIABLE old_result
                    OUTPUT_VARIABLE old_out ERROR_VARIABLE old_err TIMEOUT 10)
    if(NOT result STREQUAL expected OR NOT old_result STREQUAL expected
       OR NOT out STREQUAL old_out OR NOT err STREQUAL old_err)
        message(FATAL_ERROR "CLI mismatch for ${ARGN}\n"
                "gemu (${result}): ${out}${err}\n"
                "gpuemu (${old_result}): ${old_out}${old_err}")
    endif()
endfunction()

compare_cli(0 --help)
compare_cli(0 v3d --help)
compare_cli(0 backends --json)
compare_cli(0 run --help)
compare_cli(0 run examples/compute/kernels.ptx --backend ptx --entry choose --check choose --json)
compare_cli(0 run examples/reduce_sum)
compare_cli(0 v3d run examples/v3d/kernels.v3d --entry chunk_sum --check sum)
compare_cli(0 v3d disasm examples/v3d/lanes.bin)
compare_cli(1 run examples/vector_add --max-steps 1)
