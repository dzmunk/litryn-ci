# The inspection reader's interface version from its one source, cli/inspection_abi.h, as
# litryn_inspection_abi. Read by the reader's asset step (wasm/inspection) and by the page's
# geometry adapter (EditorHost.cmake), so neither can name another.
# Normalized: another configure dependency names the same file, and the generator refuses one
# file named twice.
cmake_path(SET litryn_inspection_abi_header NORMALIZE
    "${CMAKE_CURRENT_LIST_DIR}/../cli/inspection_abi.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${litryn_inspection_abi_header}")
file(STRINGS "${litryn_inspection_abi_header}" litryn_inspection_abi
    REGEX "^#define LITRYN_INSPECTION_ABI [0-9]+$")
string(REGEX REPLACE "^#define LITRYN_INSPECTION_ABI ([0-9]+)$" "\\1" litryn_inspection_abi
    "${litryn_inspection_abi}")
if(NOT litryn_inspection_abi MATCHES "^[0-9]+$")
    message(FATAL_ERROR "No LITRYN_INSPECTION_ABI in ${litryn_inspection_abi_header}")
endif()
