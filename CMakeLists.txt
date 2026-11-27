cmake_minimum_required(VERSION 3.28)
project(AnomalyMonolithVK VERSION 0.1.0 LANGUAGES C CXX)

option(XRAY_USE_MIMALLOC "Use mimalloc instead of legacy pooled allocator / TBB" ON)
option(XRAY_ENABLE_TESTS "Build H0 CTest smoke tests" ON)
option(XRAY_BUILD_LEGACY_R1_R3 "Build legacy R1/R2/R3 DX8-10 renderers (disabled in Monolith-VK)" OFF)
set(XRAY_ANOMALY_DIR "C:/Anomaly" CACHE PATH "Read-only path to local Anomaly 1.5.3 game data for smoke tests")

if(XRAY_BUILD_LEGACY_R1_R3)
    message(FATAL_ERROR "Legacy R1/R2/R3 renderers are excluded by the H0 modernization plan")
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/MonolithToolchain.cmake")

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

set(MONOLITH_SRC_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(MONOLITH_SDK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/sdk")

if(XRAY_USE_MIMALLOC)
    find_package(mimalloc CONFIG REQUIRED)
endif()

find_library(OGG_LIBRARY NAMES ogg REQUIRED)
find_library(VORBIS_LIBRARY NAMES vorbis REQUIRED)
find_library(VORBISFILE_LIBRARY NAMES vorbisfile REQUIRED)
find_library(JPEG_LIBRARY NAMES jpeg turbojpeg REQUIRED)

# Layer 0: Core
add_subdirectory("src/xrCore")

# Layer 1: Third-party & Foundation Engine Subsystems
add_subdirectory("src/3rd party/luajit-2")
add_subdirectory("src/3rd party/luabind")
add_subdirectory("src/3rd party/lua-extensions")
add_subdirectory("src/Layers/xrAPI")
add_subdirectory("src/xrXMLParser")
add_subdirectory("src/xrCDB")
add_subdirectory("src/xrCPU_Pipe")
add_subdirectory("src/xrParticles")
add_subdirectory("src/xrNetServer")
add_subdirectory("src/3rd party/ode")
add_subdirectory("src/3rd party/OpenAL-new")
add_subdirectory("src/xrSound")
add_subdirectory("src/xrPhysics")
add_subdirectory("src/3rd party/imgui")
add_subdirectory("src/3rd party/giflib")
add_subdirectory("sdk/include/theora" "${CMAKE_BINARY_DIR}/theora")

# Layer 2A: Additional Third-Party & Compatibility Libraries
add_subdirectory("src/3rd party/crypto")
add_subdirectory("src/3rd party/cximage")
add_subdirectory("src/3rd party/NVTT")
add_subdirectory("src/ReShadeCompat")

# Layer 2B: DX11 Renderer (R4)
add_subdirectory("src/Layers/xrRenderPC_R4")

# Layer 2C: Core Engine Library (xrEngine)
add_subdirectory("src/xrEngine")

# Layer 2D: Game Logic Library (xrGame)
add_subdirectory("src/xrGame")

# Tests
if(XRAY_ENABLE_TESTS)
    enable_testing()
    add_executable(h0_xrcore_smoke tests/h0_xrcore_smoke.cpp)
    target_link_libraries(h0_xrcore_smoke PRIVATE xrCore)
    target_compile_definitions(h0_xrcore_smoke PRIVATE
        "ANOMALY_GAME_DIR=\"${XRAY_ANOMALY_DIR}\""
        "TEST_WORK_DIR=\"${CMAKE_BINARY_DIR}/test_work\""
    )
    add_test(NAME h0_xrcore_smoke COMMAND h0_xrcore_smoke)
    set_tests_properties(h0_xrcore_smoke PROPERTIES ENVIRONMENT "XRAY_NO_DIALOGS=1" TIMEOUT 60)

    add_executable(h0_layer1_smoke tests/h0_layer1_smoke.cpp)
    target_link_libraries(h0_layer1_smoke PRIVATE
        xrCore
        xrXMLParser
        xrCDB
        xrParticles
        xrAPI
        luabind
        luajit
    )
    target_compile_definitions(h0_layer1_smoke PRIVATE
        "ANOMALY_GAME_DIR=\"${XRAY_ANOMALY_DIR}\""
        "TEST_WORK_DIR=\"${CMAKE_BINARY_DIR}/test_work\""
    )
    add_test(NAME h0_layer1_smoke COMMAND h0_layer1_smoke)
    set_tests_properties(h0_layer1_smoke PROPERTIES ENVIRONMENT "XRAY_NO_DIALOGS=1" TIMEOUT 60)
endif()
