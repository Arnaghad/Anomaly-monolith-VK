add_library(xrCore STATIC
    $<$<BOOL:${WIN32}>:blackbox/BlackBoxUI.cpp>
    $<$<BOOL:${WIN32}>:blackbox/BSUFunctions.cpp>
    $<$<BOOL:${WIN32}>:blackbox/CrashHandler.cpp>
    $<$<BOOL:${WIN32}>:blackbox/GetLoadedModules.cpp>
    $<$<BOOL:${WIN32}>:blackbox/IsNT.cpp>
    $<$<BOOL:${WIN32}>:blackbox/NT4ProcessInfo.cpp>
    $<$<BOOL:${WIN32}>:blackbox/stdafx_.cpp>
    $<$<BOOL:${WIN32}>:blackbox/TLHELPProcessInfo.cpp>
    $<$<NOT:$<BOOL:${WIN32}>>:pal/win32_compat.cpp>
    clsid.cpp
    cpuid.cpp
    crc32.cpp
    dump_string.cpp
    ShaderSourceCRC.cpp
    FileSystem.cpp
    $<$<BOOL:${WIN32}>:FileSystem_borland.cpp>
    file_stream_reader.cpp
    FS.cpp
    FTimer.cpp
    LocatorAPI.cpp
    LocatorAPI_auth.cpp
    LocatorAPI_defs.cpp
    Lock.cpp
    log.cpp
    LzHuf.cpp
    lzo_compressor.cpp
    memory_allocation_stats.cpp
    memory_monitor.cpp
    memory_usage.cpp
    mezz_stringbuffer.cpp
    Model.cpp
    NET_utils.cpp
    os_clipboard.cpp
    ppmd_compressor.cpp
    rt_compressor.cpp
    rt_compressor9.cpp
    rt_lzo1x_1.cpp
    rt_lzo1x_9x.cpp
    rt_lzo1x_d1.cpp
    rt_lzo1x_d2.cpp
    rt_lzo1x_d3.cpp
    rt_lzo_init.cpp
    ScopeLock.cpp
    stdafx.cpp
    stream_reader.cpp
    string_concatenations.cpp
    xrCore.cpp
    $<$<BOOL:${WIN32}>:xrDebugNew.cpp>
    $<$<NOT:$<BOOL:${WIN32}>>:xrDebug_posix.cpp>
    xrMemory.cpp
    xrMemory_align.cpp
    xrMemory_debug.cpp
    xrMemory_POOL.cpp
    xrMemory_pso_Copy.cpp
    xrMemory_pso_Fill.cpp
    xrMemory_pso_Fill32.cpp
    xrMemory_subst_borland.cpp
    xrMemory_subst_msvc.cpp
    xrsharedmem.cpp
    xrstring.cpp
    xrSyncronize.cpp
    Xr_ini.cpp
    xr_shared.cpp
    xr_trims.cpp
    _compressed_normal.cpp
    _math.cpp
    _sphere.cpp
    _std_extensions.cpp
)

target_include_directories(xrCore PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${MONOLITH_SRC_ROOT}"
    "${MONOLITH_SRC_ROOT}/3rd party"
    "${MONOLITH_SRC_ROOT}/3rd party/robin_hood"
    "${MONOLITH_SRC_ROOT}/3rd party/fastdelegate"
    "${MONOLITH_SRC_ROOT}/3rd party/fast_dynamic_cast"
    "${MONOLITH_SRC_ROOT}/3rd party/optick-git/src"
    "${MONOLITH_SDK_ROOT}/include"
)

target_compile_definitions(xrCore
    PRIVATE
        XRCORE_EXPORTS
        PURE_ALLOC
    PUBLIC
        $<$<BOOL:${XRAY_USE_MIMALLOC}>:XRAY_USE_MIMALLOC=1>
)

target_link_libraries(xrCore PRIVATE monolith_pal)
target_link_libraries(xrCore PUBLIC
    $<$<BOOL:${XRAY_USE_MIMALLOC}>:mimalloc>
    $<$<BOOL:${WIN32}>:dbghelp>
    $<$<BOOL:${WIN32}>:winmm>
    $<$<BOOL:${WIN32}>:shlwapi>
    $<$<BOOL:${WIN32}>:psapi>
    $<$<BOOL:${WIN32}>:ole32>
    $<$<BOOL:${WIN32}>:comdlg32>
    $<$<BOOL:${WIN32}>:ws2_32>
)

if(MINGW OR CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set_source_files_properties(
        rt_lzo1x_1.cpp
        rt_lzo1x_9x.cpp
        rt_lzo1x_d1.cpp
        rt_lzo1x_d2.cpp
        rt_lzo1x_d3.cpp
        LzHuf.cpp
        ppmd_compressor.cpp
        PROPERTIES COMPILE_OPTIONS "-O2;-fno-tree-vectorize;-fno-tree-slp-vectorize;-fno-tree-loop-distribute-patterns"
    )
endif()
