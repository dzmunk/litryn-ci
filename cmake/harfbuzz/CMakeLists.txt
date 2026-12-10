# Litryn-owned integration scope. Upstream directory/compiler options cannot leak
# back into Litryn; no generated amalgamation, host package, or network is used.
set(BUILD_SHARED_LIBS OFF)
set(BUILD_FRAMEWORK OFF)
set(SKIP_INSTALL_ALL ON)
set(CMAKE_DISABLE_FIND_PACKAGE_Python3 TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_PkgConfig TRUE)
foreach(feature CAIRO FREETYPE GRAPHITE2 GLIB ICU CORETEXT UNISCRIBE GDI DIRECTWRITE GOBJECT INTROSPECTION)
    set(HB_HAVE_${feature} OFF)
endforeach()
foreach(feature UTILS SUBSET RASTER VECTOR GPU)
    set(HB_BUILD_${feature} OFF)
endforeach()
set(HB_BUILD_GPU_DEMO OFF CACHE STRING "Litryn builds the shaping library only" FORCE)
# HarfBuzz's CMake frontend defines no upstream test/doc/benchmark targets.
# It auto-enables FreeType when a parent target has this name, despite its option.
if(TARGET freetype)
    message(FATAL_ERROR "Litryn's minimal vendored HarfBuzz build requires isolation from a parent freetype target")
endif()
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../dependencies/harfbuzz"
                 "${CMAKE_CURRENT_BINARY_DIR}/upstream" EXCLUDE_FROM_ALL)
set_property(TARGET harfbuzz PROPERTY POSITION_INDEPENDENT_CODE ON)
# Treat upstream includes as system headers for Litryn's strict C diagnostics.
get_target_property(hb_includes harfbuzz INTERFACE_INCLUDE_DIRECTORIES)
set_property(TARGET harfbuzz PROPERTY INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${hb_includes}")
if(LITRYN_ENABLE_SANITIZERS AND NOT MSVC)
    target_compile_options(harfbuzz PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(harfbuzz INTERFACE -fsanitize=address,undefined)
endif()
add_library(litryn_harfbuzz_dependency INTERFACE)
target_link_libraries(litryn_harfbuzz_dependency INTERFACE harfbuzz)
