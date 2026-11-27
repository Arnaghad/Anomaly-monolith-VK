cmake_minimum_required(VERSION 3.28)
project(AnomalyMonolithVK VERSION 0.1.0 LANGUAGES C CXX)

option(XRAY_USE_MIMALLOC "Use mimalloc instead of legacy pooled allocator / TBB" OFF)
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

# Layer 2E: Main Engine Executable (xrEngine.exe)
add_executable(xrEngine WIN32
    src/xrEngine/x_ray.cpp
    src/xrEngine/resource.rc
)
target_include_directories(xrEngine PRIVATE
    "${MONOLITH_SRC_ROOT}/xrEngine"
    "${MONOLITH_SRC_ROOT}"
    "${MONOLITH_SRC_ROOT}/Include"
    "${MONOLITH_SRC_ROOT}/3rd party"
    "${MONOLITH_SRC_ROOT}/3rd party/imgui"
    "${MONOLITH_SRC_ROOT}/3rd party/giflib"
    "${MONOLITH_SDK_ROOT}/include"
    "${MONOLITH_SDK_ROOT}/include/OpenAutomate"
)
target_include_directories(xrEngine SYSTEM AFTER PRIVATE
    "${MONOLITH_SDK_ROOT}/include/dxsdk"
)
target_compile_definitions(xrEngine PRIVATE
    STATIC_RENDERER_R4
    ENGINE_BUILD
    AL_LIBTYPE_STATIC
)
target_link_libraries(xrEngine PRIVATE
    "$<LINK_GROUP:RESCAN,xrEngine_lib,xrGame,xrRender_R4,xrPhysics,xrSound,xrNetServer,xrCDB,xrParticles,xrXMLParser,xrAPI,xrCore,luabind,luajit,lua_extensions,crypto,cximage,NVTT,ReShadeCompat,imgui,giflib,theora,ode,OpenAL-new,xrCPU_Pipe>"
    d3d11
    d3dx9_43
    d3dx10_43
    dxgi
    dxguid
    d3dcompiler
    d3d10
    dinput8
    dsound
    xinput
    icuuc
    cfgmgr32
    vfw32
    winmm
    ws2_32
    iphlpapi
    dbghelp
    psapi
    imm32
    ole32
    oleaut32
    uuid
    shlwapi
    comctl32
    gdi32
    user32
    advapi32
    shell32
    version
    setupapi
    bcrypt
    crypt32
    avrt
)

get_filename_component(_MINGW_BIN_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
set(_XRENGINE_RUNTIME_DLLS
    "${MONOLITH_SDK_ROOT}/binaries/discord_game_sdk.dll"
)
foreach(_dll_name
    libicuuc78.dll
    libicudt78.dll
    libwinpthread-1.dll
    libgcc_s_seh-1.dll
    libstdc++-6.dll
    libjpeg-8.dll
    libogg-0.dll
    libvorbis-0.dll
    libvorbisfile-3.dll
)
    if(EXISTS "${_MINGW_BIN_DIR}/${_dll_name}")
        list(APPEND _XRENGINE_RUNTIME_DLLS "${_MINGW_BIN_DIR}/${_dll_name}")
    endif()
endforeach()
if(XRAY_USE_MIMALLOC AND EXISTS "${_MINGW_BIN_DIR}/libmimalloc.dll")
    list(APPEND _XRENGINE_RUNTIME_DLLS "${_MINGW_BIN_DIR}/libmimalloc.dll")
endif()
add_custom_command(TARGET xrEngine POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${_XRENGINE_RUNTIME_DLLS}
        "$<TARGET_FILE_DIR:xrEngine>"
    COMMENT "Staging runtime DLLs alongside xrEngine.exe"
)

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
