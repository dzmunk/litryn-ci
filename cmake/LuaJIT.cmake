# Both backends expose the Lua 5.1 C API to the same bounded adapter.
set(LITRYN_LUA_PROVIDER luajit CACHE STRING "Lua runtime: luajit or lua51")
set_property(CACHE LITRYN_LUA_PROVIDER PROPERTY STRINGS luajit lua51)
if(LITRYN_LUA_PROVIDER STREQUAL "lua51")
    include(cmake/Lua51.cmake)
    return()
elseif(NOT LITRYN_LUA_PROVIDER STREQUAL "luajit")
    message(FATAL_ERROR "Unknown LITRYN_LUA_PROVIDER")
endif()
# Optional native adapter. No discovery or upstream build occurs when disabled.
if(CMAKE_CONFIGURATION_TYPES)
    message(FATAL_ERROR "LuaJIT requires an isolated single-configuration build directory")
endif()
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR
   NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$" OR
   NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR CMAKE_CROSSCOMPILING OR
   NOT CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang)$")
    message(FATAL_ERROR "LITRYN_BUILD_LUAJIT supports native Linux x86-64 GCC/Clang with GC64 only; browser/cross/other targets are not admitted")
endif()
find_program(LITRYN_LUAJIT_MAKE NAMES gmake make)
if(NOT LITRYN_LUAJIT_MAKE)
    message(FATAL_ERROR "LITRYN_BUILD_LUAJIT requires GNU make for the pinned upstream build")
endif()
set(litryn_luajit_source "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/luajit")
set(litryn_luajit_build "${CMAKE_CURRENT_BINARY_DIR}/luajit-upstream")
file(GLOB_RECURSE litryn_luajit_inputs CONFIGURE_DEPENDS "${litryn_luajit_source}/*")
# The pin's state-creation OOM uses direct assembly unwinding. NO_UNWIND
# selects the upstream frame layout that saves all callee-saved registers,
# including r12/r13. No foreign exceptions may cross this private C boundary.
set(litryn_luajit_flags
    "-DLUAJIT_DISABLE_FFI -DLUAJIT_USE_SYSMALLOC -DLUAJIT_NO_UNWIND -ffp-contract=off")
# Target C must notify ASan before the noreturn internal-unwind assembly entries,
# including lj_err_mem's direct state-initialization OOM path. Host generators
# remain unsanitized; the project consumer supplies the final sanitizer link.
set(litryn_luajit_target_flags "")
if(LITRYN_ENABLE_SANITIZERS)
    set(litryn_luajit_target_flags "-fsanitize=address")
endif()
# Upstream make does not track command-line flag changes. A changed configuration
# must recopy/clean/rebuild the archive even with a timestamp-based CMake generator.
set(litryn_luajit_configuration "${CMAKE_CURRENT_BINARY_DIR}/luajit-configuration.txt")
file(GENERATE OUTPUT "${litryn_luajit_configuration}" CONTENT
    "compiler=${CMAKE_C_COMPILER}\nversion=${CMAKE_C_COMPILER_VERSION}\nconfiguration=$<CONFIG>\nflags=${litryn_luajit_flags}\ntarget=${litryn_luajit_target_flags}\n")

add_custom_command(OUTPUT "${litryn_luajit_build}/src/libluajit.a" "${litryn_luajit_build}/src/luajit.h"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${litryn_luajit_source}" "${litryn_luajit_build}"
    COMMAND ${LITRYN_LUAJIT_MAKE} -C "${litryn_luajit_build}/src" clean
    COMMAND ${LITRYN_LUAJIT_MAKE} -C "${litryn_luajit_build}/src"
        "CC=${CMAKE_C_COMPILER}" "HOST_CC=${CMAKE_C_COMPILER}"
        "BUILDMODE=static" "XCFLAGS=${litryn_luajit_flags}"
        "CFLAGS=" "LDFLAGS=" "TARGET_CFLAGS=${litryn_luajit_target_flags}" "HOST_CFLAGS="
        "HOST_LDFLAGS=" "TARGET_LDFLAGS=" "TARGET_SHLDFLAGS=" "TARGET_FLAGS=" "CROSS="
        "CCOPT=$<IF:$<CONFIG:Debug>,-O0,-O2> -fomit-frame-pointer" "CCDEBUG=-g" libluajit.a
    DEPENDS ${litryn_luajit_inputs} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/LuaJIT.cmake"
        "${litryn_luajit_configuration}"
    VERBATIM)
add_custom_target(litryn_luajit_upstream DEPENDS "${litryn_luajit_build}/src/libluajit.a" "${litryn_luajit_build}/src/luajit.h")
add_library(litryn_luajit_vm STATIC IMPORTED)
set_target_properties(litryn_luajit_vm PROPERTIES IMPORTED_LOCATION "${litryn_luajit_build}/src/libluajit.a")
add_library(litryn_luajit STATIC src/luajit.c src/lua_language.c src/document_evaluate.c src/document_preview.c)
add_library(litryn::luajit ALIAS litryn_luajit)
add_dependencies(litryn_luajit litryn_luajit_upstream)
target_include_directories(litryn_luajit SYSTEM PRIVATE "${litryn_luajit_build}/src")
target_compile_definitions(litryn_luajit PRIVATE LUAJIT_DISABLE_FFI LUAJIT_USE_SYSMALLOC LUAJIT_NO_UNWIND)
target_link_libraries(litryn_luajit PUBLIC litryn::core PRIVATE litryn_luajit_vm m ${CMAKE_DL_LIBS})
litryn_configure_target(litryn_luajit)
