function(krc_apply_sanitizers target)
    if(NOT KRC_SANITIZE)
        return()
    endif()
    if(MSVC)
        message(FATAL_ERROR
            "KRC_SANITIZE is supported on GCC/Clang only (use the Linux sanitize preset; "
            "the Windows dev host has no x64 MSVC ASan runtime and MSVC has no UBSan; "
            "see docs/sanitizer-platform-gap.md)")
    endif()
    target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer -g)
    target_link_options(${target} PRIVATE -fsanitize=address,undefined)
endfunction()
