set(BULLET_PHYSICS_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(BULLET_VERSION "3.25")
set(BUILD_SHARED_LIBS OFF)
set(INSTALL_LIBS OFF)

add_subdirectory(src/LinearMath)
add_subdirectory(src/BulletCollision)
add_subdirectory(src/BulletDynamics)
add_subdirectory(src/BulletSoftBody)

foreach(_bt_tgt LinearMath BulletCollision BulletDynamics BulletSoftBody)
    set_target_properties(${_bt_tgt} PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
    )
    target_include_directories(${_bt_tgt} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    if(XRAY_PHYSICS_BULLET_MT)
        target_compile_definitions(${_bt_tgt} PUBLIC BT_THREADSAFE=1)
    endif()
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${_bt_tgt} PRIVATE -w "$<$<NOT:$<CONFIG:Debug>>:-fstrict-aliasing>")
    elseif(MSVC)
        target_compile_options(${_bt_tgt} PRIVATE /w)
    endif()
endforeach()

if(XRAY_PHYSICS_BULLET_MT AND NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(LinearMath PUBLIC Threads::Threads)
endif()

add_library(monolith_bullet INTERFACE)
target_include_directories(monolith_bullet SYSTEM INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(XRAY_PHYSICS_BULLET_MT)
    target_compile_definitions(monolith_bullet INTERFACE BT_THREADSAFE=1)
endif()
target_link_libraries(monolith_bullet INTERFACE
    BulletSoftBody
    BulletDynamics
    BulletCollision
    LinearMath
)
