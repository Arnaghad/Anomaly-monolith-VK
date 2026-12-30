#!/usr/bin/env python3
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path

REPO = Path(sys.argv[1]).resolve()
sys.path.insert(0, str(REPO / "tools"))
from check_portable_paths import has_build_path
EXCLUDE_ENGINE_LUA = {
    "../../xrEngine/ai_script_lua_debug.cpp",
    "../../xrEngine/ai_script_lua_extension.cpp",
}


def parse_vcxproj_sources(vcxproj: Path) -> set[str]:
    tree = ET.parse(vcxproj)
    ns = {"ms": "http://schemas.microsoft.com/developer/msbuild/2003"}
    out = set()
    for elem in tree.findall(".//ms:ClCompile", ns):
        inc = elem.attrib.get("Include")
        if inc:
            norm = inc.replace("\\", "/")
            if norm not in EXCLUDE_ENGINE_LUA:
                out.add(norm)
    return out


def parse_cmake_sources(cmake_file: Path, target_name: str) -> set[str]:
    text = cmake_file.read_text(encoding="utf-8")
    m = re.search(rf"add_library\(\s*{re.escape(target_name)}\s+STATIC\s+(.*?)\n\)", text, re.S)
    assert m, f"Could not find add_library({target_name} STATIC ...) in {cmake_file}"
    out = set()
    for line in m.group(1).splitlines():
        item = line.strip().strip('"').strip("'")
        if item:
            out.add(item)
    return out


def check_source_sets() -> None:
    expected_counts = {"R1": 134, "R2": 185, "R3": 215}
    for r, count in expected_counts.items():
        rdir = REPO / "src" / "Layers" / f"xrRenderPC_{r}"
        vxs = parse_vcxproj_sources(rdir / f"xrRender_{r}.vcxproj")
        cms = parse_cmake_sources(rdir / "CMakeLists.txt", f"xrRender_{r}")
        if vxs != cms:
            only_vx = sorted(vxs - cms)
            only_cm = sorted(cms - vxs)
            raise AssertionError(f"{r} source mismatch: only_vcxproj={only_vx}, only_cmake={only_cm}")
        if len(cms) != count:
            raise AssertionError(f"{r} expected {count} sources, got {len(cms)}")


def check_compile_commands_if_present() -> None:
    cc_path = REPO / "build" / "windows-x64-cross-legacy-release" / "compile_commands.json"
    if not cc_path.exists():
        return
    entries = json.loads(cc_path.read_text(encoding="utf-8"))
    for entry in entries:
        src = Path(entry["file"]).name
        cmd = entry["command"]
        defs = re.findall(r"-D(STATIC_RENDERER_R[1-4]|XRAY_NATIVE_R5)\b", cmd)
        if len(defs) > 1:
            raise AssertionError(f"Multiple STATIC_RENDERER_RN on {entry['file']}: {defs}")
        if "xrEngine_lib" in cmd or "/xrGame.dir/" in cmd:
            if defs:
                raise AssertionError(f"Common library {entry['file']} must not define {defs}")
        if "/AnomalyLauncher.dir/" in entry.get("output", "") and src.endswith(".cpp"):
            architecture_flags = [arg for arg in shlex.split(cmd) if arg.startswith("-march=")]
            if "-march=x86-64-v3" in architecture_flags:
                assert architecture_flags[-1] == "-march=x86-64", (
                    f"Launcher {entry['file']} must run on baseline x86-64 CPUs"
                )


