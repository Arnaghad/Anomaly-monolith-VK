add_library(xrSound STATIC
    guids.cpp
    NotificationClient.cpp
    OpenALDeviceList.cpp
    sound.cpp
    SoundRender_Cache.cpp
    SoundRender_Core.cpp
    SoundRender_CoreA.cpp
    SoundRender_Core_Processor.cpp
    SoundRender_Core_SourceManager.cpp
    SoundRender_Core_StartStop.cpp
    SoundRender_Emitter.cpp
    SoundRender_Emitter_FSM.cpp
    SoundRender_Emitter_StartStop.cpp
    SoundRender_Emitter_streamer.cpp
    SoundRender_Environment.cpp
    SoundRender_Source.cpp
    SoundRender_Source_loader.cpp
    SoundRender_Target.cpp
    SoundRender_TargetA.cpp
    stdafx.cpp
)

target_include_directories(xrSound PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${MONOLITH_SRC_ROOT}"
    "${MONOLITH_SDK_ROOT}/include"
)

target_compile_definitions(xrSound PRIVATE XRSOUND_EXPORTS)

target_link_libraries(xrSound PUBLIC
    xrCore
    xrCDB
    OpenAL-new
    "${VORBISFILE_LIBRARY}"
    "${VORBIS_LIBRARY}"
    "${OGG_LIBRARY}"
    ole32
    uuid
)
