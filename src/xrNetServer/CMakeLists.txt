add_library(xrNetServer STATIC
    ip_filter.cpp
    NET_AuthCheck.cpp
    NET_Client.cpp
    NET_Common.cpp
    NET_Compressor.cpp
    NET_Log.cpp
    NET_Server.cpp
    stdafx.cpp
)

target_include_directories(xrNetServer PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${MONOLITH_SRC_ROOT}"
    "${MONOLITH_SDK_ROOT}/include"
)

target_compile_definitions(xrNetServer PRIVATE XR_NETSERVER_EXPORTS)

target_link_libraries(xrNetServer PUBLIC
    xrCore
    $<$<PLATFORM_ID:Windows>:ws2_32>
    $<$<PLATFORM_ID:Windows>:ole32>
)
if(NOT WIN32)
    target_sources(xrNetServer PRIVATE NET_Loopback.cpp)
endif()
