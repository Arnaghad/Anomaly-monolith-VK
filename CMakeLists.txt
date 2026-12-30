cmake_minimum_required(VERSION 3.28)
project(AnomalyMonolithVK VERSION 0.1.0 LANGUAGES C CXX)

option(XRAY_USE_MIMALLOC "Use mimalloc instead of legacy pooled allocator / TBB" OFF)
option(XRAY_ENABLE_TESTS "Build H0/H1 CTest smoke and contract tests" ON)
option(XRAY_ENABLE_XRRAZOM "Enable the experimental xrRazom LAN session in xrGame" OFF)
option(XRAY_BUILD_XRRAZOM_TRANSPORT_TESTS "Build the standalone xrRazom GameNetworkingSockets transport test" OFF)
option(XRAY_BUILD_LEGACY_R1_R3 "Build legacy R1/R2/R3 DX8-10 renderers on Windows x64" OFF)
option(XRAY_USE_SDL3 "Use SDL3 for windowing and input instead of Win32/DirectInput8" ON)
option(XRAY_BUILD_PAL_TESTS_ONLY "Build standalone cross-platform H1 PAL + SDL3 library and contract tests" OFF)
option(XRAY_BUILD_VULKAN_RHI "Build Vulkan 1.4 RHI core, DXC shader compiler, and DDS loader (Stage H2.1)" ON)
option(XRAY_PHYSICS_USE_BULLET "Use Bullet physics backend (btSoftRigidDynamicsWorld) behind xrPhysics (reversible rollback to ODE)" ON)
option(XRAY_COLLISION_USE_BULLET_BVH "Use Bullet btOptimizedBvh as multithreaded alternative to OPCODE in xrCDB" OFF)
option(XRAY_USE_SYSTEM_BULLET "Prefer system Bullet via pkg-config when available on native Linux" ON)
option(XRAY_PHYSICS_BULLET_MT "Enable multithreaded Bullet (BT_THREADSAFE=1, btDiscreteDynamicsWorldMt)" ON)
option(XRAY_BUILD_LINUX_FULL_ENGINE "Build the native Linux engine layers" OFF)
option(XRAY_BUILD_WINDOWS_R5_ONLY "Build the Windows engine with only the Vulkan R5 renderer" OFF)
set(_xray_combined_default OFF)
if(WIN32 AND MINGW AND XRAY_BUILD_VULKAN_RHI AND NOT XRAY_BUILD_PAL_TESTS_ONLY AND NOT XRAY_BUILD_WINDOWS_R5_ONLY)
    set(_xray_combined_default ON)
