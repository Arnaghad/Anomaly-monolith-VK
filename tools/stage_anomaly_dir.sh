#!/usr/bin/env bash
set -euo pipefail

PLATFORM=""
EDITION="unified"
TARGET=""
SOURCE_ANOMALY=""
REPO="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
LEGACY_SOURCE="monolith"
LEGACY_SOURCE_SET=0
LINUX_BIN_DIR=""
WIN_BIN_DIR=""
WIN_R5_EXE=""
RUST_LAUNCHER=""
LEGACY_BASELINE_BIN_DIR=""
CLEAN_GAMEDATA=0
NO_SAVES=0
SYNC_ONLY=0

usage() {
    cat <<'EOF'
Usage: stage_anomaly_dir.sh --platform <linux|windows> --target <path> [options]

Options:
  --platform <linux|windows>          Target platform (required)
  --edition <unified|lan|solo>        Build edition to stage (default: unified single exe)
  --target <path>                     Target Anomaly directory path (required)
  --source-anomaly <path>             Original Anomaly directory (default: ../Anomaly relative to the repo)
  --repo <path>                       anomaly-monolith-vk repo path (default: script's repository)
  --legacy-source <monolith|vanilla>  Source for DX8-DX10 EXEs (default: monolith for solo, vanilla for lan)
  --linux-bin-dir <path>              Linux bin dir override
  --win-bin-dir <path>                Windows v3/full bin dir override
  --win-r5-exe <path>                 Standalone Windows R5 executable for AnomalyVK.exe
  --rust-launcher <path>              Override the Windows Rust launcher or include the Linux GUI
  --legacy-baseline-bin-dir <path>    Windows baseline (no-V3) bin dir override
  --clean-gamedata                    Copy only repo/gamedata without Anomaly/gamedata base
  --no-saves                          Do not copy appdata/savedgames
  --sync-only                         Update only bin/, repo/gamedata/ overlay, and launcher
  -h, --help                          Show this help
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --platform)
            PLATFORM="${2:-}"
            shift 2
            ;;
        --edition)
            EDITION="${2:-}"
            shift 2
            ;;
        --target)
            TARGET="${2:-}"
            shift 2
            ;;
        --source-anomaly)
            SOURCE_ANOMALY="${2:-}"
            shift 2
            ;;
        --repo)
            REPO="${2:-}"
            shift 2
            ;;
        --legacy-source)
            LEGACY_SOURCE="${2:-}"
            LEGACY_SOURCE_SET=1
            shift 2
            ;;
        --linux-bin-dir)
            LINUX_BIN_DIR="${2:-}"
            shift 2
            ;;
        --win-bin-dir)
            WIN_BIN_DIR="${2:-}"
            shift 2
            ;;
        --win-r5-exe)
            WIN_R5_EXE="${2:?--win-r5-exe requires a path}"
            shift 2
            ;;
        --rust-launcher)
            RUST_LAUNCHER="${2:?--rust-launcher requires a binary}"
            shift 2
            ;;
        --legacy-baseline-bin-dir)
            LEGACY_BASELINE_BIN_DIR="${2:-}"
            shift 2
            ;;
        --clean-gamedata)
            CLEAN_GAMEDATA=1
            shift
            ;;
        --no-saves)
            NO_SAVES=1
            shift
            ;;
        --sync-only)
            SYNC_ONLY=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Unknown argument: $1" >&2
            usage >&2
            exit 1
            ;;
    esac
done

SOURCE_ANOMALY="${SOURCE_ANOMALY:-$REPO/../Anomaly}"

if [[ "$PLATFORM" != "linux" && "$PLATFORM" != "windows" ]]; then
    echo "Error: --platform must be 'linux' or 'windows'." >&2
    exit 1
fi

if [[ "$EDITION" != "unified" && "$EDITION" != "lan" && "$EDITION" != "solo" ]]; then
    echo "Error: --edition must be 'unified', 'lan', or 'solo'." >&2
    exit 1
fi

if [[ "$LEGACY_SOURCE_SET" -eq 0 && ( "$EDITION" == "lan" || "$EDITION" == "unified" ) ]]; then
    LEGACY_SOURCE="vanilla"
fi

