# SPDX-License-Identifier: MIT
<#
.SYNOPSIS
  Isolated tests for tools\release\Setup-PatientZero.ps1 (install, upgrade, restore, uninstall).

.DESCRIPTION
  Everything happens under -Root (default out\test-setup): fake VST3 folders, OBS plug-in folders,
  a portable OBS folder and the state folder. Real profiles and plug-in folders are never touched:
  every run passes explicit -Vst3Dir, -ObsPluginsDir, -StateDir and scan folders, and the host
  check is skipped except in the case that tests it with a renamed copy of cmd.exe.
  -Package uses a real staged release folder (its vst3\ and obs\, SHA256SUMS.txt and
  BUILD-RECORD.json); without it a synthetic package is generated.
  -Shell picks the PowerShell that runs the setup script (powershell.exe is what the .cmd files use).
#>
param(
    [string]$Root = '',
    [string]$Package = '',
    [ValidateSet('powershell.exe', 'pwsh')][string]$Shell = 'powershell.exe'
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$setup = Join-Path $repo 'tools\release\Setup-PatientZero.ps1'
if (-not $Root) { $Root = Join-Path $repo "out\test-setup-$($Shell -replace '\.exe$','')" }
if (Test-Path $Root) { Remove-Item -Recurse -Force $Root }
New-Item -ItemType Directory -Force $Root | Out-Null
$Root = (Resolve-Path $Root).Path

$fail = 0
function Check([string]$Name, [bool]$Ok) {
    if ($Ok) { Write-Host "  ok    $Name" } else { Write-Host "  FAIL  $Name"; $script:fail++ }
}
function Hash([string]$p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash }

# ---- packages -------------------------------------------------------------------------------
function New-SyntheticPackage([string]$Dir, [string]$Tag) {
    New-Item -ItemType Directory -Force "$Dir\vst3\patient-zero.vst3\Contents\x86_64-win", "$Dir\vst3\patient-zero.vst3\Contents\Resources",
    "$Dir\obs\patient-zero-obs\bin\64bit", "$Dir\obs\patient-zero-obs\data\locale", "$Dir\obs\patient-zero-follow\bin\64bit", "$Dir\obs\patient-zero-panel\bin\64bit" | Out-Null
    Set-Content "$Dir\vst3\patient-zero.vst3\Contents\x86_64-win\patient-zero.vst3" "vst3 binary $Tag"
    Set-Content "$Dir\vst3\patient-zero.vst3\Contents\Resources\moduleinfo.json" '{ "CID": "B1D65FF0074444FAA72CEF6EF031DF59" }'
    Set-Content "$Dir\obs\patient-zero-obs\bin\64bit\patient-zero-obs.dll" "obs binary $Tag"
    Set-Content "$Dir\obs\patient-zero-obs\data\locale\en-US.ini" "PatientZero=`"Patient Zero $Tag`""
    Set-Content "$Dir\obs\patient-zero-follow\bin\64bit\patient-zero-follow.dll" "follow binary $Tag"
    Set-Content "$Dir\obs\patient-zero-panel\bin\64bit\patient-zero-panel.dll" "panel binary $Tag"
    "{ `"version`": `"$Tag`", `"commit`": `"$('0' * 40)`" }" | Set-Content "$Dir\BUILD-RECORD.json"
    Copy-Item $setup $Dir
    Get-ChildItem $Dir -Recurse -File | Where-Object Name -ne 'SHA256SUMS.txt' | ForEach-Object {
        "{0}  {1}" -f (Hash $_.FullName).ToLowerInvariant(), ($_.FullName.Substring($Dir.Length + 1) -replace '\\', '/')
    } | Set-Content "$Dir\SHA256SUMS.txt"
}
$pkgA = Join-Path $Root 'pkgA'; $pkgB = Join-Path $Root 'pkgB'
if ($Package) {
    Copy-Item (Resolve-Path $Package).Path $pkgA -Recurse
    Copy-Item $setup $pkgA
    New-SyntheticPackage $pkgB 'B'
} else {
    New-SyntheticPackage $pkgA 'A'
    New-SyntheticPackage $pkgB 'B'
}