endif()
option(XRAY_BUILD_COMBINED_R4_R5 "Build a single Windows xrEngine.exe containing both DX11 R4 and delay-loaded Vulkan R5" ${_xray_combined_default})
set(_anomaly_default "${CMAKE_CURRENT_SOURCE_DIR}/../Anomaly")
if(WIN32 AND NOT CMAKE_CROSSCOMPILING AND NOT EXISTS "${_anomaly_default}/fsgame.ltx"
   AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../Anomaly-Monolith-VK-Windows/fsgame.ltx")
    set(_anomaly_default "${CMAKE_CURRENT_SOURCE_DIR}/../Anomaly-Monolith-VK-Windows")
endif()
set(XRAY_ANOMALY_DIR "${_anomaly_default}" CACHE STRING "Read-only path to local Anomaly 1.5.3 game data for smoke tests")

if(XRAY_ENABLE_XRRAZOM AND XRAY_BUILD_PAL_TESTS_ONLY)
    message(FATAL_ERROR "XRAY_ENABLE_XRRAZOM requires a full engine build")
endif()

if(XRAY_BUILD_WINDOWS_R5_ONLY AND
   (NOT WIN32 OR NOT XRAY_BUILD_VULKAN_RHI OR XRAY_BUILD_PAL_TESTS_ONLY OR XRAY_BUILD_LEGACY_R1_R3))
    message(FATAL_ERROR "XRAY_BUILD_WINDOWS_R5_ONLY requires a full Windows build with Vulkan and without R1-R3")
endif()

if(XRAY_BUILD_COMBINED_R4_R5 AND
   (NOT WIN32 OR NOT MINGW OR NOT XRAY_BUILD_VULKAN_RHI OR XRAY_BUILD_PAL_TESTS_ONLY OR XRAY_BUILD_WINDOWS_R5_ONLY))
    message(FATAL_ERROR "XRAY_BUILD_COMBINED_R4_R5 requires a full Windows MinGW build with Vulkan and without XRAY_BUILD_WINDOWS_R5_ONLY")
endif()

if(XRAY_BUILD_LEGACY_R1_R3)
    if(XRAY_BUILD_PAL_TESTS_ONLY)
        message(FATAL_ERROR "XRAY_BUILD_LEGACY_R1_R3=ON is incompatible with XRAY_BUILD_PAL_TESTS_ONLY=ON")
    endif()
    if(NOT WIN32)
        message(FATAL_ERROR "XRAY_BUILD_LEGACY_R1_R3=ON is only supported on Windows x64 builds (native or MinGW cross-compile)")
    endif()
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/MonolithToolchain.cmake")

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

set(MONOLITH_SRC_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(MONOLITH_SDK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/sdk")
if(WIN32)
    set(MONOLITH_DXC_NAME "dxcompiler.dll")
else()
    set(MONOLITH_DXC_NAME "libdxcompiler.so")
endif()
set(MONOLITH_DXC_LIBRARY "${MONOLITH_SDK_ROOT}/binaries/${MONOLITH_DXC_NAME}")

if(XRAY_USE_MIMALLOC AND NOT XRAY_BUILD_PAL_TESTS_ONLY)
    find_package(mimalloc CONFIG REQUIRED)
endif()

if(XRAY_USE_SDL3 OR XRAY_BUILD_PAL_TESTS_ONLY)
    find_package(SDL3 CONFIG REQUIRED)
endif()

# Stage H1 standalone cross-platform PAL + SDL3 module & contract tests
add_library(monolith_pal STATIC
    src/xrCore/pal/clock.cpp
    src/xrCore/pal/sync.cpp
    src/xrCore/pal/file_mapping.cpp
    src/xrCore/pal/diagnostics.cpp
    src/xrCore/pal/case_insensitive_path.cpp
    src/xrCore/pal/os.cpp
    src/xrEngine/pal_input_sdl3.cpp
    src/xrEngine/pal_window_sdl3.cpp
)
target_compile_features(monolith_pal PUBLIC cxx_std_23)
target_include_directories(monolith_pal PUBLIC
    "${MONOLITH_SRC_ROOT}/xrCore"
    "${MONOLITH_SRC_ROOT}/xrEngine"
)
find_package(Threads REQUIRED)
target_link_libraries(monolith_pal PUBLIC
    SDL3::SDL3
    Threads::Threads
    $<$<PLATFORM_ID:Linux>:dl>
)

if(XRAY_ENABLE_TESTS)
    enable_testing()
    if(XRAY_ENABLE_XRRAZOM)
        find_program(XRAY_TEST_LUA NAMES luajit lua NO_CMAKE_FIND_ROOT_PATH)
        if(XRAY_TEST_LUA)
            add_test(NAME xrr_lan_menu_contract
                COMMAND "${XRAY_TEST_LUA}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/xrr_lan_menu_contract.lua"
                    "${CMAKE_CURRENT_SOURCE_DIR}/gamedata/scripts/modxml_xrr_lan_menu.script")
            add_test(NAME xrr_lan_character_contract
                COMMAND "${XRAY_TEST_LUA}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/xrr_lan_character_contract.lua"
                    "${CMAKE_CURRENT_SOURCE_DIR}/gamedata/scripts")
            add_test(NAME xrr_peer_state_contract
                COMMAND "${XRAY_TEST_LUA}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/xrr_peer_state_contract.lua"
                    "${CMAKE_CURRENT_SOURCE_DIR}/gamedata/scripts")
            add_test(NAME xrr_world_sync_contract
                COMMAND "${XRAY_TEST_LUA}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/xrr_world_sync_contract.lua"
                    "${CMAKE_CURRENT_SOURCE_DIR}/gamedata/scripts")
            add_test(NAME xrr_stage7_10_scripts_contract
                COMMAND "${XRAY_TEST_LUA}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/xrr_stage7_10_scripts_contract.lua"
                    "${CMAKE_CURRENT_SOURCE_DIR}/gamedata/scripts")
        endif()
    endif()
    set(_test_anomaly_dir "${XRAY_ANOMALY_DIR}")
    string(REPLACE "\\" "/" _test_anomaly_dir "${_test_anomaly_dir}")

    add_executable(h1_pal_core_contract tests/h1_pal_core_contract.cpp)
    target_link_libraries(h1_pal_core_contract PRIVATE monolith_pal)
    add_test(NAME h1_pal_core_contract COMMAND h1_pal_core_contract)
    set_tests_properties(h1_pal_core_contract PROPERTIES TIMEOUT 60)

    add_executable(h1_vfs_case_insensitive_contract tests/h1_vfs_case_insensitive_contract.cpp)
    target_link_libraries(h1_vfs_case_insensitive_contract PRIVATE monolith_pal)
    add_test(NAME h1_vfs_case_insensitive_contract COMMAND h1_vfs_case_insensitive_contract)
    set_tests_properties(h1_vfs_case_insensitive_contract PROPERTIES TIMEOUT 60)

    add_executable(h1_sdl3_window_input_contract tests/h1_sdl3_window_input_contract.cpp)
    target_link_libraries(h1_sdl3_window_input_contract PRIVATE monolith_pal)
    add_test(NAME h1_sdl3_window_input_contract COMMAND h1_sdl3_window_input_contract)
    set_tests_properties(h1_sdl3_window_input_contract PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy" TIMEOUT 60)

    add_executable(camera_viewport_clip_contract tests/camera_viewport_clip_contract.cpp)
    target_compile_features(camera_viewport_clip_contract PRIVATE cxx_std_23)
    add_test(NAME camera_viewport_clip_contract COMMAND camera_viewport_clip_contract)
    set_tests_properties(camera_viewport_clip_contract PROPERTIES TIMEOUT 60)

    add_executable(launcher_config_contract
        tests/launcher_config_contract.cpp
        src/launcher/launcher_config.cpp
    )
    target_compile_features(launcher_config_contract PRIVATE cxx_std_23)
    target_include_directories(launcher_config_contract PRIVATE "${MONOLITH_SRC_ROOT}/launcher")
    add_test(NAME launcher_config_contract COMMAND launcher_config_contract)
    set_tests_properties(launcher_config_contract PROPERTIES TIMEOUT 30)

    add_executable(renderer_selection_contract
        tests/renderer_selection_contract.cpp
    )
    target_compile_features(renderer_selection_contract PRIVATE cxx_std_23)
    target_include_directories(renderer_selection_contract PRIVATE "${MONOLITH_SRC_ROOT}/xrEngine")
    add_test(NAME renderer_selection_contract COMMAND renderer_selection_contract)
    set_tests_properties(renderer_selection_contract PROPERTIES TIMEOUT 30)

    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(
            NAME h1_source_hygiene_contract
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/h1_source_hygiene_contract.py" "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_BINARY_DIR}"
        )
        set_tests_properties(h1_source_hygiene_contract PROPERTIES TIMEOUT 30)

        add_test(
            NAME r1_r2_r3_cmake_contract
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/r1_r2_r3_cmake_contract.py" "${CMAKE_CURRENT_SOURCE_DIR}"
        )
        set_tests_properties(r1_r2_r3_cmake_contract PROPERTIES TIMEOUT 30)
        if(WIN32 AND NOT CMAKE_CROSSCOMPILING)
            # Native MinGW shells do not always include MSYS2's bash and coreutils.
            get_filename_component(_mingw_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
            get_filename_component(_msys_root "${_mingw_bin}/../.." ABSOLUTE)
            if(EXISTS "${_msys_root}/usr/bin/bash.exe")
                set_tests_properties(r1_r2_r3_cmake_contract PROPERTIES
                    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_msys_root}/usr/bin"
                    TIMEOUT 90)
            endif()
        endif()
    endif()
endif()

if(XRAY_BUILD_VULKAN_RHI)
    add_library(spirv_reflect STATIC
        "${MONOLITH_SRC_ROOT}/3rd party/spirv_reflect/spirv_reflect.c"
    )
    target_include_directories(spirv_reflect PUBLIC
        "${MONOLITH_SRC_ROOT}/3rd party/spirv_reflect"
    )

    add_subdirectory("src/Layers/xrRender_VK")

    if(XRAY_ENABLE_TESTS)
        add_executable(h2_rhi_vulkan_core_contract tests/h2_rhi_vulkan_core_contract.cpp)
        target_link_libraries(h2_rhi_vulkan_core_contract PRIVATE xrRender_VK_rhi)
        add_test(NAME h2_rhi_vulkan_core_contract COMMAND h2_rhi_vulkan_core_contract)
        set_tests_properties(h2_rhi_vulkan_core_contract PROPERTIES TIMEOUT 60)

        add_executable(h2_shader_compiler_cache_contract tests/h2_shader_compiler_cache_contract.cpp)
        target_link_libraries(h2_shader_compiler_cache_contract PRIVATE xrRender_VK_rhi)
        add_test(NAME h2_shader_compiler_cache_contract COMMAND h2_shader_compiler_cache_contract)
        set(_H2_DXC_ENV "SDL_VIDEODRIVER=dummy")
        if(NOT WIN32 AND EXISTS "${MONOLITH_DXC_LIBRARY}")
            list(APPEND _H2_DXC_ENV "XRAY_DXC_PATH=${MONOLITH_DXC_LIBRARY}")
        endif()
        set_tests_properties(h2_shader_compiler_cache_contract PROPERTIES ENVIRONMENT "${_H2_DXC_ENV}" TIMEOUT 60)

        add_executable(h2_dds_anomaly_loader_contract tests/h2_dds_anomaly_loader_contract.cpp)
        target_link_libraries(h2_dds_anomaly_loader_contract PRIVATE xrRender_VK_rhi)
        add_test(NAME h2_dds_anomaly_loader_contract COMMAND h2_dds_anomaly_loader_contract)
        set_tests_properties(h2_dds_anomaly_loader_contract PROPERTIES TIMEOUT 60)

        foreach(_h2_vk_test
            h2_vk_ui_imgui_video_contract
            h2_vk_level_ogf_scene_contract
            h2_vk_multithreaded_secondary_cmd_contract
            h2_vk_materials_blenders_contract
            h2_vk_grass_effects_weather_contract
            h2_vk_pip_sss_nvg_ppe_contract
            h2_vk_taa_soft_particles_contract
            h2_vk_pom_skin_aniso_contract
            h2_vk_lru_shadow_atlas_contract
            h3_vk_gpu_skinning_128bones_contract
            h3_vk_runtime_lod_contract
            h3_vk_r5_dx11_parity_contract
            h4_vk_parallel_pipeline_contract
        )
            add_executable(${_h2_vk_test} "tests/${_h2_vk_test}.cpp")
            target_link_libraries(${_h2_vk_test} PRIVATE xrRender_VK_rhi)
            add_test(NAME ${_h2_vk_test} COMMAND ${_h2_vk_test})
            set_tests_properties(${_h2_vk_test} PROPERTIES ENVIRONMENT "${_H2_DXC_ENV}" TIMEOUT 60)
        endforeach()

        foreach(_fixture_test h2_dds_anomaly_loader_contract h2_vk_ui_imgui_video_contract
                h2_vk_level_ogf_scene_contract h2_vk_materials_blenders_contract)
            target_compile_definitions(${_fixture_test} PRIVATE
                XRAY_ANOMALY_DATA_ROOT="${_test_anomaly_dir}" XRAY_TEST_REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
        endforeach()

        add_executable(h4_mt_stability_contract "tests/h4_mt_stability_contract.cpp")
        target_compile_features(h4_mt_stability_contract PRIVATE cxx_std_23)
        target_include_directories(h4_mt_stability_contract PRIVATE "${MONOLITH_SRC_ROOT}/xrCore")
        target_link_libraries(h4_mt_stability_contract PRIVATE xrRender_VK_rhi)
        add_test(NAME h4_mt_stability_contract COMMAND h4_mt_stability_contract)
        set_tests_properties(h4_mt_stability_contract PROPERTIES TIMEOUT 60)
    endif()
endif()

add_subdirectory("src/3rd party/luajit-2")

if(XRAY_ENABLE_TESTS OR XRAY_BUILD_XRRAZOM_TRANSPORT_TESTS OR XRAY_ENABLE_XRRAZOM)
    set(XRAY_XRRAZOM_BUILD_TAG "-mvk.33" CACHE STRING "Build tag advertised in the xrRazom handshake")
    if(NOT XRAY_XRRAZOM_BUILD_TAG MATCHES "^[-.A-Za-z0-9_]+$")
        message(FATAL_ERROR "XRAY_XRRAZOM_BUILD_TAG must be a non-empty version suffix using letters, digits, dot, hyphen or underscore")
    endif()
    add_library(xrr_protocol STATIC
        src/xrGame/xrRazom/core/xrr_id_space.cpp
        src/xrGame/xrRazom/net/xrr_handshake.cpp
        src/xrGame/xrRazom/player/xrr_peer_db.cpp
        src/xrGame/xrRazom/player/xrr_player_wire.cpp
        src/xrGame/xrRazom/mirror/xrr_creature_wire.cpp
        src/xrGame/xrRazom/sync/xrr_creation_rows.cpp
        src/xrGame/xrRazom/sync/xrr_world_join.cpp
        src/xrGame/xrRazom/sync/xrr_world_mdata.cpp
        src/xrGame/xrRazom/sync/xrr_env_wire.cpp
        src/xrGame/xrRazom/sync/xrr_item_wire.cpp
        src/xrGame/xrRazom/sync/xrr_world_sync_wire.cpp
        src/xrGame/xrRazom/sync/xrr_world_rows.cpp
    )
    target_compile_features(xrr_protocol PUBLIC cxx_std_23)
    target_compile_definitions(xrr_protocol PRIVATE "XRR_BUILD_TAG=\"${XRAY_XRRAZOM_BUILD_TAG}\"")
    target_include_directories(xrr_protocol PUBLIC "${MONOLITH_SRC_ROOT}/xrGame/xrRazom")

    # Stage 10: Opus + RNNoise voice codec and radio DSP (static archives preferred on Windows).
    find_path(XRAY_OPUS_INCLUDE_DIR NAMES opus/opus.h opus.h
        HINTS "${CMAKE_CURRENT_SOURCE_DIR}/build/xrr-deps/opus-win/include"
              "${CMAKE_CURRENT_SOURCE_DIR}/build/xrr-deps/opus-linux/include")
    if(WIN32)
        find_library(XRAY_OPUS_LIBRARY NAMES libopus.a opus
            HINTS "${CMAKE_CURRENT_SOURCE_DIR}/build/xrr-deps/opus-win/lib"
                  "${CMAKE_CURRENT_SOURCE_DIR}/build/xrr-deps/opus-win/lib64")
    else()
        find_library(XRAY_OPUS_LIBRARY NAMES opus libopus.so.0
            HINTS "${CMAKE_CURRENT_SOURCE_DIR}/build/xrr-deps/opus-linux/lib64"
                  "${CMAKE_CURRENT_SOURCE_DIR}/build/xrr-deps/opus-linux/lib")
    endif()
    find_path(XRAY_RNNOISE_INCLUDE_DIR NAMES rnnoise.h
        HINTS "${CMAKE_CURRENT_SOURCE_DIR}/build/xrr-deps/rnnoise-win/include"
              "${CMAKE_CURRENT_SOURCE_DIR}/build/xrr-deps/rnnoise-linux/include"
        NO_CMAKE_FIND_ROOT_PATH)
    if(WIN32)
        find_library(XRAY_RNNOISE_LIBRARY NAMES librnnoise.a rnnoise
            HINTS "${CMAKE_CURRENT_SOURCE_DIR}/build/xrr-deps/rnnoise-win/lib"
                  "${CMAKE_CURRENT_SOURCE_DIR}/build/xrr-deps/rnnoise-win/lib64"
            NO_CMAKE_FIND_ROOT_PATH)
    else()
        find_library(XRAY_RNNOISE_LIBRARY NAMES rnnoise librnnoise.so.0
            HINTS "${CMAKE_CURRENT_SOURCE_DIR}/build/xrr-deps/rnnoise-linux/lib64"
                  "${CMAKE_CURRENT_SOURCE_DIR}/build/xrr-deps/rnnoise-linux/lib")
    endif()
    if(XRAY_ENABLE_XRRAZOM AND (NOT XRAY_OPUS_LIBRARY OR NOT XRAY_OPUS_INCLUDE_DIR))
        message(FATAL_ERROR "XRAY_ENABLE_XRRAZOM requires libopus (install mingw-w64-x86_64-opus or libopus-dev)")
    endif()
    if(XRAY_OPUS_LIBRARY AND XRAY_OPUS_INCLUDE_DIR)
        add_library(xrr_voice_core STATIC
            src/xrGame/xrRazom/voice/xrr_voice_radio.cpp
            src/xrGame/xrRazom/voice/xrr_voice_codec.cpp
        )
        target_compile_features(xrr_voice_core PUBLIC cxx_std_23)
        target_include_directories(xrr_voice_core PUBLIC "${MONOLITH_SRC_ROOT}/xrGame/xrRazom")
        target_include_directories(xrr_voice_core PRIVATE "${XRAY_OPUS_INCLUDE_DIR}")
        target_link_libraries(xrr_voice_core PUBLIC xrr_protocol PRIVATE "${XRAY_OPUS_LIBRARY}")
        target_compile_definitions(xrr_voice_core PUBLIC XRAY_HAS_OPUS=1)
        if(XRAY_RNNOISE_LIBRARY AND XRAY_RNNOISE_INCLUDE_DIR)
            target_include_directories(xrr_voice_core PRIVATE "${XRAY_RNNOISE_INCLUDE_DIR}")
            target_link_libraries(xrr_voice_core PRIVATE "${XRAY_RNNOISE_LIBRARY}")
            target_compile_definitions(xrr_voice_core PUBLIC XRAY_HAS_RNNOISE=1)
            message(STATUS "xrRazom voice codec enabled: Opus (${XRAY_OPUS_LIBRARY}) + RNNoise (${XRAY_RNNOISE_LIBRARY})")
        else()
            message(STATUS "xrRazom voice codec enabled: Opus (${XRAY_OPUS_LIBRARY}), RNNoise unavailable (VAD fallback)")
        endif()
        if(UNIX)
            target_link_libraries(xrr_voice_core PRIVATE m)
        endif()
        if(XRAY_ENABLE_TESTS)
            add_executable(xrr_voice_contract tests/xrr_voice_contract.cpp)
            target_link_libraries(xrr_voice_contract PRIVATE xrr_voice_core)
            add_test(NAME xrr_voice_contract COMMAND xrr_voice_contract)
            set_tests_properties(xrr_voice_contract PROPERTIES TIMEOUT 60)
        endif()
    endif()
endif()

if(XRAY_ENABLE_TESTS)
    add_executable(xrr_handshake_contract tests/xrr_handshake_contract.cpp)
    target_link_libraries(xrr_handshake_contract PRIVATE xrr_protocol)
    add_test(NAME xrr_handshake_contract COMMAND xrr_handshake_contract)

    add_executable(xrr_world_join_contract tests/xrr_world_join_contract.cpp)
    target_link_libraries(xrr_world_join_contract PRIVATE xrr_protocol)
    add_test(NAME xrr_world_join_contract COMMAND xrr_world_join_contract)

    add_executable(xrr_player_wire_contract tests/xrr_player_wire_contract.cpp)
    target_link_libraries(xrr_player_wire_contract PRIVATE xrr_protocol)
    add_test(NAME xrr_player_wire_contract COMMAND xrr_player_wire_contract)

    add_executable(xrr_peer_db_contract tests/xrr_peer_db_contract.cpp)
    target_link_libraries(xrr_peer_db_contract PRIVATE xrr_protocol)
    add_test(NAME xrr_peer_db_contract COMMAND xrr_peer_db_contract)

    add_executable(server_spawn_order_contract tests/server_spawn_order_contract.cpp)
    target_compile_features(server_spawn_order_contract PRIVATE cxx_std_23)
    add_test(NAME server_spawn_order_contract COMMAND server_spawn_order_contract)
endif()

if(XRAY_ENABLE_XRRAZOM OR XRAY_BUILD_XRRAZOM_TRANSPORT_TESTS)
    if(WIN32)
        set(_xrr_gns_hint "${CMAKE_CURRENT_SOURCE_DIR}/build/xrr-deps/gns-win/lib/cmake/GameNetworkingSockets")
        set(_xrr_protobuf_hint "${CMAKE_CURRENT_SOURCE_DIR}/build/xrr-deps/protobuf-win/lib/cmake/protobuf")
    else()
        set(_xrr_gns_hint "${CMAKE_CURRENT_SOURCE_DIR}/build/xrr-deps/gns-linux/lib64/cmake/GameNetworkingSockets")
        set(_xrr_protobuf_hint "${CMAKE_CURRENT_SOURCE_DIR}/build/xrr-deps/protobuf-linux/lib64/cmake/protobuf")
    endif()
    if(NOT Protobuf_DIR AND EXISTS "${_xrr_protobuf_hint}/protobuf-config.cmake")
        set(Protobuf_DIR "${_xrr_protobuf_hint}" CACHE PATH "Protobuf CMake config directory")
    endif()
    # GNS uses find_dependency(Protobuf) in module mode, which ignores Protobuf_DIR.
    if(WIN32 AND NOT CMAKE_CROSSCOMPILING AND Protobuf_DIR AND NOT Protobuf_ROOT
       AND NOT DEFINED ENV{Protobuf_ROOT})
        get_filename_component(Protobuf_ROOT "${Protobuf_DIR}/../../.." ABSOLUTE)
    endif()
    find_package(GameNetworkingSockets CONFIG REQUIRED HINTS "${_xrr_gns_hint}")

    set(XRAY_STEAMWORKS_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../sdk" CACHE PATH
        "Path to unpacked Steamworks SDK (headers only; loaded dynamically at runtime)")
    add_library(xrr_steam_transport STATIC src/xrGame/xrRazom/net/xrr_steam_transport.cpp)
    target_compile_features(xrr_steam_transport PRIVATE cxx_std_23)
    target_include_directories(xrr_steam_transport PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/xrGame/xrRazom")
    if(EXISTS "${XRAY_STEAMWORKS_SDK_DIR}/public/steam/steam_api_flat.h")
        target_include_directories(xrr_steam_transport PRIVATE "${XRAY_STEAMWORKS_SDK_DIR}/public")
        target_compile_definitions(xrr_steam_transport PRIVATE XRAY_HAS_STEAMWORKS_HEADERS=1)
        message(STATUS "xrRazom Steamworks dynamic transport enabled (headers: ${XRAY_STEAMWORKS_SDK_DIR}/public)")
    else()
        message(STATUS "xrRazom Steamworks SDK headers not found at ${XRAY_STEAMWORKS_SDK_DIR}; building stub transport")
    endif()
    if(UNIX)
        target_link_libraries(xrr_steam_transport PRIVATE ${CMAKE_DL_LIBS})
    endif()

    add_library(xrr_lan_session STATIC
        src/xrGame/xrRazom/net/xrr_lan_session.cpp
        src/xrGame/xrRazom/net/xrr_gns_transport.cpp
    )
    if(TARGET GameNetworkingSockets::GameNetworkingSockets_s)
        set(_xrr_gns_target GameNetworkingSockets::GameNetworkingSockets_s)
    else()
        set(_xrr_gns_target GameNetworkingSockets::GameNetworkingSockets)
    endif()
    target_link_libraries(xrr_lan_session PUBLIC xrr_protocol PRIVATE ${_xrr_gns_target} xrr_steam_transport)
endif()

if(XRAY_BUILD_XRRAZOM_TRANSPORT_TESTS)
    add_executable(xrr_gns_transport_smoke tests/xrr_gns_transport_smoke.cpp)
    target_link_libraries(xrr_gns_transport_smoke PRIVATE xrr_protocol ${_xrr_gns_target})
    add_executable(xrr_lan_session_smoke tests/xrr_lan_session_smoke.cpp)
    target_link_libraries(xrr_lan_session_smoke PRIVATE xrr_lan_session)
    add_executable(xrr_transport_contract tests/xrr_transport_contract.cpp)
    target_link_libraries(xrr_transport_contract PRIVATE xrr_lan_session)
    if(XRAY_ENABLE_TESTS)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        add_test(NAME xrr_gns_transport_smoke
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/xrr_gns_transport_smoke.py"
                "$<TARGET_FILE:xrr_gns_transport_smoke>" ${CMAKE_CROSSCOMPILING_EMULATOR})
        set_tests_properties(xrr_gns_transport_smoke PROPERTIES TIMEOUT 60)
        add_test(NAME xrr_lan_session_smoke
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/xrr_gns_transport_smoke.py"
                "$<TARGET_FILE:xrr_lan_session_smoke>" --session ${CMAKE_CROSSCOMPILING_EMULATOR})
        set_tests_properties(xrr_lan_session_smoke PROPERTIES TIMEOUT 90)
        add_test(NAME xrr_transport_contract COMMAND xrr_transport_contract)
        set_tests_properties(xrr_transport_contract PROPERTIES TIMEOUT 30)
    endif()
endif()

add_library(luajit_marshal_migrator STATIC
    "src/3rd party/lua-extensions/lj_bc_migrate.c"
    "src/3rd party/lua-extensions/lmarshal.c"
    "src/3rd party/lua-extensions/scop_save_migrator.cpp"
)
target_compile_features(luajit_marshal_migrator PRIVATE cxx_std_23)
target_include_directories(luajit_marshal_migrator PUBLIC
    "${MONOLITH_SRC_ROOT}/3rd party/lua-extensions"
)
target_link_libraries(luajit_marshal_migrator PUBLIC luajit)

if(XRAY_ENABLE_TESTS)
    add_executable(h4_luajit_gc64_save_migration_contract "tests/h4_luajit_gc64_save_migration_contract.cpp")
    target_compile_features(h4_luajit_gc64_save_migration_contract PRIVATE cxx_std_23)
    target_link_libraries(h4_luajit_gc64_save_migration_contract PRIVATE luajit_marshal_migrator)
    target_compile_definitions(h4_luajit_gc64_save_migration_contract PRIVATE
        XRAY_ANOMALY_DATA_ROOT="${_test_anomaly_dir}"
    )
    add_test(NAME h4_luajit_gc64_save_migration_contract COMMAND h4_luajit_gc64_save_migration_contract)
    set_tests_properties(h4_luajit_gc64_save_migration_contract PROPERTIES TIMEOUT 60)
endif()

# Stage H5: Bullet Physics backend (btSoftRigidDynamicsWorld) & optional btOptimizedBvh CDB queries
if(XRAY_PHYSICS_USE_BULLET OR XRAY_COLLISION_USE_BULLET_BVH OR XRAY_ENABLE_TESTS)
    set(_MONOLITH_BULLET_RESOLVED OFF)
    if(XRAY_USE_SYSTEM_BULLET AND NOT CMAKE_CROSSCOMPILING AND NOT XRAY_PHYSICS_BULLET_MT)
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(BULLET QUIET IMPORTED_TARGET GLOBAL bullet)
            if(BULLET_FOUND)
                add_library(monolith_bullet INTERFACE)
                target_link_libraries(monolith_bullet INTERFACE PkgConfig::BULLET)
                set(_MONOLITH_BULLET_RESOLVED ON)
            endif()
        endif()
    endif()
    if(NOT _MONOLITH_BULLET_RESOLVED)
        add_subdirectory("src/3rd party/bullet3")
    endif()

    add_subdirectory("src/xrPhysics/bullet")

    if(XRAY_ENABLE_TESTS)
        add_executable(h5_physics_bullet_parity_contract "tests/h5_physics_bullet_parity_contract.cpp")
        target_compile_features(h5_physics_bullet_parity_contract PRIVATE cxx_std_23)
        target_link_libraries(h5_physics_bullet_parity_contract PRIVATE xrPhysics_bullet)
        add_test(NAME h5_physics_bullet_parity_contract COMMAND h5_physics_bullet_parity_contract)
        set_tests_properties(h5_physics_bullet_parity_contract PROPERTIES TIMEOUT 60)

        add_executable(h5_cdb_bullet_bvh_parity_contract "tests/h5_cdb_bullet_bvh_parity_contract.cpp")
        target_compile_features(h5_cdb_bullet_bvh_parity_contract PRIVATE cxx_std_23)
        target_link_libraries(h5_cdb_bullet_bvh_parity_contract PRIVATE xrPhysics_bullet Threads::Threads)
        add_test(NAME h5_cdb_bullet_bvh_parity_contract COMMAND h5_cdb_bullet_bvh_parity_contract)
        set_tests_properties(h5_cdb_bullet_bvh_parity_contract PROPERTIES TIMEOUT 60)
    endif()
endif()

if(XRAY_BUILD_PAL_TESTS_ONLY)
    return()
endif()

if(WIN32 OR XRAY_BUILD_LINUX_FULL_ENGINE)
    find_library(OGG_LIBRARY NAMES ogg REQUIRED)
    find_library(VORBIS_LIBRARY NAMES vorbis REQUIRED)
    find_library(VORBISFILE_LIBRARY NAMES vorbisfile REQUIRED)
    if(WIN32)
        find_library(JPEG_LIBRARY NAMES jpeg turbojpeg REQUIRED)
    else()
        find_library(JPEG_LIBRARY NAMES libjpeg.so.62 jpeg REQUIRED)
    endif()
endif()

# Layer 0: Core
add_subdirectory("src/xrCore")

if(XRAY_ENABLE_TESTS OR XRAY_ENABLE_XRRAZOM)
    add_library(xrr_content STATIC
        src/xrGame/xrRazom/net/xrr_content.cpp
        src/xrGame/xrRazom/sync/xrr_world_rows_codec.cpp
    )
    target_link_libraries(xrr_content PUBLIC xrr_protocol PRIVATE xrCore)
endif()

if(XRAY_ENABLE_TESTS)
    add_executable(xrr_world_rows_contract tests/xrr_world_rows_contract.cpp tests/xrcore_test_hooks.cpp)
    target_link_libraries(xrr_world_rows_contract PRIVATE xrr_content xrCore)
    add_test(NAME xrr_world_rows_contract COMMAND xrr_world_rows_contract)

    add_executable(id_generator_contract tests/id_generator_contract.cpp)
    target_compile_features(id_generator_contract PRIVATE cxx_std_23)
    target_include_directories(id_generator_contract PRIVATE "${MONOLITH_SRC_ROOT}/xrGame")
    target_link_libraries(id_generator_contract PRIVATE xrCore)
    add_test(NAME id_generator_contract COMMAND id_generator_contract)

    add_executable(xrr_id_space_contract tests/xrr_id_space_contract.cpp tests/xrcore_test_hooks.cpp)
    target_compile_features(xrr_id_space_contract PRIVATE cxx_std_23)
    target_include_directories(xrr_id_space_contract PRIVATE "${MONOLITH_SRC_ROOT}/xrGame")
    target_link_libraries(xrr_id_space_contract PRIVATE xrr_protocol xrCore)
    add_test(NAME xrr_id_space_contract COMMAND xrr_id_space_contract)
endif()

# Layer 1: Third-party & Foundation Engine Subsystems
add_subdirectory("src/3rd party/luabind")
add_subdirectory("src/3rd party/lua-extensions")
add_subdirectory("src/Layers/xrAPI")
add_subdirectory("src/xrXMLParser")
add_subdirectory("src/xrCDB")
add_subdirectory("src/xrCPU_Pipe")
add_subdirectory("src/xrParticles")

if(WIN32 OR XRAY_BUILD_LINUX_FULL_ENGINE)
add_subdirectory("src/xrNetServer")
add_subdirectory("src/3rd party/ode")
if(WIN32)
    add_subdirectory("src/3rd party/OpenAL-new")
endif()
add_subdirectory("src/xrSound")
add_subdirectory("src/xrPhysics")
add_subdirectory("src/3rd party/imgui")
add_subdirectory("src/3rd party/giflib")
add_subdirectory("sdk/include/theora" "${CMAKE_BINARY_DIR}/theora")

# Layer 2A: Additional Third-Party & Compatibility Libraries
add_subdirectory("src/3rd party/crypto")
add_subdirectory("src/3rd party/cximage")
endif()

if(WIN32 OR (XRAY_BUILD_LINUX_FULL_ENGINE AND XRAY_BUILD_VULKAN_RHI))
add_subdirectory("src/Layers/xrRender_common")
endif()

if(WIN32)
add_subdirectory("src/ReShadeCompat")

# Layer 2B: DirectX renderers
if(NOT XRAY_BUILD_WINDOWS_R5_ONLY)
    add_subdirectory("src/3rd party/NVTT")
    add_subdirectory("src/Layers/xrRenderPC_R4")
endif()
if(XRAY_BUILD_LEGACY_R1_R3)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/Layers/xrRenderPC_R1/CMakeLists.txt")
        add_subdirectory("src/Layers/xrRenderPC_R1")
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/Layers/xrRenderPC_R2/CMakeLists.txt")
        add_subdirectory("src/Layers/xrRenderPC_R2")
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/Layers/xrRenderPC_R3/CMakeLists.txt")
        add_subdirectory("src/Layers/xrRenderPC_R3")
    endif()
endif()
endif() # WIN32

if(XRAY_BUILD_VULKAN_RHI AND (WIN32 OR XRAY_BUILD_LINUX_FULL_ENGINE))
    add_subdirectory("src/Layers/xrRender_VK/factories")
    add_subdirectory("src/Layers/xrRender_R5")
endif()

if(WIN32 OR (XRAY_BUILD_LINUX_FULL_ENGINE AND XRAY_BUILD_VULKAN_RHI))
# Layer 2C: Core Engine Library (xrEngine)
add_subdirectory("src/xrEngine")

# Layer 2D: Game Logic Library (xrGame)
add_subdirectory("src/xrGame")
endif()

if(XRAY_ENABLE_XRRAZOM)
    if(NOT TARGET xrGame)
        message(FATAL_ERROR "XRAY_ENABLE_XRRAZOM requires a full engine build")
    endif()
    set(_xrr_rescan_libs "xrr_content,")
    set_property(SOURCE src/xrEngine/x_ray.cpp APPEND PROPERTY COMPILE_DEFINITIONS XRAY_ENABLE_XRRAZOM)
endif()

if(WIN32)
get_filename_component(_MINGW_BIN_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
set(_MINGW_DLL_SEARCH_DIRS "${_MINGW_BIN_DIR}")
foreach(_root_dir IN LISTS CMAKE_FIND_ROOT_PATH)
    if(EXISTS "${_root_dir}/bin")
        list(APPEND _MINGW_DLL_SEARCH_DIRS "${_root_dir}/bin")
    endif()
endforeach()
list(REMOVE_DUPLICATES _MINGW_DLL_SEARCH_DIRS)

set(_XRENGINE_RUNTIME_DLLS
    "${MONOLITH_SDK_ROOT}/binaries/discord_game_sdk.dll"
)
foreach(_dll_name
    libiconv-2.dll
    libicuuc78.dll
    libicudt78.dll
    icuuc78.dll
    icudata78.dll
    libwinpthread-1.dll
    libgcc_s_seh-1.dll
    libstdc++-6.dll
    libjpeg-8.dll
    libjpeg-62.dll
    libogg-0.dll
    libvorbis-0.dll
    libvorbisfile-3.dll
)
    foreach(_dir IN LISTS _MINGW_DLL_SEARCH_DIRS)
        if(EXISTS "${_dir}/${_dll_name}")
            list(APPEND _XRENGINE_RUNTIME_DLLS "${_dir}/${_dll_name}")
            break()
        endif()
    endforeach()
endforeach()
if(XRAY_USE_MIMALLOC)
    foreach(_dir IN LISTS _MINGW_DLL_SEARCH_DIRS)
        if(EXISTS "${_dir}/libmimalloc.dll")
            list(APPEND _XRENGINE_RUNTIME_DLLS "${_dir}/libmimalloc.dll")
            break()
        endif()
    endforeach()
endif()
if(XRAY_USE_SDL3)
    foreach(_dir IN LISTS _MINGW_DLL_SEARCH_DIRS)
        if(EXISTS "${_dir}/SDL3.dll")
            list(APPEND _XRENGINE_RUNTIME_DLLS "${_dir}/SDL3.dll")
            break()
        endif()
    endforeach()
endif()

add_custom_target(stage_windows_runtime
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${_XRENGINE_RUNTIME_DLLS} "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
    COMMENT "Staging Windows runtime DLLs"
    VERBATIM
)

if(NOT CMAKE_CROSSCOMPILING)
    # Reuse the engine's decoder in the host-side Python staging tool only.
    add_library(xray_stage_lzo SHARED tools/xray_stage_lzo.def)
    set_target_properties(xray_stage_lzo PROPERTIES LINKER_LANGUAGE CXX PREFIX ""
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tools")
    target_link_libraries(xray_stage_lzo PRIVATE xrCore)
    if(XRAY_ENABLE_TESTS AND Python3_Interpreter_FOUND)
        add_dependencies(h1_sdl3_window_input_contract stage_windows_runtime xray_stage_lzo)
        add_test(NAME windows_staging_contract
            COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/windows_staging_contract.py"
                "$<TARGET_FILE:h1_sdl3_window_input_contract>")
        set_tests_properties(windows_staging_contract PROPERTIES TIMEOUT 30)
    endif()
endif()

function(monolith_add_windows_engine_executable)
    cmake_parse_arguments(ARG "" "TARGET;BACKEND_MANIFEST;CXX_STANDARD_FEATURE" "RENDERER_LIBS;EXTRA_COMPILE_DEFS;DIRECTX_LIBS" ${ARGN})
    add_executable(${ARG_TARGET} WIN32
        src/xrEngine/x_ray.cpp
        "${ARG_BACKEND_MANIFEST}"
        src/xrEngine/resource.rc
    )
    if(ARG_CXX_STANDARD_FEATURE)
        target_compile_features(${ARG_TARGET} PRIVATE ${ARG_CXX_STANDARD_FEATURE})
    endif()
    target_include_directories(${ARG_TARGET} PRIVATE
        "${MONOLITH_SRC_ROOT}/xrEngine"
        "${MONOLITH_SRC_ROOT}"
        "${MONOLITH_SRC_ROOT}/Include"
        "${MONOLITH_SRC_ROOT}/3rd party"
        "${MONOLITH_SRC_ROOT}/3rd party/imgui"
        "${MONOLITH_SRC_ROOT}/3rd party/giflib"
        "${MONOLITH_SDK_ROOT}/include"
        "${MONOLITH_SDK_ROOT}/include/OpenAutomate"
    )
    target_compile_definitions(${ARG_TARGET} PRIVATE
        ${ARG_EXTRA_COMPILE_DEFS}
        ENGINE_BUILD
        AL_LIBTYPE_STATIC
        $<$<BOOL:${XRAY_USE_SDL3}>:XRAY_USE_SDL3>
    )
    set(_texture_tools)
    if(TARGET NVTT AND ARG_DIRECTX_LIBS)
        set(_texture_tools "NVTT,")
    endif()
    string(JOIN "," _renderer_libs_csv ${ARG_RENDERER_LIBS})
    target_link_libraries(${ARG_TARGET} PRIVATE
        "$<LINK_GROUP:RESCAN,xrEngine_lib,xrGame,${_xrr_rescan_libs}${_renderer_libs_csv},xrPhysics,xrSound,xrNetServer,xrCDB,xrParticles,xrXMLParser,xrAPI,xrCore,luabind,luajit,lua_extensions,crypto,cximage,${_texture_tools}ReShadeCompat,imgui,giflib,theora,ode,OpenAL-new,xrCPU_Pipe>"
        ${ARG_DIRECTX_LIBS}
        $<$<BOOL:${XRAY_USE_SDL3}>:SDL3::SDL3>
        $<$<NOT:$<BOOL:${XRAY_USE_SDL3}>>:dinput8>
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
    add_dependencies(${ARG_TARGET} stage_windows_runtime)
    if(TARGET xray_stage_lzo)
        add_dependencies(${ARG_TARGET} xray_stage_lzo)
    endif()
endfunction()

# Layer 2E: Main Engine Executables
if(NOT XRAY_BUILD_WINDOWS_R5_ONLY)
    if(XRAY_BUILD_COMBINED_R4_R5)
        monolith_add_windows_engine_executable(
            TARGET xrEngine
            BACKEND_MANIFEST src/xrEngine/backends/compiled_backends_r4_r5.cpp
            RENDERER_LIBS xrRender_R4 xrRender_R5 xrRender_common xrRender_VK_factories xrRender_VK_rhi imgui_dx11
            DIRECTX_LIBS d3d11 d3dx9_43 d3dx10_43 dxgi dxguid d3dcompiler d3d10
        )
        set_target_properties(xrEngine PROPERTIES XRAY_DELAY_LOAD_VULKAN TRUE)
        if(MINGW)
            target_link_options(xrEngine PRIVATE "-Wl,-Map,$<TARGET_FILE_DIR:xrEngine>/xrEngine.map")
        endif()
    else()
        monolith_add_windows_engine_executable(
            TARGET xrEngine
            BACKEND_MANIFEST src/xrEngine/backends/compiled_backends_r4.cpp
            RENDERER_LIBS xrRender_R4 xrRender_common imgui_dx11
            DIRECTX_LIBS d3d11 d3dx9_43 d3dx10_43 dxgi dxguid d3dcompiler d3d10
        )
    endif()
endif()

if(TARGET xrRender_R5 AND NOT XRAY_BUILD_COMBINED_R4_R5)
    monolith_add_windows_engine_executable(
        TARGET xrEngine_R5
        BACKEND_MANIFEST src/xrEngine/backends/compiled_backends_r5.cpp
        RENDERER_LIBS xrRender_R5 xrRender_common xrRender_VK_factories xrRender_VK_rhi
    )
    if(MINGW)
        target_link_options(xrEngine_R5 PRIVATE "-Wl,-Map,$<TARGET_FILE_DIR:xrEngine_R5>/xrEngine_R5.map")
    endif()
endif()

if(TARGET h0_render_r5_windows_smoke)
    add_dependencies(h0_render_r5_windows_smoke stage_windows_runtime)
endif()

if(XRAY_BUILD_LEGACY_R1_R3)
    if(TARGET xrRender_R1)
        monolith_add_windows_engine_executable(
            TARGET xrEngine_R1
            BACKEND_MANIFEST src/xrEngine/backends/compiled_backends_r1.cpp
            CXX_STANDARD_FEATURE cxx_std_23
            RENDERER_LIBS xrRender_R1 imgui_dx9
            DIRECTX_LIBS d3d9 d3dx9_43 dxguid
        )
    endif()
    if(TARGET xrRender_R2)
        monolith_add_windows_engine_executable(
            TARGET xrEngine_R2
            BACKEND_MANIFEST src/xrEngine/backends/compiled_backends_r2.cpp
            CXX_STANDARD_FEATURE cxx_std_23
            RENDERER_LIBS xrRender_R2 imgui_dx9
            DIRECTX_LIBS d3d9 d3dx9_43 dxguid
        )
    endif()
    if(TARGET xrRender_R3)
        monolith_add_windows_engine_executable(
            TARGET xrEngine_R3
            BACKEND_MANIFEST src/xrEngine/backends/compiled_backends_r3.cpp
            CXX_STANDARD_FEATURE cxx_std_23
            RENDERER_LIBS xrRender_R3 imgui_dx10
            DIRECTX_LIBS d3d10 d3dx10_43 d3dx9_43 dxgi dxguid d3dcompiler
        )
    endif()
endif()

# Retain the legacy launcher for explicit builds only. Windows releases use the Rust GUI.
add_executable(AnomalyLauncher WIN32 EXCLUDE_FROM_ALL
    src/launcher/anomaly_launcher_win.cpp
    src/launcher/launcher_config.cpp
    src/launcher/anomaly_launcher.rc
)
target_compile_features(AnomalyLauncher PRIVATE cxx_std_23)
target_include_directories(AnomalyLauncher PRIVATE "${MONOLITH_SRC_ROOT}/launcher")
target_link_options(AnomalyLauncher PRIVATE -municode -static -static-libgcc -static-libstdc++)
if(MINGW AND XRAY_ENABLE_X86_64_V3)
    # The launcher must run on baseline CPUs to select a compatible engine.
    target_compile_options(AnomalyLauncher PRIVATE -march=x86-64)
    target_link_options(AnomalyLauncher PRIVATE -march=x86-64)
endif()
target_link_libraries(AnomalyLauncher PRIVATE gdiplus comctl32 ole32 user32 gdi32 shell32 advapi32)
elseif(XRAY_BUILD_LINUX_FULL_ENGINE AND XRAY_BUILD_VULKAN_RHI)
find_library(ICUUC_LIBRARY NAMES icuuc libicuuc.so.78 REQUIRED)

add_executable(xrEngine
    src/xrEngine/x_ray.cpp
    src/xrEngine/backends/compiled_backends_r5.cpp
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
target_compile_definitions(xrEngine PRIVATE
    ENGINE_BUILD
    $<$<BOOL:${XRAY_USE_SDL3}>:XRAY_USE_SDL3>
)
target_link_libraries(xrEngine PRIVATE
    "$<LINK_GROUP:RESCAN,xrEngine_lib,xrGame,${_xrr_rescan_libs}xrRender_R5,xrRender_common,xrRender_VK_factories,xrRender_VK_rhi,monolith_pal,xrPhysics,xrPhysics_bullet,xrSound,xrNetServer,xrCDB,xrParticles,xrXMLParser,xrAPI,xrCore,luabind,luajit,lua_extensions,crypto,cximage,imgui,giflib,theora,ode,xrCPU_Pipe>"
    SDL3::SDL3
    ${ICUUC_LIBRARY}
    dl
    Threads::Threads
)
set_target_properties(xrEngine PROPERTIES BUILD_RPATH "$ORIGIN")
target_link_options(xrEngine PRIVATE -Wl,--disable-new-dtags)

add_executable(AnomalyVK
    src/launcher/linux_launcher.cpp
)
target_compile_features(AnomalyVK PRIVATE cxx_std_23)
endif() # WIN32 / Linux full engine

if(XRAY_BUILD_VULKAN_RHI AND EXISTS "${MONOLITH_DXC_LIBRARY}")
    set(_dxc_primary_target "")
    if(TARGET xrEngine AND (NOT WIN32 OR XRAY_BUILD_COMBINED_R4_R5))
        set(_dxc_primary_target xrEngine)
    elseif(TARGET xrEngine_R5)
        set(_dxc_primary_target xrEngine_R5)
    endif()
    if(_dxc_primary_target)
        add_custom_target(stage_dxc
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${_dxc_primary_target}>"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${MONOLITH_DXC_LIBRARY}" "$<TARGET_FILE_DIR:${_dxc_primary_target}>/${MONOLITH_DXC_NAME}"
            COMMENT "Staging ${MONOLITH_DXC_NAME} alongside ${_dxc_primary_target}"
            VERBATIM
        )
        add_dependencies(${_dxc_primary_target} stage_dxc)
        if(TARGET xrEngine_R5 AND NOT _dxc_primary_target STREQUAL "xrEngine_R5")
            add_dependencies(xrEngine_R5 stage_dxc)
        endif()
    endif()
endif()

if(WIN32 AND XRAY_ENABLE_TESTS AND Python3_Interpreter_FOUND)
    if(TARGET xrEngine AND XRAY_BUILD_COMBINED_R4_R5)
        add_test(
            NAME windows_renderer_imports_contract_combined
            COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/windows_renderer_imports_contract.py"
                --mode combined
                --exe "$<TARGET_FILE:xrEngine>"
                --check-runtime-dlls-dir "$<TARGET_FILE_DIR:xrEngine>"
        )
        set_tests_properties(windows_renderer_imports_contract_combined PROPERTIES TIMEOUT 30)
    elseif(TARGET xrEngine)
        add_test(
            NAME windows_renderer_imports_contract_r4
            COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/windows_renderer_imports_contract.py"
                --mode r4-only
                --exe "$<TARGET_FILE:xrEngine>"
        )
        set_tests_properties(windows_renderer_imports_contract_r4 PROPERTIES TIMEOUT 30)
    endif()
    if(TARGET xrEngine_R5)
        add_test(
            NAME windows_renderer_imports_contract_r5
            COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/windows_renderer_imports_contract.py"
                --mode r5-only
                --exe "$<TARGET_FILE:xrEngine_R5>"
        )
        set_tests_properties(windows_renderer_imports_contract_r5 PROPERTIES TIMEOUT 30)
    endif()
endif()

# Tests
if(XRAY_ENABLE_TESTS)
    enable_testing()
    if(CMAKE_CROSSCOMPILING AND WIN32)
        set(_H0_TEST_WORK_DIR "Z:${CMAKE_BINARY_DIR}/test_work")
    else()
        set(_H0_TEST_WORK_DIR "${CMAKE_BINARY_DIR}/test_work")
    endif()
    add_executable(h0_xrcore_smoke tests/h0_xrcore_smoke.cpp tests/xrcore_test_hooks.cpp)
    target_link_libraries(h0_xrcore_smoke PRIVATE xrCore xrr_content)
    target_compile_definitions(h0_xrcore_smoke PRIVATE
        "ANOMALY_GAME_DIR=\"${XRAY_ANOMALY_DIR}\""
        "TEST_WORK_DIR=\"${_H0_TEST_WORK_DIR}\""
    )
    add_test(NAME h0_xrcore_smoke COMMAND h0_xrcore_smoke)
    add_test(NAME xrr_content_fingerprint COMMAND h0_xrcore_smoke --xrrazom-content)
    set_tests_properties(h0_xrcore_smoke xrr_content_fingerprint PROPERTIES ENVIRONMENT "XRAY_NO_DIALOGS=1" TIMEOUT 60)

    add_executable(h0_net_packet_bounds tests/h0_net_packet_bounds.cpp)
    target_link_libraries(h0_net_packet_bounds PRIVATE xrCore)
    add_test(NAME h0_net_packet_bounds COMMAND h0_net_packet_bounds)
    add_test(NAME h0_net_packet_rejects_overflow
        COMMAND ${CMAKE_COMMAND}
            "-DTEST_PROGRAM=$<TARGET_FILE:h0_net_packet_bounds>"
            "-DTEST_EMULATOR=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/h0_net_packet_rejects_overflow.cmake")
    set_tests_properties(h0_net_packet_bounds h0_net_packet_rejects_overflow PROPERTIES
        ENVIRONMENT "XRAY_NO_DIALOGS=1" TIMEOUT 60)

    add_executable(h0_lfs_directory tests/h0_lfs_directory.cpp)
    target_link_libraries(h0_lfs_directory PRIVATE lua_extensions)
    add_test(NAME h0_lfs_directory COMMAND h0_lfs_directory)
    set_tests_properties(h0_lfs_directory PROPERTIES TIMEOUT 60)

    add_executable(xrr_crc32_contract tests/xrr_crc32_contract.cpp tests/xrcore_test_hooks.cpp)
    target_link_libraries(xrr_crc32_contract PRIVATE xrCore)
    add_test(NAME xrr_crc32_contract COMMAND xrr_crc32_contract)

    add_executable(npc_torch_motion_contract tests/npc_torch_motion_contract.cpp)
    target_link_libraries(npc_torch_motion_contract PRIVATE xrCore)
    add_test(NAME npc_torch_motion_contract COMMAND npc_torch_motion_contract)

    if(TARGET xrRender_common AND (TARGET xrRender_R5 OR TARGET xrRender_R4))
        set(_abi_objs)
        set(_abi_defs)
        add_library(renderer_abi_tu_engine OBJECT tests/renderer_abi_tu_engine.cpp)
        target_compile_features(renderer_abi_tu_engine PRIVATE cxx_std_23)
        target_compile_definitions(renderer_abi_tu_engine PRIVATE
            ENGINE_BUILD
            $<$<BOOL:${XRAY_USE_SDL3}>:XRAY_USE_SDL3>
        )
        target_include_directories(renderer_abi_tu_engine PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/tests"
            "${MONOLITH_SRC_ROOT}/xrEngine"
            "${MONOLITH_SRC_ROOT}"
            "${MONOLITH_SRC_ROOT}/Include"
            "${MONOLITH_SDK_ROOT}/include"
        )
        target_link_libraries(renderer_abi_tu_engine PRIVATE xrCore xrAPI)
        list(APPEND _abi_objs $<TARGET_OBJECTS:renderer_abi_tu_engine>)

        if(TARGET xrRender_R5)
            add_library(renderer_abi_tu_r5 OBJECT tests/renderer_abi_tu_r5.cpp)
            target_compile_features(renderer_abi_tu_r5 PRIVATE cxx_std_23)
            target_include_directories(renderer_abi_tu_r5 PRIVATE
                "${CMAKE_CURRENT_SOURCE_DIR}/tests"
                "${MONOLITH_SRC_ROOT}/Layers/xrRender_R5"
                "${MONOLITH_SRC_ROOT}/Layers/xrRender_common"
                "${MONOLITH_SRC_ROOT}"
                "${MONOLITH_SRC_ROOT}/Include"
                "${MONOLITH_SDK_ROOT}/include"
            )
            target_link_libraries(renderer_abi_tu_r5 PRIVATE xrRender_common xrCore xrAPI xrCDB xrParticles xrCPU_Pipe)
            list(APPEND _abi_objs $<TARGET_OBJECTS:renderer_abi_tu_r5>)
            list(APPEND _abi_defs XRAY_ABI_HAS_R5)
        endif()

        if(TARGET xrRender_R4)
            add_library(renderer_abi_tu_r4 OBJECT tests/renderer_abi_tu_r4.cpp)
            target_compile_features(renderer_abi_tu_r4 PRIVATE cxx_std_23)
            target_compile_definitions(renderer_abi_tu_r4 PRIVATE XRRENDER_R4_EXPORTS)
            target_include_directories(renderer_abi_tu_r4 PRIVATE
                "${CMAKE_CURRENT_SOURCE_DIR}/tests"
                "${MONOLITH_SRC_ROOT}/Layers/xrRenderPC_R4"
                "${MONOLITH_SRC_ROOT}/Layers/xrRender"
                "${MONOLITH_SRC_ROOT}/Layers/xrRenderDX10"
                "${MONOLITH_SRC_ROOT}/Layers/xrRender_common"
                "${MONOLITH_SRC_ROOT}"
                "${MONOLITH_SRC_ROOT}/Include"
                "${MONOLITH_SDK_ROOT}/include"
                "${MONOLITH_SDK_ROOT}/include/nvapi"
                "${MONOLITH_SDK_ROOT}/include/OpenAutomate"
            )
            target_include_directories(renderer_abi_tu_r4 SYSTEM AFTER PRIVATE
                "${MONOLITH_SDK_ROOT}/include/dxsdk"
            )
            target_link_libraries(renderer_abi_tu_r4 PRIVATE xrRender_common xrCore xrAPI xrCDB xrParticles xrCPU_Pipe)
            list(APPEND _abi_objs $<TARGET_OBJECTS:renderer_abi_tu_r4>)
            list(APPEND _abi_defs XRAY_ABI_HAS_R4)
        endif()

        add_executable(renderer_abi_contract
            tests/renderer_abi_contract_main.cpp
            tests/h0_render_r5_linux_host.cpp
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
            ${_abi_objs}
        )
        target_compile_features(renderer_abi_contract PRIVATE cxx_std_23)
        target_compile_definitions(renderer_abi_contract PRIVATE ${_abi_defs})
        target_include_directories(renderer_abi_contract PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/tests"
            "${MONOLITH_SRC_ROOT}"
            "${MONOLITH_SRC_ROOT}/Include"
            "${MONOLITH_SDK_ROOT}/include"
        )
        target_link_libraries(renderer_abi_contract PRIVATE xrRender_common xrSound theora xrAPI xrCore xrCDB xrParticles xrCPU_Pipe)
        if(TARGET stage_windows_runtime)
            add_dependencies(renderer_abi_contract stage_windows_runtime)
        endif()
        add_test(NAME renderer_abi_contract COMMAND renderer_abi_contract)
        set_tests_properties(renderer_abi_contract PROPERTIES ENVIRONMENT "XRAY_NO_DIALOGS=1" TIMEOUT 60)
    endif()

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
        "TEST_WORK_DIR=\"${_H0_TEST_WORK_DIR}\""
    )
    add_test(NAME h0_layer1_smoke COMMAND h0_layer1_smoke)
    set_tests_properties(h0_layer1_smoke PROPERTIES ENVIRONMENT "XRAY_NO_DIALOGS=1" TIMEOUT 60)
endif()

if(XRAY_ENABLE_TESTS AND XRAY_BUILD_LINUX_FULL_ENGINE AND NOT WIN32)
    add_executable(h0_layer2_smoke tests/h0_layer2_smoke.cpp tests/h0_layer2_image_codecs.cpp)
    set(_h0_crypto crypto)
    if(TARGET crypto_legacy_test)
        set(_h0_crypto crypto_legacy_test)
    endif()
    target_link_libraries(h0_layer2_smoke PRIVATE xrSound xrPhysics xrNetServer ${_h0_crypto} cximage theora giflib imgui)
    target_compile_definitions(h0_layer2_smoke PRIVATE
        "ANOMALY_GAME_DIR=\"${XRAY_ANOMALY_DIR}\""
        "TEST_WORK_DIR=\"${_H0_TEST_WORK_DIR}\""
        $<$<BOOL:${XRAY_PHYSICS_USE_BULLET}>:XRAY_TEST_BULLET>
    )
    add_test(NAME h0_layer2_smoke COMMAND h0_layer2_smoke)
    set_tests_properties(h0_layer2_smoke PROPERTIES ENVIRONMENT "XRAY_NO_DIALOGS=1;ALSOFT_DRIVERS=null" TIMEOUT 60)
endif()
