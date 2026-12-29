# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
#
# Launches an isolated synthetic-source Satellite instance on an ephemeral
# loopback port with a fresh APPDATA directory (NEVER touching any existing
# user Satellite process) and runs DishLiveSatelliteE2ETests against it.

param(
    [string]$SatelliteRepo = "..\satellite",
    [string]$BuildDir = "build-debug",
    [int]$Port = 19876
)

$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
$testExe = Join-Path $repoRoot "$BuildDir\tests\DishLiveSatelliteE2ETests.exe"
if (-not (Test-Path $testExe)) {
    Write-Error "DishLiveSatelliteE2ETests.exe not found at $testExe. Build target DishLiveSatelliteE2ETests first."
    exit 1
}

$satExeCandidates = @(
    (Join-Path $SatelliteRepo "build-debug\satellite.exe"),
    (Join-Path $SatelliteRepo "build-release\satellite.exe"),
    (Join-Path $SatelliteRepo "build\satellite.exe")
)
$satExe = $satExeCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $satExe) {
    Write-Error "Satellite binary not found under $SatelliteRepo. Build Satellite first."
    exit 1
}

$tmpAppData = Join-Path ([System.IO.Path]::GetTempPath()) ("dish-e2e-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $tmpAppData | Out-Null

$prevAppData = $env:APPDATA
$prevLocalAppData = $env:LOCALAPPDATA
$prevSource = $env:SATELLITE_SCREEN_SOURCE
$prevPort = $env:SATELLITE_PORT
$satProc = $null

try {
    $env:APPDATA = $tmpAppData
    $env:LOCALAPPDATA = $tmpAppData
    $env:SATELLITE_SCREEN_SOURCE = "synthetic"
    $env:SATELLITE_PORT = "$Port"

    $satProc = Start-Process -FilePath $satExe -ArgumentList "--headless" -PassThru -WindowStyle Hidden
    Start-Sleep -Seconds 2

    $env:DISH_E2E_SATELLITE_HOST = "127.0.0.1"
    $env:DISH_E2E_SATELLITE_PORT = "$Port"
    & $testExe
    $exitCode = $LASTEXITCODE
    if ($exitCode -ne 0) {
        exit $exitCode
    }
}
finally {
    if ($satProc -and -not $satProc.HasExited) {
        Stop-Process -Id $satProc.Id -Force -ErrorAction SilentlyContinue
    }
    $env:APPDATA = $prevAppData
    $env:LOCALAPPDATA = $prevLocalAppData
    $env:SATELLITE_SCREEN_SOURCE = $prevSource
    $env:SATELLITE_PORT = $prevPort
    Remove-Item -Path $tmpAppData -Recurse -Force -ErrorAction SilentlyContinue
}
