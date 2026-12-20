set(crypto_sources
    crypto.cpp
    openssl/src/asn1_lib.c
    openssl/src/a_bitstr.c
    openssl/src/a_d2i_fp.c
    openssl/src/a_dup.c
    openssl/src/a_int.c
    openssl/src/a_object.c
    openssl/src/a_type.c
    openssl/src/bio_lib.c
    openssl/src/bn_add.c
    openssl/src/bn_asm.c
    openssl/src/bn_blind.c
    openssl/src/bn_ctx.c
    openssl/src/bn_div.c
    openssl/src/bn_exp.c
    openssl/src/bn_exp2.c
    openssl/src/bn_gcd.c
    openssl/src/bn_kron.c
    openssl/src/bn_lib.c
    openssl/src/bn_mod.c
    openssl/src/bn_mont.c
    openssl/src/bn_mul.c
    openssl/src/bn_prime.c
    openssl/src/bn_print.c
    openssl/src/bn_rand.c
    openssl/src/bn_recp.c
    openssl/src/bn_shift.c
    openssl/src/bn_sqr.c
    openssl/src/bn_sqrt.c
    openssl/src/bn_word.c
    openssl/src/bss_file.c
    openssl/src/buffer.c
    openssl/src/buf_str.c
    openssl/src/b_print.c
    openssl/src/cryptlib.c
    openssl/src/dh_check.c
    openssl/src/dh_key.c
    openssl/src/dh_lib.c
    openssl/src/digest.c
    openssl/src/dsa_asn1.c
    openssl/src/dsa_depr.c
    openssl/src/dsa_err.c
    openssl/src/dsa_gen.c
    openssl/src/dsa_key.c
    openssl/src/dsa_lib.c
    openssl/src/dsa_ossl.c
    openssl/src/dsa_sign.c
    openssl/src/dsa_utl.c
    openssl/src/dsa_vrf.c
    openssl/src/eng_ctrl.c
    openssl/src/eng_init.c
    openssl/src/eng_lib.c
    openssl/src/eng_list.c
    openssl/src/eng_table.c
    openssl/src/err.c
    openssl/src/err_def.c
    openssl/src/ex_data.c
    openssl/src/lhash.c
    openssl/src/md_rand.c
    openssl/src/mem.c
    openssl/src/mem_clr.c
    openssl/src/m_sha1.c
    openssl/src/obj_dat.c
    openssl/src/obj_lib.c
    openssl/src/rand_eng.c
    openssl/src/rand_lib.c
    openssl/src/rsa_lib.c
    openssl/src/rsa_sign.c
    openssl/src/sha1dgst.c
    openssl/src/sha1_one.c
    openssl/src/sha256.c
    openssl/src/sha512.c
    openssl/src/sha_dgst.c
    openssl/src/sha_one.c
    openssl/src/stack.c
    openssl/src/tasn_dec.c
    openssl/src/tasn_enc.c
    openssl/src/tasn_fre.c
    openssl/src/tasn_new.c
    openssl/src/tasn_typ.c
    openssl/src/tasn_utl.c
    openssl/src/tb_dh.c
    openssl/src/tb_digest.c
    openssl/src/tb_dsa.c
    openssl/src/tb_rand.c
    openssl/src/x_algor.c
    openssl/src/x_bignum.c
    openssl/src/x_long.c
    openssl/src/x_sig.c
    xr_dsa.cpp
    xr_sha.cpp
)

if(WIN32)
    list(APPEND crypto_sources openssl/src/rand_win.c)
else()
    list(APPEND crypto_sources openssl/src/rand_posix.c)
endif()

set(crypto_include_dirs
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/openssl"
    "${MONOLITH_SDK_ROOT}/include"
    "${MONOLITH_SRC_ROOT}/Include"
)

set(crypto_compile_target crypto)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND XRAY_ENABLE_XRRAZOM)
    # Keep the vendored OpenSSL C symbols private even when GNS is linked statically.
    # Resolve the C++ wrapper's references before localizing the C symbols in the ELF object.
    set(crypto_compile_target crypto_legacy_objects)
    add_library(crypto_legacy_objects OBJECT ${crypto_sources})
    set_target_properties(crypto_legacy_objects PROPERTIES C_VISIBILITY_PRESET hidden)
    target_compile_options(crypto_legacy_objects PRIVATE -fno-lto)
    target_link_libraries(crypto_legacy_objects PRIVATE xrCore)

    set(crypto_object "${CMAKE_CURRENT_BINARY_DIR}/crypto_legacy.o")
    add_custom_command(OUTPUT "${crypto_object}"
        COMMAND "${CMAKE_LINKER}" -r -o "${crypto_object}.tmp" $<TARGET_OBJECTS:crypto_legacy_objects>
        COMMAND "${CMAKE_OBJCOPY}" --localize-hidden "${crypto_object}.tmp" "${crypto_object}"
        DEPENDS $<TARGET_OBJECTS:crypto_legacy_objects>
        BYPRODUCTS "${crypto_object}.tmp"
        COMMAND_EXPAND_LISTS VERBATIM
    )
    add_library(crypto STATIC "${crypto_object}")
    set_target_properties(crypto PROPERTIES LINKER_LANGUAGE CXX)
    if(XRAY_ENABLE_TESTS)
        # The layer 2 smoke test exercises the legacy DSA C API directly.
        add_library(crypto_legacy_test STATIC $<TARGET_OBJECTS:crypto_legacy_objects>)
        target_include_directories(crypto_legacy_test PUBLIC ${crypto_include_dirs})
        target_link_libraries(crypto_legacy_test PUBLIC xrCore)
    endif()
    target_include_directories(crypto_legacy_objects PRIVATE ${crypto_include_dirs})
else()
    add_library(crypto STATIC ${crypto_sources})
endif()

target_include_directories(crypto PUBLIC ${crypto_include_dirs})
target_compile_definitions(${crypto_compile_target} PRIVATE CRYPTO_BUILD)
target_link_libraries(crypto PUBLIC xrCore)
