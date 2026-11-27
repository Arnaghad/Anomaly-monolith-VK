add_library(cximage STATIC
    ximacfg.cpp
    ximaenc.cpp
    ximaexif.cpp
    xImage.cpp
    ximainfo.cpp
    ximaint.cpp
    ximajpg.cpp
    ximalpha.cpp
    ximalyr.cpp
    ximapal.cpp
    ximasel.cpp
    ximath.cpp
    xmemfile.cpp
)

target_include_directories(cximage PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${MONOLITH_SRC_ROOT}"
    "${MONOLITH_SDK_ROOT}/include"
)

target_compile_definitions(cximage PRIVATE CXIMAGE_BUILD)
if(MSVC)
    target_compile_definitions(cximage PRIVATE JAS_WIN_MSVC_BUILD)
endif()

target_link_libraries(cximage PUBLIC
    xrCore
    "${JPEG_LIBRARY}"
)
