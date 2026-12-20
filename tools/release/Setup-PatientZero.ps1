# SPDX-License-Identifier: MIT
<#
.SYNOPSIS
  Install, upgrade, roll back or uninstall Patient Zero (VST3 sender for Cubase + OBS source).

.DESCRIPTION
  Ships at the root of the release package next to vst3\ and obs\. Install.cmd, Uninstall.cmd and
  Restore.cmd run it with Windows PowerShell 5.1, so it must stay 5.1-compatible.

  Install
    1. Verifies every file it installs against the package's SHA256SUMS.txt.
    2. Refuses while Cubase, Nuendo or OBS is running (files would be locked or half-loaded).
    3. Looks for other copies that must not coexist: patient-zero.vst3 or the pre-R3
       streambridge-send.vst3 in the VST3 folders (same class IDs), and patient-zero-obs or
       streambridge-obs in the OBS plug-in folders. It moves them to the backup only with
       -RemoveOldCopies or your "y" at the prompt; otherwise it stops and changes nothing.
    4. Moves an existing installation to a timestamped backup under %LOCALAPPDATA%\PatientZero
       (outside every VST3 and OBS folder, so a backup is never scanned as a duplicate).
    5. Copies the VST3 bundle to %LOCALAPPDATA%\Programs\Common\VST3 (per user) and the OBS
       module to %ProgramData%\obs-studio\plugins (all users; needs administrator once), or with
       -PortableObs into a portable OBS folder's obs-plugins\64bit and data\obs-plugins.
       With -Follow (Install-WithFollow.cmd) it also installs the optional patient-zero-follow
       companion (docs/12): OBS recording follows the Cubase transport. Since R9 (docs/15) the
       follow settings live in the Patient Zero dock, so -Follow also installs the dock.
       With -Panel it installs the optional patient-zero-panel dock (docs/13, docs/14): View > Docks >
       Patient Zero in OBS. Install-Full.cmd installs both.
    6. Verifies the installed bytes and writes %LOCALAPPDATA%\PatientZero\installed.json.
  If any step fails after the backup, it puts the previous files back.

  Restore    Puts back what the last install replaced (rollback), from its backup.
  Uninstall  Removes the installed bundle and module. Backups are kept and their folder is shown.

  Only items with this product's names are ever removed. Nothing else is touched: no Cubase or OBS
  settings, scene collections, projects, registry, services or drivers. When a target folder needs
  administrator rights, the script asks Windows (UAC) to run itself elevated with the same,
  already resolved paths, so the per-user folders stay those of the user who started it.

  Exit codes: 0 done, 1 failed (nothing or the previous state left in place), 2 blocked
  (a host is running or an old copy was not approved), 3 administrator rights needed or declined.
