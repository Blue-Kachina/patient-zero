# SPDX-License-Identifier: MIT
<#
.SYNOPSIS
  Fetch (optional) and verify third-party checkouts against cmake/dependencies.lock.json.
.DESCRIPTION
  Verifies commit SHAs, nested submodule SHAs, license file hashes and the OBS template
  buildspec/preset hashes. With -Fetch, clones missing checkouts into -Root first, checking
  $LASTEXITCODE after every native command. Never modifies the lockfile.
.EXAMPLE
  pwsh tools/scripts/Test-Dependencies.ps1
  pwsh tools/scripts/Test-Dependencies.ps1 -Root out/m0/clean-deps -Fetch
#>
[CmdletBinding()]
param(
    [string]$Root = (Join-Path $PSScriptRoot '..\..\third_party'),
    [string]$Lock = (Join-Path $PSScriptRoot '..\..\cmake\dependencies.lock.json'),
    [switch]$Fetch
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Invoke-Native {
    param([Parameter(Mandatory)][string]$Exe, [Parameter(ValueFromRemainingArguments)][string[]]$Args)
    $out = & $Exe @Args 2>&1
    if ($LASTEXITCODE -ne 0) { throw "$Exe $($Args -join ' ') failed ($LASTEXITCODE): $out" }
    return $out
}

$lockData = Get-Content -Raw -LiteralPath $Lock | ConvertFrom-Json
$deps = $lockData.dependencies
$map = [ordered]@{ 'vst3sdk' = 'vst3sdk'; 'libsamplerate' = 'libsamplerate'; 'obs-plugintemplate' = 'obs-template' }
New-Item -ItemType Directory -Force -Path $Root | Out-Null
$Root = (Resolve-Path -LiteralPath $Root).Path
$failures = [System.Collections.Generic.List[string]]::new()

function Check([bool]$ok, [string]$what) {
    if ($ok) { Write-Host "  ok   $what" } else { Write-Host "  FAIL $what"; $script:failures.Add($what) }
}

foreach ($name in $map.Keys) {
    $d = $deps.$name
    $dir = Join-Path $Root $map[$name]
    Write-Host "[$name] $dir"
    if (-not (Test-Path -LiteralPath $dir)) {
        if (-not $Fetch) { Check $false "$name checkout present"; continue }
        Invoke-Native git clone --quiet $d.url $dir | Out-Null
        Invoke-Native git -C $dir -c advice.detachedHead=false checkout --quiet --detach $d.commit | Out-Null
        if ($d.PSObject.Properties.Name -contains 'submodules') {
            Invoke-Native git -C $dir submodule update --quiet --init --recursive | Out-Null
        }
    }
    $head = (Invoke-Native git -C $dir rev-parse HEAD | Select-Object -First 1).Trim()
    Check ($head -eq $d.commit) "$name commit $head"
    if ($d.PSObject.Properties.Name -contains 'submodules') {
        $status = Invoke-Native git -C $dir submodule status --recursive
        foreach ($sub in $d.submodules.PSObject.Properties) {
            $line = $status | Where-Object { $_ -match "\s$([regex]::Escape($sub.Name))(\s|$)" } | Select-Object -First 1
            $ok = $line -and ($line.ToString().TrimStart(' ', '+', '-').StartsWith($sub.Value)) -and -not $line.ToString().StartsWith('+')
            Check $ok "$name submodule $($sub.Name) $($sub.Value)"
        }
    }
    $lic = Join-Path $dir $d.license_file
    Check ((Get-FileHash -Algorithm SHA256 -LiteralPath $lic).Hash.ToLower() -eq $d.license_sha256) "$name license $($d.license_file)"
    if ($name -eq 'obs-plugintemplate') {
        Check ((Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $dir 'buildspec.json')).Hash.ToLower() -eq $d.buildspec_sha256) 'obs-plugintemplate buildspec.json'
        Check ((Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $dir 'CMakePresets.json')).Hash.ToLower() -eq $d.presets_sha256) 'obs-plugintemplate CMakePresets.json'
        $spec = Get-Content -Raw -LiteralPath (Join-Path $dir 'buildspec.json') | ConvertFrom-Json
        foreach ($p in $d.buildspec_dependencies_windows_x64.PSObject.Properties) {
            Check ($spec.dependencies.($p.Name).hashes.'windows-x64' -eq $p.Value.sha256) "buildspec $($p.Name) windows-x64 hash"
        }
    }
}

if ($failures.Count) { Write-Host "$($failures.Count) check(s) failed"; exit 1 }
Write-Host 'All dependency checks passed.'
exit 0
