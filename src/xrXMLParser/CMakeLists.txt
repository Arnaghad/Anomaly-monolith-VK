add_library(xrXMLParser STATIC
    StdAfx.cpp
    tinyxml.cpp
    tinyxmlerror.cpp
    tinyxmlparser.cpp
    xrXMLParser.cpp
)

target_include_directories(xrXMLParser PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${MONOLITH_SRC_ROOT}"
    "${MONOLITH_SDK_ROOT}/include"
)

target_compile_definitions(xrXMLParser PRIVATE XRXMLPARSER_EXPORTS)

target_link_libraries(xrXMLParser PUBLIC xrCore)
