# Monolith-VK Toolchain and Common Definitions (Phase H0)

include_guard(GLOBAL)

# Keep C++17 initially to match upstream VS2022 .vcxproj baselines; H1+ will raise to C++23/26.
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Monolith-VK requires a 64-bit toolchain")
endif()

add_compile_definitions(
    WIN32
    _WINDOWS
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
    _CRT_SECURE_NO_DEPRECATE
    _SILENCE_STDEXT_HASH_DEPRECATION_WARNINGS
    _SECURE_SCL=0
    XRAY_STATIC_BUILD
)

if(WIN32)
    add_compile_definitions(_WIN32_WINNT=0x0601 WINVER=0x0601)
endif()

if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_compile_definitions(DEBUG _DEBUG)
else()
    add_compile_definitions(NDEBUG)
endif()

if(MINGW OR CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    # GCC on Windows x64 defines __x86_64__ / _WIN64, while X-Ray checks _M_AMD64 / _M_X64 / _MT.
    add_compile_definitions(
        _M_AMD64=100
        _M_X64=100
        _MT=1
        MINGW_HAS_SECURE_API=1
    )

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
        add_link_options(-static-libgcc -static-libstdc++)
    endif()
endif()
