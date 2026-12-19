#!/usr/bin/env python3
"""H1 source hygiene contract checks for anomaly-monolith-vk."""

from __future__ import annotations

import pathlib
import re
import sys


def main() -> int:
    if len(sys.argv) < 2:
        print("Usage: h1_source_hygiene_contract.py <repo_root>", file=sys.stderr)
        return 2

    root = pathlib.Path(sys.argv[1]).resolve()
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
    forbidden_win_re = re.compile(r'^\s*(?:#\s*include\s*<\s*(?:windows|windowsx|dinput)\.h\s*>|.*\bLPDIRECTINPUT\b)', re.IGNORECASE)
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

    # 5. R5 owns the Vulkan entry point on both platforms. Shared headers live in xrRender.
    layers = root / "src/Layers"
    r5 = layers / "xrRender_R5"
    for name in ("r5_vulkan_render.cpp", "r5_vulkan_render.h"):
        if not (r5 / name).is_file() or (layers / "xrRenderPC_R4" / name).exists():
            errors.append(f"{name} must live exclusively in {r5.relative_to(root)}")
    r4_include = re.compile(r'^\s*#\s*include\s*[<"][^">]*xrRenderPC_R4[/\\]', re.IGNORECASE)
    for path in r5.rglob("*"):
        if path.suffix not in {".h", ".cpp", ".inl", ".hpp"}:
            continue
        for idx, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            if r4_include.match(line):
                errors.append(f"R4 include in {path.relative_to(root)}:{idx}: {line.strip()}")

    if errors:
        for err in errors:
            print(f"[FAIL] {err}", file=sys.stderr)
        return 1

    print("[PASS] h1_source_hygiene_contract")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
