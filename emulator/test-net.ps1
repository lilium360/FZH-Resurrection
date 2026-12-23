# Builds and runs the tests of the network core (tests/network/, target shadps4_net_test) in their own
# build folder. Same requirements as build.ps1; Google Test is downloaded the first time.
#
# Usage: powershell -ExecutionPolicy Bypass -File test-net.ps1 [-Filter <gtest filter>] [-LlvmDir <dir>] [-Configure]
param(
    [string]$BuildDir = (Join-Path $PSScriptRoot 'build\tests'),
    [string]$LlvmDir = $env:LLVM_DIR,
    [string]$VsDir,
    [string]$Filter = '*',
    [int]$Jobs = [Environment]::ProcessorCount,
    [switch]$Configure
)
$ErrorActionPreference = 'Stop'

& (Join-Path $PSScriptRoot 'build.ps1') -BuildDir $BuildDir -LlvmDir $LlvmDir -VsDir $VsDir -Jobs $Jobs `
    -Configure:$Configure -Targets shadps4_net_test, shadps4_net_lab -CMakeOptions '-DENABLE_TESTS=ON'
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $BuildDir 'tests\shadps4_net_test.exe') "--gtest_filter=$Filter" --gtest_brief=1
exit $LASTEXITCODE
