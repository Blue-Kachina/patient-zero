# SPDX-License-Identifier: MIT
<#
.SYNOPSIS
  M0 probe: register a throwaway native audio input in an isolated portable OBS and check the log.
.DESCRIPTION
  1. Downloads the pinned OBS ZIP into out/hosts/downloads (if absent) and verifies its SHA-256
     against cmake/dependencies.lock.json. Refuses to continue on mismatch.
  2. Extracts it to out/hosts/obs-<version>, creates portable_mode.txt.
  3. Builds tools/probes/obs-register/probe-main.c from a clean copy of the pinned template
     (out/m0/obs-probe), stages it in the legacy portable layout:
       obs-plugins/64bit/patient-zero-m0-probe.dll, data/obs-plugins/patient-zero-m0-probe/
     (33.0.3 measurement: root plugins/<m>/bin/64bit and config/obs-studio/plugins/<m>/bin/64bit
     are NOT scanned in portable mode; ProgramData plug-ins are skipped in portable mode.)
  4. Launches obs64.exe --portable --multi with the updater disabled, waits for the probe line,
     closes only that process (graceful first), and reports PASS/FAIL.
  Never touches an installed OBS, ProgramData or the user's profile.
#>
[CmdletBinding()]
param(
    [ValidateSet('OBS-Studio-33.0.3-Windows-x64.zip', 'OBS-Studio-33.1.0-beta1-Windows-x64.zip')]
    [string]$Archive = 'OBS-Studio-33.0.3-Windows-x64.zip',
    [int]$TimeoutSeconds = 120
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$lock = Get-Content -Raw (Join-Path $repo 'cmake\dependencies.lock.json') | ConvertFrom-Json
$expected = $lock.obs_host_archives.$Archive.sha256
if (-not $expected) { throw "No pinned hash for $Archive" }
$version = ($Archive -replace '^OBS-Studio-', '' -replace '-Windows-x64\.zip$', '')
$tag = $version
$downloads = Join-Path $repo 'out\hosts\downloads'
$zip = Join-Path $downloads $Archive
$root = Join-Path $repo "out\hosts\obs-$version"
New-Item -ItemType Directory -Force -Path $downloads | Out-Null

if (-not (Test-Path $zip)) {
    $ProgressPreference = 'SilentlyContinue'
    Invoke-WebRequest -Uri "https://github.com/obsproject/obs-studio/releases/download/$tag/$Archive" -OutFile $zip
}
$actual = (Get-FileHash -Algorithm SHA256 -LiteralPath $zip).Hash.ToLower()
if ($actual -ne $expected) { throw "SHA-256 mismatch for ${Archive}: $actual (expected $expected)" }
Write-Host "archive ok $Archive $actual"

if (-not (Test-Path $root)) { Expand-Archive -LiteralPath $zip -DestinationPath $root }
New-Item -ItemType File -Force -Path (Join-Path $root 'portable_mode.txt') | Out-Null
$bin = Join-Path $root 'bin\64bit'
Write-Host "host $((Get-Item (Join-Path $bin 'obs64.exe')).VersionInfo.ProductVersion) at $root"

# Build the probe from a clean template export (reuses .deps downloads, which are hash-checked).
$probe = Join-Path $repo 'out\m0\obs-probe'
$stock = Join-Path $repo 'out\m0\obs-template-stock'
if (-not (Test-Path $probe)) {
    if (-not (Test-Path $stock)) { throw 'Run tools/scripts/Invoke-M0Probes.ps1 first (creates the template export)' }
    New-Item -ItemType Directory -Force -Path $probe | Out-Null
    robocopy $stock $probe /E /NFL /NDL /NJH /NJS /XD build_x64 (Join-Path $stock '.deps\obs-studio-31.1.1\build_x64') (Join-Path $stock '.deps\obs-studio-31.1.1\build_x86') | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "robocopy failed ($LASTEXITCODE)" }
    $spec = Get-Content -Raw (Join-Path $probe 'buildspec.json') | ConvertFrom-Json
    $spec.name = 'patient-zero-m0-probe'; $spec.displayName = 'Patient Zero M0 probe'
    $spec | ConvertTo-Json -Depth 10 | Set-Content -Encoding utf8 (Join-Path $probe 'buildspec.json')
}
Copy-Item (Join-Path $repo 'tools\probes\obs-register\probe-main.c') (Join-Path $probe 'src\plugin-main.c') -Force
Push-Location $probe
try {
    cmake --preset windows-x64-local *> (Join-Path $repo 'out\m0\obs-probe-configure.log')
    if ($LASTEXITCODE) { throw 'probe configure failed; see out/m0/obs-probe-configure.log' }
    cmake --build --preset windows-x64-local *> (Join-Path $repo 'out\m0\obs-probe-build.log')
    if ($LASTEXITCODE) { throw 'probe build failed; see out/m0/obs-probe-build.log' }
} finally { Pop-Location }

