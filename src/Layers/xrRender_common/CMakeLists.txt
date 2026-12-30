add_library(xrRender_common STATIC
    xrRender_backend_ops.cpp
    Animation.cpp
    FBasicVisual.cpp
    FHierrarhyVisual.cpp
    FLOD.cpp
    FProgressive.cpp
    FSkinned.cpp
    FTreeVisual.cpp
    FVisual.cpp
    HOM.cpp
    iParticleCustom.cpp
    ModelPool.cpp
    occRasterizer.cpp
    occRasterizer_core.cpp
    ParticleEffect.cpp
    ParticleEffectActions.cpp
    ParticleEffectDef.cpp
    ParticleGroup.cpp
    PSLibrary.cpp
    SkeletonAnimated.cpp
    SkeletonCustom.cpp
    SkeletonRigid.cpp
    SkeletonX.cpp
    xrRender_console.cpp
)

target_compile_features(xrRender_common PRIVATE cxx_std_23)
target_include_directories(xrRender_common
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE
        "${MONOLITH_SRC_ROOT}"
        "${MONOLITH_SRC_ROOT}/Include"
        "${MONOLITH_SDK_ROOT}/include"
)
target_precompile_headers(xrRender_common PRIVATE xrRender_common_pch.h)
target_link_libraries(xrRender_common PUBLIC xrCore xrAPI xrCDB xrParticles xrCPU_Pipe)
