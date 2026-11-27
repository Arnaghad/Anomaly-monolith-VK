set(LUAJIT_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/gen")
file(MAKE_DIRECTORY "${LUAJIT_GEN_DIR}")

add_executable(luajit_minilua
    src/host/minilua.c
)
if(WIN32)
    target_compile_definitions(luajit_minilua PRIVATE _CRT_SECURE_NO_DEPRECATE)
endif()

add_custom_command(
    OUTPUT "${LUAJIT_GEN_DIR}/buildvm_arch.h"
    COMMAND luajit_minilua "${CMAKE_CURRENT_SOURCE_DIR}/dynasm/dynasm.lua"
        -LN -D WIN -D JIT -D FFI -D P64
        -o "${LUAJIT_GEN_DIR}/buildvm_arch.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/vm_x86.dasc"
    DEPENDS
        luajit_minilua
        "${CMAKE_CURRENT_SOURCE_DIR}/dynasm/dynasm.lua"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/vm_x86.dasc"
    COMMENT "Generating LuaJIT buildvm_arch.h"
)

add_executable(luajit_buildvm
    src/host/buildvm.c
    src/host/buildvm_peobj.c
    src/host/buildvm_lib.c
    src/host/buildvm_asm.c
    src/host/buildvm_fold.c
    "${LUAJIT_GEN_DIR}/buildvm_arch.h"
)
target_include_directories(luajit_buildvm PRIVATE
    "${LUAJIT_GEN_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/dynasm"
)
if(WIN32)
    target_compile_definitions(luajit_buildvm PRIVATE _CRT_SECURE_NO_DEPRECATE)
endif()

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
)
set(LUAJIT_LIB_SRCS_ABS)
foreach(_src IN LISTS LUAJIT_LIB_SRCS)
    list(APPEND LUAJIT_LIB_SRCS_ABS "${CMAKE_CURRENT_SOURCE_DIR}/src/${_src}")
endforeach()

add_custom_command(
    OUTPUT "${LUAJIT_GEN_DIR}/lj_vm.obj"
    COMMAND luajit_buildvm -m peobj -o "${LUAJIT_GEN_DIR}/lj_vm.obj"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src"
    DEPENDS luajit_buildvm
    COMMENT "Generating LuaJIT lj_vm.obj"
)
add_custom_command(
    OUTPUT "${LUAJIT_GEN_DIR}/lj_bcdef.h"
    COMMAND luajit_buildvm -m bcdef -o "${LUAJIT_GEN_DIR}/lj_bcdef.h" ${LUAJIT_LIB_SRCS}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src"
    DEPENDS luajit_buildvm ${LUAJIT_LIB_SRCS_ABS}
    COMMENT "Generating LuaJIT lj_bcdef.h"
)
add_custom_command(
    OUTPUT "${LUAJIT_GEN_DIR}/lj_ffdef.h"
    COMMAND luajit_buildvm -m ffdef -o "${LUAJIT_GEN_DIR}/lj_ffdef.h" ${LUAJIT_LIB_SRCS}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src"
    DEPENDS luajit_buildvm ${LUAJIT_LIB_SRCS_ABS}
    COMMENT "Generating LuaJIT lj_ffdef.h"
)
add_custom_command(
    OUTPUT "${LUAJIT_GEN_DIR}/lj_libdef.h"
    COMMAND luajit_buildvm -m libdef -o "${LUAJIT_GEN_DIR}/lj_libdef.h" ${LUAJIT_LIB_SRCS}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src"
    DEPENDS luajit_buildvm ${LUAJIT_LIB_SRCS_ABS}
    COMMENT "Generating LuaJIT lj_libdef.h"
)
add_custom_command(
    OUTPUT "${LUAJIT_GEN_DIR}/lj_recdef.h"
    COMMAND luajit_buildvm -m recdef -o "${LUAJIT_GEN_DIR}/lj_recdef.h" ${LUAJIT_LIB_SRCS}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src"
    DEPENDS luajit_buildvm ${LUAJIT_LIB_SRCS_ABS}
    COMMENT "Generating LuaJIT lj_recdef.h"
)
add_custom_command(
    OUTPUT "${LUAJIT_GEN_DIR}/vmdef.lua"
    COMMAND luajit_buildvm -m vmdef -o "${LUAJIT_GEN_DIR}/vmdef.lua" ${LUAJIT_LIB_SRCS}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src"
    DEPENDS luajit_buildvm ${LUAJIT_LIB_SRCS_ABS}
    COMMENT "Generating LuaJIT vmdef.lua"
)
add_custom_command(
    OUTPUT "${LUAJIT_GEN_DIR}/lj_folddef.h"
    COMMAND luajit_buildvm -m folddef -o "${LUAJIT_GEN_DIR}/lj_folddef.h" lj_opt_fold.c
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src"
    DEPENDS luajit_buildvm "${CMAKE_CURRENT_SOURCE_DIR}/src/lj_opt_fold.c"
    COMMENT "Generating LuaJIT lj_folddef.h"
)

add_custom_target(luajit_codegen DEPENDS
    "${LUAJIT_GEN_DIR}/lj_vm.obj"
    "${LUAJIT_GEN_DIR}/lj_bcdef.h"
    "${LUAJIT_GEN_DIR}/lj_ffdef.h"
    "${LUAJIT_GEN_DIR}/lj_libdef.h"
    "${LUAJIT_GEN_DIR}/lj_recdef.h"
    "${LUAJIT_GEN_DIR}/vmdef.lua"
    "${LUAJIT_GEN_DIR}/lj_folddef.h"
)

set_source_files_properties("${LUAJIT_GEN_DIR}/lj_vm.obj" PROPERTIES
    EXTERNAL_OBJECT TRUE
    GENERATED TRUE
)

add_library(luajit STATIC
    src/lj_alloc.c
    src/lj_api.c
    src/lj_asm.c
    src/lj_bc.c
    src/lj_bcread.c
    src/lj_bcwrite.c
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
    src/lj_profile.c
    src/lj_allocprof.c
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
    src/lj_record.c
    src/lj_snap.c
    src/lj_state.c
    src/lj_str.c
    src/lj_strscan.c
    src/lj_tab.c
    src/lj_trace.c
    src/lj_udata.c
    src/lj_vmevent.c
    src/lj_vmmath.c
    src/lib_aux.c
    src/lib_base.c
    src/lib_bit.c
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
    src/xr_alloc.c
    "${LUAJIT_GEN_DIR}/lj_vm.obj"
)
add_dependencies(luajit luajit_codegen)
target_include_directories(luajit
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
    PRIVATE
        "${LUAJIT_GEN_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/host"
)
target_compile_definitions(luajit PRIVATE _CRT_SECURE_NO_DEPRECATE)
