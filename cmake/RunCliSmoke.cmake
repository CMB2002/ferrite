# Runs ferrite-cli against a scripted session and checks for expected output.
execute_process(
    COMMAND ${CLI}
    INPUT_FILE ${INPUT}
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    RESULT_VARIABLE rc)

if(NOT rc EQUAL 0)
    message(FATAL_ERROR "ferrite-cli exited with ${rc}\n${err}")
endif()

foreach(expected "TRADE     maker=1 taker=3" "CANCELLED id=2" "spread=")
    string(FIND "${out}" "${expected}" pos)
    if(pos EQUAL -1)
        message(FATAL_ERROR "expected '${expected}' in output:\n${out}")
    endif()
endforeach()
