add_library(giflib STATIC
    dgif_lib.c
    egif_lib.c
    gifalloc.c
    gif_err.c
    gif_font.c
    gif_hash.c
    openbsd-reallocarray.c
)

target_include_directories(giflib PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
