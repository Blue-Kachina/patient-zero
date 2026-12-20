# SPDX-License-Identifier: MIT
<#
.SYNOPSIS
  Re-run the M0 SDK probes privately under out/m0 (never installs anything).
.DESCRIPTION
  1. Stock Steinberg samples (adelay, prefetchable) built with the SDK validator post-build step,
     plugin links disabled, VSTGUI disabled.
  2. Unmodified OBS plug-in template exported from the pinned checkout, built with a local
     user preset that selects an installed Windows SDK.
  Logs go to out/m0/*.log. Checks $LASTEXITCODE after each native command.
#>
[CmdletBinding()]
param([switch]$SkipVst, [switch]$SkipObs)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$out = Join-Path $repo 'out\m0'
New-Item -ItemType Directory -Force -Path $out | Out-Null

function Invoke-Logged([string]$log, [string]$exe, [string[]]$argv) {
    & $exe @argv *> (Join-Path $out $log)
    if ($LASTEXITCODE -ne 0) { throw "$exe failed ($LASTEXITCODE); see out/m0/$log" }
}

& (Join-Path $PSScriptRoot 'Test-Dependencies.ps1')
if ($LASTEXITCODE -ne 0) { throw 'dependency lock check failed' }

if (-not $SkipVst) {
    $b = Join-Path $out 'vst3sdk'
    Invoke-Logged 'vst3sdk-configure.log' cmake @('-S', "$repo\third_party\vst3sdk", '-B', $b, '-G', 'Visual Studio 17 2022', '-A', 'x64',
        '-DSMTG_CREATE_PLUGIN_LINK=OFF', '-DSMTG_RUN_VST_VALIDATOR=ON', '-DSMTG_ENABLE_VSTGUI_SUPPORT=OFF',
        '-DSMTG_PLUGIN_TARGET_USER_PROGRAM_FILES_COMMON=OFF')
    Invoke-Logged 'vst3sdk-build-adelay.log' cmake @('--build', $b, '--config', 'Release', '--target', 'adelay', 'prefetchable')
    Select-String -Path (Join-Path $out 'vst3sdk-build-adelay.log') -Pattern 'Result: \d+ tests passed, \d+ tests failed' |
        ForEach-Object { $_.Line.Trim() }
}

if (-not $SkipObs) {
    $t = Join-Path $out 'obs-template-stock'
    if (-not (Test-Path $t)) {
        New-Item -ItemType Directory -Force -Path $t | Out-Null
        $tar = Join-Path $out 'obs-template.tar'
        git -C "$repo\third_party\obs-template" archive -o $tar HEAD
        if ($LASTEXITCODE) { throw 'git archive failed' }
        tar -x -f $tar -C $t
        if ($LASTEXITCODE) { throw 'tar failed' }
        Remove-Item $tar
    }
    @'
{
  "version": 8,
  "configurePresets": [
    { "name": "windows-x64-local", "inherits": ["windows-x64"], "architecture": "x64,version=10.0.26100.0" }
  ],
  "buildPresets": [
    { "name": "windows-x64-local", "configurePreset": "windows-x64-local", "configuration": "RelWithDebInfo" }
  ]
}
'@ | Set-Content -Encoding utf8 (Join-Path $t 'CMakeUserPresets.json')
    Push-Location $t
    try {
        Invoke-Logged 'obs-template-configure.log' cmake @('--preset', 'windows-x64-local')
        Invoke-Logged 'obs-template-build.log' cmake @('--build', '--preset', 'windows-x64-local')
    } finally { Pop-Location }
    Get-ChildItem (Join-Path $t 'build_x64') -Recurse -Filter '*.dll' | ForEach-Object FullName
}
Write-Host 'M0 probes completed.'
