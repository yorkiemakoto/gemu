function(check_help)
    execute_process(COMMAND "${CLI}" ${ARGN} --help RESULT_VARIABLE result
                    OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 10)
    if(NOT "${result}" STREQUAL "0" OR NOT "${err}" STREQUAL "")
        message(FATAL_ERROR "Help failed with ${result}: ${err}")
    endif()
    set(required "gemu v3d run" "gemu v3d disasm" "--size" "--max-steps"
        "--profile" "--line-size" "--events" "--timing" "--timing-repeat" "--timing-set" "--timing-sync"
        "--timing-phase")
    if(ARGC)
        list(APPEND required "--entry" "--check" "--arg" "--buffer" "--uniform"
             "--single" "--hex" "--trace" "--groups" "--local" "--extent" "--shared" "--reverse")
    else()
        list(APPEND required "gemu run" "gemu backends" "--backend" "gemu run --help" "gemu v3d --help" "gemu replay" "gemu diff" "--dump" "--trace" "--reverse")
    endif()
    foreach(term IN LISTS required)
        if(NOT out MATCHES "${term}")
            message(FATAL_ERROR "Missing '${term}' in help output:\n${out}")
        endif()
    endforeach()
endfunction()

check_help()
check_help(v3d)
