add_library(lua_extensions STATIC
    base.cpp
    lfs.c
    lj_bc_migrate.c
    lmarshal.c
    scop_save_migrator.cpp
    luasocket/auxiliar.c
    luasocket/buffer.c
    luasocket/compat.c
    luasocket/except.c
    luasocket/inet.c
    luasocket/io.c
    luasocket/luasocket.c
    luasocket/mime.c
    luasocket/options.c
    luasocket/select.c
    luasocket/tcp.c
    luasocket/timeout.c
    luasocket/udp.c
    $<$<BOOL:${WIN32}>:luasocket/wsocket.c>
    $<$<NOT:$<BOOL:${WIN32}>>:luasocket/usocket.c>
    luapanda.cpp
    script_additional_libs.cpp
)

target_include_directories(lua_extensions PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${MONOLITH_SRC_ROOT}"
)

target_link_libraries(lua_extensions PUBLIC
    luajit
    xrCore
    $<$<BOOL:${WIN32}>:ws2_32>
)