def check_staging_contract() -> None:
    stage_script = REPO / "tools" / "stage_anomaly_dir.sh"
    with tempfile.TemporaryDirectory(prefix="monolith_stage_test_") as td:
        root = Path(td)
        src_anom = root / "src_anomaly"
        win_v3 = root / "win_v3"
        win_base = root / "win_base"
        target = root / "target"

        for d in [src_anom / "bin", src_anom / "db", src_anom / "appdata", win_v3, win_base]:
            d.mkdir(parents=True, exist_ok=True)
        for rf in ["fsgame.ltx", "default-44100.mhr", "default-48000.mhr"]:
            (src_anom / rf).write_text("stub\n", encoding="utf-8")

        # Populate vanilla legacy files too (to prove negative test catches missing Monolith-VK binary)
        for vf in [
            "AnomalyDX8.exe", "AnomalyDX8AVX.exe",
            "AnomalyDX9.exe", "AnomalyDX9AVX.exe",
            "AnomalyDX10.exe", "AnomalyDX10AVX.exe",
            "icudt65.dll", "icuuc65.dll", "tbb.dll", "soft_oal.dll",
        ]:
            (src_anom / "bin" / vf).write_bytes(b"VANILLA_" + vf.encode())

        dlls = [
            "SDL3.dll", "dxcompiler.dll", "discord_game_sdk.dll", "icuuc78.dll", "icudata78.dll",
            "libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll", "libjpeg-62.dll",
            "libogg-0.dll", "libvorbis-0.dll", "libvorbisfile-3.dll",
        ]
        for dll in dlls:
            (win_v3 / dll).write_bytes(b"DLL_" + dll.encode())
        launcher = root / "monolith-launcher.exe"
        launcher.write_bytes(b"RUST_LAUNCHER")
        (win_v3 / "xrEngine.exe").write_bytes(b"V3_COMBINED")
        (win_base / "xrEngine.exe").write_bytes(b"BASE_R4")
        for r in [1, 2, 3]:
            (win_v3 / f"xrEngine_R{r}.exe").write_bytes(f"V3_R{r}".encode())
            (win_base / f"xrEngine_R{r}.exe").write_bytes(f"BASE_R{r}".encode())

        # Minimal loose overlays also work without packed game data.
        menus = {"ukr": ("Вийти у Windows", "Вийти з гри", "грн"), "eng": ("Exit to Windows", "Exit game", "RU")}
        old_barman = "Бармен (Корчмар). $clr_1Корчмар. До Корчмаря. Корчмарю. З Корчмарем. Інші корчмарі."
        new_barman = "Бармен. $clr_1Бармен. До Бармена. Бармену. З Барменом. Інші бармени."
        old_dolg = "Обов'язок. До Обов’язку. З Обов'язком. Обов'язківці, обов'язківця, обов'язці."
        new_dolg = "Долг. До Долгу. З Долгом. Долгівці, долгівця, долгівці."
        common = "Обов'язково виконай свій обов'язок. Список обов’язків."
        for lang, (old, _, unit) in menus.items():
            path = src_anom / "gamedata/configs/text" / lang / "ui_st_mm.xml"
            path.parent.mkdir(parents=True)
            path.write_bytes((f'<string id="ui_mm_quit2windows"><text>{old}</text></string>\r\n'
                              '<string id="bar"><text>Корчмар у Корчмі. До Корчми. Бар (Корчму) «100 Рентген».</text></string>'
                              f'<string id="barman"><text>{old_barman}</text></string>'
                              f'<string id="dolg"><text>{old_dolg} {common}</text></string>'
                              f'<string id="st_roubles"><text>%s {unit}</text></string>').encode("cp1251"))
        script = src_anom / "gamedata/scripts/ui_inventory.script"
        script.parent.mkdir()
        script.write_bytes(b'local section = "roubles"\nreturn amount .. " RU"')

        # Mix forward slashes with the native target path as MSYS2 does when
        # resolving the default build directory for a Windows --target.
        subprocess.run(
            [
                "bash", str(stage_script),
                "--platform", "windows",
                "--target", str(target),
                "--repo", str(REPO),
                "--source-anomaly", str(src_anom),
                "--no-saves",
                "--legacy-source", "monolith",
                "--win-bin-dir", win_v3.as_posix(),
                "--rust-launcher", str(launcher),
                "--legacy-baseline-bin-dir", str(win_base),
            ],
            check=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        assert (target / launcher.name).read_bytes() == launcher.read_bytes()
        assert not (target / "AnomalyLauncher.exe").exists()
        assert not (target / "AnomalyLauncher.cfg").exists()
        for r in [1, 2, 3]:
            dx = r + 7
            assert (target / "bin" / f"AnomalyDX{dx}.exe").read_bytes() == f"BASE_R{r}".encode()
            assert (target / "bin" / f"AnomalyDX{dx}AVX.exe").read_bytes() == f"V3_R{r}".encode()
        assert not (target / "bin" / "icudt65.dll").exists()
        assert not (target / "bin" / "tbb.dll").exists()
        assert (target / "bin" / "staging_manifest.txt").exists()
        assert (target / "bin" / "AnomalyVK.exe").read_bytes() == b"V3_COMBINED"
        assert (target / "bin" / "AnomalyDX11AVX.exe").read_bytes() == b"V3_COMBINED"
        assert (target / "bin" / "AnomalyDX11.exe").read_bytes() == b"BASE_R4"
        assert (target / "commandline.txt").read_bytes() == b"-smap4096\r\n"
        first_manifest = (target / "bin" / "staging_manifest.txt").read_text()
        assert any(
            line.startswith("AnomalyVK.exe target=xrEngine ") and line.endswith("src=xrEngine.exe")
            for line in first_manifest.splitlines()
        )
        for dll in dlls:
            assert (target / "bin" / dll).read_bytes() == (win_v3 / dll).read_bytes()

        # Exercise the native MSYS2 import names on the sync-only pass.
        (target / "AnomalyLauncher.exe").write_bytes(b"LEGACY")
        launcher.write_bytes(b"RUST_UPDATE")
        native_dlls = ["libicuuc78.dll", "libicudt78.dll", "libjpeg-8.dll", "libiconv-2.dll"]
        for dll in ["icuuc78.dll", "icudata78.dll", "libjpeg-62.dll"]:
            (win_v3 / dll).unlink()
        for dll in native_dlls:
            (win_v3 / dll).write_bytes(b"MSYS2_" + dll.encode())
        standalone_r5 = root / "standalone_r5.exe"
        fs_config = root / "fsgame.ltx"
        for absolute in [r"D:\Games", "/media/games", r"\\server\games"]:
            fs_config.write_text(f"$arch_dir$ = false | false | {absolute} | db\n")
            assert has_build_path(fs_config)
        fs_config.write_text("$arch_dir$ = false | false | $fs_root$ | db\\ ; /media/games\n")
        assert not has_build_path(fs_config)
        for path, encoding in [("/home/builder/project/src/xrGame/foo.cpp", "utf-8"),
                               ("G:/libraries/openssl/lib/engines", "utf-8"),
                               (r"Z:\work\repo\src\xrEngine\foo.cpp", "utf-16le")]:
            standalone_r5.write_bytes(b"MZ\0" + path.encode(encoding) + b"\0\0")
            assert has_build_path(standalone_r5)
        standalone_r5.write_bytes(b"MZ\0src/xrGame/foo.cpp\0./build/xrr-deps/sources/example.cpp\0")
        assert not has_build_path(standalone_r5)
        standalone_r5.write_bytes(b"V3_R5")
        custom_cmd = b"-smap2048 -dbg\r\n"
        custom_user = b"renderer renderer_r4\r\nrs_v_sync on\r\n"
        (target / "commandline.txt").write_bytes(custom_cmd)
        (target / "appdata" / "user.ltx").write_bytes(custom_user)
        subprocess.run(
            [
                "bash", str(stage_script),
                "--platform", "windows",
                "--target", str(target),
                "--repo", str(REPO),
                "--source-anomaly", str(src_anom),
                "--sync-only",
                "--win-bin-dir", str(win_v3),
                "--rust-launcher", str(launcher),
                "--legacy-baseline-bin-dir", str(win_base),
                "--win-r5-exe", str(standalone_r5),
            ],
            check=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        assert (target / "commandline.txt").read_bytes() == custom_cmd
        assert (target / "appdata" / "user.ltx").read_bytes() == custom_user
        assert (target / launcher.name).read_bytes() == b"RUST_UPDATE"
        assert not (target / "AnomalyLauncher.exe").exists()
        assert (target / "bin" / "AnomalyVK.exe").read_bytes() == b"V3_R5"
        for dll in native_dlls:
            assert (target / "bin" / dll).read_bytes() == (win_v3 / dll).read_bytes()
        assert (target / "bin" / "AnomalyDX11AVX.exe").read_bytes() == b"V3_COMBINED"
        manifest = (target / "bin" / "staging_manifest.txt").read_text()
        assert "dxcompiler_src=dxcompiler.dll" in manifest
        assert "/" not in manifest and "\\" not in manifest
        assert any(
            line.startswith("AnomalyVK.exe target=xrEngine_R5 ") and line.endswith(f"src={standalone_r5.name}")
            for line in manifest.splitlines()
        )

        for lang, (_, label, _) in menus.items():
            path = target / "gamedata/configs/text" / lang / "ui_st_mm.xml"
            bar = ("Бармен у Барі. До Бару. Бар «100 Рентген»." if lang == "ukr" else
                   "Корчмар у Корчмі. До Корчми. Бар (Корчму) «100 Рентген».")
            barman = new_barman if lang == "ukr" else old_barman
            dolg = new_dolg if lang == "ukr" else old_dolg
            assert path.read_bytes().decode("cp1251") == (
                f'<string id="ui_mm_quit2windows"><text>{label}</text></string>\r\n'
                f'<string id="bar"><text>{bar}</text></string>'
                f'<string id="barman"><text>{barman}</text></string>'
                f'<string id="dolg"><text>{dolg} {common}</text></string>'
                '<string id="st_roubles"><text>%s K</text></string>')
        signs = target / "gamedata/textures/prop/prop_dolg_signs.dds"
        assert signs.read_bytes() == (REPO / "tools/localization" / signs.name).read_bytes()
        direction_signs = target / "gamedata/textures/wm/wm_freedon_sign.dds"
        assert direction_signs.read_bytes() == (REPO / "tools/localization" / direction_signs.name).read_bytes()
        assert (target / "gamedata/scripts/ui_inventory.script").read_bytes() == (
            b'local section = "roubles"\nreturn amount .. " K"')

        # Negative test under --sync-only: missing xrEngine.exe fails before touching target/bin
        marker = target / "bin" / "MARKER_KEEP"
        marker.write_text("untouched", encoding="utf-8")
        combined_bin = win_v3 / "xrEngine.exe"
        combined_bin.unlink()
        proc_r5 = subprocess.run(
            [
                "bash", str(stage_script),
                "--platform", "windows",
                "--target", str(target),
                "--repo", str(REPO),
                "--source-anomaly", str(src_anom),
                "--sync-only",
                "--legacy-source", "monolith",
                "--win-bin-dir", str(win_v3),
                "--rust-launcher", str(launcher),
                "--legacy-baseline-bin-dir", str(win_base),
            ],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        assert proc_r5.returncode != 0, "Expected staging to fail when xrEngine.exe is missing"
        assert "xrEngine.exe" in proc_r5.stderr, f"Expected missing file name in stderr: {proc_r5.stderr}"
        assert marker.exists() and marker.read_text(encoding="utf-8") == "untouched"
        combined_bin.write_bytes(b"V3_COMBINED")

        # Negative test under --sync-only: remove one baseline exe and place a marker in target/bin
        (win_base / "xrEngine_R2.exe").unlink()

        proc = subprocess.run(
            [
                "bash", str(stage_script),
                "--platform", "windows",
                "--target", str(target),
                "--repo", str(REPO),
                "--source-anomaly", str(src_anom),
                "--sync-only",
                "--legacy-source", "monolith",
                "--win-bin-dir", str(win_v3),
                "--rust-launcher", str(launcher),
                "--legacy-baseline-bin-dir", str(win_base),
            ],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        assert proc.returncode != 0, "Expected staging to fail when xrEngine_R2.exe is missing"
        assert "xrEngine_R2.exe" in proc.stderr, f"Expected missing file name in stderr: {proc.stderr}"
        assert marker.exists() and marker.read_text(encoding="utf-8") == "untouched"


def check_linux_staging_contract() -> None:
    if not sys.platform.startswith("linux") or not shutil.which("gcc"):
        return
    stage_script = REPO / "tools" / "stage_anomaly_dir.sh"
    with tempfile.TemporaryDirectory(prefix="monolith_linux_stage_test_") as td:
        root = Path(td)
        src_anom = root / "src_anomaly"
        linux_bin = root / "linux_bin"
        ext_libs = root / "ext_libs"
        target = root / "target"

        for d in [src_anom / "db", src_anom / "appdata", linux_bin, ext_libs]:
            d.mkdir(parents=True, exist_ok=True)
        for rf in ["fsgame.ltx", "default-44100.mhr", "default-48000.mhr"]:
            (src_anom / rf).write_text("stub\n", encoding="utf-8")

        sub_c = root / "sub.c"
        dep_c = root / "dep.c"
        main_c = root / "main.c"
        sub_c.write_text("int xrr_stage_sub(void) { return 40; }\n", encoding="utf-8")
        dep_c.write_text(
            "int xrr_stage_sub(void);\nint xrr_stage_dep(void) { return xrr_stage_sub() + 2; }\n",
            encoding="utf-8",
        )
        main_c.write_text(
            "int xrr_stage_dep(void);\nint main(void) { return xrr_stage_dep() == 42 ? 0 : 1; }\n",
            encoding="utf-8",
        )

        subprocess.run(
            [
                "gcc", "-shared", "-fPIC", "-s",
                "-Wl,-soname,libxrr_stage_sub.so.0",
                "-o", str(ext_libs / "libxrr_stage_sub.so.0"),
                str(sub_c),
            ],
            check=True,
        )
        subprocess.run(
            [
                "gcc", "-shared", "-fPIC", "-s",
                "-Wl,-soname,libxrr_stage_dep.so.0",
                "-Wl,--no-as-needed",
                f"-L{ext_libs}", "-l:libxrr_stage_sub.so.0",
                "-o", str(ext_libs / "libxrr_stage_dep.so.0"),
                str(dep_c),
            ],
            check=True,
        )
        subprocess.run(
            [
                "gcc", "-s",
                "-Wl,--disable-new-dtags", "-Wl,-rpath,$ORIGIN",
                "-Wl,--no-as-needed",
                f"-L{ext_libs}", "-l:libxrr_stage_dep.so.0",
                "-o", str(linux_bin / "xrEngine"),
                str(main_c),
            ],
            check=True,
        )
        (linux_bin / "AnomalyVK").write_bytes(b"LAUNCHER")
        (linux_bin / "libdxcompiler.so").write_bytes(b"DXC")

        env_with_ext = dict(os.environ, LD_LIBRARY_PATH=str(ext_libs))
        subprocess.run(
            [
                "bash", str(stage_script),
                "--platform", "linux",
                "--edition", "solo",
                "--target", str(target),
                "--repo", str(REPO),
                "--source-anomaly", str(src_anom),
                "--no-saves",
                "--linux-bin-dir", str(linux_bin),
            ],
            check=True,
            env=env_with_ext,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )

        assert (target / "bin" / "libxrr_stage_dep.so.0").is_file()
        assert (target / "bin" / "libxrr_stage_sub.so.0").is_file()
        assert not (target / "bin" / "libc.so.6").exists()
        manifest = (target / "bin" / "staging_manifest.txt").read_text(encoding="utf-8")
        assert "runtime_libs=libxrr_stage_dep.so.0 libxrr_stage_sub.so.0" in manifest
        assert "/" not in manifest and "\\" not in manifest

        # Remove source libraries and execute without LD_LIBRARY_PATH to prove DT_RPATH=$ORIGIN works transitively.
        shutil.rmtree(ext_libs)
        env_no_ld = dict(os.environ)
        env_no_ld.pop("LD_LIBRARY_PATH", None)
        run_proc = subprocess.run([str(target / "bin" / "xrEngine")], env=env_no_ld)
        assert run_proc.returncode == 0, f"Staged xrEngine failed without LD_LIBRARY_PATH: rc={run_proc.returncode}"

        # Negative --sync-only test: missing runtime dependency must fail before touching target/bin.
        marker = target / "bin" / "MARKER_KEEP"
        marker.write_text("untouched", encoding="utf-8")
        neg_proc = subprocess.run(
            [
                "bash", str(stage_script),
                "--platform", "linux",
                "--edition", "solo",
                "--sync-only",
                "--target", str(target),
                "--repo", str(REPO),
                "--source-anomaly", str(src_anom),
                "--linux-bin-dir", str(linux_bin),
            ],
            env=env_no_ld,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        assert neg_proc.returncode != 0, "Expected Linux staging to fail when runtime library is missing"
        assert "libxrr_stage_dep.so.0" in neg_proc.stderr, f"Expected missing lib name in stderr: {neg_proc.stderr}"
        assert marker.exists() and marker.read_text(encoding="utf-8") == "untouched"


if __name__ == "__main__":
    check_source_sets()
    check_compile_commands_if_present()
    check_staging_contract()
    check_linux_staging_contract()
    print("[PASS] r1_r2_r3_cmake_contract")
