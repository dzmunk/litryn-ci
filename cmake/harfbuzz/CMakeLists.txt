# Litryn-owned integration scope. Upstream directory/compiler options cannot leak
# back into Litryn; no generated amalgamation, host package, or network is used.
set(BUILD_SHARED_LIBS OFF)
set(BUILD_FRAMEWORK OFF)
set(SKIP_INSTALL_ALL ON)
set(CMAKE_DISABLE_FIND_PACKAGE_Python3 TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_PkgConfig TRUE)
# On Windows its own locks are Windows' (hb-mutex.hh), so a program needs no POSIX threads library.
if(WIN32)
    set(CMAKE_DISABLE_FIND_PACKAGE_Threads TRUE)
endif()
foreach(feature CAIRO FREETYPE GRAPHITE2 GLIB ICU CORETEXT UNISCRIBE GDI DIRECTWRITE GOBJECT INTROSPECTION)
    set(HB_HAVE_${feature} OFF)
endforeach()
foreach(feature UTILS RASTER VECTOR GPU)
    set(HB_BUILD_${feature} OFF)
endforeach()
# The subsetter writes the PDF's embedded fonts (OUTPUT "PDF fonts"); nothing else of it is used.
set(HB_BUILD_SUBSET ON)
set(HB_BUILD_GPU_DEMO OFF CACHE STRING "Litryn builds the shaping and subsetting libraries only" FORCE)
# HarfBuzz's CMake frontend defines no upstream test/doc/benchmark targets.
# It auto-enables FreeType when a parent target has this name, despite its option.
if(TARGET freetype)
    message(FATAL_ERROR "Litryn's minimal vendored HarfBuzz build requires isolation from a parent freetype target")
endif()
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../dependencies/harfbuzz"
                 "${CMAKE_CURRENT_BINARY_DIR}/upstream" EXCLUDE_FROM_ALL)
set_property(TARGET harfbuzz harfbuzz-subset PROPERTY POSITION_INDEPENDENT_CODE ON)
# HarfBuzz allows a run 4,096 operations for each character, so that no font keeps it busy for ever,
# and counts them in an int: from 524,288 characters on the allowance was negative and the run was
# refused. There it is as many as an int holds. `len` is the run's length where hb-buffer.cc, alone,
# reads the factor.
target_compile_definitions(harfbuzz PRIVATE
                           "HB_BUFFER_MAX_OPS_FACTOR=(len < 524288u ? 4096u : 0x7fffffffu / len)")
# Treat upstream includes as system headers for Litryn's strict C diagnostics.
get_target_property(hb_includes harfbuzz INTERFACE_INCLUDE_DIRECTORIES)
set_property(TARGET harfbuzz harfbuzz-subset PROPERTY INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${hb_includes}")
if(LITRYN_ENABLE_SANITIZERS AND NOT MSVC)
    foreach(upstream harfbuzz harfbuzz-subset)
        target_compile_options(${upstream} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(${upstream} INTERFACE -fsanitize=address,undefined)
    endforeach()
endif()
add_library(litryn_harfbuzz_dependency INTERFACE)
target_link_libraries(litryn_harfbuzz_dependency INTERFACE harfbuzz)
add_library(litryn_harfbuzz_subset_dependency INTERFACE)
target_link_libraries(litryn_harfbuzz_subset_dependency INTERFACE harfbuzz-subset harfbuzz)