if [[ -n "$WIN_R5_EXE" && ( "$PLATFORM" != "windows" || ! -f "$WIN_R5_EXE" ) ]]; then
    echo "Error: --win-r5-exe requires an existing Windows R5 executable." >&2
    exit 1
fi

if [[ "$LEGACY_SOURCE" != "monolith" && "$LEGACY_SOURCE" != "vanilla" ]]; then
    echo "Error: --legacy-source must be 'monolith' or 'vanilla'." >&2
    exit 1
fi

if [[ -z "$TARGET" ]]; then
    echo "Error: --target is required." >&2
    exit 1
fi

if [[ "$TARGET" -ef "$SOURCE_ANOMALY" ]]; then
    echo "Error: --target must be separate from --source-anomaly." >&2
    exit 1
fi

if [[ ! -d "$REPO/gamedata" ]]; then
    echo "Error: repo gamedata directory not found: $REPO/gamedata" >&2
    exit 1
fi

if [[ "$SYNC_ONLY" -eq 0 && ! -d "$SOURCE_ANOMALY" ]]; then
    echo "Error: source Anomaly directory not found: $SOURCE_ANOMALY" >&2
    exit 1
fi

# Validate required binaries before touching target
if [[ -z "$LINUX_BIN_DIR" ]]; then
    if [[ "$EDITION" == "lan" || "$EDITION" == "unified" ]]; then
        LINUX_BIN_DIR="$REPO/build/linux-x64-xrrazom-release/bin"
    else
        LINUX_BIN_DIR="$REPO/build/linux-x64-release/bin"
    fi
fi
LINUX_DXC_FALLBACK="$REPO/sdk/binaries/libdxcompiler.so"
WINDOWS_HOST=0
case "$OSTYPE" in
    msys*|cygwin*) WINDOWS_HOST=1 ;;
esac
if [[ -z "$WIN_BIN_DIR" ]]; then
    if [[ "$WINDOWS_HOST" == 1 && "$EDITION" != "solo" ]]; then
        WIN_BIN_DIR="$REPO/build/windows-x64-xrrazom-release/bin"
    elif [[ "$EDITION" == "lan" || "$EDITION" == "unified" ]]; then
        WIN_BIN_DIR="$REPO/build/windows-x64-cross-xrrazom-release/bin"
    elif [[ "$LEGACY_SOURCE" == "monolith" ]]; then
        WIN_BIN_DIR="$REPO/build/windows-x64-cross-legacy-release/bin"
    else
        WIN_BIN_DIR="$REPO/build/windows-x64-cross-release/bin"
    fi
fi
if [[ -z "$LEGACY_BASELINE_BIN_DIR" ]]; then
    LEGACY_BASELINE_BIN_DIR="$REPO/build/windows-x64-cross-legacy-baseline/bin"
fi

WIN_DLLS=(
    "SDL3.dll"
    "discord_game_sdk.dll"
    "libgcc_s_seh-1.dll"
    "libstdc++-6.dll"
    "libwinpthread-1.dll"
    "libogg-0.dll"
    "libvorbis-0.dll"
    "libvorbisfile-3.dll"
)

WIN_VANILLA_LEGACY_FILES=(
    "AnomalyDX8.exe"
    "AnomalyDX8AVX.exe"
    "AnomalyDX9.exe"
    "AnomalyDX9AVX.exe"
    "AnomalyDX10.exe"
    "AnomalyDX10AVX.exe"
    "icudt65.dll"
    "icuuc65.dll"
    "tbb.dll"
    "soft_oal.dll"
)

resolve_win_dxc() {
    local cand
    for cand in \
        "$WIN_BIN_DIR/dxcompiler.dll" \
        "$REPO/sdk/binaries/dxcompiler.dll" \
        "$REPO/build/windows-x64-cross-release/bin/dxcompiler.dll" \
        "$SOURCE_ANOMALY/bin/dxcompiler.dll"; do
        if [[ -f "$cand" ]]; then
            echo "$cand"
            return 0
        fi
    done
    return 1
}

