function(litryn_configure_target target)
    set_target_properties(${target} PROPERTIES
        C_STANDARD 17 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX)
    elseif(CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wconversion -Wsign-conversion
            -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wcast-align
            -Wwrite-strings -Wformat=2 -Wundef -Wvla)
    endif()
    # Native-sized test fixtures need the same explicit Wasm stack already used
    # by the layout tests. This configures the harness, not engine resource quotas.
    if(EMSCRIPTEN AND target MATCHES "^litryn_.*tests$")
        target_link_options(${target} PRIVATE "-sENVIRONMENT=node" "-sEXIT_RUNTIME=1"
            "-sALLOW_MEMORY_GROWTH=1" "-sSTACK_SIZE=2097152")
    endif()
    if(LITRYN_ENABLE_SANITIZERS)
        target_compile_options(${target} PRIVATE
            -fsanitize=address,undefined -fno-omit-frame-pointer)
        # Static archives have no link step; consumers need the sanitizer runtime.
        target_link_options(${target} PUBLIC -fsanitize=address,undefined)
    endif()
endfunction()
