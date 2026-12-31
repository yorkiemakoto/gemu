execute_process(COMMAND "${CLI}" ${ARGS}
                RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 10)
if(NOT "${result}" STREQUAL "1" OR NOT err MATCHES "${EXPECTED}" OR out MATCHES "PASS")
    message(FATAL_ERROR "Expected failure /${EXPECTED}/, got ${result} ${out} ${err}")
endif()
