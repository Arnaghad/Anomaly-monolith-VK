# Portable C sources for libtheora (excludes 7 x86_vc inline-asm files for x64 MinGW builds).
add_library(theora STATIC
    lib/analyze.c
    lib/apiwrapper.c
    lib/bitpack.c
    lib/cpu.c
    lib/decapiwrapper.c
    lib/decinfo.c
    lib/decode.c
    lib/dequant.c
    lib/encapiwrapper.c
    lib/encfrag.c
    lib/encinfo.c
    lib/encode.c
    lib/enquant.c
    lib/fdct.c
    lib/fragment.c
    lib/huffdec.c
    lib/huffenc.c
    lib/idct.c
    lib/info.c
    lib/internal.c
    lib/mathops.c
    lib/mcenc.c
    lib/quant.c
    lib/rate.c
    lib/state.c
    lib/tokenize.c
)

target_include_directories(theora
    PUBLIC
        "${MONOLITH_SDK_ROOT}/include"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/lib"
)

target_link_libraries(theora PUBLIC "${OGG_LIBRARY}")
