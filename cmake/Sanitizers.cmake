function(ferrite_enable_sanitizers target)
    if(NOT FERRITE_SANITIZER OR MSVC)
        return()
    endif()

    string(REPLACE "+" "," flags "${FERRITE_SANITIZER}")
    if(flags MATCHES "thread" AND flags MATCHES "address")
        message(FATAL_ERROR "ThreadSanitizer cannot be combined with AddressSanitizer")
    endif()

    target_compile_options(${target} PRIVATE -fsanitize=${flags} -fno-omit-frame-pointer -fno-sanitize-recover=all)
    target_link_options(${target} PRIVATE -fsanitize=${flags})
endfunction()