resolve_linux_runtime_libs() {
    local engine_bin="$1"
    local bin_dir="$2"
    python3 - "$engine_bin" "$bin_dir" <<'PY'
import os
import re
import subprocess
import sys

engine_bin, bin_dir = sys.argv[1], sys.argv[2]
with open(engine_bin, "rb") as f:
    if f.read(4) != b"\x7fELF":
        sys.exit(0)

env = os.environ.copy()
env["LC_ALL"] = "C"
existing_ld = env.get("LD_LIBRARY_PATH", "")
env["LD_LIBRARY_PATH"] = f"{bin_dir}:{existing_ld}" if existing_ld else bin_dir

proc = subprocess.run(["ldd", engine_bin], env=env, text=True, capture_output=True)
if proc.returncode != 0:
    sys.stderr.write(f"Error: ldd failed for {engine_bin}:\n{proc.stderr}{proc.stdout}")
    sys.exit(1)

skip_re = re.compile(
    r"^(?:linux-vdso\.so|ld-linux[^/]*\.so|libc\.so|libm\.so|libdl\.so|libpthread\.so|"
    r"librt\.so|libresolv\.so|libnss_[^/]*\.so|libnsl\.so|libutil\.so|libanl\.so|"
    r"libcrypt\.so|libgcc_s\.so|libstdc\+\+\.so|libz\.so|libvulkan\.so|"
    r"libGL[^/]*\.so|libEGL[^/]*\.so|libdrm[^/]*\.so|libgbm\.so|"
    r"libX11[^/]*\.so|libXext\.so|libXcursor\.so|libXi\.so|libXrandr\.so|libXfixes\.so|"
    r"libxcb[^/]*\.so|libwayland-[^/]*\.so|libxkbcommon[^/]*\.so|"
    r"libasound\.so|libpipewire-[^/]*\.so|libpulse[^/]*\.so|libdbus-[^/]*\.so|"
    r"libsystemd\.so|libudev\.so|libfontconfig\.so|libfreetype\.so)(?:\.|$)"
)
explicit_staged = {"libdxcompiler.so", "libsteam_api.so"}
entry_re = re.compile(r"^(\S+)\s+=>\s+(\S+)\s+\(0x[0-9a-fA-F]+\)$")

missing = []
bundled = {}
for raw in proc.stdout.splitlines():
    line = raw.strip()
    if "=> not found" in line:
        missing.append(line.split()[0])
        continue
    m = entry_re.match(line)
    if not m:
        continue
    soname, resolved = m.group(1), m.group(2)
    if soname in explicit_staged or skip_re.match(soname):
        continue
    if not os.path.isfile(resolved):
        missing.append(soname)
        continue
    bundled[soname] = os.path.realpath(resolved)

if missing:
    sys.stderr.write("Error: missing Linux runtime libraries for xrEngine: " + ", ".join(sorted(set(missing))) + "\n")
    sys.exit(1)

for soname in sorted(bundled):
    print(f"{soname}\t{bundled[soname]}")
PY
}

verify_linux_runtime_libs() {
    local target_bin="$1"
    shift
    python3 - "$target_bin" "$@" <<'PY'
import os
import re
import subprocess
import sys

target_bin = sys.argv[1]
expected = sys.argv[2:]
engine_bin = os.path.join(target_bin, "xrEngine")
with open(engine_bin, "rb") as f:
    if f.read(4) != b"\x7fELF":
        sys.exit(0)

env = os.environ.copy()
env["LC_ALL"] = "C"
env["LD_LIBRARY_PATH"] = target_bin

proc = subprocess.run(["ldd", engine_bin], env=env, text=True, capture_output=True)
if proc.returncode != 0:
    sys.stderr.write(f"Error: post-copy ldd failed for {engine_bin}:\n{proc.stderr}{proc.stdout}")
    sys.exit(1)

entry_re = re.compile(r"^(\S+)\s+=>\s+(\S+)\s+\(0x[0-9a-fA-F]+\)$")
missing = []
resolved_map = {}
for raw in proc.stdout.splitlines():
    line = raw.strip()
    if "=> not found" in line:
        missing.append(line.split()[0])
        continue
    m = entry_re.match(line)
    if m:
        resolved_map[m.group(1)] = os.path.realpath(m.group(2))

if missing:
    sys.stderr.write("Error: post-copy unresolved Linux runtime libraries: " + ", ".join(sorted(set(missing))) + "\n")
    sys.exit(1)

wrong = []
for soname in expected:
    want = os.path.realpath(os.path.join(target_bin, soname))
    got = resolved_map.get(soname)
    if got != want:
        wrong.append(f"{soname} (got={got}, want={want})")

if wrong:
    sys.stderr.write("Error: bundled Linux runtime libraries did not resolve from target bin/: " + ", ".join(wrong) + "\n")
    sys.exit(1)
PY
}