$vst = Join-Path $Root 'user\VST3'
$vstGlobal = Join-Path $Root 'programfiles\VST3'
$obsDir = Join-Path $Root 'programdata\obs-studio\plugins'
$obsLegacy = Join-Path $Root 'programfiles\obs-studio\obs-plugins\64bit'
$state = Join-Path $Root 'state'
New-Item -ItemType Directory -Force $vst, $vstGlobal, $obsDir, $obsLegacy | Out-Null
# Unrelated plug-ins that must survive everything.
New-Item -ItemType Directory -Force "$vst\Other.vst3\Contents\x86_64-win", "$obsDir\other-obs\bin\64bit" | Out-Null
Set-Content "$vst\Other.vst3\Contents\x86_64-win\Other.vst3" 'other'
Set-Content "$obsDir\other-obs\bin\64bit\other-obs.dll" 'other'
Set-Content "$obsLegacy\some-other.dll" 'other'
function Get-Unrelated { "$(Hash "$vst\Other.vst3\Contents\x86_64-win\Other.vst3")$(Hash "$obsDir\other-obs\bin\64bit\other-obs.dll")$(Hash "$obsLegacy\some-other.dll")" }
$unrelated = Get-Unrelated

function Run([string]$Pkg, [string[]]$Extra, [switch]$Hosts, [string]$ObsScan = '') {
    if (-not $ObsScan) { $ObsScan = "$obsDir;$obsLegacy" }
    $a = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $Pkg 'Setup-PatientZero.ps1'),
        '-Vst3Dir', $vst, '-ObsPluginsDir', $obsDir, '-StateDir', $state,
        '-Vst3ScanDirs', "$vst;$vstGlobal", '-ObsScanDirs', $ObsScan, '-NonInteractive', '-NoElevate') + $Extra
    if (-not $Hosts) { $a += '-SkipHostCheck' }
    $out = & $Shell @a 2>&1 | Out-String
    $code = $LASTEXITCODE
    $out.TrimEnd() -split "`r?`n" | ForEach-Object { Write-Host "        | $_" }
    [pscustomobject]@{ Code = $code; Out = $out }
}
$vstBin = "$vst\patient-zero.vst3\Contents\x86_64-win\patient-zero.vst3"
$obsBin = "$obsDir\patient-zero-obs\bin\64bit\patient-zero-obs.dll"
$aVst = Hash "$pkgA\vst3\patient-zero.vst3\Contents\x86_64-win\patient-zero.vst3"
$aObs = Hash "$pkgA\obs\patient-zero-obs\bin\64bit\patient-zero-obs.dll"
$bVst = Hash "$pkgB\vst3\patient-zero.vst3\Contents\x86_64-win\patient-zero.vst3"
$bObs = Hash "$pkgB\obs\patient-zero-obs\bin\64bit\patient-zero-obs.dll"
function Snapshot { (Get-ChildItem $Root -Recurse -Force | Where-Object { $_.FullName -notlike "$pkgA*" -and $_.FullName -notlike "$pkgB*" } | ForEach-Object { $_.FullName.Substring($Root.Length) }) -join '|' }

Write-Host "Setup script tests ($Shell) in $Root"

Write-Host '1. dry run changes nothing'
$before = Snapshot
$r = Run $pkgA @('-DryRun')
Check 'exit 0' ($r.Code -eq 0)
Check 'no files changed' ((Snapshot) -eq $before)

Write-Host '2. fresh install'
$r = Run $pkgA @()
Check 'exit 0' ($r.Code -eq 0)
Check 'VST3 bundle installed and matches' ((Test-Path $vstBin) -and (Hash $vstBin) -eq $aVst)
Check 'OBS module installed and matches' ((Test-Path $obsBin) -and (Hash $obsBin) -eq $aObs)
Check 'locale installed' (Test-Path "$obsDir\patient-zero-obs\data\locale\en-US.ini")
Check 'manifest written' (Test-Path "$state\installed.json")
Check 'no partial copies left' (-not (Get-ChildItem $Root -Recurse -Force -Filter '*.pz-partial'))

Write-Host '3. upgrade to B keeps A in a backup'
$r = Run $pkgB @()
Check 'exit 0' ($r.Code -eq 0)
Check 'B installed' ((Hash $vstBin) -eq $bVst -and (Hash $obsBin) -eq $bObs)
$m = Get-Content "$state\installed.json" -Raw | ConvertFrom-Json
Check 'manifest says B' ($m.version -eq 'B')
Check 'backup holds A bundle' ((Get-ChildItem $m.backup -Recurse -File -Filter 'patient-zero.vst3' | ForEach-Object { Hash $_.FullName }) -contains $aVst)
Check 'backup is outside the VST3 and OBS folders' (-not $m.backup.StartsWith($vst) -and -not $m.backup.StartsWith($obsDir))

