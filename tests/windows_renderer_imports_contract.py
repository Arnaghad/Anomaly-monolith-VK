#!/usr/bin/env python3
"""Verify PE32+ regular (Directory #1) and delay-load (Directory #13) imports
for Windows xrEngine.exe / xrEngine_R5.exe builds."""

from __future__ import annotations

import argparse
import pathlib
import struct
import sys


def _rva_to_offset(rva: int, sections: list[tuple[int, int, int, int]]) -> int | None:
    for vaddr, vsize, raw_ptr, raw_size in sections:
        span = max(vsize, raw_size)
        if vaddr <= rva < vaddr + span:
            delta = rva - vaddr
            if delta < raw_size:
                return raw_ptr + delta
            return None
    return None


def _read_cstr(data: bytes, offset: int | None) -> str | None:
    if offset is None or offset < 0 or offset >= len(data):
        return None
    end = data.find(b"\x00", offset, min(len(data), offset + 512))
    if end == -1:
        return None
    return data[offset:end].decode("ascii", errors="replace")


def _read_thunk_names(
    data: bytes,
    int_rva: int,
    sections: list[tuple[int, int, int, int]],
    is_rva: bool,
    image_base: int,
    thunk_size: int = 8,
) -> list[str]:
    names: list[str] = []
    if not int_rva:
        return names
    rva = int_rva if is_rva else (int_rva - image_base)
    if rva < 0:
        return names
    off = _rva_to_offset(rva, sections)
    if off is None:
        return names
    ordinal_flag = 1 << (thunk_size * 8 - 1)
    fmt = "<Q" if thunk_size == 8 else "<I"
    while off + thunk_size <= len(data):
        (thunk,) = struct.unpack_from(fmt, data, off)
        off += thunk_size
        if thunk == 0:
            break
        if thunk & ordinal_flag:
            continue
        hint_rva = thunk if is_rva else (thunk - image_base)
        hint_off = _rva_to_offset(int(hint_rva), sections)
        if hint_off is None or hint_off + 2 >= len(data):
            continue
        name = _read_cstr(data, hint_off + 2)
        if name:
            names.append(name)
    return names


def parse_pe32plus_imports(path: pathlib.Path) -> tuple[dict[str, list[str]], dict[str, list[str]]]:
    data = path.read_bytes()
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise ValueError(f"{path}: not a valid PE file (missing MZ header)")
    (pe_off,) = struct.unpack_from("<I", data, 0x3C)
    if pe_off + 24 > len(data) or data[pe_off : pe_off + 4] != b"PE\x00\x00":
        raise ValueError(f"{path}: invalid PE signature")

    _machine, num_sections, _ts, _sym_ptr, _num_syms, opt_size, _chars = struct.unpack_from(
        "<HHIIIHH", data, pe_off + 4
    )
    opt_off = pe_off + 24
    if opt_off + opt_size > len(data) or opt_size < 112:
        raise ValueError(f"{path}: truncated optional header")
    (magic,) = struct.unpack_from("<H", data, opt_off)
    if magic == 0x20B:
        (image_base,) = struct.unpack_from("<Q", data, opt_off + 24)
        (num_dirs,) = struct.unpack_from("<I", data, opt_off + 108)
        dd_off = opt_off + 112
        thunk_size = 8
    elif magic == 0x10B:
        (image_base,) = struct.unpack_from("<I", data, opt_off + 28)
        (num_dirs,) = struct.unpack_from("<I", data, opt_off + 92)
        dd_off = opt_off + 96
        thunk_size = 4
    else:
        raise ValueError(f"{path}: unexpected PE optional header magic=0x{magic:x}")
    dirs: list[tuple[int, int]] = []
    for i in range(num_dirs):
        if dd_off + (i + 1) * 8 > opt_off + opt_size:
            break
        dirs.append(struct.unpack_from("<II", data, dd_off + i * 8))

    sec_off = opt_off + opt_size
    sections: list[tuple[int, int, int, int]] = []
    for i in range(num_sections):
        entry = sec_off + i * 40
        if entry + 40 > len(data):
            break
        vsize, vaddr, raw_size, raw_ptr = struct.unpack_from("<IIII", data, entry + 8)
        sections.append((vaddr, vsize, raw_ptr, raw_size))

    regular: dict[str, list[str]] = {}
    if len(dirs) > 1:
        imp_rva, imp_size = dirs[1]
        imp_off = _rva_to_offset(imp_rva, sections) if imp_rva else None
        if imp_off is not None and imp_size >= 20:
            cur = 0
            while cur + 20 <= imp_size and imp_off + cur + 20 <= len(data):
                oft, _ts, _fwd, name_rva, ft = struct.unpack_from("<IIIII", data, imp_off + cur)
                cur += 20
                if oft == 0 and name_rva == 0 and ft == 0:
                    break
                dll_name = _read_cstr(data, _rva_to_offset(name_rva, sections))
                if not dll_name:
                    continue
                dll_key = dll_name.lower()
                funcs = _read_thunk_names(data, oft if oft else ft, sections, True, image_base, thunk_size)
                regular.setdefault(dll_key, []).extend(funcs)

    delayed: dict[str, list[str]] = {}
    if len(dirs) > 13:
        dly_rva, dly_size = dirs[13]
        dly_off = _rva_to_offset(dly_rva, sections) if dly_rva else None
        if dly_off is not None and dly_size >= 32:
            # Read all full 32-byte ImgDelayDescr entries within dly_size (including the last).
            cur = 0
            while cur + 32 <= dly_size and dly_off + cur + 32 <= len(data):
                gr_attrs, name_rva, _mod_rva, _iat_rva, int_rva, _bound, _unload, _ts = (
                    struct.unpack_from("<IIIIIIII", data, dly_off + cur)
                )
                cur += 32
                if name_rva == 0:
                    break
                is_rva = (gr_attrs & 1) != 0
                actual_name_rva = name_rva if is_rva else (name_rva - image_base)
                dll_name = _read_cstr(data, _rva_to_offset(int(actual_name_rva), sections))
                if not dll_name:
                    continue
                dll_key = dll_name.lower()
                funcs = _read_thunk_names(data, int_rva, sections, is_rva, image_base, thunk_size)
                delayed.setdefault(dll_key, []).extend(funcs)

    return regular, delayed


