if(NOT DEFINED PROGRAM OR NOT DEFINED EXPECTED)
    message(FATAL_ERROR "PROGRAM and EXPECTED are required")
endif()

set(program_arguments)
if(DEFINED ARGUMENT)
    list(APPEND program_arguments "${ARGUMENT}")
endif()

execute_process(
    COMMAND "${PROGRAM}" ${program_arguments}
    RESULT_VARIABLE result
    OUTPUT_VARIABLE standard_output
    ERROR_VARIABLE standard_error
)

if(NOT result EQUAL 64)
    message(FATAL_ERROR
        "${PROGRAM} returned ${result}; expected command-line usage status 64")
endif()

set(combined_output "${standard_output}${standard_error}")
string(FIND "${combined_output}" "${EXPECTED}" usage_position)
if(usage_position EQUAL -1)
    message(FATAL_ERROR
        "${PROGRAM} output did not contain '${EXPECTED}': ${combined_output}")
endif()
