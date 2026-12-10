# Optional audited PNG provider. No upstream configure, download, CPU-specific
# dispatch or project warning settings enter these targets. The unmodified PNG
# configuration retains upstream stdio APIs; the bounded adapter uses callbacks.
set(litryn_png_root "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/png")
add_library(litryn_zlib_dependency STATIC
    ${litryn_png_root}/zlib/adler32.c
    ${litryn_png_root}/zlib/crc32.c ${litryn_png_root}/zlib/deflate.c
    ${litryn_png_root}/zlib/inffast.c
    ${litryn_png_root}/zlib/inflate.c ${litryn_png_root}/zlib/inftrees.c
    ${litryn_png_root}/zlib/trees.c
    ${litryn_png_root}/zlib/zutil.c)
target_include_directories(litryn_zlib_dependency SYSTEM PUBLIC "${litryn_png_root}/zlib")
target_compile_definitions(litryn_zlib_dependency PUBLIC Z_SOLO)
configure_file("${litryn_png_root}/libpng/scripts/pnglibconf.h.prebuilt"
    "${CMAKE_CURRENT_BINARY_DIR}/png-config/pnglibconf.h" COPYONLY)
add_library(litryn_png_dependency STATIC
    ${litryn_png_root}/libpng/png.c ${litryn_png_root}/libpng/pngerror.c
    ${litryn_png_root}/libpng/pngget.c ${litryn_png_root}/libpng/pngmem.c
    ${litryn_png_root}/libpng/pngpread.c ${litryn_png_root}/libpng/pngread.c
    ${litryn_png_root}/libpng/pngrio.c ${litryn_png_root}/libpng/pngrtran.c
    ${litryn_png_root}/libpng/pngrutil.c ${litryn_png_root}/libpng/pngset.c
    ${litryn_png_root}/libpng/pngtrans.c ${litryn_png_root}/libpng/pngwio.c
    ${litryn_png_root}/libpng/pngwrite.c ${litryn_png_root}/libpng/pngwtran.c
    ${litryn_png_root}/libpng/pngwutil.c)
target_include_directories(litryn_png_dependency SYSTEM PUBLIC
    "${litryn_png_root}/libpng" "${CMAKE_CURRENT_BINARY_DIR}/png-config")
target_compile_definitions(litryn_png_dependency PRIVATE
    PNG_ARM_NEON_OPT=0 PNG_INTEL_SSE_OPT=0 PNG_POWERPC_VSX_OPT=0
    PNG_MIPS_MSA_OPT=0 PNG_MIPS_MMI_OPT=0 PNG_LOONGARCH_LSX_OPT=0 PNG_RISCV_RVV_OPT=0)
target_link_libraries(litryn_png_dependency PUBLIC litryn_zlib_dependency)
if(NOT MSVC)
    target_link_libraries(litryn_png_dependency PUBLIC m)
endif()
foreach(target litryn_zlib_dependency litryn_png_dependency)
    set_target_properties(${target} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
    if(LITRYN_ENABLE_SANITIZERS)
        target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(${target} PUBLIC -fsanitize=address,undefined)
    endif()
endforeach()