$dll = Join-Path $probe 'build_x64\RelWithDebInfo\patient-zero-m0-probe.dll'
New-Item -ItemType Directory -Force -Path (Join-Path $root 'obs-plugins\64bit'), (Join-Path $root 'data\obs-plugins\patient-zero-m0-probe\locale') | Out-Null
Copy-Item $dll (Join-Path $root 'obs-plugins\64bit\') -Force
Copy-Item (Join-Path $probe 'data\locale\en-US.ini') (Join-Path $root 'data\obs-plugins\patient-zero-m0-probe\locale\') -Force

$logs = Join-Path $root 'config\obs-studio\logs'
$before = @(Get-ChildItem $logs -Filter *.txt -ErrorAction SilentlyContinue).Count
$p = Start-Process -FilePath (Join-Path $bin 'obs64.exe') -WorkingDirectory $bin -PassThru `
    -ArgumentList '--portable', '--multi', '--disable-updater', '--disable-shutdown-check', '--disable-missing-files-check'
$hasVst3Scanner = Test-Path (Join-Path $root 'core\obs-vst3')
$log = $null
$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
try {
    while ((Get-Date) -lt $deadline -and -not $p.HasExited) {
        Start-Sleep -Seconds 2
        $all = @(Get-ChildItem $logs -Filter *.txt -ErrorAction SilentlyContinue | Sort-Object LastWriteTime)
        if ($all.Count -gt $before) {
            $log = $all[-1]
            if (Select-String -LiteralPath $log.FullName -Pattern 'Startup complete' -Quiet) {
                # 33.1.0-beta1 runs an out-of-process VST3 scan at startup and ignores a close
                # request until it finishes (measured 2026-12-19). Wait for it on such hosts.
                if (-not $hasVst3Scanner -or (Select-String -LiteralPath $log.FullName -Pattern 'VST3 Scanner\] Completed scan' -Quiet)) {
                    Start-Sleep -Seconds 2; break
                }
            }
        }
    }
} finally {
    if (-not $p.HasExited) {
        [void]$p.CloseMainWindow()
        if (-not $p.WaitForExit(30000)) { Stop-Process -Id $p.Id; Write-Host 'portable OBS did not close gracefully; stopped'; $forced = $true }
    }
}
if (-not $log) { throw 'no new OBS log found' }
$forced = [bool](Get-Variable forced -ValueOnly -ErrorAction SilentlyContinue)
$lines = Select-String -LiteralPath $log.FullName -Pattern 'SBPROBE' | ForEach-Object { $_.Line }
$lines | ForEach-Object { Write-Host $_ }
Write-Host "log: $($log.FullName)"
if (($lines -match 'RESULT=PASS') -and ($lines -match 'SBPROBE unloaded') -and -not $forced) { Write-Host 'PROBE PASS (registered, instantiated, unloaded on graceful close)'; exit 0 }
Write-Host 'PROBE FAIL'; exit 1