LINUX_DXC_SRC=""
LINUX_RUNTIME_SONAMES=()
LINUX_RUNTIME_SRCS=()
WIN_DXC_SRC=""
if [[ "$PLATFORM" == "linux" ]]; then
    if [[ ! -f "$LINUX_BIN_DIR/AnomalyVK" ]]; then
        echo "Error: missing Linux launcher binary: $LINUX_BIN_DIR/AnomalyVK" >&2
        exit 1
    fi
    if [[ ! -f "$LINUX_BIN_DIR/xrEngine" ]]; then
        echo "Error: missing Linux binary: $LINUX_BIN_DIR/xrEngine" >&2
        exit 1
    fi
    if [[ -f "$LINUX_BIN_DIR/libdxcompiler.so" ]]; then
        LINUX_DXC_SRC="$LINUX_BIN_DIR/libdxcompiler.so"
    elif [[ -f "$LINUX_DXC_FALLBACK" ]]; then
        LINUX_DXC_SRC="$LINUX_DXC_FALLBACK"
    else
        echo "Error: missing libdxcompiler.so in $LINUX_BIN_DIR or $LINUX_DXC_FALLBACK" >&2
        exit 1
    fi
    runtime_libs_tsv="$(resolve_linux_runtime_libs "$LINUX_BIN_DIR/xrEngine" "$LINUX_BIN_DIR")"
    if [[ -n "$runtime_libs_tsv" ]]; then
        while IFS=$'\t' read -r soname src; do
            [[ -n "$soname" ]] || continue
            LINUX_RUNTIME_SONAMES+=("$soname")
            LINUX_RUNTIME_SRCS+=("$src")
        done <<< "$runtime_libs_tsv"
    fi
else
    RUST_LAUNCHER="${RUST_LAUNCHER:-$REPO/build/rust/x86_64-pc-windows-gnu/release/monolith-launcher.exe}"
    if [[ ! -f "$WIN_BIN_DIR/xrEngine.exe" ]]; then
        echo "Error: missing Windows binary: $WIN_BIN_DIR/xrEngine.exe" >&2
        exit 1
    fi
    if [[ -n "$WIN_R5_EXE" ]]; then
        R5_SRC="$WIN_R5_EXE"
        R5_TARGET="xrEngine_R5"
    elif [[ -f "$WIN_BIN_DIR/xrEngine_R5.exe" ]]; then
        R5_SRC="$WIN_BIN_DIR/xrEngine_R5.exe"
        R5_TARGET="xrEngine_R5"
    else
        R5_SRC="$WIN_BIN_DIR/xrEngine.exe"
        R5_TARGET="xrEngine"
    fi
    if [[ ! -f "$R5_SRC" ]]; then
        echo "Error: missing Windows Vulkan R5 binary: $R5_SRC" >&2
        exit 1
    fi
    # Native MSYS2 and the Linux cross toolchain use different import names.
    # Preserve the actual names, including both variants for mixed builds.
    if [[ -f "$WIN_BIN_DIR/libicuuc78.dll" ]]; then
        WIN_DLLS+=(libicuuc78.dll libicudt78.dll)
    fi
    if [[ -f "$WIN_BIN_DIR/icuuc78.dll" || ! -f "$WIN_BIN_DIR/libicuuc78.dll" ]]; then
        WIN_DLLS+=(icuuc78.dll icudata78.dll)
    fi
    if [[ -f "$WIN_BIN_DIR/libjpeg-8.dll" ]]; then
        WIN_DLLS+=(libjpeg-8.dll)
    fi
    if [[ -f "$WIN_BIN_DIR/libjpeg-62.dll" || ! -f "$WIN_BIN_DIR/libjpeg-8.dll" ]]; then
        WIN_DLLS+=(libjpeg-62.dll)
    fi
    if [[ -f "$WIN_BIN_DIR/libiconv-2.dll" ]]; then
        WIN_DLLS+=(libiconv-2.dll)
    fi
    for dll in "${WIN_DLLS[@]}"; do
        if [[ ! -f "$WIN_BIN_DIR/$dll" ]]; then
            echo "Error: missing Windows runtime DLL: $WIN_BIN_DIR/$dll" >&2
            exit 1
        fi
    done
    if ! WIN_DXC_SRC="$(resolve_win_dxc)"; then
        echo "Error: missing Windows DXC runtime DLL: dxcompiler.dll (checked $WIN_BIN_DIR, $REPO/sdk/binaries, $REPO/build/windows-x64-cross-release/bin, $SOURCE_ANOMALY/bin)" >&2
        exit 1
    fi
    if [[ "$LEGACY_SOURCE" == "monolith" ]]; then
        for r in 1 2 3; do
            if [[ ! -f "$WIN_BIN_DIR/xrEngine_R$r.exe" ]]; then
                echo "Error: missing Monolith-VK v3 legacy binary: $WIN_BIN_DIR/xrEngine_R$r.exe" >&2
                exit 1
            fi
            if [[ ! -f "$LEGACY_BASELINE_BIN_DIR/xrEngine_R$r.exe" ]]; then
                echo "Error: missing Monolith-VK baseline legacy binary: $LEGACY_BASELINE_BIN_DIR/xrEngine_R$r.exe" >&2
                exit 1
            fi
        done
    else
        for legacy in "${WIN_VANILLA_LEGACY_FILES[@]}"; do
            if [[ ! -f "$SOURCE_ANOMALY/bin/$legacy" ]]; then
                echo "Error: missing vanilla legacy file for hybrid bin: $SOURCE_ANOMALY/bin/$legacy" >&2
                exit 1
            fi
        done
    fi