Write-Host '4. restore puts A back'
$r = Run $pkgB @('-Action', 'Restore')
Check 'exit 0' ($r.Code -eq 0)
Check 'A back' ((Hash $vstBin) -eq $aVst -and (Hash $obsBin) -eq $aObs)
$m = Get-Content "$state\installed.json" -Raw | ConvertFrom-Json
Check 'manifest back to A' ($m.version -ne 'B')

Write-Host '5. old copies block the install without approval'
New-Item -ItemType Directory -Force "$vstGlobal\patient-zero.vst3\Contents\x86_64-win", "$vstGlobal\Old\streambridge-send.vst3", "$obsDir\streambridge-obs\bin\64bit" | Out-Null
Set-Content "$vstGlobal\patient-zero.vst3\Contents\x86_64-win\patient-zero.vst3" 'global duplicate'
Set-Content "$vstGlobal\Old\streambridge-send.vst3\x" 'old'
Set-Content "$obsDir\streambridge-obs\bin\64bit\streambridge-obs.dll" 'old'
Set-Content "$obsLegacy\patient-zero-obs.dll" 'legacy duplicate'
$before = Snapshot
$r = Run $pkgB @()
Check 'exit 2' ($r.Code -eq 2)
Check 'lists all four, no inner-file match' (([regex]::Matches($r.Out, '(?m)^\s+\S.*(patient-zero\.vst3|streambridge-send\.vst3|streambridge-obs|patient-zero-obs\.dll)\s*$')).Count -eq 4)
Check 'nothing changed' ((Snapshot) -eq $before)

Write-Host '6. -RemoveOldCopies moves them to the backup and installs'
$r = Run $pkgB @('-RemoveOldCopies')
Check 'exit 0' ($r.Code -eq 0)
Check 'old copies gone' (-not (Test-Path "$vstGlobal\patient-zero.vst3") -and -not (Test-Path "$vstGlobal\Old\streambridge-send.vst3") -and -not (Test-Path "$obsDir\streambridge-obs") -and -not (Test-Path "$obsLegacy\patient-zero-obs.dll"))
Check 'B installed' ((Hash $vstBin) -eq $bVst)
Check 'unrelated folder Old\ kept' (Test-Path "$vstGlobal\Old")

Write-Host '7. restore brings old copies back exactly'
$r = Run $pkgB @('-Action', 'Restore')
Check 'exit 0' ($r.Code -eq 0)
Check 'global duplicate back' ((Get-Content "$vstGlobal\patient-zero.vst3\Contents\x86_64-win\patient-zero.vst3") -eq 'global duplicate')
Check 'legacy DLL back' ((Get-Content "$obsLegacy\patient-zero-obs.dll") -eq 'legacy duplicate')
Check 'A back' ((Hash $vstBin) -eq $aVst)
Remove-Item -Recurse -Force "$vstGlobal\patient-zero.vst3", "$vstGlobal\Old", "$obsDir\streambridge-obs", "$obsLegacy\patient-zero-obs.dll"

Write-Host '8. damaged package is refused before anything changes'
$pkgBad = Join-Path $Root 'pkgBad'
Copy-Item $pkgB $pkgBad -Recurse
Add-Content "$pkgBad\obs\patient-zero-obs\bin\64bit\patient-zero-obs.dll" 'x'
$before = Snapshot
$r = Run $pkgBad @()
Check 'exit 1' ($r.Code -eq 1)
Check 'message names the file' ($r.Out -match 'does not match SHA256SUMS')
Remove-Item -Recurse -Force $pkgBad
Check 'nothing changed' ((Snapshot) -eq $before)

Write-Host '9. a running host blocks the install'
$fake = Join-Path $Root 'fakehost\obs64.exe'
New-Item -ItemType Directory -Force (Split-Path $fake) | Out-Null
Copy-Item "$env:SystemRoot\System32\cmd.exe" $fake
$p = Start-Process $fake -ArgumentList '/k' -WindowStyle Hidden -PassThru
try {
    Start-Sleep -Milliseconds 300
    $before = Snapshot
    $r = Run $pkgB @() -Hosts
    Check 'exit 2' ($r.Code -eq 2)
    Check 'names obs64' ($r.Out -match 'obs64')
    Check 'nothing changed' ((Snapshot) -eq $before)
} finally { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue; Start-Sleep -Milliseconds 300 }

