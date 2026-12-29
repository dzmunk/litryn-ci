# The frame budget's negative control (docs/VALIDATION.md "Stack"): with the options a production
# library compiles with, a frame over the budget fails to compile and one within it compiles.
# -DCOMPILER= -DOPTIONS=(|-separated) -DSOURCE= -DOUTPUT=
string(REPLACE "|" ";" options "${OPTIONS}")
foreach(case IN ITEMS within over)
    set(define)
    if(case STREQUAL "over")
        set(define -DLITRYN_FRAME_OVER)
    endif()
    execute_process(COMMAND "${COMPILER}" ${options} -std=c17 ${define} -c "${SOURCE}" -o "${OUTPUT}"
                    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(case STREQUAL "within" AND NOT status EQUAL 0)
        message(FATAL_ERROR "a frame within the budget failed to compile:\n${err}")
    endif()
    if(case STREQUAL "over" AND status EQUAL 0)
        message(FATAL_ERROR "a frame over the budget compiled; the budget is not enforced")
    endif()
    if(case STREQUAL "over" AND NOT err MATCHES "frame-larger-than")
        message(FATAL_ERROR "a frame over the budget failed for another reason:\n${err}")
    endif()
endforeach()
message(STATUS "a frame over the budget fails to compile; one within it compiles")
