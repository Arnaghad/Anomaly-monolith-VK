add_library(xrRender_R5 STATIC
    r5_vulkan_render.cpp
    r5_level_materials.cpp
)

target_compile_features(xrRender_R5 PRIVATE cxx_std_23)
target_include_directories(xrRender_R5 PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${MONOLITH_SRC_ROOT}"
    "${MONOLITH_SRC_ROOT}/Include"
    "${MONOLITH_SDK_ROOT}/include"
)
target_precompile_headers(xrRender_R5 PRIVATE stdafx.h)
target_link_libraries(xrRender_R5 PUBLIC xrRender_common xrRender_VK_factories xrCDB xrParticles xrAPI xrCPU_Pipe)

if(XRAY_ENABLE_TESTS)
    if(WIN32)
        set(_r5_smoke h0_render_r5_windows_smoke)
    else()
        set(_r5_smoke h0_render_r5_linux_smoke)
    endif()
    add_executable(${_r5_smoke}
        "${CMAKE_SOURCE_DIR}/tests/h0_render_r5_linux_smoke.cpp"
        "${CMAKE_SOURCE_DIR}/tests/h0_render_r5_linux_host.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/bone.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/defines.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/GameFont.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/GameMtlLib.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/GameMtlLib_Engine.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/IRender.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/IRenderable.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/MbHelpers.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/shader_bus.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/SkeletonMotions.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/xrTheora_Stream.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/xrTheora_Surface.cpp"
    )
    set(_r5_test_work_dir "${CMAKE_BINARY_DIR}/test_work")
    if(CMAKE_CROSSCOMPILING AND WIN32)
        set(_r5_test_work_dir "Z:${_r5_test_work_dir}")
    endif()
    target_compile_definitions(${_r5_smoke} PRIVATE "TEST_WORK_DIR=\"${_r5_test_work_dir}\"")
    target_include_directories(${_r5_smoke} PRIVATE "${MONOLITH_SDK_ROOT}/include")
    target_link_libraries(${_r5_smoke} PRIVATE xrRender_R5 xrSound theora)
    add_test(NAME ${_r5_smoke} COMMAND ${_r5_smoke})
    set_tests_properties(${_r5_smoke} PROPERTIES ENVIRONMENT "XRAY_NO_DIALOGS=1" TIMEOUT 60)
    add_test(NAME h2_vk_resize_contract COMMAND ${_r5_smoke} --resize)
    set_tests_properties(h2_vk_resize_contract PROPERTIES ENVIRONMENT "XRAY_NO_DIALOGS=1" TIMEOUT 60)
    if(NOT CMAKE_CROSSCOMPILING AND EXISTS "${MONOLITH_DXC_LIBRARY}")
        set_property(TEST h2_vk_resize_contract APPEND PROPERTY ENVIRONMENT "XRAY_DXC_PATH=${MONOLITH_DXC_LIBRARY}")
    endif()
endif()
