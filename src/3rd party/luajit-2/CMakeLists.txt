if(NOT WIN32)
    enable_language(ASM)
endif()

set(LUAJIT_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/gen")
file(MAKE_DIRECTORY "${LUAJIT_GEN_DIR}")

set(LUAJIT_LIB_SRCS
    lib_base.c
    lib_math.c
    lib_bit.c
    lib_string.c
    lib_table.c
    lib_io.c
    lib_os.c
    lib_package.c
    lib_debug.c
    lib_jit.c
    lib_ffi.c
    lib_buffer.c
)
set(LUAJIT_LIB_SRCS_ABS)
foreach(_src IN LISTS LUAJIT_LIB_SRCS)
    list(APPEND LUAJIT_LIB_SRCS_ABS "${CMAKE_CURRENT_SOURCE_DIR}/src/${_src}")
endforeach()

# LuaJIT 2.1 GC64 (LJ_GC64=1, LJ_FR2=1) on x86_64 uses vm_x64.dasc.
set(_DASM_FLAGS -LN -D ENDIAN_LE -D P64 -D JIT -D FFI -D FPU -D HFABI -D VER=)
if(WIN32)
    list(APPEND _DASM_FLAGS -D WIN)
    set(_LJ_TARGET_OS_DEF "-DLUAJIT_OS=LUAJIT_OS_WINDOWS")
    set(_LJ_VM_MODE peobj)
    set(_LJ_VM_OUT "${LUAJIT_GEN_DIR}/lj_vm.obj")
else()
    set(_LJ_TARGET_OS_DEF "-DLUAJIT_OS=LUAJIT_OS_LINUX")
    set(_LJ_VM_MODE elfasm)
    set(_LJ_VM_OUT "${LUAJIT_GEN_DIR}/lj_vm.S")
endif()

if(CMAKE_CROSSCOMPILING)
    find_program(LUAJIT_HOST_CC NAMES cc gcc clang REQUIRED NO_CMAKE_FIND_ROOT_PATH)
    set(_MINILUA_CMD "${LUAJIT_GEN_DIR}/minilua_host")
    set(_BUILDVM_CMD "${LUAJIT_GEN_DIR}/buildvm_host")

    add_custom_command(
        OUTPUT "${_MINILUA_CMD}"
        COMMAND "${LUAJIT_HOST_CC}" -O2
            "${CMAKE_CURRENT_SOURCE_DIR}/src/host/minilua.c"
            -lm -o "${_MINILUA_CMD}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/host/minilua.c"
        COMMENT "Building host LuaJIT 2.1 minilua_host"
    )
    set(_MINILUA_DEP "${_MINILUA_CMD}")

    add_custom_command(
        OUTPUT "${LUAJIT_GEN_DIR}/luajit.h"
        COMMAND "${_MINILUA_CMD}" "${CMAKE_CURRENT_SOURCE_DIR}/src/host/genversion.lua"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/luajit_rolling.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/.relver"
            "${LUAJIT_GEN_DIR}/luajit.h"
        DEPENDS
            "${_MINILUA_CMD}"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/host/genversion.lua"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/luajit_rolling.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/.relver"
        COMMENT "Generating LuaJIT 2.1 luajit.h"
    )

    add_custom_command(
        OUTPUT "${LUAJIT_GEN_DIR}/buildvm_arch.h"
        COMMAND "${_MINILUA_CMD}" "${CMAKE_CURRENT_SOURCE_DIR}/dynasm/dynasm.lua"
            ${_DASM_FLAGS}
            -o "${LUAJIT_GEN_DIR}/buildvm_arch.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/vm_x64.dasc"
        DEPENDS
            "${_MINILUA_CMD}"
            "${CMAKE_CURRENT_SOURCE_DIR}/dynasm/dynasm.lua"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/vm_x64.dasc"
        COMMENT "Generating LuaJIT 2.1 GC64 buildvm_arch.h"
    )

    add_custom_command(
        OUTPUT "${_BUILDVM_CMD}"
        COMMAND "${LUAJIT_HOST_CC}" -O2
            "-I${LUAJIT_GEN_DIR}"
            "-I${CMAKE_CURRENT_SOURCE_DIR}/src"
            "-I${CMAKE_CURRENT_SOURCE_DIR}/dynasm"
            -DLUAJIT_TARGET=LUAJIT_ARCH_X64
            ${_LJ_TARGET_OS_DEF}
            -D_CRT_SECURE_NO_DEPRECATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src/host/buildvm.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/host/buildvm_peobj.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/host/buildvm_lib.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/host/buildvm_asm.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/host/buildvm_fold.c"
            -o "${_BUILDVM_CMD}"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/src/host/buildvm.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/host/buildvm_peobj.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/host/buildvm_lib.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/host/buildvm_asm.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/host/buildvm_fold.c"
            "${LUAJIT_GEN_DIR}/buildvm_arch.h"
            "${LUAJIT_GEN_DIR}/luajit.h"
        COMMENT "Building host LuaJIT 2.1 buildvm_host"
    )
    set(_BUILDVM_DEP "${_BUILDVM_CMD}")
else()
    add_executable(luajit_minilua
        src/host/minilua.c
    )
    if(WIN32)
        target_compile_definitions(luajit_minilua PRIVATE _CRT_SECURE_NO_DEPRECATE)
    else()
        target_link_libraries(luajit_minilua PRIVATE m)
    endif()
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        target_compile_options(luajit_minilua PRIVATE -fno-lto)
        target_link_options(luajit_minilua PRIVATE -fno-lto)
    endif()

    add_custom_command(
        OUTPUT "${LUAJIT_GEN_DIR}/luajit.h"
        COMMAND luajit_minilua "${CMAKE_CURRENT_SOURCE_DIR}/src/host/genversion.lua"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/luajit_rolling.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/.relver"
            "${LUAJIT_GEN_DIR}/luajit.h"
        DEPENDS
            luajit_minilua
            "${CMAKE_CURRENT_SOURCE_DIR}/src/host/genversion.lua"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/luajit_rolling.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/.relver"
        COMMENT "Generating LuaJIT 2.1 luajit.h"
    )

    add_custom_command(
        OUTPUT "${LUAJIT_GEN_DIR}/buildvm_arch.h"
        COMMAND luajit_minilua "${CMAKE_CURRENT_SOURCE_DIR}/dynasm/dynasm.lua"
            ${_DASM_FLAGS}
            -o "${LUAJIT_GEN_DIR}/buildvm_arch.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/vm_x64.dasc"
        DEPENDS
            luajit_minilua
            "${CMAKE_CURRENT_SOURCE_DIR}/dynasm/dynasm.lua"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/vm_x64.dasc"
        COMMENT "Generating LuaJIT 2.1 GC64 buildvm_arch.h"
    )

    add_executable(luajit_buildvm
        src/host/buildvm.c
        src/host/buildvm_peobj.c
        src/host/buildvm_lib.c
        src/host/buildvm_asm.c
        src/host/buildvm_fold.c
        "${LUAJIT_GEN_DIR}/buildvm_arch.h"
        "${LUAJIT_GEN_DIR}/luajit.h"
    )
    target_include_directories(luajit_buildvm PRIVATE
        "${LUAJIT_GEN_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/dynasm"
    )
    target_compile_definitions(luajit_buildvm PRIVATE
        LUAJIT_TARGET=LUAJIT_ARCH_X64
        ${_LJ_TARGET_OS_DEF}
    )
    if(WIN32)
        target_compile_definitions(luajit_buildvm PRIVATE _CRT_SECURE_NO_DEPRECATE)
    endif()
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        target_compile_options(luajit_buildvm PRIVATE -fno-lto)
        target_link_options(luajit_buildvm PRIVATE -fno-lto)
    endif()

    set(_MINILUA_CMD luajit_minilua)
    set(_BUILDVM_CMD luajit_buildvm)
    set(_MINILUA_DEP luajit_minilua)
    set(_BUILDVM_DEP luajit_buildvm)
endif()

add_custom_command(
    OUTPUT "${_LJ_VM_OUT}"
    COMMAND "${_BUILDVM_CMD}" -m ${_LJ_VM_MODE} -o "${_LJ_VM_OUT}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src"
    DEPENDS "${_BUILDVM_DEP}"
    COMMENT "Generating LuaJIT 2.1 GC64 VM (${_LJ_VM_MODE})"
)
add_custom_command(
    OUTPUT "${LUAJIT_GEN_DIR}/lj_bcdef.h"
    COMMAND "${_BUILDVM_CMD}" -m bcdef -o "${LUAJIT_GEN_DIR}/lj_bcdef.h" ${LUAJIT_LIB_SRCS}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src"
    DEPENDS "${_BUILDVM_DEP}" ${LUAJIT_LIB_SRCS_ABS}
    COMMENT "Generating LuaJIT lj_bcdef.h"
)
add_custom_command(
    OUTPUT "${LUAJIT_GEN_DIR}/lj_ffdef.h"
    COMMAND "${_BUILDVM_CMD}" -m ffdef -o "${LUAJIT_GEN_DIR}/lj_ffdef.h" ${LUAJIT_LIB_SRCS}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src"
    DEPENDS "${_BUILDVM_DEP}" ${LUAJIT_LIB_SRCS_ABS}
    COMMENT "Generating LuaJIT lj_ffdef.h"
)
add_custom_command(
    OUTPUT "${LUAJIT_GEN_DIR}/lj_libdef.h"
    COMMAND "${_BUILDVM_CMD}" -m libdef -o "${LUAJIT_GEN_DIR}/lj_libdef.h" ${LUAJIT_LIB_SRCS}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src"
    DEPENDS "${_BUILDVM_DEP}" ${LUAJIT_LIB_SRCS_ABS}
    COMMENT "Generating LuaJIT lj_libdef.h"
)
add_custom_command(
    OUTPUT "${LUAJIT_GEN_DIR}/lj_recdef.h"
    COMMAND "${_BUILDVM_CMD}" -m recdef -o "${LUAJIT_GEN_DIR}/lj_recdef.h" ${LUAJIT_LIB_SRCS}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src"
    DEPENDS "${_BUILDVM_DEP}" ${LUAJIT_LIB_SRCS_ABS}
    COMMENT "Generating LuaJIT lj_recdef.h"
)
add_custom_command(
    OUTPUT "${LUAJIT_GEN_DIR}/vmdef.lua"
    COMMAND "${_BUILDVM_CMD}" -m vmdef -o "${LUAJIT_GEN_DIR}/vmdef.lua" ${LUAJIT_LIB_SRCS}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src"
    DEPENDS "${_BUILDVM_DEP}" ${LUAJIT_LIB_SRCS_ABS}
    COMMENT "Generating LuaJIT vmdef.lua"
)
add_custom_command(
    OUTPUT "${LUAJIT_GEN_DIR}/lj_folddef.h"
    COMMAND "${_BUILDVM_CMD}" -m folddef -o "${LUAJIT_GEN_DIR}/lj_folddef.h" lj_opt_fold.c
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src"
    DEPENDS "${_BUILDVM_DEP}" "${CMAKE_CURRENT_SOURCE_DIR}/src/lj_opt_fold.c"
    COMMENT "Generating LuaJIT lj_folddef.h"
)

add_custom_target(luajit_codegen DEPENDS
    "${LUAJIT_GEN_DIR}/luajit.h"
    "${_LJ_VM_OUT}"
    "${LUAJIT_GEN_DIR}/lj_bcdef.h"
    "${LUAJIT_GEN_DIR}/lj_ffdef.h"
    "${LUAJIT_GEN_DIR}/lj_libdef.h"
    "${LUAJIT_GEN_DIR}/lj_recdef.h"
    "${LUAJIT_GEN_DIR}/vmdef.lua"
    "${LUAJIT_GEN_DIR}/lj_folddef.h"
)

if(WIN32)
    set_source_files_properties("${_LJ_VM_OUT}" PROPERTIES
        EXTERNAL_OBJECT TRUE
        GENERATED TRUE
    )
else()
    set_source_files_properties("${_LJ_VM_OUT}" PROPERTIES
        GENERATED TRUE
    )
endif()

add_library(luajit STATIC
    src/lj_assert.c
    src/lj_alloc.c
    src/lj_api.c
    src/lj_asm.c
    src/lj_bc.c
    src/lj_bcread.c
    src/lj_bcwrite.c
    src/lj_buf.c
    src/lj_carith.c
    src/lj_ccall.c
    src/lj_ccallback.c
    src/lj_cconv.c
    src/lj_cdata.c
    src/lj_char.c
    src/lj_clib.c
    src/lj_cparse.c
    src/lj_crecord.c
    src/lj_ctype.c
    src/lj_debug.c
    src/lj_dispatch.c
    src/lj_err.c
    src/lj_ffrecord.c
    src/lj_func.c
    src/lj_gc.c
    src/lj_gdbjit.c
    src/lj_ir.c
    src/lj_lex.c
    src/lj_lib.c
    src/lj_load.c
    src/lj_mcode.c
    src/lj_meta.c
    src/lj_obj.c
    src/lj_opt_dce.c
    src/lj_opt_fold.c
    src/lj_opt_loop.c
    src/lj_opt_mem.c
    src/lj_opt_narrow.c
    src/lj_opt_sink.c
    src/lj_opt_split.c
    src/lj_parse.c
    src/lj_prng.c
    src/lj_profile.c
    src/lj_record.c
    src/lj_serialize.c
    src/lj_snap.c
    src/lj_state.c
    src/lj_str.c
    src/lj_strfmt.c
    src/lj_strfmt_num.c
    src/lj_strscan.c
    src/lj_tab.c
    src/lj_trace.c
    src/lj_udata.c
    src/lj_vmevent.c
    src/lj_vmmath.c
    src/lib_aux.c
    src/lib_base.c
    src/lib_bit.c
    src/lib_buffer.c
    src/lib_debug.c
    src/lib_ffi.c
    src/lib_init.c
    src/lib_io.c
    src/lib_jit.c
    src/lib_math.c
    src/lib_os.c
    src/lib_package.c
    src/lib_string.c
    src/lib_table.c
    "${_LJ_VM_OUT}"
)
add_dependencies(luajit luajit_codegen)
target_include_directories(luajit
    PUBLIC
        "${LUAJIT_GEN_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/host"
)
target_compile_definitions(luajit PRIVATE _CRT_SECURE_NO_DEPRECATE)
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options(luajit PRIVATE "$<$<COMPILE_LANGUAGE:C>:-fno-lto>")
endif()
if(NOT WIN32)
    target_compile_definitions(luajit PRIVATE
        LUAJIT_UNWIND_EXTERNAL
        _FILE_OFFSET_BITS=64
        _LARGEFILE_SOURCE
    )
    target_compile_options(luajit PRIVATE -U_FORTIFY_SOURCE -fno-stack-protector)
    target_link_libraries(luajit PUBLIC m dl)
endif()
