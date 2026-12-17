add_library(xrRender_R5 STATIC
    ../xrRenderPC_R4/r5_vulkan_render.cpp
    ../xrRender/Animation.cpp
    ../xrRender/FBasicVisual.cpp
    ../xrRender/FHierrarhyVisual.cpp
    ../xrRender/FLOD.cpp
    ../xrRender/FProgressive.cpp
    ../xrRender/FSkinned.cpp
    ../xrRender/FTreeVisual.cpp
    ../xrRender/FVisual.cpp
    ../xrRender/HOM.cpp
    ../xrRender/iParticleCustom.cpp
    ../xrRender/ModelPool.cpp
    ../xrRender/occRasterizer.cpp
    ../xrRender/occRasterizer_core.cpp
    ../xrRender/ParticleEffect.cpp
    ../xrRender/ParticleEffectActions.cpp
    ../xrRender/ParticleEffectDef.cpp
    ../xrRender/ParticleGroup.cpp
    ../xrRender/PSLibrary.cpp
    ../xrRender/SkeletonAnimated.cpp
    ../xrRender/SkeletonCustom.cpp
    ../xrRender/SkeletonRigid.cpp
    ../xrRender/SkeletonX.cpp
    ../xrRender/xrRender_console.cpp
)

target_compile_features(xrRender_R5 PRIVATE cxx_std_23)
target_compile_definitions(xrRender_R5 PRIVATE XRAY_NATIVE_R5)
target_include_directories(xrRender_R5 PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${MONOLITH_SRC_ROOT}"
    "${MONOLITH_SRC_ROOT}/Include"
    "${MONOLITH_SRC_ROOT}/Layers/xrRender"
    "${MONOLITH_SDK_ROOT}/include"
)
target_precompile_headers(xrRender_R5 PRIVATE stdafx.h)
target_link_libraries(xrRender_R5 PUBLIC xrRender_VK_factories xrCDB xrParticles xrAPI xrCPU_Pipe)

if(XRAY_ENABLE_TESTS)
    # L4 supplies the engine host. The contract test hosts the renderer with
    # the real portable engine components and a small set of test globals.
    add_executable(h0_render_r5_linux_smoke
        "${CMAKE_SOURCE_DIR}/tests/h0_render_r5_linux_smoke.cpp"
        "${CMAKE_SOURCE_DIR}/tests/h0_render_r5_linux_host.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/bone.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/defines.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/GameFont.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/GameMtlLib.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/IRender.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/IRenderable.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/MbHelpers.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/shader_bus.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/SkeletonMotions.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/xrTheora_Stream.cpp"
        "${MONOLITH_SRC_ROOT}/xrEngine/xrTheora_Surface.cpp"
    )
    target_compile_definitions(h0_render_r5_linux_smoke PRIVATE "TEST_WORK_DIR=\"${CMAKE_BINARY_DIR}/test_work\"")
    target_include_directories(h0_render_r5_linux_smoke PRIVATE "${MONOLITH_SDK_ROOT}/include")
    target_link_libraries(h0_render_r5_linux_smoke PRIVATE xrRender_R5 xrSound theora)
    add_test(NAME h0_render_r5_linux_smoke COMMAND h0_render_r5_linux_smoke)
    set_tests_properties(h0_render_r5_linux_smoke PROPERTIES ENVIRONMENT "XRAY_NO_DIALOGS=1" TIMEOUT 60)
endif()
