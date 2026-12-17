if(NOT DEFINED INPUT OR NOT DEFINED OUTPUT OR NOT DEFINED SYMBOL)
    message(FATAL_ERROR "embed_binary.cmake requires -DINPUT=... -DOUTPUT=... -DSYMBOL=...")
endif()

if(NOT EXISTS "${INPUT}")
    message(FATAL_ERROR "Input file does not exist: ${INPUT}")
endif()

file(SIZE "${INPUT}" _size)
get_filename_component(_out_dir "${OUTPUT}" DIRECTORY)
file(MAKE_DIRECTORY "${_out_dir}")

file(WRITE "${OUTPUT}.tmp" "#pragma once\n\ninline constexpr unsigned char ${SYMBOL}[] = {\n")

set(_offset 0)
set(_chunk_size 4096)
while(_offset LESS _size)
    file(READ "${INPUT}" _hex OFFSET ${_offset} LIMIT ${_chunk_size} HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _bytes "${_hex}")
    file(APPEND "${OUTPUT}.tmp" "    ${_bytes}\n")
    math(EXPR _offset "${_offset} + ${_chunk_size}")
endwhile()

file(APPEND "${OUTPUT}.tmp" "};\n")
execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${OUTPUT}.tmp" "${OUTPUT}")
file(REMOVE "${OUTPUT}.tmp")
