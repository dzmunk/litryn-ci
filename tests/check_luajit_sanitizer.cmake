# Faults are isolated from positive execution. A crash or internal ASan assertion
# is not evidence that the intended memory-error detector remains effective.
foreach(mode stack after-recovery heap)
    execute_process(COMMAND "${EXECUTABLE}" "--negative-${mode}"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 15)
    if(mode STREQUAL "heap")
        set(category "heap-use-after-free")
    else()
        set(category "stack-buffer-overflow")
    endif()
    if(NOT result MATCHES "^[1-9][0-9]*$" OR NOT "${error}" MATCHES "ERROR: AddressSanitizer: ${category}" OR
       "${error}" MATCHES "CHECK failed|check failed|DEADLYSIGNAL")
        message(FATAL_ERROR "${mode}: expected ${category}, exit=${result}\n${output}\n${error}")
    endif()
    message(STATUS "PASS sanitizer detection ${mode}: ${category}, exit=${result}")
endforeach()
