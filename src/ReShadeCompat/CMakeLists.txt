add_library(ReShadeCompat STATIC
    addon.cpp
    stdafx.cpp
)

target_include_directories(ReShadeCompat PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${MONOLITH_SRC_ROOT}"
    "${MONOLITH_SRC_ROOT}/3rd party"
    "${MONOLITH_SDK_ROOT}/include"
)

target_compile_definitions(ReShadeCompat PRIVATE
    PURE_ALLOC
    XRCORE_EXPORTS
)

target_link_libraries(ReShadeCompat PUBLIC
    xrCore
    d3d11
    dxgi
)