Write-Host '10. unwritable target without elevation'
$locked = Join-Path $Root 'locked\VST3'
New-Item -ItemType Directory -Force $locked | Out-Null
$me = [Security.Principal.WindowsIdentity]::GetCurrent().Name
& icacls $locked /deny "${me}:(W,D,DC)" | Out-Null
try {
    $a = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $pkgB 'Setup-PatientZero.ps1'), '-SkipObs',
        '-Vst3Dir', $locked, '-StateDir', "$Root\state-locked", '-Vst3ScanDirs', $locked, '-ObsScanDirs', "$Root\none", '-NonInteractive', '-NoElevate', '-SkipHostCheck')
    $out = & $Shell @a 2>&1 | Out-String; $code = $LASTEXITCODE
    $out.TrimEnd() -split "`r?`n" | ForEach-Object { Write-Host "        | $_" }
    Check 'exit 3' ($code -eq 3)
    Check 'nothing installed' (-not (Test-Path "$locked\patient-zero.vst3"))
} finally { & icacls $locked /remove:d $me | Out-Null }

Write-Host '11. a tampered backup record cannot delete an unrelated plug-in'
$m = Get-Content "$state\installed.json" -Raw | ConvertFrom-Json
# Install B over A so a backup exists, then point its record at Other.vst3.
$r = Run $pkgB @()
$m = Get-Content "$state\installed.json" -Raw | ConvertFrom-Json
$bj = Join-Path $m.backup 'backup.json'
$rec = Get-Content $bj -Raw | ConvertFrom-Json
$rec.items[0].original = "$vst\Other.vst3"
$rec | ConvertTo-Json -Depth 6 | Set-Content $bj
$r = Run $pkgB @('-Action', 'Restore')
Check 'exit 1' ($r.Code -eq 1)
Check 'Other.vst3 untouched' (Test-Path "$vst\Other.vst3\Contents\x86_64-win\Other.vst3")
Check 'B still installed' ((Hash $vstBin) -eq $bVst)

Write-Host '12. uninstall removes only Patient Zero'
$r = Run $pkgB @('-Action', 'Uninstall')
Check 'exit 0' ($r.Code -eq 0)
Check 'bundle and module gone' (-not (Test-Path "$vst\patient-zero.vst3") -and -not (Test-Path "$obsDir\patient-zero-obs"))
Check 'manifest gone' (-not (Test-Path "$state\installed.json"))
Check 'unrelated plug-ins untouched' ((Get-Unrelated) -eq $unrelated)
$r = Run $pkgB @('-Action', 'Uninstall')
Check 'second uninstall is a no-op' ($r.Code -eq 0 -and $r.Out -match 'not installed')

Write-Host '13. portable OBS layout'
$port = Join-Path $Root 'obs-portable'
New-Item -ItemType Directory -Force "$port\bin\64bit" | Out-Null
Set-Content "$port\portable_mode.txt" ''
$r = Run $pkgB @('-SkipVst3', '-PortableObs', $port) -ObsScan "$port\obs-plugins\64bit;$port\data\obs-plugins"
Check 'exit 0' ($r.Code -eq 0)
Check 'DLL in obs-plugins\64bit' ((Hash "$port\obs-plugins\64bit\patient-zero-obs.dll") -eq $bObs)
Check 'locale in data\obs-plugins' (Test-Path "$port\data\obs-plugins\patient-zero-obs\locale\en-US.ini")
Check 'ProgramData folder untouched' (-not (Test-Path "$obsDir\patient-zero-obs"))
$r = Run $pkgB @('-SkipVst3', '-PortableObs', $port, '-Action', 'Uninstall') -ObsScan "$port\obs-plugins\64bit;$port\data\obs-plugins"
Check 'portable uninstall' ($r.Code -eq 0 -and -not (Test-Path "$port\obs-plugins\64bit\patient-zero-obs.dll") -and -not (Test-Path "$port\data\obs-plugins\patient-zero-obs"))