fi

# Check the inputs before modifying an existing installation. Prebuilt
# static dependencies can retain paths from a different builder.
if [[ "$PLATFORM" == "linux" ]]; then
    portable_files=("$LINUX_BIN_DIR/xrEngine" "$LINUX_BIN_DIR/AnomalyVK")
else
    portable_files=("$WIN_BIN_DIR/xrEngine.exe")
    if [[ "$R5_SRC" != "$WIN_BIN_DIR/xrEngine.exe" ]]; then
        portable_files+=("$R5_SRC")
    fi
    if [[ "$LEGACY_SOURCE" == "monolith" ]]; then
        if [[ -f "$LEGACY_BASELINE_BIN_DIR/xrEngine.exe" ]]; then
            portable_files+=("$LEGACY_BASELINE_BIN_DIR/xrEngine.exe")
        fi
        for r in 1 2 3; do
            portable_files+=("$WIN_BIN_DIR/xrEngine_R$r.exe" "$LEGACY_BASELINE_BIN_DIR/xrEngine_R$r.exe")
        done
    fi
fi
if [[ "$SYNC_ONLY" -eq 0 && -f "$SOURCE_ANOMALY/fsgame.ltx" ]]; then
    portable_files+=("$SOURCE_ANOMALY/fsgame.ltx")
fi
if [[ -n "$RUST_LAUNCHER" ]]; then
    if [[ ! -f "$RUST_LAUNCHER" ]]; then
        echo "Error: missing Rust launcher: $RUST_LAUNCHER" >&2
        echo "Build it with tools/build_monolith_launcher.sh $PLATFORM or pass --rust-launcher <path>." >&2
        exit 1
    fi
    portable_files+=("$RUST_LAUNCHER")
fi
python3 "$REPO/tools/check_portable_paths.py" "${portable_files[@]}"

mkdir -p "$TARGET" "$TARGET/bin"

