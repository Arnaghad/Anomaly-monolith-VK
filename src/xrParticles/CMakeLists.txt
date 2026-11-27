add_library(xrParticles STATIC
    noise.cpp
    particle_actions.cpp
    particle_actions_collection.cpp
    particle_actions_collection_io.cpp
    particle_core.cpp
    particle_effect.cpp
    particle_manager.cpp
    stdafx.cpp
)

target_include_directories(xrParticles PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${MONOLITH_SRC_ROOT}"
    "${MONOLITH_SDK_ROOT}/include"
)

target_compile_definitions(xrParticles PRIVATE XR_PARTICLES_EXPORTS)

target_link_libraries(xrParticles PUBLIC xrCore)
