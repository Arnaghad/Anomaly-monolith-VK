# Resolve the host MinGW package before CMake has populated its system prefixes.
# An explicit toolchain takes priority, including during nested try_compile calls.
if(DEFINED ENV{XRAY_MINGW_TOOLCHAIN} AND NOT "$ENV{XRAY_MINGW_TOOLCHAIN}" STREQUAL "")
    set(_mingw_toolchain "$ENV{XRAY_MINGW_TOOLCHAIN}")
else()
    find_file(_mingw_toolchain NAMES toolchain-mingw64.cmake
        HINTS ENV PATH PATH_SUFFIXES ../share/mingw
        NO_CMAKE_FIND_ROOT_PATH REQUIRED)
endif()
include("${_mingw_toolchain}")
