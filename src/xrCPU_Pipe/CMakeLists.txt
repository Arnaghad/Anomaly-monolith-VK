add_library(xrCPU_Pipe STATIC
    PLC.cpp
    StdAfx.cpp
    ttapi.cpp
    xrCPU_Pipe.cpp
    xrSkin2W.cpp
    xrSkin2W_SSE.cpp
    xrSkin2W_thread.cpp
)

target_include_directories(xrCPU_Pipe PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${MONOLITH_SRC_ROOT}"
    "${MONOLITH_SDK_ROOT}/include"
)

target_compile_definitions(xrCPU_Pipe PRIVATE XRCPU_PIPE_EXPORTS)

target_link_libraries(xrCPU_Pipe PUBLIC xrCore)
