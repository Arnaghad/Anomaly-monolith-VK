add_library(luabind STATIC
    luabind/src/class.cpp
    luabind/src/class_info.cpp
    luabind/src/class_registry.cpp
    luabind/src/class_rep.cpp
    luabind/src/create_class.cpp
    luabind/src/error.cpp
    luabind/src/find_best_match.cpp
    luabind/src/function.cpp
    luabind/src/implicit_cast.cpp
    luabind/src/link_compatibility.cpp
    luabind_memory.cpp
    luabind/src/object.cpp
    luabind/src/object_rep.cpp
    luabind/src/open.cpp
    luabind/src/pcall.cpp
    luabind/src/ref.cpp
    luabind/src/scope.cpp
    luabind/src/stack_content_by_name.cpp
    luabind/src/weak_ref.cpp
    luabind/src/wrapper_base.cpp
)

target_include_directories(luabind
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${MONOLITH_SDK_ROOT}/include"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/luabind/src"
)

target_compile_definitions(luabind
    PRIVATE
        LUABIND_BUILDING
        _HAS_ITERATOR_DEBUGGING=0
    PUBLIC
        LUABIND_NO_EXCEPTIONS
)

target_link_libraries(luabind PUBLIC
    luajit
    xrCore
)