if [[ "$SYNC_ONLY" -eq 0 ]]; then
    for root_file in fsgame.ltx default-44100.mhr default-48000.mhr; do
        if [[ -f "$SOURCE_ANOMALY/$root_file" ]]; then
            cp -a "$SOURCE_ANOMALY/$root_file" "$TARGET/$root_file"
        else
            echo "Error: missing $SOURCE_ANOMALY/$root_file" >&2
            exit 1
        fi
    done

    if [[ ! -f "$TARGET/commandline.txt" ]]; then
        if [[ "$PLATFORM" == "linux" ]]; then
            printf '%s\n' '-r5 -smap4096' > "$TARGET/commandline.txt"
        else
            printf '%s\r\n' '-smap4096' > "$TARGET/commandline.txt"
        fi
    fi

    if [[ ! -e "$TARGET/db" ]]; then
        cp -a --reflink=auto "$SOURCE_ANOMALY/db" "$TARGET/db"
    fi

    if [[ -d "$SOURCE_ANOMALY/tools" && ! -e "$TARGET/tools" ]]; then
        cp -a --reflink=auto "$SOURCE_ANOMALY/tools" "$TARGET/tools"
    fi

    mkdir -p "$TARGET/appdata/logs" "$TARGET/appdata/savedgames" "$TARGET/appdata/shaders_cache"
    if [[ ! -f "$TARGET/appdata/user.ltx" && -f "$SOURCE_ANOMALY/appdata/user.ltx" ]]; then
        cp -a "$SOURCE_ANOMALY/appdata/user.ltx" "$TARGET/appdata/user.ltx"
    fi

    if [[ "$NO_SAVES" -eq 0 && -d "$SOURCE_ANOMALY/appdata/savedgames" ]]; then
        shopt -s nullglob
        saves=("$SOURCE_ANOMALY/appdata/savedgames"/*)
        shopt -u nullglob
        if [[ ${#saves[@]} -gt 0 ]]; then
            cp -an --reflink=auto "${saves[@]}" "$TARGET/appdata/savedgames/"
        fi
    fi

    if [[ "$CLEAN_GAMEDATA" -eq 0 && ! -e "$TARGET/gamedata" && -d "$SOURCE_ANOMALY/gamedata" ]]; then
        cp -a --reflink=auto "$SOURCE_ANOMALY/gamedata" "$TARGET/gamedata"
    fi
fi

mkdir -p "$TARGET/gamedata"
if command -v rsync >/dev/null 2>&1; then
    rsync -a --exclude='.vscode/' "$REPO/gamedata/" "$TARGET/gamedata/"
else
    cp -a "$REPO/gamedata/." "$TARGET/gamedata/"
fi
rm -rf "$TARGET/gamedata/scripts/.vscode"
rm -f "$TARGET/gamedata/scripts/modxml_zz_xrr_"*
if [[ "$EDITION" == "solo" ]]; then
    rm -f "$TARGET/gamedata/scripts/modxml_xrr_"* \
          "$TARGET/gamedata/scripts/xrr_"*.script \
          "$TARGET/gamedata/configs/ui/ui_mm_xrr_"* \
          "$TARGET/gamedata/configs/ui/ui_xrr_"* \
          "$TARGET/gamedata/configs/text/"*"/ui_mm_xrr_"* \
          "$TARGET/gamedata/configs/text/"*"/ui_xrr_"* \
          "$TARGET/gamedata/configs/mod_system_xrr_proxy.ltx"
fi

if [[ "$WINDOWS_HOST" == 1 && "$PLATFORM" == "windows" ]]; then
    export XRAY_STAGE_BIN_DIR="$(cygpath -am "$WIN_BIN_DIR")"
fi
python3 "$REPO/tools/integrate_ua_localization.py" --refresh-overrides --anomaly-dir "$TARGET"

if [[ -f "$REPO/License.txt" ]]; then
    cp -a "$REPO/License.txt" "$TARGET/License.txt"
fi
if [[ "$EDITION" == "lan" || "$EDITION" == "unified" ]]; then
    if [[ -f "$REPO/NOTICE.txt" ]]; then
        cp -a "$REPO/NOTICE.txt" "$TARGET/NOTICE.txt"
    fi
    mkdir -p "$TARGET/third_party_licenses"
    if [[ -f "$REPO/build/xrr-deps/sources/GameNetworkingSockets-1.5.1/LICENSE" ]]; then
        cp -a "$REPO/build/xrr-deps/sources/GameNetworkingSockets-1.5.1/LICENSE" \
              "$TARGET/third_party_licenses/GameNetworkingSockets.txt"
    fi
    if [[ -f "$REPO/build/xrr-deps/sources/protobuf-3.21.12/LICENSE" ]]; then
        cp -a "$REPO/build/xrr-deps/sources/protobuf-3.21.12/LICENSE" \
              "$TARGET/third_party_licenses/protobuf.txt"
    fi
fi

# Strictly populate bin/ with whitelist for selected platform
rm -rf "$TARGET/bin"
mkdir -p "$TARGET/bin"

if [[ "$PLATFORM" == "linux" ]]; then
    rm -f "$TARGET/run_anomaly_vk.sh"
    cp -a "$LINUX_BIN_DIR/AnomalyVK" "$TARGET/AnomalyVK"
    chmod +x "$TARGET/AnomalyVK"

    cp -a "$LINUX_BIN_DIR/xrEngine" "$TARGET/bin/xrEngine"
    chmod +x "$TARGET/bin/xrEngine"
    cp -aL "$LINUX_DXC_SRC" "$TARGET/bin/libdxcompiler.so"

    if [[ ${#LINUX_RUNTIME_SONAMES[@]} -gt 0 ]]; then
        for i in "${!LINUX_RUNTIME_SONAMES[@]}"; do
            cp -aL "${LINUX_RUNTIME_SRCS[$i]}" "$TARGET/bin/${LINUX_RUNTIME_SONAMES[$i]}"
            chmod u+w "$TARGET/bin/${LINUX_RUNTIME_SONAMES[$i]}"
        done
        verify_linux_runtime_libs "$TARGET/bin" "${LINUX_RUNTIME_SONAMES[@]}"
    else
        verify_linux_runtime_libs "$TARGET/bin"
    fi

    if [[ "$EDITION" == "lan" || "$EDITION" == "unified" ]]; then
        STEAM_SO_SRC="$REPO/../sdk/redistributable_bin/linux64/libsteam_api.so"
        if [[ -f "$STEAM_SO_SRC" ]]; then
            cp -a "$STEAM_SO_SRC" "$TARGET/bin/libsteam_api.so"
            printf '41700\n' > "$TARGET/bin/steam_appid.txt"
        fi
    fi

    GIT_REV="$(git -C "$REPO" rev-parse --short HEAD 2>/dev/null || echo unknown)"
    {
        echo "# Anomaly Monolith-VK staging manifest"
        echo "platform=linux"
        echo "edition=$EDITION"
        echo "revision=$GIT_REV"
        echo "dxcompiler_src=libdxcompiler.so"
        echo "xrEngine sha256=$(sha256sum < "$TARGET/bin/xrEngine" | awk '{print $1}') src=xrEngine"
        if [[ ${#LINUX_RUNTIME_SONAMES[@]} -gt 0 ]]; then
            echo "runtime_libs=${LINUX_RUNTIME_SONAMES[*]}"
        fi
    } > "$TARGET/bin/staging_manifest.txt"
    if [[ -n "$RUST_LAUNCHER" ]]; then
        install -m 755 "$RUST_LAUNCHER" "$TARGET/monolith-launcher"
    fi
else
    rm -f "$TARGET/run_anomaly_vk.bat"

    cp -a "$R5_SRC" "$TARGET/bin/AnomalyVK.exe"
    cp -a --reflink=auto "$WIN_BIN_DIR/xrEngine.exe" "$TARGET/bin/AnomalyDX11AVX.exe"
    if [[ "$LEGACY_SOURCE" == "monolith" && -f "$LEGACY_BASELINE_BIN_DIR/xrEngine.exe" ]]; then
        DX11_BASE_SRC="$LEGACY_BASELINE_BIN_DIR/xrEngine.exe"
        DX11_BASE_PROFILE="baseline"
    else
        DX11_BASE_SRC="$WIN_BIN_DIR/xrEngine.exe"
        DX11_BASE_PROFILE="x86-64-v3"
    fi
    cp -a --reflink=auto "$DX11_BASE_SRC" "$TARGET/bin/AnomalyDX11.exe"

    for dll in "${WIN_DLLS[@]}"; do
        cp -a "$WIN_BIN_DIR/$dll" "$TARGET/bin/$dll"
    done
    cp -aL "$WIN_DXC_SRC" "$TARGET/bin/dxcompiler.dll"

    if [[ "$EDITION" == "lan" || "$EDITION" == "unified" ]]; then
        STEAM_DLL_SRC="$REPO/../sdk/redistributable_bin/win64/steam_api64.dll"
        if [[ -f "$STEAM_DLL_SRC" ]]; then
            cp -a "$STEAM_DLL_SRC" "$TARGET/bin/steam_api64.dll"
            printf '41700\r\n' > "$TARGET/bin/steam_appid.txt"
        fi
    fi

    GIT_REV="$(git -C "$REPO" rev-parse --short HEAD 2>/dev/null || echo unknown)"
    MANIFEST="$TARGET/bin/staging_manifest.txt"
    {
        echo "# Anomaly Monolith-VK staging manifest"
        echo "platform=windows"
        echo "edition=$EDITION"
        echo "revision=$GIT_REV"
        echo "legacy_source=$LEGACY_SOURCE"
        echo "dxcompiler_src=dxcompiler.dll"
    } > "$MANIFEST"

    verify_and_record_exe() {
        local dst_name="$1"
        local src_path="$2"
        local cmake_target="$3"
        local cpu_profile="$4"
        local dst_path="$TARGET/bin/$dst_name"
        local src_hash dst_hash
        # GNU sha256sum prefixes escaped Windows filenames with a backslash.
        src_hash="$(sha256sum < "$src_path" | awk '{print $1}')"
        dst_hash="$(sha256sum < "$dst_path" | awk '{print $1}')"
        if [[ "$src_hash" != "$dst_hash" ]]; then
            echo "Error: post-copy SHA-256 mismatch for $dst_name ($dst_hash != $src_hash)" >&2
            exit 1
        fi
        local src_name="${src_path//\\//}"
        echo "$dst_name target=$cmake_target profile=$cpu_profile sha256=$dst_hash src=${src_name##*/}" >> "$MANIFEST"
    }

    verify_and_record_exe "AnomalyVK.exe" "$R5_SRC" "$R5_TARGET" "x86-64-v3"
    verify_and_record_exe "AnomalyDX11AVX.exe" "$WIN_BIN_DIR/xrEngine.exe" "xrEngine" "x86-64-v3"
    verify_and_record_exe "AnomalyDX11.exe" "$DX11_BASE_SRC" "xrEngine" "$DX11_BASE_PROFILE"

    if [[ "$LEGACY_SOURCE" == "monolith" ]]; then
        for r in 1 2 3; do
            dx=$((r + 7))
            cp -a "$LEGACY_BASELINE_BIN_DIR/xrEngine_R$r.exe" "$TARGET/bin/AnomalyDX${dx}.exe"
            cp -a "$WIN_BIN_DIR/xrEngine_R$r.exe" "$TARGET/bin/AnomalyDX${dx}AVX.exe"
            verify_and_record_exe "AnomalyDX${dx}.exe" "$LEGACY_BASELINE_BIN_DIR/xrEngine_R$r.exe" "xrEngine_R$r" "baseline"
            verify_and_record_exe "AnomalyDX${dx}AVX.exe" "$WIN_BIN_DIR/xrEngine_R$r.exe" "xrEngine_R$r" "x86-64-v3"
        done
    else
        for legacy in "${WIN_VANILLA_LEGACY_FILES[@]}"; do
            cp -a --reflink=auto "$SOURCE_ANOMALY/bin/$legacy" "$TARGET/bin/$legacy"
        done
    fi

    if [[ -f "$SOURCE_ANOMALY/bin/alsoft.ini" ]]; then
        cp -a "$SOURCE_ANOMALY/bin/alsoft.ini" "$TARGET/bin/alsoft.ini"
        sed -E -i \
            -e 's/^([[:space:]]*)(stereo-mode[[:space:]]*=[[:space:]]*headphones)/\1#\2/' \
            -e 's/^([[:space:]]*)(hrtf-paths[[:space:]]*=[[:space:]]*\.)/\1#\2/' \
            -e 's/^([[:space:]]*default-hrtf[[:space:]]*=)[[:space:]]*(\r?)$/\1 Built-In HRTF\2/' \
            "$TARGET/bin/alsoft.ini"
    fi

    install -m 755 "$RUST_LAUNCHER" "$TARGET/monolith-launcher.exe"
    # Retire the Win32 executable only after its replacement is installed.
    rm -f "$TARGET/AnomalyLauncher.exe"
fi

echo "Staged $PLATFORM ($EDITION) Anomaly Monolith-VK at: $TARGET"
