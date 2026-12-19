add_library(imgui STATIC
    imgui.cpp
    imgui_custom.cpp
    imgui_demo.cpp
    imgui_draw.cpp
    imgui_tables.cpp
    imgui_widgets.cpp
)

target_include_directories(imgui PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

if(WIN32 AND NOT XRAY_BUILD_WINDOWS_R5_ONLY)
    add_library(imgui_dx9 STATIC
        backends/imgui_impl_dx9.cpp
    )
    target_link_libraries(imgui_dx9 PUBLIC imgui PRIVATE d3d9)

    add_library(imgui_dx10 STATIC
        backends/imgui_impl_dx10.cpp
    )
    target_link_libraries(imgui_dx10 PUBLIC imgui PRIVATE d3d10 d3dcompiler)

    add_library(imgui_dx11 STATIC
        backends/imgui_impl_dx11.cpp
    )
    target_link_libraries(imgui_dx11 PUBLIC imgui PRIVATE d3d11 d3dcompiler dxgi)
endif()
