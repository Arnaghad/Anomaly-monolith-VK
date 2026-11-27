add_library(xrAPI STATIC
    stdafx.cpp
    xrAPI.cpp
)

target_include_directories(xrAPI PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${MONOLITH_SRC_ROOT}"
    "${MONOLITH_SRC_ROOT}/Include"
)

target_compile_definitions(xrAPI PRIVATE XRAPI_EXPORTS)

target_link_libraries(xrAPI PUBLIC xrCore)
