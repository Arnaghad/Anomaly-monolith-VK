# Monolith-VK Toolchain and Common Definitions (Phase H0 / H1)

include_guard(GLOBAL)

# Keep C++17 initially to match upstream VS2022 .vcxproj baselines; PAL / H1 targets use C++23.
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Monolith-VK requires a 64-bit toolchain")
endif()

add_compile_definitions(
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
    _CRT_SECURE_NO_DEPRECATE
    _SILENCE_STDEXT_HASH_DEPRECATION_WARNINGS
    _SECURE_SCL=0
    XRAY_STATIC_BUILD
)

if(WIN32)
    add_compile_definitions(
        WIN32
        _WINDOWS
        _WIN32_WINNT=0x0601
        WINVER=0x0601
    )
endif()

if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_compile_definitions(DEBUG _DEBUG)
else()
    add_compile_definitions(NDEBUG)
endif()

option(XRAY_ENABLE_X86_64_V3 "Enable -march=x86-64-v3 (AVX2/FMA/BMI2) in non-Debug builds" ON)
option(XRAY_ENABLE_LTO "Enable Link-Time Optimization (-flto=auto) in non-Debug GCC builds" ON)

if(MINGW OR CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    # Keep __FILE__ in shipped assertions relative to the project, even in
    # out-of-tree builds. Do not expose the builder's checkout or home path.
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        add_compile_options(
            "$<$<COMPILE_LANGUAGE:C,CXX>:-ffile-prefix-map=${CMAKE_SOURCE_DIR}/=>"
            "$<$<COMPILE_LANGUAGE:C,CXX>:-ffile-prefix-map=${CMAKE_BINARY_DIR}/=build/>"
        )
    endif()
    if(XRAY_ENABLE_X86_64_V3 AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
        add_compile_options("$<$<AND:$<COMPILE_LANGUAGE:C,CXX>,$<NOT:$<CONFIG:Debug>>>:-march=x86-64-v3>")
        add_link_options("$<$<NOT:$<CONFIG:Debug>>:-march=x86-64-v3>")
        if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            # GCC PR 54412: Windows x64 SEH ABI guarantees 16-byte stack alignment and prevents
            # GCC from dynamically realigning the stack for 32-byte YMM spills (vmovdqa/vmovaps).
            add_compile_options("$<$<AND:$<COMPILE_LANGUAGE:C,CXX>,$<NOT:$<CONFIG:Debug>>>:-Wa,-muse-unaligned-vector-move>")
            add_link_options("$<$<NOT:$<CONFIG:Debug>>:-Wa,-muse-unaligned-vector-move>")
        endif()
    endif()
    if(XRAY_ENABLE_LTO AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        if(CMAKE_CXX_COMPILER_AR AND EXISTS "${CMAKE_CXX_COMPILER_AR}")
            set(CMAKE_AR "${CMAKE_CXX_COMPILER_AR}" CACHE FILEPATH "Archiver" FORCE)
        endif()
        if(CMAKE_CXX_COMPILER_RANLIB AND EXISTS "${CMAKE_CXX_COMPILER_RANLIB}")
            set(CMAKE_RANLIB "${CMAKE_CXX_COMPILER_RANLIB}" CACHE FILEPATH "Ranlib" FORCE)
        endif()
        add_compile_options("$<$<AND:$<COMPILE_LANGUAGE:C,CXX>,$<NOT:$<CONFIG:Debug>>>:-flto=auto>")
        add_link_options(
            "$<$<NOT:$<CONFIG:Debug>>:-flto=auto>"
            "$<$<NOT:$<CONFIG:Debug>>:-Wno-lto-type-mismatch>"
            "$<$<NOT:$<CONFIG:Debug>>:-Wno-odr>"
        )
    endif()
    if(WIN32)
        # GCC on Windows x64 defines __x86_64__ / _WIN64, while X-Ray checks _M_AMD64 / _M_X64 / _MT.
        add_compile_definitions(
            _M_AMD64=100
            _M_X64=100
            _MT=1
            MINGW_HAS_SECURE_API=1
        )
    else()
        add_compile_definitions(_MT=1)
        add_compile_options(-fPIC)
    endif()

    add_compile_options(
        -fno-strict-aliasing
        "$<$<NOT:$<CONFIG:Debug>>:-fno-delete-null-pointer-checks>"
        -Wno-unknown-pragmas
        -Wno-unused-parameter
        -Wno-unused-variable
        -Wno-unused-but-set-variable
        -Wno-sign-compare
        -Wno-reorder
        -Wno-write-strings
        -Wno-missing-field-initializers
        -Wno-cast-function-type
        -Wno-class-memaccess
        -Wno-deprecated-declarations
        -Wno-attributes
        -Wno-parentheses
        -Wno-switch
        -Wno-format
        -Wno-comment
        -Wno-multichar
    )
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        add_compile_options(
            "$<$<COMPILE_LANGUAGE:CXX>:-fno-operator-names>"
            "$<$<COMPILE_LANGUAGE:CXX>:-Wno-template-body>"
            "$<$<COMPILE_LANGUAGE:CXX>:-Wno-changes-meaning>"
            "$<$<COMPILE_LANGUAGE:CXX>:-Wno-conversion-null>"
            "$<$<COMPILE_LANGUAGE:CXX>:-Wno-non-template-friend>"
            "$<$<COMPILE_LANGUAGE:CXX>:-fpermissive>"
        )
        if(WIN32)
            add_link_options(-static-libgcc -static-libstdc++)
        endif()
    endif()
endif()
