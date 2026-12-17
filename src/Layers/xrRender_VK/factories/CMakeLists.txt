add_library(xrRender_VK_factories STATIC
    vk_render_context.cpp
    vk_factories.cpp
    vk_game_scene.cpp
)

target_compile_features(xrRender_VK_factories PUBLIC cxx_std_23)
target_include_directories(xrRender_VK_factories PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/.."
    "${MONOLITH_SRC_ROOT}"
    "${MONOLITH_SRC_ROOT}/Include"
    "${MONOLITH_SRC_ROOT}/xrCore"
    "${MONOLITH_SRC_ROOT}/xrEngine"
    "${MONOLITH_SRC_ROOT}/3rd party/imgui"
)
target_link_libraries(xrRender_VK_factories PUBLIC
    xrRender_VK_rhi
    xrCore
    xrAPI
    imgui
)
