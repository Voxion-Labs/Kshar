# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

[CmdletBinding()]
param(
    [ValidateSet("Debug", "Release", "RelWithDebInfo")]
    [string]$BuildType = "RelWithDebInfo",
    [string]$BuildDir = "build",
    [switch]$WithPython,
    [switch]$DisableWerror,
    [switch]$Clean,
    [int]$Jobs = [Environment]::ProcessorCount
)

$ErrorActionPreference = "Stop"
$RootDir = Split-Path -Parent $PSScriptRoot
Push-Location $RootDir

try {
    $cmakeFile = Join-Path $RootDir "CMakeLists.txt"
    if (-not (Test-Path $cmakeFile) -or ((Get-Item $cmakeFile).Length -eq 0)) {
        throw "CMakeLists.txt is empty; native build targets are not yet initialized."
    }

    if ($Clean -and (Test-Path $BuildDir)) {
        Remove-Item -Recurse -Force $BuildDir
    }

    $werrorFlag = if ($DisableWerror) { "OFF" } else { "ON" }
    $cmakeArgs = @(
        "-S", ".",
        "-B", $BuildDir,
        "-DKSHAR_WERROR=$werrorFlag",
        "-DKSHAR_BUILD_TESTS=ON",
        "-DKSHAR_BUILD_EXAMPLES=ON"
    )

    if (Get-Command ninja -ErrorAction SilentlyContinue) {
        $cmakeArgs += @("-G", "Ninja", "-DCMAKE_BUILD_TYPE=$BuildType")
    }

    & cmake @cmakeArgs
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed ($LASTEXITCODE)" }

    & cmake --build $BuildDir --config $BuildType --parallel $Jobs
    if ($LASTEXITCODE -ne 0) { throw "CMake build failed ($LASTEXITCODE)" }

    & ctest --test-dir $BuildDir -C $BuildType --output-on-failure --parallel $Jobs
    if ($LASTEXITCODE -ne 0) { throw "CTest failed ($LASTEXITCODE)" }

    if ($WithPython) {
        $pyproject = Join-Path $RootDir "pyproject.toml"
        if (-not (Test-Path $pyproject) -or ((Get-Item $pyproject).Length -eq 0)) {
            throw "pyproject.toml is empty; Python packaging is not yet initialized."
        }
        & python -m pip install --no-build-isolation -e .
        if ($LASTEXITCODE -ne 0) { throw "Editable Python install failed ($LASTEXITCODE)" }

        & python -m pytest tests/python tests/integration -v --strict-markers
        if ($LASTEXITCODE -ne 0) { throw "pytest failed ($LASTEXITCODE)" }
    }

    & python (Join-Path $RootDir "scripts\check_all.py")
    if ($LASTEXITCODE -ne 0) { throw "check_all.py failed ($LASTEXITCODE)" }
}
finally {
    Pop-Location
}
