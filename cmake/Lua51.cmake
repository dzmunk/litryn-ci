# Pinned upstream sources; no discovery/download or standard libraries opened.
set(litryn_luajit_build "${CMAKE_CURRENT_SOURCE_DIR}/dependencies/lua-5.1.5")
set(lua51_core lapi lcode ldebug ldo ldump lfunc lgc llex lmem lobject lopcodes
    lparser lstate lstring ltable ltm lundump lvm lzio)
set(lua51_sources "")
foreach(name IN LISTS lua51_core)
    list(APPEND lua51_sources "${litryn_luajit_build}/src/${name}.c")
endforeach()
add_library(litryn_luajit_vm STATIC ${lua51_sources})
# Supported upstream configuration hook; checked conversions avoid undefined
# float-to-integer casts for large/nonfinite table keys without source patches.
target_compile_definitions(litryn_luajit_vm PRIVATE
    LUA_USER_H="${CMAKE_CURRENT_SOURCE_DIR}/src/lua51_config.h")
# Instrument upstream too, without applying project warning policy to it.
if(LITRYN_ENABLE_SANITIZERS)
    target_compile_options(litryn_luajit_vm PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(litryn_luajit_vm INTERFACE -fsanitize=address,undefined)
endif()
add_library(litryn_luajit STATIC src/luajit.c src/lua_language.c src/document_evaluate.c src/document_preview.c)
add_library(litryn::luajit ALIAS litryn_luajit)
target_include_directories(litryn_luajit SYSTEM PRIVATE "${litryn_luajit_build}/src")
target_compile_definitions(litryn_luajit PUBLIC LITRYN_LUA51=1)
target_link_libraries(litryn_luajit PUBLIC litryn::core PRIVATE litryn_luajit_vm m)
litryn_configure_target(litryn_luajit)
