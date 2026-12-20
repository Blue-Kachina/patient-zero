# SPDX-License-Identifier: MIT
<#
.SYNOPSIS
  M7 release staging (docs/07 "Staging and packaging", docs/08 M7): a clean build of a COMMITTED
  revision into a matched, unsigned Windows x64 pair, staged and zipped under out\release.

.DESCRIPTION
  1. Creates a detached git worktree of -Revision (default HEAD) under out\release\src-<sha>, so
     uncommitted edits can never reach the package. Third-party checkouts are linked read-only
     (junctions) and verified first against cmake\dependencies.lock.json (Test-Dependencies.ps1).
  2. Fresh build directories: the VST3 sender (Release, SDK validator runs after the build) and
     the OBS adapter (RelWithDebInfo, template preset windows-x64-local).
  3. Stages:
       vst3\patient-zero.vst3\                        whole bundle (copy to a VST3 folder)
       obs\patient-zero-obs\bin\64bit\patient-zero-obs.dll   %ProgramData% layout (docs/07)
       obs\patient-zero-obs\data\locale\en-US.ini
       obs\patient-zero-follow\bin\64bit\patient-zero-follow.dll   optional M8 companion (docs/12),
                                                      installed only with Setup -Follow
       obs\patient-zero-panel\bin\64bit\patient-zero-panel.dll     optional M9 dock (docs/13, Qt from
                                                      OBS's runtime), installed only with Setup -Panel
       licenses\  MIT (sender, tools), GPL-2.0 (OBS adapter), Steinberg VST3 SDK (MIT),
                  libsamplerate (BSD-2-Clause), obs-plugintemplate (GPL-2.0 text),
                  VSTGUI (BSD-3-Clause, when the sender is built with the R4 editor)
       dependencies.lock.json, BUILD-RECORD.json (commit, toolchain, hashes, imports, IDs),
       INSTALL.md, RELEASE-NOTES.md (from docs\release\), SHA256SUMS.txt,
       Setup-PatientZero.ps1 with Install.cmd, Install-WithFollow.cmd, Install-Full.cmd, Uninstall.cmd
       and Restore.cmd
       (from tools\release\)
     plus a corresponding-source ZIP (git archive of the same commit) and a separate symbols ZIP
     that is NOT part of the deliverable.
  Never writes outside the repository's out\ folder. Installs nothing. Signs nothing.
#>
param(
    [string]$Revision = 'HEAD',
    [string]$Version = '',
    [string]$OutRoot = 'out\release',
    # Re-package an existing staged build of the same revision (no rebuild): refresh the docs,
    # BUILD-RECORD, SHA256SUMS and archives only, so the binaries that were tested stay the ones
    # shipped. -DocsFrom takes INSTALL.md and RELEASE-NOTES.md from a folder instead of the commit.
    [switch]$PackageOnly,
    [string]$DocsFrom = ''
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
Set-Location $repo
function Invoke-Native([string]$Exe, [string[]]$A, [string]$Log) {
    & $Exe @A *> $Log
    if ($LASTEXITCODE) { throw "$Exe $($A -join ' ') failed ($LASTEXITCODE); see $Log" }
}
# The main checkout owns third_party and the OBS template's .deps; a linked worktree shares them.
$common = (git rev-parse --path-format=absolute --git-common-dir).Trim()
$main = Split-Path $common -Parent
$sha = (git rev-parse --verify "$Revision^{commit}").Trim()
$short = $sha.Substring(0, 10)
$OutRoot = Join-Path $repo $OutRoot
New-Item -ItemType Directory -Force $OutRoot | Out-Null
$src = Join-Path $OutRoot "src-$short"
$logs = Join-Path $OutRoot "logs-$short"
New-Item -ItemType Directory -Force $logs | Out-Null

$sendBuild = Join-Path $OutRoot "build-send-$short"
if ($PackageOnly) {
    if (-not (Test-Path (Join-Path $sendBuild 'VST3\Release\patient-zero.vst3')) -or -not (Test-Path (Join-Path $src 'adapters\obs\build_x64\RelWithDebInfo\patient-zero-obs.dll'))) {
        throw "-PackageOnly needs an existing build of $short; run without it first"
    }
} else {
# ---- 1. clean source tree ----------------------------------------------------------------
if (Test-Path $src) { git worktree remove --force $src; if (Test-Path $src) { Remove-Item -Recurse -Force $src } }
git worktree prune
Invoke-Native git @('worktree', 'add', '--detach', $src, $sha) (Join-Path $logs 'worktree.log')
foreach ($d in 'libsamplerate', 'obs-template', 'vst3sdk') {
    New-Item -ItemType Junction -Path (Join-Path $src "third_party\$d") -Target (Join-Path $main "third_party\$d") | Out-Null
}
New-Item -ItemType Junction -Path (Join-Path $src 'adapters\obs\.deps') -Target (Join-Path $main 'adapters\obs\.deps') | Out-Null
# Local preset override (Windows SDK version only; recorded in the lock as local_preset_override).
Copy-Item (Join-Path $main 'adapters\obs\CMakeUserPresets.json') (Join-Path $src 'adapters\obs\') -Force
Invoke-Native pwsh @('-NoProfile', '-File', (Join-Path $src 'tools\scripts\Test-Dependencies.ps1'), '-Root', (Join-Path $src 'third_party'), '-Lock', (Join-Path $src 'cmake\dependencies.lock.json')) (Join-Path $logs 'dependencies.log')

# ---- 2. clean builds -----------------------------------------------------------------------
if (Test-Path $sendBuild) { Remove-Item -Recurse -Force $sendBuild }
Invoke-Native cmake @('-S', (Join-Path $src 'adapters\vst3'), '-B', $sendBuild, '-G', 'Visual Studio 17 2022', '-A', 'x64') (Join-Path $logs 'send-configure.log')
Invoke-Native cmake @('--build', $sendBuild, '--config', 'Release', '--parallel') (Join-Path $logs 'send-build.log')
Invoke-Native ctest @('--test-dir', $sendBuild, '-C', 'Release', '-R', 'vst3_validator', '--output-on-failure') (Join-Path $logs 'send-validator.log')
Push-Location (Join-Path $src 'adapters\obs')
try {
    if (Test-Path build_x64) { Remove-Item -Recurse -Force build_x64 }
    Invoke-Native cmake @('--preset', 'windows-x64-local') (Join-Path $logs 'obs-configure.log')
    Invoke-Native cmake @('--build', '--preset', 'windows-x64-local') (Join-Path $logs 'obs-build.log')
} finally { Pop-Location }
}

# ---- 3. stage ------------------------------------------------------------------------------
$bs = Get-Content (Join-Path $src 'adapters\obs\buildspec.json') -Raw | ConvertFrom-Json
$cmakeVst = Get-Content (Join-Path $src 'adapters\vst3\CMakeLists.txt') -Raw
$vstVersion = [regex]::Match($cmakeVst, 'project\(patient-zero\s+VERSION\s+([0-9.]+)').Groups[1].Value
if (-not $Version) { $Version = $bs.version }
if (-not $vstVersion.StartsWith($Version)) { throw "version mismatch: OBS buildspec $($bs.version), VST3 project $vstVersion" }
$name = "patient-zero-$Version-win-x64"
$stage = Join-Path $OutRoot $name
if ($PackageOnly -and (Test-Path $stage)) {
    # Keep the tested binaries byte for byte: compare against the build before re-staging.
    $a = (Get-FileHash (Join-Path $stage 'vst3\patient-zero.vst3\Contents\x86_64-win\patient-zero.vst3')).Hash
    $b = (Get-FileHash (Join-Path $sendBuild 'VST3\Release\patient-zero.vst3\Contents\x86_64-win\patient-zero.vst3')).Hash
    $c = (Get-FileHash (Join-Path $stage 'obs\patient-zero-obs\bin\64bit\patient-zero-obs.dll')).Hash
    $d = (Get-FileHash (Join-Path $src 'adapters\obs\build_x64\RelWithDebInfo\patient-zero-obs.dll')).Hash
    if ($a -ne $b -or $c -ne $d) { throw 'staged binaries differ from the build; refusing to re-package' }
    $sf = Join-Path $stage 'obs\patient-zero-follow\bin\64bit\patient-zero-follow.dll'
    $bf = Join-Path $src 'adapters\obs\build_x64\RelWithDebInfo\patient-zero-follow.dll'
    if ((Test-Path $sf) -and (Get-FileHash $sf).Hash -ne (Get-FileHash $bf).Hash) { throw 'staged companion differs from the build; refusing to re-package' }
    $sp = Join-Path $stage 'obs\patient-zero-panel\bin\64bit\patient-zero-panel.dll'
    $bp = Join-Path $src 'adapters\obs\build_x64\RelWithDebInfo\patient-zero-panel.dll'
    if ((Test-Path $sp) -and (Get-FileHash $sp).Hash -ne (Get-FileHash $bp).Hash) { throw 'staged panel differs from the build; refusing to re-package' }
}
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
$bundleSrc = Join-Path $sendBuild 'VST3\Release\patient-zero.vst3'
$obsDll = Join-Path $src 'adapters\obs\build_x64\RelWithDebInfo\patient-zero-obs.dll'
New-Item -ItemType Directory -Force (Join-Path $stage 'vst3'), (Join-Path $stage 'obs\patient-zero-obs\bin\64bit'), (Join-Path $stage 'obs\patient-zero-obs\data\locale'), (Join-Path $stage 'licenses') | Out-Null
Copy-Item $bundleSrc (Join-Path $stage 'vst3\') -Recurse
Get-ChildItem (Join-Path $stage 'vst3') -Recurse -Include *.pdb, *.ilk, *.exp, *.lib | Remove-Item -Force
Copy-Item $obsDll (Join-Path $stage 'obs\patient-zero-obs\bin\64bit\')
Copy-Item (Join-Path $src 'adapters\obs\data\locale\en-US.ini') (Join-Path $stage 'obs\patient-zero-obs\data\locale\')
# M8 companion (built since the commit that added it; older revisions stage without it).
$followDll = Join-Path $src 'adapters\obs\build_x64\RelWithDebInfo\patient-zero-follow.dll'
$hasFollow = Test-Path $followDll
if ($hasFollow) {
    New-Item -ItemType Directory -Force (Join-Path $stage 'obs\patient-zero-follow\bin\64bit') | Out-Null
    Copy-Item $followDll (Join-Path $stage 'obs\patient-zero-follow\bin\64bit\')
}
# M9 panel dock (docs/13), same rule.
$panelDll = Join-Path $src 'adapters\obs\build_x64\RelWithDebInfo\patient-zero-panel.dll'
$hasPanel = Test-Path $panelDll
if ($hasPanel) {
    New-Item -ItemType Directory -Force (Join-Path $stage 'obs\patient-zero-panel\bin\64bit') | Out-Null
    Copy-Item $panelDll (Join-Path $stage 'obs\patient-zero-panel\bin\64bit\')
}
$lic = Join-Path $stage 'licenses'
Copy-Item (Join-Path $src 'LICENSE') (Join-Path $lic 'LICENSE-patient-zero-MIT.txt')
Copy-Item (Join-Path $src 'adapters\obs\LICENSE') (Join-Path $lic 'LICENSE-patient-zero-obs-GPL-2.0.txt')
Copy-Item (Join-Path $src 'third_party\vst3sdk\LICENSE.txt') (Join-Path $lic 'NOTICE-steinberg-vst3sdk-MIT.txt')
# Since R4 the sender links VSTGUI (BSD-3-Clause) for the Specimen editor.
if ((Get-Content (Join-Path $src 'adapters\vst3\CMakeLists.txt') -Raw) -match 'SMTG_ENABLE_VSTGUI_SUPPORT ON') {
    Copy-Item (Join-Path $src 'third_party\vst3sdk\vstgui4\LICENSE') (Join-Path $lic 'NOTICE-steinberg-vstgui4-BSD-3-Clause.txt')
}
Copy-Item (Join-Path $src 'third_party\libsamplerate\COPYING') (Join-Path $lic 'NOTICE-libsamplerate-BSD-2-Clause.txt')
Copy-Item (Join-Path $src 'third_party\obs-template\LICENSE') (Join-Path $lic 'NOTICE-obs-plugintemplate-GPL-2.0.txt')
Copy-Item (Join-Path $src 'cmake\dependencies.lock.json') $stage
$docsDir = if ($DocsFrom) { (Resolve-Path $DocsFrom).Path } else { Join-Path $src 'docs\release' }
foreach ($doc in 'INSTALL.md', 'RELEASE-NOTES.md') {
    $p = Join-Path $docsDir $doc
    if (-not (Test-Path $p)) { throw "missing $doc in $docsDir" }
    Copy-Item $p $stage
}
# Install/uninstall/rollback script and its double-click wrappers, from the same commit.
$setupFiles = @('Setup-PatientZero.ps1', 'Install.cmd', 'Uninstall.cmd', 'Restore.cmd')
if ($hasFollow) { $setupFiles += 'Install-WithFollow.cmd' }
if ($hasFollow -and $hasPanel) { $setupFiles += 'Install-Full.cmd' }
foreach ($f in $setupFiles) {
    $p = Join-Path $src "tools\release\$f"
    if (-not (Test-Path $p)) { throw "missing tools\release\$f in $short (the setup script was added after this commit)" }
    Copy-Item $p $stage
}

# Runtime imports (dumpbin from the newest installed MSVC).
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$dumpbin = & $vswhere -latest -products * -find 'VC/Tools/MSVC/**/bin/Hostx64/x64/dumpbin.exe' | Select-Object -First 1
function Get-Imports([string]$f) {
    if (-not $dumpbin) { return @('dumpbin not found') }
    @(& $dumpbin /nologo /dependents $f | ForEach-Object { $_.Trim() } | Where-Object { $_ -match '\.dll$' -and $_ -notmatch '^Dump of' })
}
$vstBin = Join-Path $stage 'vst3\patient-zero.vst3\Contents\x86_64-win\patient-zero.vst3'
$stagedObs = Join-Path $stage 'obs\patient-zero-obs\bin\64bit\patient-zero-obs.dll'
# docs/05 module contract: the audio module never links Qt or the frontend API (R6, R7).
$audioImports = Get-Imports $stagedObs
$forbidden = @($audioImports | Where-Object { $_ -match '^(Qt\d|obs-frontend-api)' })
if ($forbidden.Count) { throw "patient-zero-obs.dll imports $($forbidden -join ', '); the audio module must stay free of Qt and the frontend API" }
# moduleinfo.json is JSON5-like (trailing commas): strip them before parsing.
$moduleInfo = (Get-Content (Join-Path $stage 'vst3\patient-zero.vst3\Contents\Resources\moduleinfo.json') -Raw) -replace ',(\s*[}\]])', '$1' | ConvertFrom-Json
$sourceId = [regex]::Match((Get-Content (Join-Path $src 'adapters\obs\src\patient-zero-source.hpp') -Raw), 'SB_OBS_SOURCE_ID\s+"([^"]+)"').Groups[1].Value
$cl = (& (Join-Path (Split-Path $dumpbin) 'cl.exe') 2>&1 | Select-Object -First 1) -replace '\s+$', ''
$record = [ordered]@{
    product = 'Patient Zero'; vendor = 'Otitis Media'; version = $Version; vst3_project_version = $vstVersion
    commit = $sha; docs_from = $(if ($DocsFrom) { 'working copy (docs only, after measurement)' } else { "commit $short" }); built_utc = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')
    signed = $false; architecture = 'x64'
    toolchain = [ordered]@{
        cmake = ((cmake --version | Select-Object -First 1) -replace 'cmake version ', '')
        msvc_dumpbin_host = $cl
        vst3_build_log_compiler = ([regex]::Match((Get-Content (Join-Path $logs 'send-configure.log') -Raw), 'The CXX compiler identification is ([^\r\n]+)').Groups[1].Value)
        obs_build_log_compiler = ([regex]::Match((Get-Content (Join-Path $logs 'obs-configure.log') -Raw), 'The CXX compiler identification is ([^\r\n]+)').Groups[1].Value)
        os = [System.Environment]::OSVersion.VersionString
    }
    vst3 = [ordered]@{
        bundle = 'patient-zero.vst3'
        classes = @($moduleInfo.Classes | ForEach-Object { [ordered]@{ name = $_.Name; cid = $_.CID; category = $_.Category; sub_categories = $_.'Sub Categories'; version = $_.Version; sdk = $_.'SDKVersion' } })
        factory_vendor = $moduleInfo.'Factory Info'.Vendor
        runtime_imports = Get-Imports $vstBin
    }
    obs = [ordered]@{ module = 'patient-zero-obs'; source_id = $sourceId; libobs_headers = $bs.dependencies.'obs-studio'.version
        runtime_imports = $audioImports
        follow_companion = $(if ($hasFollow) { [ordered]@{ module = 'patient-zero-follow'
                runtime_imports = Get-Imports (Join-Path $stage 'obs\patient-zero-follow\bin\64bit\patient-zero-follow.dll') } } else { $null })
        panel = $(if ($hasPanel) { [ordered]@{ module = 'patient-zero-panel'; dock_id = 'patient_zero_panel'; qt_headers = $bs.dependencies.qt6.version
                runtime_imports = Get-Imports (Join-Path $stage 'obs\patient-zero-panel\bin\64bit\patient-zero-panel.dll') } } else { $null }) }
    validator = ((Get-Content (Join-Path $logs 'send-validator.log')) | Select-String 'tests passed|Passed' | ForEach-Object { $_.Line.Trim() })
}
$record | ConvertTo-Json -Depth 8 | Set-Content (Join-Path $stage 'BUILD-RECORD.json') -Encoding utf8NoBOM

# Checksums for every staged file.
$sums = Get-ChildItem $stage -Recurse -File | Where-Object Name -ne 'SHA256SUMS.txt' | Sort-Object FullName | ForEach-Object {
    "{0}  {1}" -f (Get-FileHash $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant(), ($_.FullName.Substring($stage.Length + 1) -replace '\\', '/')
}
$sums | Set-Content (Join-Path $stage 'SHA256SUMS.txt') -Encoding utf8NoBOM

# ---- 4. archives -----------------------------------------------------------------------------
$zip = Join-Path $OutRoot "$name.zip"
$srcZip = Join-Path $OutRoot "patient-zero-$Version-source.zip"
$symZip = Join-Path $OutRoot "patient-zero-$Version-symbols-NOT-FOR-DISTRIBUTION.zip"
Remove-Item $zip, $srcZip, $symZip -ErrorAction SilentlyContinue
Compress-Archive -Path $stage -DestinationPath $zip
Invoke-Native git @('archive', '--format=zip', "--prefix=patient-zero-$Version-source/", '-o', $srcZip, $sha) (Join-Path $logs 'archive.log')
$pdbs = @(Get-ChildItem $sendBuild -Recurse -Filter 'patient-zero*.pdb') + @(Get-ChildItem (Join-Path $src 'adapters\obs\build_x64\RelWithDebInfo') -Filter 'patient-zero-*.pdb')
if ($pdbs.Count) { Compress-Archive -Path $pdbs.FullName -DestinationPath $symZip }
$outSums = foreach ($f in $zip, $srcZip) { "{0}  {1}" -f (Get-FileHash $f -Algorithm SHA256).Hash.ToLowerInvariant(), (Split-Path $f -Leaf) }
$outSums | Set-Content (Join-Path $OutRoot "patient-zero-$Version-SHA256SUMS.txt") -Encoding utf8NoBOM
Write-Host "commit   $sha"
Write-Host "stage    $stage"
Write-Host "zip      $zip"
Write-Host "source   $srcZip"
Write-Host "symbols  $symZip (local only)"
$outSums | ForEach-Object { Write-Host "  $_" }
