find_package(Vulkan QUIET)
if(NOT Vulkan_FOUND)
    find_path(Vulkan_INCLUDE_DIR NAMES vulkan/vulkan.h)
    find_library(Vulkan_LIBRARY NAMES vulkan-1 vulkan)
    if(NOT Vulkan_INCLUDE_DIR OR NOT Vulkan_LIBRARY)
        message(FATAL_ERROR "Vulkan headers and library are required for xrRender_VK_rhi")
    endif()
    add_library(Vulkan::Vulkan UNKNOWN IMPORTED)
    set_target_properties(Vulkan::Vulkan PROPERTIES
        IMPORTED_LOCATION "${Vulkan_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${Vulkan_INCLUDE_DIR}"
    )
endif()

add_library(xrRender_VK_rhi STATIC
    rhi/rhi_device.cpp
    rhi/shader_disk_cache.cpp
    rhi/shader_compiler.cpp
    vulkan/vulkan_diagnostics.cpp
    vulkan/vulkan_memory.cpp
    vulkan/vulkan_performance.cpp
    vulkan/vulkan_platform_surface.cpp
    vulkan/vulkan_runtime_probe.cpp
    vulkan/vulkan_device_memory.cpp
    vulkan/vulkan_resource_operations.cpp
    vulkan/vulkan_render_passes.cpp
    vulkan/vulkan_material_resources.cpp
    vulkan/vulkan_capture.cpp
    vulkan/vulkan_backend.cpp
    vulkan/vk_render_thread.cpp
    vulkan/vk_secondary_recorder.cpp
    vulkan/material_contract.cpp
    dds/dds_loader.cpp
    ui/vk_texture_manager.cpp
    ui/vk_ui_renderer.cpp
    scene/vk_level_loader.cpp
    scene/vk_ogf_loader.cpp
    scene/vk_scene_renderer.cpp
    scene/vk_gpu_skinning.cpp
    scene/vk_runtime_lod.cpp
    materials/vk_material_library.cpp
    materials/vk_advanced_shading.cpp
    effects/vk_detail_grass.cpp
    effects/vk_particles_wallmarks.cpp
    effects/vk_soft_particles.cpp
    effects/vk_environment_weather.cpp
    postprocess/vk_postprocess_stack.cpp
    postprocess/vk_taa.cpp
    shadows/vk_lru_shadow_atlas.cpp
)

target_compile_features(xrRender_VK_rhi PUBLIC cxx_std_23)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(xrRender_VK_rhi PRIVATE "$<$<NOT:$<CONFIG:Debug>>:-fstrict-aliasing>")
endif()
target_compile_definitions(xrRender_VK_rhi PUBLIC
    XRAY_RENDER_VULKAN_BUILDING=1
)
target_include_directories(xrRender_VK_rhi PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
set(vulkan_link_library Vulkan::Vulkan)
if(MINGW AND XRAY_BUILD_COMBINED_R4_R5)
    # Keep Vulkan optional when combined xrEngine.exe starts in R4 mode.
    set(_vulkan_import_lib "")
    get_target_property(_vulkan_import_lib Vulkan::Vulkan IMPORTED_LOCATION)
    if(NOT _vulkan_import_lib)
        get_target_property(_vulkan_import_lib Vulkan::Vulkan IMPORTED_IMPLIB)
    endif()
    if(NOT _vulkan_import_lib AND Vulkan_LIBRARY)
        set(_vulkan_import_lib "${Vulkan_LIBRARY}")
    endif()
    if(NOT _vulkan_import_lib OR NOT EXISTS "${_vulkan_import_lib}")
        message(FATAL_ERROR "Cannot locate Vulkan import library for delay-load generation (got '${_vulkan_import_lib}')")
    endif()

    if(NOT CMAKE_NM)
        find_program(CMAKE_NM NAMES x86_64-w64-mingw32-nm nm)
    endif()
    if(NOT CMAKE_DLLTOOL)
        find_program(CMAKE_DLLTOOL NAMES x86_64-w64-mingw32-dlltool dlltool)
    endif()
    if(NOT CMAKE_NM OR NOT CMAKE_DLLTOOL)
        message(FATAL_ERROR "CMAKE_NM and CMAKE_DLLTOOL are required to generate libvulkan-delay.a")
    endif()

    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_vulkan_import_lib}")
    execute_process(COMMAND "${CMAKE_NM}" --defined-only --format=posix "${_vulkan_import_lib}"
        OUTPUT_VARIABLE vulkan_symbols COMMAND_ERROR_IS_FATAL ANY)
    string(REGEX MATCHALL "(^|\n)vk[A-Za-z0-9_]+ T" vulkan_exports "${vulkan_symbols}")
    if(NOT vulkan_exports)
        message(FATAL_ERROR "No Vulkan entry points found in ${_vulkan_import_lib}")
    endif()
    set(vulkan_def "EXPORTS\n")
    foreach(vulkan_export IN LISTS vulkan_exports)
        string(REGEX REPLACE "[\n ]|T$" "" vulkan_symbol "${vulkan_export}")
        string(APPEND vulkan_def "    ${vulkan_symbol}\n")
    endforeach()
    set(vulkan_def_path "${CMAKE_CURRENT_BINARY_DIR}/vulkan-delay.def")
    set(vulkan_delay_path "${CMAKE_CURRENT_BINARY_DIR}/libvulkan-delay.a")
    file(WRITE "${vulkan_def_path}" "${vulkan_def}")
    execute_process(COMMAND "${CMAKE_DLLTOOL}" -m i386:x86-64 -D vulkan-1.dll
        -d "${vulkan_def_path}" -y "${vulkan_delay_path}" COMMAND_ERROR_IS_FATAL ANY)
    if(NOT EXISTS "${vulkan_delay_path}")
        message(FATAL_ERROR "Failed to generate Vulkan delay-load library: ${vulkan_delay_path}")
    endif()

    add_library(xr_vulkan_delay INTERFACE)
    target_include_directories(xr_vulkan_delay SYSTEM INTERFACE
        "$<TARGET_PROPERTY:Vulkan::Vulkan,INTERFACE_INCLUDE_DIRECTORIES>")
    target_link_libraries(xr_vulkan_delay INTERFACE "${vulkan_delay_path}" delayimp)
    set(vulkan_link_library "$<IF:$<BOOL:$<TARGET_PROPERTY:XRAY_DELAY_LOAD_VULKAN>>,xr_vulkan_delay,Vulkan::Vulkan>")
endif()

target_link_libraries(xrRender_VK_rhi PUBLIC
    monolith_pal
    spirv_reflect
    "${vulkan_link_library}"
    SDL3::SDL3
)
