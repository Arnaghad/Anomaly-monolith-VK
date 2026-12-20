set(_XRENGINE_WIN32_SOURCES)
if(WIN32)
    list(APPEND _XRENGINE_WIN32_SOURCES
        "../3rd party/discord/achievement_manager.cpp"
        "../3rd party/discord/activity_manager.cpp"
        "../3rd party/discord/application_manager.cpp"
        "../3rd party/discord/core.cpp"
        "../3rd party/discord/image_manager.cpp"
        "../3rd party/discord/lobby_manager.cpp"
        "../3rd party/discord/network_manager.cpp"
        "../3rd party/discord/overlay_manager.cpp"
        "../3rd party/discord/relationship_manager.cpp"
        "../3rd party/discord/storage_manager.cpp"
        "../3rd party/discord/store_manager.cpp"
        "../3rd party/discord/types.cpp"
        "../3rd party/discord/user_manager.cpp"
        "../3rd party/discord/voice_manager.cpp"
        Device_wndproc.cpp
        Text_Console.cpp
        Text_Console_WndProc.cpp
        tntQAVI.cpp
        xr_input_xinput.cpp
    )
else()
    list(APPEND _XRENGINE_WIN32_SOURCES
        EngineAPI.cpp
        GIFResource.cpp
        xr_ioc_cmd.cpp
    )
endif()

set(_XRENGINE_GENERATED_SOURCES)
if(XRAY_USE_SDL3)
    set(_STALKER_ICON_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/stalker_icon_ico.h")
    add_custom_command(
        OUTPUT "${_STALKER_ICON_HEADER}"
        COMMAND "${CMAKE_COMMAND}"
            -DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/stalker_cs.ico
            -DOUTPUT=${_STALKER_ICON_HEADER}
            -DSYMBOL=kStalkerIconIco
            -P "${CMAKE_SOURCE_DIR}/cmake/embed_binary.cmake"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/stalker_cs.ico"
            "${CMAKE_SOURCE_DIR}/cmake/embed_binary.cmake"
        COMMENT "Embedding stalker_cs.ico into stalker_icon_ico.h"
        VERBATIM
    )
    list(APPEND _XRENGINE_GENERATED_SOURCES "${_STALKER_ICON_HEADER}")
endif()

add_library(xrEngine_lib STATIC
    ${_XRENGINE_WIN32_SOURCES}
    ${_XRENGINE_GENERATED_SOURCES}
    ai_script_lua_debug.cpp
    ai_script_lua_extension.cpp
    bone.cpp
    CameraBase.cpp
    CameraManager.cpp
    cf_dynamic_mesh.cpp
    CustomHUD.cpp
    defines.cpp
    device.cpp
    MonitorList.cpp
    Device_create.cpp
    Device_destroy.cpp
    Device_Initialize.cpp
    Device_Misc.cpp
    Device_overdraw.cpp
    edit_actions.cpp
    Effector.cpp
    EffectorPP.cpp
    Engine.cpp
    Envelope.cpp
    Environment.cpp
    Environment_misc.cpp
    Environment_render.cpp
    EventAPI.cpp
    FDemoPlay.cpp
    FDemoRecord.cpp
    Feel_Touch.cpp
    Feel_Vision.cpp
    fmesh.cpp
    GameFont.cpp
    GameMtlLib.cpp
    GameMtlLib_Engine.cpp
    ICollidable.cpp
    IGame_Level.cpp
    IGame_Level_check_textures.cpp
    IGame_ObjectPool.cpp
    IGame_Persistent.cpp
    IInputReceiver.cpp
    imgui_base.cpp
    imgui_base_input.cpp
    imgui_helper.cpp
    interp.cpp
    IRenderable.cpp
    ISheduled.cpp
    LightAnimLibrary.cpp
    line_editor.cpp
    line_edit_control.cpp
    mailSlot.cpp
    MbHelpers.cpp
    motion.cpp
    ObjectAnimator.cpp
    ObjectDump.cpp
    perlin.cpp
    phdebug.cpp
    PS_instance.cpp
    pure.cpp
    pure_relcase.cpp
    Rain.cpp
    IRender.cpp
    shader_bus.cpp
    SkeletonMotions.cpp
    StatGraph.cpp
    Stats.cpp
    stdafx.cpp
    thunderbolt.cpp
    xrHemisphere.cpp
    xrImage_Resampler.cpp
    xrSASH.cpp
    xrSheduler.cpp
    xrTheora_Stream.cpp
    xrTheora_Surface.cpp
    xrTheora_Surface_mmx.cpp
    xr_collide_form.cpp
    xr_efflensflare.cpp
    Xr_input.cpp
    XR_IOConsole.cpp
    XR_IOConsole_callback.cpp
    XR_IOConsole_control.cpp
    XR_IOConsole_get.cpp
    xr_object.cpp
    xr_object_list.cpp
    _scripting.cpp
)

if(XRAY_ENABLE_XRRAZOM)
    set_property(SOURCE device.cpp APPEND PROPERTY COMPILE_DEFINITIONS XRAY_ENABLE_XRRAZOM)
endif()

target_include_directories(xrEngine_lib
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${MONOLITH_SRC_ROOT}"
        "${MONOLITH_SRC_ROOT}/Include"
        "${MONOLITH_SRC_ROOT}/3rd party"
        "${MONOLITH_SRC_ROOT}/3rd party/imgui"
        "${MONOLITH_SRC_ROOT}/3rd party/giflib"
        "${MONOLITH_SDK_ROOT}/include"
        "${MONOLITH_SDK_ROOT}/include/OpenAutomate"
)
if(XRAY_USE_SDL3)
    target_include_directories(xrEngine_lib PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/generated"
    )
endif()
if(WIN32)
    target_include_directories(xrEngine_lib SYSTEM AFTER PRIVATE
        "${MONOLITH_SDK_ROOT}/include/dxsdk"
    )
endif()

target_compile_definitions(xrEngine_lib
    PRIVATE
        ENGINE_BUILD
        $<$<BOOL:${WIN32}>:AL_LIBTYPE_STATIC>
        $<$<OR:$<NOT:$<BOOL:${WIN32}>>,$<BOOL:${XRAY_BUILD_WINDOWS_R5_ONLY}>>:XRAY_NATIVE_R5>
        $<$<NOT:$<BOOL:${WIN32}>>:XRAY_ENABLE_R5_BRIDGE>
    PUBLIC
        $<$<BOOL:${XRAY_USE_SDL3}>:XRAY_USE_SDL3>
)

target_link_libraries(xrEngine_lib PUBLIC
    xrCore
    xrAPI
    xrCDB
    xrCPU_Pipe
    xrParticles
    xrXMLParser
    xrNetServer
    xrPhysics
    xrSound
    ode
    luajit
    luabind
    lua_extensions
    imgui
    giflib
    theora
    crypto
    cximage
    $<$<BOOL:${XRAY_USE_SDL3}>:SDL3::SDL3>
)

if(WIN32)
    target_link_libraries(xrEngine_lib PUBLIC
        OpenAL-new
        $<$<NOT:$<BOOL:${XRAY_BUILD_WINDOWS_R5_ONLY}>>:NVTT>
        ReShadeCompat
        vfw32
        winmm
        $<$<NOT:$<BOOL:${XRAY_USE_SDL3}>>:dinput8>
        dsound
        "${MONOLITH_SDK_ROOT}/libraries/x64/discord_game_sdk.lib"
    )
else()
    target_link_libraries(xrEngine_lib PRIVATE
        xrRender_R5
        xrRender_VK_factories
        monolith_pal
    )
endif()
