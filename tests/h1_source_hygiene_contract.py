#!/usr/bin/env python3
"""H1/Stage 2 source hygiene contract checks for anomaly-monolith-vk."""

from __future__ import annotations

import json
import pathlib
import re
import shlex
import sys


def _parse_cmake_static_sources(cmake_path: pathlib.Path, target_name: str) -> list[pathlib.Path]:
    text = cmake_path.read_text(encoding="utf-8")
    m = re.search(rf"add_library\(\s*{re.escape(target_name)}\s+STATIC\s+(.*?)\n\)", text, re.S)
    if not m:
        raise ValueError(f"Could not find add_library({target_name} STATIC ...) in {cmake_path}")
    out: list[pathlib.Path] = []
    for line in m.group(1).splitlines():
        s = line.strip().strip('"').strip("'")
        if s and not s.startswith("#"):
            out.append((cmake_path.parent / s).resolve())
    return out


def _extract_include_paths(tokens: list[str]) -> list[str]:
    paths: list[str] = []
    i = 0
    while i < len(tokens):
        tok = tokens[i]
        if tok in ("-I", "-isystem") and i + 1 < len(tokens):
            paths.append(tokens[i + 1])
            i += 2
            continue
        if tok.startswith("-I") and len(tok) > 2:
            paths.append(tok[2:])
        elif tok.startswith("-isystem") and len(tok) > 8:
            paths.append(tok[8:])
        i += 1
    return paths


def _extract_defines(tokens: list[str]) -> list[str]:
    defs: list[str] = []
    i = 0
    while i < len(tokens):
        tok = tokens[i]
        if tok == "-D" and i + 1 < len(tokens):
            defs.append(tokens[i + 1])
            i += 2
            continue
        if tok.startswith("-D") and len(tok) > 2:
            defs.append(tok[2:])
        i += 1
    return defs


def _norm_path(p: str) -> str:
    return p.replace("\\", "/").rstrip("/")


