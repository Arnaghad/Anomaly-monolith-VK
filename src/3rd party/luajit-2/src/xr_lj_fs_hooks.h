#ifndef XR_LJ_FS_HOOKS_H
#define XR_LJ_FS_HOOKS_H

#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef FILE* (*xr_lj_fopen_fn)(const char* path, const char* mode);
typedef int (*xr_lj_remove_fn)(const char* path);
typedef int (*xr_lj_rename_fn)(const char* oldpath, const char* newpath);
typedef int (*xr_lj_resolve_path_fn)(const char* raw, int for_create, char* out, size_t out_size);

void xr_lj_set_fs_hooks(
    xr_lj_fopen_fn fopen_fn,
    xr_lj_remove_fn remove_fn,
    xr_lj_rename_fn rename_fn,
    xr_lj_resolve_path_fn resolve_fn
);

FILE* xr_lj_fopen(const char* path, const char* mode);
int xr_lj_remove(const char* path);
int xr_lj_rename(const char* oldpath, const char* newpath);
const char* xr_lj_resolve_path(const char* raw, int for_create, char* buf, size_t buf_size);

#ifdef __cplusplus
}
#endif

#endif
