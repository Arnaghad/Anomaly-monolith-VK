# Engine-side visual, animation, occlusion and particle sources used by R4 and native R5.
# Compile them with the host renderer's definitions to keep a single layout per executable.
set(XR_RENDER_ENGINE_VISUAL_SOURCES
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
