"""Verify the native Windows DLLs without picking up MSYS2 libraries from PATH."""

import ctypes
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import integrate_ua_localization as localization


def main() -> None:
    sdl_test = Path(sys.argv[1]).resolve()
    system_root = Path(os.environ["SystemRoot"])
    env = dict(os.environ, SDL_VIDEODRIVER="dummy",
               PATH=os.pathsep.join(map(str, (system_root / "System32", system_root))))
    # Suppress Windows loader dialogs if a dependency is missing.
    ctypes.windll.kernel32.SetErrorMode(0x0001 | 0x8000)
    subprocess.run([str(sdl_test)], cwd=sdl_test.parent, env=env, check=True, timeout=20)

    os.environ["XRAY_STAGE_BIN_DIR"] = str(sdl_test.parent)
    # Short LZO1X literal run followed by the end-of-stream marker.
    expected = b"Windows staging test"
    compressed = bytes([17 + len(expected)]) + expected + b"\x11\x00\x00"
    with tempfile.TemporaryDirectory() as tmp:
        db = Path(tmp) / "fixture.db0"
        db.write_bytes(compressed)
        result = localization.read_xdb_file(db, (len(expected), len(compressed), 0), None)
        if result != expected:
            raise RuntimeError("Incorrect LZO1X output")
    getattr(localization._stage_library("libogg.so.0", "libogg-0.dll"), "ogg_page_checksum_set")


if __name__ == "__main__":
    main()
