cmake_minimum_required(VERSION 3.31.6)
project(litryn_native_inspection_wasm LANGUAGES C)
if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "The inspection bridge requires Emscripten")
endif()
set(root "${CMAKE_CURRENT_LIST_DIR}/../..")
include("${root}/cmake/InspectionAbi.cmake")
add_executable(litryn_inspection
    "${root}/app/inspection_wasm.c"
    "${root}/src/native_edit.c" "${root}/src/native_edit_order.c" "${root}/src/native_inspection.c" "${root}/src/native_inspection_packet.c"
    "${root}/src/native_packet_reader.c"
    "${root}/src/native_pointer.c"
    "${root}/src/page_box.c" "${root}/src/page_line_boxes.c" "${root}/src/allocator.c" "${root}/src/vector.c")
target_include_directories(litryn_inspection PRIVATE "${root}/src" "${root}/include")
set_target_properties(litryn_inspection PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED YES C_EXTENSIONS NO SUFFIX ".mjs")
target_compile_options(litryn_inspection PRIVATE -ffp-contract=off -Wall -Wextra -Wpedantic -Werror -Wconversion -Wsign-conversion -Wshadow -Wvla)
target_link_options(litryn_inspection PRIVATE --no-entry
    "-sMODULARIZE=1" "-sEXPORT_ES6=1" "-sENVIRONMENT=web,node"
    "-sFILESYSTEM=0" "-sDYNAMIC_EXECUTION=0"
    "-sALLOW_MEMORY_GROWTH=1" "-sMAXIMUM_MEMORY=4GB"
    "-sSTACK_SIZE=1048576" "-sABORTING_MALLOC=0"
    "-sEXPORTED_FUNCTIONS=_malloc,_free" "-sEXPORTED_RUNTIME_METHODS=HEAPU8")
add_custom_command(TARGET litryn_inspection POST_BUILD
    COMMAND "${CMAKE_COMMAND}" "-DROOT=${CMAKE_CURRENT_BINARY_DIR}" "-DABI=${litryn_inspection_abi}"
        -P "${CMAKE_CURRENT_LIST_DIR}/assets.cmake" VERBATIM)
