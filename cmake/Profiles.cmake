# Optional named defaults, usable directly with CMake 3.31.6. Explicit -D settings
# always win; Options.cmake still rejects disabled prerequisites. A profile is
# fixed for one build directory so cached options cannot silently leak between it
# and another profile. Unprofiled manual configurations retain their old behavior.
set(LITRYN_PROFILE "" CACHE STRING "Named build defaults; empty selects manual configuration")
set(litryn_profiles core editing native release editor sanitizer
    typesetting-library linebreak-library lineflow-library reconstruct-library
    discretionary-library composition-library hyphenation-library liang-library)
set_property(CACHE LITRYN_PROFILE PROPERTY STRINGS "" ${litryn_profiles})
if(NOT LITRYN_PROFILE STREQUAL "" AND NOT LITRYN_PROFILE IN_LIST litryn_profiles)
    message(FATAL_ERROR "Unknown LITRYN_PROFILE: ${LITRYN_PROFILE}")
endif()
if(DEFINED LITRYN_CONFIGURED_PROFILE)
    if(NOT LITRYN_PROFILE STREQUAL LITRYN_CONFIGURED_PROFILE)
        message(FATAL_ERROR "Changing LITRYN_PROFILE requires a new build directory")
    endif()
elseif(NOT LITRYN_PROFILE STREQUAL "" AND EXISTS "${CMAKE_BINARY_DIR}/CMakeCache.txt")
    message(FATAL_ERROR "Selecting a profile for an existing manual build requires a new build directory")
endif()
set(LITRYN_CONFIGURED_PROFILE "${LITRYN_PROFILE}" CACHE INTERNAL "Original build profile")
if(LITRYN_PROFILE STREQUAL "")
    return()
endif()

# Every optional feature has an explicit profile default, including disabled
# providers and hosts. No dependency is downloaded or discovered by this file.
set(litryn_profile_features
    TEXT_DISPLAY EDITOR NATIVE_PUBLICATION LUAJIT RASTER_PNG
    TESTS EDITING TYPESETTING PARAGRAPH_OPTIMIZER HYPHENATION_LIANG HYPHENATION
    TRACKING GLYPH_GEOMETRY PAGINATION BLOCK_LAYOUT LINE_GEOMETRY MARGIN_PROTRUSION
    FONT_EXPANSION JUSTIFICATION LINE_COMPOSE LINE_DISCRETIONARY LINE_RECONSTRUCT
    LINEFLOW LINEBREAK HARFBUZZ_ADAPTER CLI LEX_DUMP PARSE_DUMP
    BENCHMARKS UNICODE_PROBE)
set(litryn_profile_enabled "")
set(litryn_profile_build_type Release)
set(litryn_profile_sanitizers OFF)
set(litryn_layout_features TYPESETTING LINEBREAK LINEFLOW LINE_RECONSTRUCT
    LINE_DISCRETIONARY LINE_COMPOSE JUSTIFICATION FONT_EXPANSION TRACKING
    MARGIN_PROTRUSION LINE_GEOMETRY BLOCK_LAYOUT PAGINATION GLYPH_GEOMETRY
    HYPHENATION PARAGRAPH_OPTIMIZER)
if(LITRYN_PROFILE MATCHES "^(native|release|editor|sanitizer)$")
    set(litryn_profile_enabled TESTS EDITING CLI TEXT_DISPLAY HYPHENATION_LIANG
        ${litryn_layout_features})
    if(LITRYN_PROFILE STREQUAL "native" OR LITRYN_PROFILE STREQUAL "sanitizer")
        set(litryn_profile_build_type Debug)
    endif()
    if(LITRYN_PROFILE STREQUAL "release")
        list(APPEND litryn_profile_enabled BENCHMARKS PARSE_DUMP UNICODE_PROBE)
    elseif(LITRYN_PROFILE STREQUAL "editor")
        list(APPEND litryn_profile_enabled LUAJIT HARFBUZZ_ADAPTER
            NATIVE_PUBLICATION EDITOR RASTER_PNG)
    elseif(LITRYN_PROFILE STREQUAL "sanitizer")
        # The PNG provider too, so that every image reader's fuzz (litryn.image_fuzz) and the
        # provider's own tests run instrumented.
        list(APPEND litryn_profile_enabled RASTER_PNG)
        set(litryn_profile_sanitizers ON)
    endif()
elseif(LITRYN_PROFILE STREQUAL "editing")
    set(litryn_profile_enabled EDITING)
elseif(LITRYN_PROFILE MATCHES "-library$")
    set(litryn_profile_enabled TYPESETTING)
    if(NOT LITRYN_PROFILE STREQUAL "typesetting-library")
        list(APPEND litryn_profile_enabled LINEBREAK)
    endif()
    if(LITRYN_PROFILE MATCHES "^(lineflow|reconstruct|discretionary)-library$")
        list(APPEND litryn_profile_enabled LINEFLOW)
    endif()
    if(LITRYN_PROFILE STREQUAL "reconstruct-library")
        list(APPEND litryn_profile_enabled LINE_RECONSTRUCT)
    elseif(LITRYN_PROFILE STREQUAL "discretionary-library")
        list(APPEND litryn_profile_enabled LINE_DISCRETIONARY)
    elseif(LITRYN_PROFILE STREQUAL "composition-library")
        set(litryn_profile_enabled ${litryn_layout_features})
    elseif(LITRYN_PROFILE MATCHES "^(hyphenation|liang)-library$")
        list(APPEND litryn_profile_enabled HYPHENATION)
        if(LITRYN_PROFILE STREQUAL "liang-library")
            list(APPEND litryn_profile_enabled HYPHENATION_LIANG)
        endif()
    endif()
endif()
foreach(feature IN LISTS litryn_profile_features)
    set(enabled OFF)
    if(feature IN_LIST litryn_profile_enabled)
        set(enabled ON)
    endif()
    set(LITRYN_BUILD_${feature} ${enabled} CACHE BOOL "Build ${feature}")
endforeach()
set(CMAKE_BUILD_TYPE "${litryn_profile_build_type}" CACHE STRING "Build configuration")
set(LITRYN_ENABLE_SANITIZERS ${litryn_profile_sanitizers} CACHE BOOL "Enable ASan/UBSan")
set(LITRYN_HARFBUZZ_PROVIDER vendored CACHE STRING "Exact HarfBuzz provider")