def _find_matching(imports: dict[str, list[str]], prefixes: tuple[str, ...]) -> list[str]:
    return sorted(dll for dll in imports if dll.startswith(prefixes) and dll.endswith(".dll"))


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--mode", choices=("combined", "r4-only", "r5-only"), required=True)
    parser.add_argument("--exe", type=pathlib.Path, required=True)
    parser.add_argument("--check-runtime-dlls-dir", type=pathlib.Path, default=None)
    args = parser.parse_args()

    if not args.exe.is_file():
        print(f"FAIL: executable not found: {args.exe}", file=sys.stderr)
        return 1

    regular, delayed = parse_pe32plus_imports(args.exe)
    errors: list[str] = []

    vk_reg = _find_matching(regular, ("vulkan",))
    vk_dly = _find_matching(delayed, ("vulkan",))
    dx_prefixes = ("d3d", "d3dx", "dxgi", "d3dcompiler")
    dx_reg = _find_matching(regular, dx_prefixes)
    dx_dly = _find_matching(delayed, dx_prefixes)

    if args.mode == "combined":
        if vk_reg:
            errors.append(f"combined EXE must not regularly import Vulkan (Directory #1): {vk_reg}")
        if "vulkan-1.dll" not in delayed:
            errors.append(f"combined EXE must delay-import vulkan-1.dll (Directory #13); found: {sorted(delayed)}")
        elif "vkGetInstanceProcAddr" not in delayed["vulkan-1.dll"]:
            errors.append("combined EXE delay-import descriptor for vulkan-1.dll is missing vkGetInstanceProcAddr")
        if args.check_runtime_dlls_dir is not None:
            rt_dir = args.check_runtime_dlls_dir
            if not rt_dir.is_dir():
                errors.append(f"runtime DLL directory does not exist: {rt_dir}")
            else:
                for dll_path in sorted(rt_dir.glob("*.dll")):
                    if dll_path.name.lower().startswith("vulkan"):
                        errors.append(f"bundled runtime directory must not contain Vulkan loader: {dll_path.name}")
                        continue
                    d_reg, d_dly = parse_pe32plus_imports(dll_path)
                    d_vk_reg = _find_matching(d_reg, ("vulkan",))
                    d_vk_dly = _find_matching(d_dly, ("vulkan",))
                    if d_vk_reg or d_vk_dly:
                        errors.append(
                            f"bundled DLL {dll_path.name} imports Vulkan (regular={d_vk_reg}, delay={d_vk_dly})"
                        )
    elif args.mode == "r4-only":
        if vk_reg or vk_dly:
            errors.append(f"r4-only EXE must not import Vulkan (regular={vk_reg}, delay={vk_dly})")
    elif args.mode == "r5-only":
        if dx_reg or dx_dly:
            errors.append(f"r5-only EXE must not import DirectX/DXGI (regular={dx_reg}, delay={dx_dly})")
        if "vulkan-1.dll" not in regular:
            errors.append(f"r5-only EXE must regularly import vulkan-1.dll (Directory #1); found: {sorted(regular)}")
        elif "vkGetInstanceProcAddr" not in regular["vulkan-1.dll"]:
            errors.append("r5-only EXE regular import for vulkan-1.dll is missing vkGetInstanceProcAddr")

    if errors:
        for err in errors:
            print(f"FAIL [{args.mode}] {args.exe.name}: {err}", file=sys.stderr)
        return 1

    print(
        f"PASS windows_renderer_imports_contract [{args.mode}] {args.exe.name}: "
        f"regular={len(regular)} dlls, delay={len(delayed)} dlls"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
