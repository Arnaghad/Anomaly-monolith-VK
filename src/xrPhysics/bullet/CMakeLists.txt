add_library(xrPhysics_bullet STATIC
    bullet_material_matrix.cpp
    bullet_physics_world.cpp
    bullet_cdb_bvh.cpp
)

target_compile_features(xrPhysics_bullet PRIVATE cxx_std_23)
target_include_directories(xrPhysics_bullet PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(xrPhysics_bullet PUBLIC monolith_bullet)