#>
[CmdletBinding()]
param(
    [ValidateSet('Install', 'Uninstall', 'Restore')][string]$Action = 'Install',
    [string]$PackageRoot = '',
    [string]$Vst3Dir = '',
    [string]$ObsPluginsDir = '',
    [string]$PortableObs = '',
    [switch]$SkipVst3,
    [switch]$SkipObs,
    [switch]$RemoveOldCopies,
    # Also install the optional patient-zero-follow companion module (M8, docs/12).
    [switch]$Follow,
    # Also install the optional patient-zero-panel dock module (M9, docs/13).
    [switch]$Panel,
    # Folders searched for other copies (';'-separated also accepted). Defaults: the standard ones.
    [string[]]$Vst3ScanDirs = @(),
    [string[]]$ObsScanDirs = @(),
    [string]$StateDir = '',
    [switch]$NonInteractive,
    [switch]$NoElevate,
    [switch]$DryRun,
    # For automated tests in isolated folders only: do not look for running hosts.
    [switch]$SkipHostCheck,
    # Internal: set by the elevated relaunch.
    [switch]$Elevated,
    [string]$LogPath = ''
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2

$OwnNames = @('patient-zero.vst3', 'streambridge-send.vst3', 'patient-zero-obs', 'streambridge-obs',
    'patient-zero-obs.dll', 'streambridge-obs.dll', 'patient-zero-follow', 'patient-zero-follow.dll',
    'patient-zero-panel', 'patient-zero-panel.dll')
# Without -Follow (-Panel) an installed companion (panel) is neither replaced nor reported as another copy.
$ObsNames = @('patient-zero-obs', 'streambridge-obs', 'patient-zero-obs.dll', 'streambridge-obs.dll',
    'patient-zero-follow', 'patient-zero-follow.dll', 'patient-zero-panel', 'patient-zero-panel.dll')

function Say([string]$Text) {
    Write-Host $Text
    if ($LogPath) { Add-Content -LiteralPath $LogPath -Value $Text -Encoding UTF8 }
}
function Stop-Script([int]$Code, [string]$Text) {
    if ($Text) { Say $Text }
    exit $Code
}
function Split-List([string[]]$Values) {
    $out = @()
    foreach ($v in $Values) { foreach ($p in ($v -split ';')) { if ($p.Trim()) { $out += $p.Trim().TrimEnd('\') } } }
    , $out
}
function Get-Full([string]$Path) { [IO.Path]::GetFullPath($Path).TrimEnd('\') }

# ---- resolve paths (explicit values pass through an elevated relaunch unchanged) -------------
if (-not $PackageRoot) { $PackageRoot = $PSScriptRoot }
$PackageRoot = Get-Full $PackageRoot
if (-not $Vst3Dir) { $Vst3Dir = Join-Path $env:LOCALAPPDATA 'Programs\Common\VST3' }
if (-not $ObsPluginsDir) { $ObsPluginsDir = Join-Path $env:ProgramData 'obs-studio\plugins' }
if (-not $StateDir) { $StateDir = Join-Path $env:LOCALAPPDATA 'PatientZero' }
$Vst3Dir = Get-Full $Vst3Dir; $ObsPluginsDir = Get-Full $ObsPluginsDir; $StateDir = Get-Full $StateDir
if ($PortableObs) { $PortableObs = Get-Full $PortableObs }
$Vst3ScanDirs = Split-List $Vst3ScanDirs
$ObsScanDirs = Split-List $ObsScanDirs
if (-not $Vst3ScanDirs.Count) {
    $Vst3ScanDirs = @($Vst3Dir, (Join-Path $env:CommonProgramFiles 'VST3'))
}
if (-not $ObsScanDirs.Count) {
    if ($PortableObs) {
        $ObsScanDirs = @((Join-Path $PortableObs 'obs-plugins\64bit'), (Join-Path $PortableObs 'data\obs-plugins'))
    } else {
        $ObsScanDirs = @($ObsPluginsDir, (Join-Path $env:ProgramFiles 'obs-studio\obs-plugins\64bit'),
            (Join-Path $env:ProgramFiles 'obs-studio\data\obs-plugins'))
    }
}
$Manifest = Join-Path $StateDir 'installed.json'
$doVst3 = -not $SkipVst3
$doObs = -not $SkipObs
if (-not ($doVst3 -or $doObs)) { Stop-Script 1 'Nothing to do: both -SkipVst3 and -SkipObs were given.' }
if ($Follow -and -not $doObs) { Stop-Script 1 '-Follow installs an OBS module; it cannot be combined with -SkipObs.' }
if ($Panel -and -not $doObs) { Stop-Script 1 '-Panel installs an OBS module; it cannot be combined with -SkipObs.' }
# R9 (docs/15): the dock is the only place to turn follow on, so the companion brings it along.
if ($Follow) { $Panel = [switch]$true }

# ---- helpers ---------------------------------------------------------------------------------
function Assert-Own([string]$Path) {
    $leaf = Split-Path $Path -Leaf
    if ($OwnNames -notcontains $leaf.ToLowerInvariant()) { throw "refusing to touch '$Path': not a Patient Zero item" }
}
# Antivirus scanners briefly hold freshly written DLLs open, which makes an immediate rename or
# delete of their folder fail with "access denied". Retry for up to about 10 s.
function Invoke-Retry([scriptblock]$Body) {
    for ($i = 1; ; $i++) {
        try { & $Body; return } catch {
            if ($i -ge 40) { throw }
            Start-Sleep -Milliseconds 250
        }
    }
}
function Remove-Path([string]$Path) {
    if (Test-Path -LiteralPath $Path) { Invoke-Retry { Remove-Item -LiteralPath $Path -Recurse -Force } }
}
function Remove-Own([string]$Path) {
    Assert-Own $Path
    Remove-Path $Path
}
function Copy-Tree([string]$From, [string]$To) {
    $parent = Split-Path $To -Parent
    if (-not (Test-Path -LiteralPath $parent)) { New-Item -ItemType Directory -Force -Path $parent | Out-Null }
    if (Test-Path -LiteralPath $From -PathType Container) {
        # Copy into a temporary sibling first, then rename, so a host never sees half a bundle.
        $tmp = "$To.pz-partial"
        Remove-Path $tmp
        try {
            Copy-Item -LiteralPath $From -Destination $tmp -Recurse -Force
            Invoke-Retry { Rename-Item -LiteralPath $tmp -NewName (Split-Path $To -Leaf) }
        } catch {
            try { Remove-Path $tmp } catch { }
            throw
        }
    } else {
        Invoke-Retry { Copy-Item -LiteralPath $From -Destination $To -Force }
    }
}
function Get-TreeHashes([string]$Root) {
    $h = @{}
    if (Test-Path -LiteralPath $Root -PathType Leaf) {
        $h['.'] = (Get-FileHash -LiteralPath $Root -Algorithm SHA256).Hash
        return $h
    }
    foreach ($f in Get-ChildItem -LiteralPath $Root -Recurse -Force -File) {
        $h[$f.FullName.Substring($Root.Length).TrimStart('\')] = (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash
    }
    $h
}
function Test-SameTree([string]$A, [string]$B) {
    if (-not (Test-Path -LiteralPath $B)) { return $false }
    $ha = Get-TreeHashes $A; $hb = Get-TreeHashes $B
    if ($ha.Count -ne $hb.Count) { return $false }
    foreach ($k in $ha.Keys) { if (-not $hb.ContainsKey($k) -or $hb[$k] -ne $ha[$k]) { return $false } }
    $true
}
function Test-Writable([string]$Path) {
    $d = Split-Path $Path -Parent
    while ($d -and -not (Test-Path -LiteralPath $d -PathType Container)) { $d = Split-Path $d -Parent }
    if (-not $d) { return $false }
    $probe = Join-Path $d ('.pz-probe-' + [guid]::NewGuid().ToString('N'))
    try { [IO.File]::WriteAllText($probe, ''); Remove-Item -LiteralPath $probe -Force; $true } catch { $false }
}
function Find-OtherCopies([string[]]$Exclude) {
    $found = @()
    foreach ($dir in $(if ($doVst3) { $Vst3ScanDirs } else { @() })) {
        if (-not (Test-Path -LiteralPath $dir -PathType Container)) { continue }
        $hits = @(Get-ChildItem -LiteralPath $dir -Recurse -Force -ErrorAction SilentlyContinue |
                Where-Object { @('patient-zero.vst3', 'streambridge-send.vst3') -contains $_.Name.ToLowerInvariant() } |
                ForEach-Object { $_.FullName } | Sort-Object Length)
        # A bundle contains an inner file with the same name: keep only the outermost match.
        $kept = @()
        foreach ($p in $hits) {
            $inner = $false
            foreach ($k in $kept) { if ($p.StartsWith($k + '\', [StringComparison]::OrdinalIgnoreCase)) { $inner = $true } }
            if (-not $inner) { $kept += $p }
        }
        $found += $kept
    }
    foreach ($dir in $(if ($doObs) { $ObsScanDirs } else { @() })) {
        if (-not (Test-Path -LiteralPath $dir -PathType Container)) { continue }
        $found += @(Get-ChildItem -LiteralPath $dir -Force -ErrorAction SilentlyContinue |
                Where-Object { $ObsNames -contains $_.Name.ToLowerInvariant() -and ($Follow -or $_.Name -notlike 'patient-zero-follow*') -and
                    ($Panel -or $_.Name -notlike 'patient-zero-panel*') } |
                ForEach-Object { $_.FullName })
    }
    $ex = @($Exclude | ForEach-Object { $_.ToLowerInvariant() })
    , @($found | ForEach-Object { Get-Full $_ } | Sort-Object -Unique | Where-Object { $ex -notcontains $_.ToLowerInvariant() })
}
function Read-Json([string]$Path) { Get-Content -LiteralPath $Path -Raw -Encoding UTF8 | ConvertFrom-Json }
function Write-Json($Object, [string]$Path) {
    $dir = Split-Path $Path -Parent
    if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }
    $Object | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $Path -Encoding UTF8
}
function Test-IsAdmin {
    ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

# The install items for this package: what goes where.
function Get-InstallItems {
    $items = @()
    if ($doVst3) {
        $items += [pscustomobject]@{ Src = (Join-Path $PackageRoot 'vst3\patient-zero.vst3'); Dst = (Join-Path $Vst3Dir 'patient-zero.vst3') }
    }
    if ($doObs) {
        $mod = Join-Path $PackageRoot 'obs\patient-zero-obs'
        if ($PortableObs) {
            $items += [pscustomobject]@{ Src = (Join-Path $mod 'bin\64bit\patient-zero-obs.dll'); Dst = (Join-Path $PortableObs 'obs-plugins\64bit\patient-zero-obs.dll') }
            $items += [pscustomobject]@{ Src = (Join-Path $mod 'data'); Dst = (Join-Path $PortableObs 'data\obs-plugins\patient-zero-obs') }
        } else {
            $items += [pscustomobject]@{ Src = $mod; Dst = (Join-Path $ObsPluginsDir 'patient-zero-obs') }
        }
        if ($Follow) {
            $fol = Join-Path $PackageRoot 'obs\patient-zero-follow'
            if (-not (Test-Path -LiteralPath $fol)) { throw 'this package has no patient-zero-follow companion (obs\patient-zero-follow); -Follow needs a release from M8 on' }
            if ($PortableObs) {
                $items += [pscustomobject]@{ Src = (Join-Path $fol 'bin\64bit\patient-zero-follow.dll'); Dst = (Join-Path $PortableObs 'obs-plugins\64bit\patient-zero-follow.dll') }
            } else {
                $items += [pscustomobject]@{ Src = $fol; Dst = (Join-Path $ObsPluginsDir 'patient-zero-follow') }
            }
        }
        if ($Panel) {
            $pan = Join-Path $PackageRoot 'obs\patient-zero-panel'
            if (-not (Test-Path -LiteralPath $pan)) { throw 'this package has no patient-zero-panel dock (obs\patient-zero-panel); -Panel needs a release from M9 on' }
            if ($PortableObs) {
                $items += [pscustomobject]@{ Src = (Join-Path $pan 'bin\64bit\patient-zero-panel.dll'); Dst = (Join-Path $PortableObs 'obs-plugins\64bit\patient-zero-panel.dll') }
            } else {
                $items += [pscustomobject]@{ Src = $pan; Dst = (Join-Path $ObsPluginsDir 'patient-zero-panel') }
            }
        }
    }
    , $items
}

function Test-Package([object[]]$Items) {
    $sums = Join-Path $PackageRoot 'SHA256SUMS.txt'
    if (-not (Test-Path -LiteralPath $sums)) { throw "no SHA256SUMS.txt in $PackageRoot; run this script from the unzipped release folder" }
    $expected = @{}
    foreach ($line in Get-Content -LiteralPath $sums) {
        if ($line -match '^([0-9a-fA-F]{64})\s+(.+)$') { $expected[($Matches[2] -replace '/', '\').ToLowerInvariant()] = $Matches[1].ToUpperInvariant() }
    }
    $n = 0
    foreach ($it in $Items) {
        if (-not (Test-Path -LiteralPath $it.Src)) { throw "package is incomplete: missing $($it.Src)" }
        $files = if (Test-Path -LiteralPath $it.Src -PathType Leaf) { @(Get-Item -LiteralPath $it.Src) } else { @(Get-ChildItem -LiteralPath $it.Src -Recurse -Force -File) }
        foreach ($f in $files) {
            $rel = $f.FullName.Substring($PackageRoot.Length).TrimStart('\').ToLowerInvariant()
            if (-not $expected.ContainsKey($rel)) { throw "package file not listed in SHA256SUMS.txt: $rel" }
            if ((Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash -ne $expected[$rel]) { throw "package file does not match SHA256SUMS.txt: $rel (damaged or modified download)" }
            $n++
        }
    }
    $n
}

function Test-HostsClosed {
    if ($SkipHostCheck) { return }
    $names = @()
    if ($doVst3) { $names += 'Cubase*', 'Nuendo*', 'obs-vst3-scanner' }
    if ($doObs -or $doVst3) { $names += 'obs64', 'obs32' }
    $running = @(Get-Process -Name $names -ErrorAction SilentlyContinue | Select-Object -ExpandProperty ProcessName -Unique)
    if ($running.Count) {
        Stop-Script 2 ("Close these programs first, then run this again: " + ($running -join ', ') + '.')
    }
}

function Invoke-Elevated([string[]]$WritePaths) {
    $blocked = @($WritePaths | Where-Object { -not (Test-Writable $_) })
    if (-not $blocked.Count) { return }
    Say ''
    Say 'Administrator rights are needed to change:'
    $blocked | ForEach-Object { Say "  $_" }
    if ($DryRun) { Say '(A real run would ask Windows for administrator permission here.)'; return }
    if ($Elevated -or (Test-IsAdmin)) { Stop-Script 1 'Even with administrator rights these folders are not writable. Nothing was changed.' }
    if ($NoElevate) { Stop-Script 3 'Run this again from an administrator PowerShell, or without -NoElevate. Nothing was changed.' }
    Say 'Windows will ask for permission (UAC). Your per-user folders stay as resolved above.'
    $log = Join-Path ([IO.Path]::GetTempPath()) ('patient-zero-setup-' + [guid]::NewGuid().ToString('N') + '.log')
    $q = { param($s) '"' + $s.TrimEnd('\') + '"' }
    $argv = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (& $q $PSCommandPath), '-Action', $Action,
        '-PackageRoot', (& $q $PackageRoot), '-Vst3Dir', (& $q $Vst3Dir), '-ObsPluginsDir', (& $q $ObsPluginsDir),
        '-StateDir', (& $q $StateDir), '-Vst3ScanDirs', (& $q ($Vst3ScanDirs -join ';')), '-ObsScanDirs', (& $q ($ObsScanDirs -join ';')),
        '-NonInteractive', '-Elevated', '-LogPath', (& $q $log))
    if ($PortableObs) { $argv += '-PortableObs', (& $q $PortableObs) }
    if ($SkipVst3) { $argv += '-SkipVst3' }
    if ($SkipObs) { $argv += '-SkipObs' }
    if ($RemoveOldCopies) { $argv += '-RemoveOldCopies' }
    if ($Follow) { $argv += '-Follow' }
    if ($Panel) { $argv += '-Panel' }
    if ($SkipHostCheck) { $argv += '-SkipHostCheck' }
    $exe = (Get-Process -Id $PID).Path
    try {
        $p = Start-Process -FilePath $exe -ArgumentList ($argv -join ' ') -Verb RunAs -Wait -PassThru
    } catch {
        Stop-Script 3 'Administrator permission was declined. Nothing was changed.'
    }
    Say '--- elevated run ---'
    if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log | ForEach-Object { Write-Host $_ }; Remove-Item -LiteralPath $log -Force }
    exit $p.ExitCode
}

function Confirm-OldCopies([string[]]$Others) {
    if (-not $Others.Count) { return }
    Say ''
    Say 'Other copies found. Two copies with the same class IDs must never be installed together:'
    $Others | ForEach-Object { Say "  $_" }
    if ($RemoveOldCopies) { return }
    if (-not $NonInteractive -and -not $Elevated) {
        $a = Read-Host 'Move them to the Patient Zero backup folder? [y/N]'
        if ($a -match '^(y|yes)$') { $script:RemoveOldCopies = $true; return }
    }
    Stop-Script 2 'Nothing was changed. Remove them yourself, or run again and answer y (or pass -RemoveOldCopies).'
}

function New-Backup([string]$Kind) {
    $id = (Get-Date).ToString('yyyyMMdd-HHmmss') + "-$Kind"
    $dir = Join-Path $StateDir "backup\$id"
    $i = 1
    while (Test-Path -LiteralPath $dir) { $dir = Join-Path $StateDir "backup\$id-$i"; $i++ }
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $dir
}
# Move each existing path into $Backup (numbered slots), recording where it came from.
function Save-ToBackup([string]$Backup, [string[]]$Paths) {
    $saved = @()
    $n = 0
    foreach ($p in $Paths) {
        if (-not (Test-Path -LiteralPath $p)) { continue }
        Assert-Own $p
        $slot = Join-Path $Backup ("item{0}\{1}" -f $n, (Split-Path $p -Leaf)); $n++
        New-Item -ItemType Directory -Force -Path (Split-Path $slot -Parent) | Out-Null
        Copy-Item -LiteralPath $p -Destination $slot -Recurse -Force
        if (-not (Test-SameTree $p $slot)) { throw "backup copy of $p does not match; nothing was removed" }
        $saved += [pscustomobject]@{ original = $p; saved = $slot.Substring($Backup.Length + 1) }
    }
    $saved
}
function Restore-FromBackup([string]$Backup, [object[]]$Saved) {
    foreach ($s in $Saved) {
        Assert-Own $s.original
        Remove-Own $s.original
        Copy-Tree (Join-Path $Backup $s.saved) $s.original
    }
}

function Show-Summary([string]$Title, [object[]]$Paths) {
    Say ''
    Say $Title
    $Paths | ForEach-Object { Say "  $_" }
}

# ---- actions ---------------------------------------------------------------------------------
function Invoke-Install {
    $items = Get-InstallItems
    $record = Join-Path $PackageRoot 'BUILD-RECORD.json'
    $version = '?'; $commit = '?'
    if (Test-Path -LiteralPath $record) { $r = Read-Json $record; $version = $r.version; $commit = $r.commit }
    Say "Patient Zero $version ($($commit.Substring(0, [Math]::Min(10, $commit.Length)))) from $PackageRoot"
    $n = Test-Package $items
    Say "Package verified: $n files match SHA256SUMS.txt."
    Test-HostsClosed
    $dsts = @($items | ForEach-Object { Get-Full $_.Dst })
    $others = Find-OtherCopies $dsts
    Confirm-OldCopies $others
    $toMove = @($dsts | Where-Object { Test-Path -LiteralPath $_ }) + $others
    if ($DryRun) {
        Show-Summary 'Would install:' ($items | ForEach-Object { "$($_.Dst)" })
        if ($toMove.Count) { Show-Summary "Would move to a backup under ${StateDir}\backup:" $toMove }
        Invoke-Elevated (@($dsts) + $others)
        Stop-Script 0 'Dry run: nothing was changed.'
    }
    Invoke-Elevated (@($dsts) + $others)

    $backup = New-Backup 'install'
    $saved = @()
    try {
        $saved = @(Save-ToBackup $backup $toMove)
        if (Test-Path -LiteralPath $Manifest) { Copy-Item -LiteralPath $Manifest -Destination (Join-Path $backup 'installed.json') }
        Write-Json ([pscustomobject]@{ made_utc = (Get-Date).ToUniversalTime().ToString('o'); items = $saved }) (Join-Path $backup 'backup.json')
        foreach ($p in $toMove) { Remove-Own $p }
        foreach ($it in $items) { Copy-Tree $it.Src $it.Dst }
        foreach ($it in $items) { if (-not (Test-SameTree $it.Src $it.Dst)) { throw "installed copy of $($it.Dst) does not match the package" } }
    } catch {
        $err = $_.Exception.Message
        Say "Install failed: $err"
        Say 'Putting the previous files back...'
        try {
            foreach ($it in $items) { Remove-Own $it.Dst }
            Restore-FromBackup $backup $saved
            Say 'Previous state restored.'
        } catch { Say "Could not restore everything: $($_.Exception.Message). The backup is in $backup" }
        exit 1
    }
    $installed = [pscustomobject]@{
        product = 'Patient Zero'; version = $version; commit = $commit
        installed_utc = (Get-Date).ToUniversalTime().ToString('o'); package = $PackageRoot
        portable_obs = $PortableObs; items = $dsts; backup = $backup
    }
    Write-Json $installed $Manifest
    Show-Summary 'Installed:' $dsts
    if ($saved.Count) { Show-Summary "Previous files moved to ${backup}:" ($saved | ForEach-Object { $_.original }) }
    Say ''
    Say 'Next: start Cubase and let it scan. In OBS, Settings > Audio must be 44.1 kHz or 48 kHz, Stereo'
    Say '(restart OBS after changing it). Then add Sources > + > Patient Zero with the same output vector.'
    if ($Follow) {
        Say 'Follow companion installed: in OBS open View > Docks > Patient Zero, click the gear and turn on "Start and'
        Say 'stop OBS recording with the Cubase transport". It applies to every Patient Zero source and starts off.'
        Say 'A real-time export in Cubase also starts a recording; offline export does not.'
    }
    if ($Panel) {
        Say 'Panel installed: in OBS open View > Docks > Patient Zero. It lists every Patient Zero source.'
    }
    Say 'To undo this install, run Restore.cmd. To remove Patient Zero, run Uninstall.cmd.'
}

function Get-CurrentItems {
    if (Test-Path -LiteralPath $Manifest) {
        $m = Read-Json $Manifest
        $all = @($m.items)
        $sel = @()
        foreach ($p in $all) {
            $isVst = (Split-Path $p -Leaf) -like '*.vst3'
            if (($isVst -and $doVst3) -or (-not $isVst -and $doObs)) { $sel += $p }
        }
        return , $sel
    }
    $guess = @()
    if ($doVst3) { $guess += Join-Path $Vst3Dir 'patient-zero.vst3' }
    if ($doObs) {
        if ($PortableObs) {
            $guess += Join-Path $PortableObs 'obs-plugins\64bit\patient-zero-obs.dll'
            $guess += Join-Path $PortableObs 'data\obs-plugins\patient-zero-obs'
            $guess += Join-Path $PortableObs 'obs-plugins\64bit\patient-zero-follow.dll'
            $guess += Join-Path $PortableObs 'obs-plugins\64bit\patient-zero-panel.dll'
        } else {
            $guess += Join-Path $ObsPluginsDir 'patient-zero-obs'
            $guess += Join-Path $ObsPluginsDir 'patient-zero-follow'
            $guess += Join-Path $ObsPluginsDir 'patient-zero-panel'
        }
    }
    , @($guess | Where-Object { Test-Path -LiteralPath $_ })
}

function Invoke-Uninstall {
    $current = Get-CurrentItems
    Test-HostsClosed
    $others = Find-OtherCopies $current
    if (-not $current.Count -and -not $others.Count) { Stop-Script 0 'Patient Zero is not installed here. Nothing to do.' }
    if ($others.Count -and -not $RemoveOldCopies) {
        Show-Summary 'Also found (left in place; pass -RemoveOldCopies to move them to a backup):' $others
        $others = @()
    }
    if ($DryRun) {
        Show-Summary 'Would remove:' $current
        if ($others.Count) { Show-Summary 'Would move to a backup:' $others }
        Invoke-Elevated (@($current) + $others)
        Stop-Script 0 'Dry run: nothing was changed.'
    }
    Invoke-Elevated (@($current) + $others)
    if ($others.Count) {
        $backup = New-Backup 'uninstall'
        $saved = @(Save-ToBackup $backup $others)
        Write-Json ([pscustomobject]@{ made_utc = (Get-Date).ToUniversalTime().ToString('o'); items = $saved }) (Join-Path $backup 'backup.json')
        foreach ($p in $others) { Remove-Own $p }
        Show-Summary "Other copies moved to ${backup}:" $others
    }
    foreach ($p in $current) { Remove-Own $p }
    $left = @()
    if (Test-Path -LiteralPath $Manifest) {
        $m = Read-Json $Manifest
        $left = @($m.items | Where-Object { $current -notcontains $_ })
        if ($left.Count) {
            $m.items = $left
            Write-Json $m $Manifest
        } else { Remove-Item -LiteralPath $Manifest -Force }
    }
    Show-Summary 'Removed:' $current
    $bk = Join-Path $StateDir 'backup'
    if (Test-Path -LiteralPath $bk) { Say ''; Say "Backups of earlier versions are kept in $bk. Delete that folder when you no longer need them." }
    Say 'In OBS, remove any Patient Zero sources from your scenes to avoid "missing source" entries.'
}

function Invoke-Restore {
    if (-not (Test-Path -LiteralPath $Manifest)) { Stop-Script 1 "No install record at $Manifest, so there is nothing to roll back." }
    $m = Read-Json $Manifest
    $backup = [string]$m.backup
    $bj = Join-Path $backup 'backup.json'
    if (-not $backup -or -not (Test-Path -LiteralPath $bj)) { Stop-Script 1 "The backup of the previous version is missing ($backup)." }
    $saved = @((Read-Json $bj).items)
    foreach ($s in $saved) { Assert-Own $s.original; if (-not (Test-Path -LiteralPath (Join-Path $backup $s.saved))) { Stop-Script 1 "Backup item missing: $($s.saved)" } }
    $current = @($m.items)
    foreach ($p in $current) { Assert-Own $p }
    Test-HostsClosed
    $paths = @($current) + @($saved | ForEach-Object { $_.original })
    if ($DryRun) {
        Show-Summary 'Would remove:' $current
        Show-Summary 'Would put back:' ($saved | ForEach-Object { $_.original })
        Invoke-Elevated $paths
        Stop-Script 0 'Dry run: nothing was changed.'
    }
    Invoke-Elevated $paths
    foreach ($p in $current) { Remove-Own $p }
    Restore-FromBackup $backup $saved
    $prev = Join-Path $backup 'installed.json'
    if (Test-Path -LiteralPath $prev) { Copy-Item -LiteralPath $prev -Destination $Manifest -Force } else { Remove-Item -LiteralPath $Manifest -Force }
    Show-Summary 'Removed:' $current
    if ($saved.Count) { Show-Summary 'Put back:' ($saved | ForEach-Object { $_.original }) } else { Say 'There was no earlier version; Patient Zero is now uninstalled.' }
    Say "The backup stays in $backup."
}

try {
    switch ($Action) {
        'Install' { Invoke-Install }
        'Uninstall' { Invoke-Uninstall }
        'Restore' { Invoke-Restore }
    }
} catch {
    Stop-Script 1 "Failed: $($_.Exception.Message)"
}
exit 0
