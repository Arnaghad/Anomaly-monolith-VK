<#
.SYNOPSIS
    Bootstraps xrRazom Windows dependencies (Protobuf + GameNetworkingSockets) and runs xrRazom ctest suites.
.EXAMPLE
    .\tools\run_xrr_ctest_win.ps1 -CheckOnly
    .\tools\run_xrr_ctest_win.ps1 -BootstrapDeps
    .\tools\run_xrr_ctest_win.ps1 -BuildEngine
#>
[CmdletBinding()]
param(
    [switch]$BootstrapDeps,
    [switch]$CheckOnly,
    [switch]$BuildEngine,
    [string]$Preset = "windows-x64-xrrazom-release",
    [string]$DepsRoot = "",
    [string]$ProtobufTag = "v21.12",
    [string]$GnsTag = "v1.4.1"
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if ([string]::IsNullOrWhiteSpace($DepsRoot)) {
    $DepsRoot = Join-Path $RepoRoot "build\xrr-deps"
}

$ProtobufSrc = Join-Path $DepsRoot "src\protobuf"
$ProtobufBuild = Join-Path $DepsRoot "build\protobuf-win"
$ProtobufPrefix = Join-Path $DepsRoot "protobuf-win"
$GnsSrc = Join-Path $DepsRoot "src\GameNetworkingSockets"
$GnsBuild = Join-Path $DepsRoot "build\gns-win"
$GnsPrefix = Join-Path $DepsRoot "gns-win"

$ProtobufConfig = Join-Path $ProtobufPrefix "lib\cmake\protobuf\protobuf-config.cmake"
$GnsConfig = Join-Path $GnsPrefix "lib\cmake\GameNetworkingSockets\GameNetworkingSocketsConfig.cmake"
$GnsConfigAlt = Join-Path $GnsPrefix "lib\cmake\GameNetworkingSockets\GameNetworkingSockets-config.cmake"

function Test-Tool([string]$Name) {
    $cmd = Get-Command $Name -ErrorAction SilentlyContinue
    if ($null -eq $cmd) {
        Write-Host "[MISSING] $Name" -ForegroundColor Red
        return $false
    }
    Write-Host "[OK]      $Name -> $($cmd.Source)" -ForegroundColor Green
    return $true
}

function Test-GnsPresent {
    return (Test-Path $GnsConfig) -or (Test-Path $GnsConfigAlt)
}

Write-Host "=== xrRazom Windows Test Runner ===" -ForegroundColor Cyan
Write-Host "Repo: $RepoRoot"
Write-Host "Deps: $DepsRoot"

$toolsOk = $true
foreach ($t in @("git", "cmake", "ninja", "g++", "python3", "lua")) {
    if (-not (Test-Tool $t)) { $toolsOk = $false }
}

$hasProtobuf = Test-Path $ProtobufConfig
$hasGns = Test-GnsPresent
Write-Host ("[{0}] Protobuf config: {1}" -f $(if ($hasProtobuf) { "OK" } else { "MISSING" }), $ProtobufConfig)
Write-Host ("[{0}] GNS config:      {1}" -f $(if ($hasGns) { "OK" } else { "MISSING" }), $GnsConfig)

$mingwOpenSsl = "C:\msys64\mingw64\lib\cmake\OpenSSL\OpenSSLConfig.cmake"
$hasOpenSsl = Test-Path $mingwOpenSsl
Write-Host ("[{0}] OpenSSL (MinGW): {1}" -f $(if ($hasOpenSsl) { "OK" } else { "WARN" }), $mingwOpenSsl)

if (-not $toolsOk) {
    throw "Required build tools are missing. Install MSYS2 MinGW-w64 packages (cmake, ninja, gcc, python, lua, openssl)."
}

if ($BootstrapDeps) {
    if (-not $hasOpenSsl) {
        throw "OpenSSL was not found at $mingwOpenSsl. Install mingw-w64-x86_64-openssl first."
    }
    New-Item -ItemType Directory -Force -Path (Join-Path $DepsRoot "src"), (Join-Path $DepsRoot "build") | Out-Null

    if (-not $hasProtobuf) {
        Write-Host "=== Building Protobuf $ProtobufTag ===" -ForegroundColor Cyan
        if (-not (Test-Path $ProtobufSrc)) {
            & git clone --depth 1 --branch $ProtobufTag https://github.com/protocolbuffers/protobuf.git $ProtobufSrc
            if ($LASTEXITCODE -ne 0) { throw "git clone protobuf failed" }
        }
        & cmake -S $ProtobufSrc -B $ProtobufBuild -G Ninja `
            -DCMAKE_BUILD_TYPE=Release `
            -DCMAKE_INSTALL_PREFIX="$ProtobufPrefix" `
            -Dprotobuf_BUILD_TESTS=OFF `
            -Dprotobuf_BUILD_EXAMPLES=OFF `
            -Dprotobuf_BUILD_SHARED_LIBS=OFF `
            -Dprotobuf_WITH_ZLIB=OFF
        if ($LASTEXITCODE -ne 0) { throw "cmake configure protobuf failed" }
        & cmake --build $ProtobufBuild --target install
        if ($LASTEXITCODE -ne 0) { throw "cmake build/install protobuf failed" }
        $hasProtobuf = Test-Path $ProtobufConfig
    }

    if (-not $hasGns) {
        Write-Host "=== Building GameNetworkingSockets $GnsTag ===" -ForegroundColor Cyan
        if (-not (Test-Path $GnsSrc)) {
            & git clone --depth 1 --branch $GnsTag https://github.com/ValveSoftware/GameNetworkingSockets.git $GnsSrc
            if ($LASTEXITCODE -ne 0) { throw "git clone GameNetworkingSockets failed" }
        }
        & cmake -S $GnsSrc -B $GnsBuild -G Ninja `
            -DCMAKE_BUILD_TYPE=Release `
            -DCMAKE_INSTALL_PREFIX="$GnsPrefix" `
            -DCMAKE_PREFIX_PATH="$ProtobufPrefix" `
            -DProtobuf_DIR="$ProtobufPrefix\lib\cmake\protobuf" `
            -DProtobuf_ROOT="$ProtobufPrefix" `
            -DBUILD_SHARED_LIBS=OFF `
            -DBUILD_STATIC_LIB=ON `
            -DBUILD_EXAMPLES=OFF `
            -DBUILD_TESTS=OFF `
            -DBUILD_TOOLS=OFF `
            -DUSE_CRYPTO=OpenSSL `
            -DUSE_STEAMWEBRTC=OFF
        if ($LASTEXITCODE -ne 0) { throw "cmake configure GameNetworkingSockets failed" }
        & cmake --build $GnsBuild --target install
        if ($LASTEXITCODE -ne 0) { throw "cmake build/install GameNetworkingSockets failed" }
        $hasGns = Test-GnsPresent
    }
}

Write-Host "=== Running standalone Lua contracts ===" -ForegroundColor Cyan
Push-Location $RepoRoot
try {
    & lua tests/xrr_world_sync_contract.lua gamedata/scripts
    if ($LASTEXITCODE -ne 0) { throw "xrr_world_sync_contract.lua failed" }

    if ($CheckOnly) {
        Write-Host "=== Running standalone C++ wire contract (no GNS required) ===" -ForegroundColor Cyan
        $tmpDir = Join-Path $RepoRoot "build\xrr-check-tmp"
        New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null
        $exe = Join-Path $tmpDir "xrr_player_wire_contract.exe"
        try {
            & g++ -std=c++23 -Wall -Wextra -Isrc/xrGame/xrRazom `
                tests/xrr_player_wire_contract.cpp `
                src/xrGame/xrRazom/core/xrr_id_space.cpp `
                src/xrGame/xrRazom/player/xrr_player_wire.cpp `
                src/xrGame/xrRazom/mirror/xrr_creature_wire.cpp `
                -o $exe
            if ($LASTEXITCODE -ne 0) { throw "xrr_player_wire_contract compile failed" }
            & $exe
            if ($LASTEXITCODE -ne 0) { throw "xrr_player_wire_contract run failed" }
            Write-Host "[OK]      xrr_player_wire_contract PASS" -ForegroundColor Green
        }
        finally {
            if (Test-Path $tmpDir) { Remove-Item -Recurse -Force $tmpDir }
        }

        if (-not ($hasProtobuf -and $hasGns)) {
            Write-Host ""
            Write-Host "GNS/Protobuf deps are not installed yet." -ForegroundColor Yellow
            Write-Host "Run: .\tools\run_xrr_ctest_win.ps1 -BootstrapDeps" -ForegroundColor Yellow
            exit 0
        }
    }

    if (-not ($hasProtobuf -and $hasGns)) {
        throw "Missing Protobuf or GameNetworkingSockets in $DepsRoot. Re-run with -BootstrapDeps."
    }

    $env:Protobuf_ROOT = $ProtobufPrefix
    Write-Host "=== Configuring preset $Preset ===" -ForegroundColor Cyan
    & cmake --preset $Preset `
        "-DProtobuf_DIR=$ProtobufPrefix\lib\cmake\protobuf" `
        "-DGameNetworkingSockets_DIR=$GnsPrefix\lib\cmake\GameNetworkingSockets"
    if ($LASTEXITCODE -ne 0) { throw "cmake configure $Preset failed" }

    $buildDir = Join-Path $RepoRoot "build\$Preset"
    if ($BuildEngine) {
        Write-Host "=== Building full preset $Preset (including xrEngine) ===" -ForegroundColor Cyan
        & cmake --build --preset $Preset
        if ($LASTEXITCODE -ne 0) { throw "cmake build $Preset failed" }
    }
    else {
        Write-Host "=== Building xrRazom test targets ===" -ForegroundColor Cyan
        $targets = @(
            "xrr_handshake_contract",
            "xrr_world_join_contract",
            "xrr_player_wire_contract",
            "xrr_peer_db_contract",
            "server_spawn_order_contract",
            "xrr_gns_transport_smoke",
            "xrr_lan_session_smoke",
            "xrr_transport_contract"
        )
        & cmake --build $buildDir --target @targets
        if ($LASTEXITCODE -ne 0) { throw "cmake build test targets failed" }
    }

    Write-Host "=== Running ctest (^xrr_) ===" -ForegroundColor Cyan
    & ctest --test-dir $buildDir -R "^xrr_" --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw "ctest failed" }
    Write-Host "=== All xrRazom checks PASSED ===" -ForegroundColor Green
}
finally {
    Pop-Location
}