Write-Host '14. -Follow installs the companion and the dock; a plain install leaves them alone; uninstall removes them'
$folBin = "$obsDir\patient-zero-follow\bin\64bit\patient-zero-follow.dll"
$r = Run $pkgB @()
Check 'plain install: exit 0, no companion' ($r.Code -eq 0 -and -not (Test-Path $folBin))
$r = Run $pkgB @('-Follow')
Check 'exit 0' ($r.Code -eq 0)
Check 'companion installed and matches' ((Test-Path $folBin) -and (Hash $folBin) -eq (Hash "$pkgB\obs\patient-zero-follow\bin\64bit\patient-zero-follow.dll"))
Check 'manifest lists the companion' ((Get-Content "$state\installed.json" -Raw) -match 'patient-zero-follow')
Check '-Follow also installs the dock (R9)' (Test-Path "$obsDir\patient-zero-panel\bin\64bit\patient-zero-panel.dll")
$r = Run $pkgB @()
Check 'plain reinstall keeps the companion, no other-copy prompt' ($r.Code -eq 0 -and (Test-Path $folBin))
$r = Run $pkgB @('-Follow', '-SkipObs')
Check '-Follow with -SkipObs refused' ($r.Code -eq 1)
$r = Run $pkgB @('-Follow')
$r = Run $pkgB @('-Action', 'Uninstall')
Check 'uninstall removes the companion' ($r.Code -eq 0 -and -not (Test-Path "$obsDir\patient-zero-follow"))
$port2 = Join-Path $Root 'obs-portable2'
New-Item -ItemType Directory -Force "$port2\bin\64bit" | Out-Null
$r = Run $pkgB @('-SkipVst3', '-Follow', '-PortableObs', $port2) -ObsScan "$port2\obs-plugins\64bit;$port2\data\obs-plugins"
Check 'portable: companion and dock DLLs in obs-plugins\64bit' ($r.Code -eq 0 -and (Test-Path "$port2\obs-plugins\64bit\patient-zero-follow.dll") -and (Test-Path "$port2\obs-plugins\64bit\patient-zero-panel.dll"))
$r = Run $pkgB @('-SkipVst3', '-PortableObs', $port2, '-Action', 'Uninstall') -ObsScan "$port2\obs-plugins\64bit;$port2\data\obs-plugins"
Check 'portable uninstall removes the companion' ($r.Code -eq 0 -and -not (Test-Path "$port2\obs-plugins\64bit\patient-zero-follow.dll"))

Write-Host '15. -Panel installs the dock module; a plain install leaves it alone; uninstall removes it'
$panBin = "$obsDir\patient-zero-panel\bin\64bit\patient-zero-panel.dll"
$r = Run $pkgB @()
Check 'plain install: exit 0, no panel' ($r.Code -eq 0 -and -not (Test-Path $panBin))
$r = Run $pkgB @('-Follow', '-Panel')
Check 'exit 0' ($r.Code -eq 0)
Check 'panel installed and matches' ((Test-Path $panBin) -and (Hash $panBin) -eq (Hash "$pkgB\obs\patient-zero-panel\bin\64bit\patient-zero-panel.dll"))
Check 'companion installed with it' (Test-Path $folBin)
Check 'manifest lists the panel' ((Get-Content "$state\installed.json" -Raw) -match 'patient-zero-panel')
$r = Run $pkgB @()
Check 'plain reinstall keeps the panel, no other-copy prompt' ($r.Code -eq 0 -and (Test-Path $panBin))
$r = Run $pkgB @('-Panel', '-SkipObs')
Check '-Panel with -SkipObs refused' ($r.Code -eq 1)
$r = Run $pkgB @('-Panel')
$r = Run $pkgB @('-Action', 'Uninstall')
Check 'uninstall removes the panel' ($r.Code -eq 0 -and -not (Test-Path "$obsDir\patient-zero-panel"))
$r = Run $pkgB @('-SkipVst3', '-Panel', '-PortableObs', $port2) -ObsScan "$port2\obs-plugins\64bit;$port2\data\obs-plugins"
Check 'portable: panel DLL in obs-plugins\64bit' ($r.Code -eq 0 -and (Test-Path "$port2\obs-plugins\64bit\patient-zero-panel.dll"))
$r = Run $pkgB @('-SkipVst3', '-PortableObs', $port2, '-Action', 'Uninstall') -ObsScan "$port2\obs-plugins\64bit;$port2\data\obs-plugins"
Check 'portable uninstall removes the panel' ($r.Code -eq 0 -and -not (Test-Path "$port2\obs-plugins\64bit\patient-zero-panel.dll"))

Check 'unrelated plug-ins untouched at the end' ((Get-Unrelated) -eq $unrelated)
Write-Host ''
if ($fail) { Write-Host "FAILED: $fail check(s)"; exit 1 }
Write-Host 'PASS'
