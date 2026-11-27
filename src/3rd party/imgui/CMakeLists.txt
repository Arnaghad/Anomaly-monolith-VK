add_library(imgui STATIC
    backends/imgui_impl_dx10.cpp
    backends/imgui_impl_dx11.cpp
    backends/imgui_impl_dx9.cpp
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

target_link_libraries(imgui PUBLIC
    d3d11
    dxgi
)
