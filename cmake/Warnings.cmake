function(litryn_configure_target target)
    set(litryn_is_test OFF)
    if(target MATCHES "(tests|_bench|_fuzzer|_conformance|_stack_limit|_stack_probe)$")
        set(litryn_is_test ON)
    endif()
    set_target_properties(${target} PROPERTIES
        C_STANDARD 17 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX)
    elseif(CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Werror -Wconversion -Wsign-conversion
            -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wcast-align
            -Wwrite-strings -Wformat=2 -Wundef -Wvla)
        # Stack frames have a budget (docs/VALIDATION.md "Stack"): the smallest stack the engine
        # runs on is 1 MiB (a Windows program's main thread), so a production frame stays within
        # 32 KiB; a test's fixtures may take half of a test's 1 MiB. It binds the optimized builds
        # the engine ships as; unoptimized and sanitizer frames are larger and are not shipped.
        if(litryn_is_test)
            set(litryn_frame_budget 524288)
        else()
            set(litryn_frame_budget 32768)
        endif()
        if(NOT LITRYN_ENABLE_SANITIZERS)
            set(litryn_optimized "$<CONFIG:Release,RelWithDebInfo,MinSizeRel>")
            target_compile_options(${target} PRIVATE
                "$<${litryn_optimized}:-Wframe-larger-than=${litryn_frame_budget}>")
            if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
                target_compile_options(${target} PRIVATE
                    "$<${litryn_optimized}:-Wstack-usage=${litryn_frame_budget}>")
            endif()
        endif()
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
        # AddressSanitizer gives each local of a frame a place of its own, those of a function
        # inlined in it too: a program that runs its cases one by one would hold all of theirs at
        # once (docs/VALIDATION.md "Stack").
        if(litryn_is_test)
            target_compile_options(${target} PRIVATE -fno-inline)
        endif()
        # Static archives have no link step; consumers need the sanitizer runtime.
        target_link_options(${target} PUBLIC -fsanitize=address,undefined)
    endif()
endfunction()