def main() -> int:
    if len(sys.argv) < 2:
        print("Usage: h1_source_hygiene_contract.py <repo_root> [build_dir]", file=sys.stderr)
        return 2

    root = pathlib.Path(sys.argv[1]).resolve()
    build_dir = pathlib.Path(sys.argv[2]).resolve() if len(sys.argv) >= 3 else None
    errors: list[str] = []

    # 1. Zero backslash #include directives in modernized core/engine/include trees
    include_backslash_re = re.compile(r'^\s*#\s*include\s+[<"][^">]*\\')
    for subdir in ("src/xrCore", "src/xrEngine", "src/Include"):
        base = root / subdir
        if not base.exists():
            errors.append(f"Missing directory: {base}")
            continue
        for path in sorted(base.rglob("*")):
            if not path.is_file() or path.suffix.lower() in {".rc", ".ico", ".bmp"}:
                continue
            if path.suffix.lower() not in {".h", ".hpp", ".hh", ".c", ".cpp", ".cc", ".inl"}:
                continue
            text = path.read_text(encoding="latin-1", errors="replace")
            for idx, line in enumerate(text.splitlines(), 1):
                if include_backslash_re.match(line):
                    errors.append(f"Backslash include at {path.relative_to(root)}:{idx}: {line.strip()}")

    # 2. PAL headers and RenderDeviceRender.h must never leak raw <windows.h> or <dinput.h>
    pal_headers = [
        root / "src/xrCore/pal/platform.h",
        root / "src/xrCore/pal/platform_surface.h",
        root / "src/xrCore/pal/clock.h",
        root / "src/xrCore/pal/sync.h",
        root / "src/xrCore/pal/file_mapping.h",
        root / "src/xrCore/pal/diagnostics.h",
        root / "src/xrCore/pal/case_insensitive_path.h",
        root / "src/xrCore/pal/os.h",
        root / "src/xrEngine/xr_input_keys.h",
        root / "src/xrEngine/pal_input_sdl3.h",
        root / "src/xrEngine/pal_window_sdl3.h",
        root / "src/Include/xrRender/RenderDeviceRender.h",
    ]
    forbidden_win_re = re.compile(
        r'^\s*(?:#\s*include\s*<\s*(?:windows|windowsx|dinput)\.h\s*>|.*\bLPDIRECTINPUT\b)',
        re.IGNORECASE,
    )
    for path in pal_headers:
        if not path.exists():
            errors.append(f"Missing PAL header: {path.relative_to(root)}")
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        for idx, line in enumerate(text.splitlines(), 1):
            code_part = line.split("//", 1)[0]
            if forbidden_win_re.search(code_part):
                errors.append(f"Forbidden Win32/DInput token in PAL header {path.relative_to(root)}:{idx}: {line.strip()}")

    # 3. RenderDeviceRender.h virtual interface must use native_surface_handle, with HWND only inside XRAY_PLATFORM_WINDOWS
    rdr_path = root / "src/Include/xrRender/RenderDeviceRender.h"
    if rdr_path.exists():
        rdr_text = rdr_path.read_text(encoding="utf-8", errors="replace")
        if "xray::pal::native_surface_handle" not in rdr_text:
            errors.append("RenderDeviceRender.h does not reference xray::pal::native_surface_handle")
        before_guard = rdr_text.split("#if XRAY_PLATFORM_WINDOWS")[0]
        if "HWND" in before_guard or "HMONITOR" in before_guard:
            errors.append("RenderDeviceRender.h contains raw HWND/HMONITOR outside #if XRAY_PLATFORM_WINDOWS")

    # 4. H0.5 invariant: Russian localization directory must stay removed
    rus_dir = root / "gamedata/configs/text/rus"
    if rus_dir.exists():
        errors.append(f"Russian localization directory still present: {rus_dir.relative_to(root)}")

    # 5. R5 owns the Vulkan entry point on both platforms. Bridge references stay forbidden.
    layers = root / "src/Layers"
    r4 = layers / "xrRenderPC_R4"
    r5 = layers / "xrRender_R5"
    rcommon = layers / "xrRender_common"
    for name in ("r5_vulkan_render.cpp", "r5_vulkan_render.h"):
        if not (r5 / name).is_file() or (r4 / name).exists():
            errors.append(f"{name} must live exclusively in {r5.relative_to(root)}")

    for cmake_path in (
        root / "CMakeLists.txt",
        r4 / "CMakeLists.txt",
        r5 / "CMakeLists.txt",
        rcommon / "CMakeLists.txt",
    ):
        if not cmake_path.is_file():
            continue
        text = cmake_path.read_text(encoding="utf-8")
        for forbidden in ("xrRender_R5_bridge", "XRAY_ENABLE_R5_BRIDGE"):
            if forbidden in text:
                errors.append(f"Forbidden bridge reference '{forbidden}' in {cmake_path.relative_to(root)}")

    # 6. xrRender_common hygiene: neutral headers/sources, no backend macros or GPU includes.
    common_macro_re = re.compile(r"\b(?:USE_DX11|XRAY_NATIVE_R5|RENDER|R_R[1-4])\b")
    common_inc_re = re.compile(
        r'^\s*#\s*include\s*[<"](?:[^">]*(?:Layers/xrRender/|\.\./xrRender/|xrRenderDX10|xrRenderPC_R4|vulkan/)[^">]*|d3d[^">]*|dxgi[^">]*)[">]',
        re.IGNORECASE,
    )
    migrated_cpp_names: set[str] = set()
    migrated_header_names: set[str] = set()
    for path in sorted(rcommon.rglob("*")):
        if not path.is_file():
            continue
        if path.suffix.lower() not in {".h", ".hpp", ".inl", ".cpp"} and path.name != "CMakeLists.txt":
            continue
        if path.suffix.lower() == ".cpp":
            migrated_cpp_names.add(path.name)
        elif path.suffix.lower() in {".h", ".hpp", ".inl"}:
            migrated_header_names.add(path.name)
        text = path.read_text(encoding="latin-1", errors="replace")
        for idx, line in enumerate(text.splitlines(), 1):
            if common_macro_re.search(line):
                errors.append(f"Forbidden backend macro in {path.relative_to(root)}:{idx}: {line.strip()}")
            if common_inc_re.match(line):
                errors.append(f"Forbidden backend include in {path.relative_to(root)}:{idx}: {line.strip()}")

    # 7. xrRender_R5 hygiene: no USE_DX11, XRAY_NATIVE_R5, RENDER/R_R* defines, or R4/DX10/legacy xrRender includes.
    r5_macro_re = re.compile(r"\b(?:USE_DX11|XRAY_NATIVE_R5)\b|#\s*define\s+(?:RENDER|R_R[1-4])\b")
    r5_inc_re = re.compile(
        r'^\s*#\s*include\s*[<"][^">]*(?:xrRenderPC_R4|xrRenderDX10|Layers/xrRender/|\.\./xrRender/)',
        re.IGNORECASE,
    )
    r5_allowed_legacy_headers = {
        "../xrRender/blenders/BlenderDesc.h",
        "../xrRender/blenders/Blender_CLSID.h",
    }
    for path in sorted(r5.rglob("*")):
        if not path.is_file():
            continue
        if path.suffix.lower() not in {".h", ".hpp", ".inl", ".cpp"} and path.name != "CMakeLists.txt":
            continue
        text = path.read_text(encoding="latin-1", errors="replace")
        for idx, line in enumerate(text.splitlines(), 1):
            if r5_macro_re.search(line):
                errors.append(f"Forbidden R5 macro/define in {path.relative_to(root)}:{idx}: {line.strip()}")
            if r5_inc_re.match(line):
                m_inc = re.search(r'[<"]([^">]+)[">]', line)
                if m_inc and m_inc.group(1).replace("\\", "/") in r5_allowed_legacy_headers:
                    continue
                errors.append(f"Forbidden R4/DX10/legacy include in {path.relative_to(root)}:{idx}: {line.strip()}")

    # 8. xrRender_R4 CMake/source/header/PCH hygiene: zero USE_DX11 / XRAY_NATIVE_R5, PRIVATE include dirs, no migrated duplicates.
    r4_cmake = r4 / "CMakeLists.txt"
    r4_cmake_text = r4_cmake.read_text(encoding="utf-8")
    r4_macro_re = re.compile(r"\b(?:USE_DX11|XRAY_NATIVE_R5)\b")
    for idx, line in enumerate(r4_cmake_text.splitlines(), 1):
        if r4_macro_re.search(line):
            errors.append(f"Forbidden macro in {r4_cmake.relative_to(root)}:{idx}: {line.strip()}")
    if re.search(r"target_include_directories\s*\(\s*xrRender_R4\s+PUBLIC\b", r4_cmake_text):
        errors.append(f"{r4_cmake.relative_to(root)} must not expose PUBLIC include directories")

    try:
        r4_sources = _parse_cmake_static_sources(r4_cmake, "xrRender_R4")
    except ValueError as exc:
        errors.append(str(exc))
        r4_sources = []

    r4_check_files: set[pathlib.Path] = set()
    for src in r4_sources:
        r4_check_files.add(src)
        if src.name in migrated_cpp_names:
            errors.append(f"xrRender_R4 duplicates migrated xrRender_common source: {src.relative_to(root)}")
    for path in r4.rglob("*"):
        if path.is_file() and path.suffix.lower() in {".h", ".hpp", ".inl"}:
            r4_check_files.add(path.resolve())
    for legacy_dir in (layers / "xrRender", layers / "xrRenderDX10"):
        for path in legacy_dir.rglob("*"):
            if path.is_file() and path.suffix.lower() in {".h", ".hpp", ".inl"}:
                if path.name not in migrated_header_names:
                    r4_check_files.add(path.resolve())

    for path in sorted(r4_check_files):
        if not path.is_file():
            continue
        text = path.read_text(encoding="latin-1", errors="replace")
        for idx, line in enumerate(text.splitlines(), 1):
            if r4_macro_re.search(line):
                rel = path.relative_to(root) if path.is_relative_to(root) else path
                errors.append(f"Forbidden R4 macro in {rel}:{idx}: {line.strip()}")

    # 9. Zero USE_DX11 / XRAY_NATIVE_R5 / STATIC_RENDERER_R* in root CMakeLists, xrEngine, and xrGame (skipping .vcxproj).
    engine_macro_re = re.compile(r"\b(?:USE_DX11|XRAY_NATIVE_R5|STATIC_RENDERER_R[1-4])\b")
    for target_path in [root / "CMakeLists.txt", root / "src/xrEngine", root / "src/xrGame"]:
        files = [target_path] if target_path.is_file() else sorted(target_path.rglob("*"))
        for path in files:
            if not path.is_file() or path.suffix.lower() in {".vcxproj", ".filters", ".user"}:
                continue
            if path.suffix.lower() not in {".h", ".hpp", ".inl", ".cpp", ".c"} and path.name != "CMakeLists.txt":
                continue
            text = path.read_text(encoding="latin-1", errors="replace")
            for idx, line in enumerate(text.splitlines(), 1):
                if engine_macro_re.search(line):
                    errors.append(f"Forbidden renderer macro in {path.relative_to(root)}:{idx}: {line.strip()}")

    # 10. compile_commands.json hygiene when build_dir is supplied and present.
    if build_dir is not None:
        cc_path = build_dir / "compile_commands.json"
        if cc_path.is_file():
            entries = json.loads(cc_path.read_text(encoding="utf-8"))
            for entry in entries:
                out = _norm_path(entry.get("output", ""))
                cmd = entry.get("command", "")
                if not cmd:
                    continue
                tokens = shlex.split(cmd)
                defs = _extract_defines(tokens)
                incs = [_norm_path(p) for p in _extract_include_paths(tokens)]
                def_names = {d.split("=", 1)[0] for d in defs}
                src_label = entry.get("file", out)

                if "/xrRender_common.dir/" in out:
                    for bad_def in ("USE_DX11", "XRAY_NATIVE_R5"):
                        if bad_def in def_names:
                            errors.append(f"compile_commands {src_label}: xrRender_common has -D{bad_def}")
                    for inc in incs:
                        low = inc.lower()
                        if (
                            "dxsdk" in low
                            or "vulkan" in low
                            or "layers/xrrenderpc_r4" in low
                            or "layers/xrrenderdx10" in low
                            or low.endswith("layers/xrrender")
                        ):
                            errors.append(f"compile_commands {src_label}: xrRender_common has forbidden include {inc}")
                elif "/xrRender_R5.dir/" in out:
                    for bad_def in ("USE_DX11", "XRAY_NATIVE_R5"):
                        if bad_def in def_names:
                            errors.append(f"compile_commands {src_label}: xrRender_R5 has -D{bad_def}")
                    for inc in incs:
                        low = inc.lower()
                        if (
                            "dxsdk" in low
                            or "layers/xrrenderpc_r4" in low
                            or "layers/xrrenderdx10" in low
                            or low.endswith("layers/xrrender")
                        ):
                            errors.append(f"compile_commands {src_label}: xrRender_R5 has forbidden include {inc}")
                elif "/xrRender_R4.dir/" in out:
                    for bad_def in ("USE_DX11", "XRAY_NATIVE_R5"):
                        if bad_def in def_names:
                            errors.append(f"compile_commands {src_label}: xrRender_R4 has -D{bad_def}")
                elif any(m in out for m in ("/xrEngine_lib.dir/", "/xrGame.dir/", "/xrEngine.dir/", "/xrEngine_R5.dir/")):
                    for bad_def in ("USE_DX11", "XRAY_NATIVE_R5", "STATIC_RENDERER_R1", "STATIC_RENDERER_R2", "STATIC_RENDERER_R3", "STATIC_RENDERER_R4"):
                        if bad_def in def_names:
                            errors.append(f"compile_commands {src_label}: engine/game target has -D{bad_def}")
                    if "/xrEngine.dir/" in out or "/xrEngine_R5.dir/" in out:
                        for inc in incs:
                            low = inc.lower()
                            if (
                                "sdk/include/dxsdk" in low
                                or "layers/xrrenderpc_r4" in low
                                or "layers/xrrenderdx10" in low
                                or low.endswith("layers/xrrender")
                            ):
                                errors.append(f"compile_commands {src_label}: EXE target has forbidden include {inc}")

    if errors:
        for err in errors:
            print(f"[FAIL] {err}", file=sys.stderr)
        return 1

    print("[PASS] h1_source_hygiene_contract")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
