# Installs Beat the Beat: Rhythm Paradise (the Qilin recompilation) on Windows.
#
# Nothing of the game is in this repository, and a built game can't be
# shared either (it is compiled from the game's own code). So the installer
# builds it here, from your own disc:
#
#   1. checks the tools (CMake, Visual Studio's C++ compiler);
#   2. takes the folder of your extracted disc (SOME01 or SOMP01), or its RVZ or
#      WIA image (read by the recompiler itself: no Dolphin needed), and checks it;
#   3. recompiles the game's code and builds the game (several minutes);
#   4. puts it in its own folder, with shortcuts and an uninstaller.
#
# Run install.cmd (double-click), or:
#   powershell -ExecutionPolicy Bypass -File tools\install\install.ps1 [-Disc FOLDER|IMAGE.rvz] [-InstallDir FOLDER]
#       [-NoShortcuts] [-NoDesktop] [-Portable] [-Checked] [-Jobs N] [-KeepBuild]
#
# It needs the Internet once (CMake fetches SDL3, the Vulkan headers and
# Dear ImGui, each checked against a pinned hash). Works with Windows
# PowerShell 5.1 and later. Fails loudly: every step that can't be done says
# why and stops.
[CmdletBinding()]
param(
    [string]$Disc,
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA 'Programs\Beat the Beat - Rhythm Paradise'),
    [switch]$NoShortcuts,
    [switch]$NoDesktop,
    # Only the folder (with Play.cmd): no shortcuts, nothing in Windows' "Installed apps".
    [switch]$Portable,
    # Builds with checked memory: every access of the game's code is tested,
    # so a fault there is caught and named, at about twice the time in that
    # code (more lag on a slow computer). For reporting a crash; the default
    # is without the checks.
    [switch]$Checked,
    # The default since v0.17.0; still accepted from older command lines.
    [switch]$Unchecked,
    [int]$Jobs = 0,
    [switch]$KeepBuild
)

$ErrorActionPreference = 'Stop'
if ($Checked -and $Unchecked) {
    # Said before minutes of building, not after them.
    Write-Host 'The installation stopped: -Checked and -Unchecked contradict each other: give one.' -ForegroundColor Red
    exit 1
}
$GameName = 'Beat the Beat: Rhythm Paradise'
$ShortcutName = 'Beat the Beat - Rhythm Paradise'   # a file name: no colon
# main.dol's SHA-256 of each supported release, revision 0 (recomp/src/builds.cpp)
$DolSha256 = @{
    'e6ebeb5c894369f65dbe24cef3081d1ecb8653d611dcf258673fad649e2367ff' = 'North America, SOME01'
    '2e0368359106a2eef773c70ef083e89aafe1e49603eefc7f16b9ed414cd098fe' = 'Europe/Australia, SOMP01'
}
$UninstallKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\BeatTheBeat-QilinRecomp'
$Repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\..')).Path
$Work = Join-Path $Repo 'build-install'
$Log = Join-Path $Work 'install.log'
$StepDir = Join-Path ([System.IO.Path]::GetTempPath()) "beatthebeat-install-$PID"

# SHA-256 of a file, upper-case hex. Not Get-FileHash: that cmdlet is missing
# when Windows PowerShell inherits a PowerShell 7 module path, as it does
# when started from pwsh (or from CI's shell).
function Get-Sha256([string]$path) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $stream = [System.IO.File]::OpenRead($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($path))  # .NET resolves against the process folder, not PowerShell location
    try { return ([BitConverter]::ToString($sha.ComputeHash($stream))).Replace('-', '') }
    finally { $stream.Dispose(); $sha.Dispose() }
}
function Say([string]$text) { Write-Host $text }
function Step([string]$text) { Write-Host ''; Write-Host "== $text" -ForegroundColor Cyan }
function Fail([string]$text) {
    Write-Host ''
    Write-Host "The installation stopped: $text" -ForegroundColor Red
    if (Test-Path -LiteralPath $Log) { Write-Host "The full log is $Log" }
    # The step's output files (copied into the log) were left in the temporary folder by every failure.
    Remove-Item -LiteralPath $StepDir -Recurse -Force -ErrorAction SilentlyContinue
    exit 1
}

# One argument as the C runtime and CommandLineToArgvW read it back: quoted where it has a
# space or a quote, with the backslashes before a quote (or before the closing one) doubled. A
# folder given as "E:\" ended in \" before, which reads as a quote, not the end of the argument.
function Quote-Argument([string]$arg) {
    if ($arg -ne '' -and $arg -notmatch '[\s"]') { return $arg }
    $out = '"'; $slashes = 0
    foreach ($c in $arg.ToCharArray()) {
        if ($c -eq '\') { $slashes++; continue }
        if ($c -eq '"') { $out += ('\' * ($slashes * 2 + 1)) + '"' } else { $out += ('\' * $slashes) + $c }
        $slashes = 0
    }
    return $out + ('\' * ($slashes * 2)) + '"'
}

# Runs a program, its output into the log: its exit code.
function Invoke-Logged([string]$what, [string]$exe, [string[]]$arguments) {
    # UTF-8 (Windows PowerShell's own default is the ANSI code page: a folder or a compiler message
    # outside it became '?' in the log).
    Add-Content -LiteralPath $Log -Encoding UTF8 -Value "`r`n>>> $what`r`n>>> $exe $($arguments -join ' ')"
    # Start-Process, not the call operator: Windows PowerShell 5.1 turns a
    # native program's error output into errors of its own.
    # (In the temporary folder: Windows PowerShell reads Start-Process's redirect paths as
    # wildcards, so a repository folder with [ ] in its name, "RhythmHeavenFever [0.22.0]",
    # failed every step.)
    $out = Join-Path $StepDir 'step.out.txt'; $err = Join-Path $StepDir 'step.err.txt'
    $quoted = $arguments | ForEach-Object { Quote-Argument $_ }
    # Waited for by the process itself, not -Wait: Windows PowerShell's -Wait waits for every process
    # the step started too, and MSBuild's build nodes stay on for minutes after a build, so a
    # finished step seemed to hang. (The handle is taken at once, or 5.1 gives no exit code.)
    $p = Start-Process -FilePath $exe -ArgumentList $quoted -NoNewWindow -PassThru -RedirectStandardOutput $out -RedirectStandardError $err
    $null = $p.Handle
    $p.WaitForExit()
    Get-Content -LiteralPath $out, $err -Encoding UTF8 -ErrorAction SilentlyContinue | Add-Content -LiteralPath $Log -Encoding UTF8
    return $p.ExitCode
}

# Runs a program, its output into the log; stops with the log's end if it fails.
function Run([string]$what, [string]$exe, [string[]]$arguments) {
    $code = Invoke-Logged $what $exe $arguments
    if ($code -ne 0) {
        Write-Host ''
        Get-Content -LiteralPath $Log -Tail 30 | ForEach-Object { Write-Host "    $_" }
        Fail "$what failed (exit code $code)."
    }
}

function Find-Built([string]$dir, [string]$name) {
    foreach ($candidate in @((Join-Path $dir "Release\$name"), (Join-Path $dir $name))) {
        if (Test-Path -LiteralPath $candidate) { return $candidate }
    }
    Fail "$name wasn't found in $dir after building."
}

Say "$GameName - installation"
Say 'A static recompilation: the game is built on this computer from your own disc.'

# ---- 1. the tools ----
Step 'Checking the tools'
$missing = @()
$cmake = Get-Command cmake -ErrorAction SilentlyContinue
if ($cmake) {
    $v = (& cmake --version | Select-Object -First 1) -replace '[^\d.]', ''
    if ([version]$v -lt [version]'3.25') { $missing += "CMake 3.25 or newer (this one is $v):  winget install Kitware.CMake" }
    else { Say "  CMake $v" }
} else { $missing += 'CMake 3.25 or newer:  winget install Kitware.CMake' }

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = $null
if (Test-Path $vswhere) {
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property catalog_productDisplayVersion
}
$vsHelp = 'Visual Studio 2022 (17.10 or newer) with "Desktop development with C++":  winget install Microsoft.VisualStudio.2022.BuildTools --override "--add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --passive"'
if ($vs) {
    $vsVersion = [version](($vs -split '[^\d.]')[0])
    if ($vsVersion -lt [version]'17.10') { $missing += "$vsHelp  (this one is $vs)" } else { Say "  Visual Studio C++ $vs" }
} else { $missing += $vsHelp }

if ($missing.Count) {
    Write-Host ''
    Write-Host 'These are needed first (each line ends with a command that installs it):' -ForegroundColor Yellow
    $missing | ForEach-Object { Write-Host "  - $_" }
    Fail 'install them, open a new window and run this again.'
}
# (A repository on a network share, \\server\share, has no drive letter, and its drive says nothing
# of its room: the check is left to the build there, where before it stopped every installation.)
$drive = (Get-Item -LiteralPath $Repo).PSDrive
if ($drive -and $null -ne $drive.Free -and $drive.Free -lt 6GB) { Fail ("the build needs about 6 GB free on drive {0}: (it has {1:N1} GB)." -f $drive.Name, ($drive.Free / 1GB)) }

# ---- 2. the disc ----
Step 'Your disc'
if (-not $Disc) {
    Say '  Choose the folder of your extracted disc (Dolphin: right-click the game, Properties,'
    Say '  Filesystem, right-click "Disc", Extract Entire Disc). It holds "sys" and "files".'
    try {
        Add-Type -AssemblyName System.Windows.Forms
        $dialog = New-Object System.Windows.Forms.FolderBrowserDialog
        $dialog.Description = 'The folder of your extracted Rhythm Heaven Fever or Beat the Beat: Rhythm Paradise disc (it holds "sys" and "files")'
        $dialog.ShowNewFolderButton = $false
        if ($dialog.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) { $Disc = $dialog.SelectedPath }
    } catch { }
    if (-not $Disc) { $Disc = Read-Host '  The folder, or an .rvz or .wia disc image (or Enter to stop)' }
    if (-not $Disc) { Fail 'no disc folder was given.' }
}
$Disc = $Disc.Trim('"')
# An RVZ or WIA image keeps the game's partition decrypted: the recompiler reads it itself, after it
# is built below, into the installation's own disc folder. Before, every image needed Dolphin first.
$DiscImage = $null
if (Test-Path -LiteralPath $Disc -PathType Leaf) {
    $extension = [System.IO.Path]::GetExtension($Disc).ToLowerInvariant()
    if ($extension -ne '.rvz' -and $extension -ne '.wia') {
        Fail "$Disc is a $extension file. This reads an RVZ or WIA disc image, or an extracted disc's folder: a .wbfs or .iso is encrypted, so Dolphin is needed for it (right-click the game, Convert File, RVZ; or Properties, Filesystem, Extract Entire Disc)."
    }
    $DiscImage = (Resolve-Path -LiteralPath $Disc).Path
} elseif (-not (Test-Path -LiteralPath $Disc -PathType Container)) { Fail "$Disc isn't a folder." }
if (-not $DiscImage) {
$Disc = (Resolve-Path -LiteralPath $Disc).Path
# Chosen one level too deep ("sys" or "files", or a partition folder above)?
foreach ($candidate in @($Disc, (Split-Path $Disc -Parent), (Join-Path $Disc 'DATA'))) {
    if ($candidate -and (Test-Path -LiteralPath (Join-Path $candidate 'sys\main.dol')) -and (Test-Path -LiteralPath (Join-Path $candidate 'files'))) { $Disc = $candidate; break }
}
$Dol = Join-Path $Disc 'sys\main.dol'
if (-not (Test-Path -LiteralPath $Dol)) { Fail "$Disc has no sys\main.dol: it isn't an extracted Wii disc (it should hold ""sys"" and ""files"")." }
if (-not (Test-Path -LiteralPath (Join-Path $Disc 'files'))) { Fail "$Disc has no ""files"" folder: the whole disc must be extracted, not only its system files." }
$hash = (Get-Sha256 $Dol).ToLower()
if (-not $DolSha256.ContainsKey($hash)) {
    Fail "this isn't a supported disc. It must be Rhythm Heaven Fever (North America, SOME01) or Beat the Beat: Rhythm Paradise (Europe/Australia, SOMP01), revision 0; other regions and revisions aren't supported. (main.dol's SHA-256 is $hash.)"
}
Say "  $Disc"
Say "  The disc is a supported one ($($DolSha256[$hash]))."
} else {
    Say "  $DiscImage"
    Say '  A disc image: it is read once the recompiler is built.'
}

# ---- 3. the build ----
New-Item -ItemType Directory -Force -Path $Work | Out-Null
New-Item -ItemType Directory -Force -Path $StepDir | Out-Null
Set-Content -LiteralPath $Log -Encoding UTF8 -Value "$GameName installation, $(Get-Date -Format s)"
# How many files to compile at once: one for each processor, and no more than the free memory holds
# at 800 MB each (the largest file's figure, tools/player-kit/games.sh). -Jobs and
# CMAKE_BUILD_PARALLEL_LEVEL win.
if ($Jobs -le 0 -and $env:CMAKE_BUILD_PARALLEL_LEVEL -match '^[1-9]\d{0,3}$') { $Jobs = [int]$env:CMAKE_BUILD_PARALLEL_LEVEL }
if ($Jobs -le 0) {
    $Jobs = [Environment]::ProcessorCount
    try {
        $room = [int][math]::Floor((Get-CimInstance Win32_OperatingSystem -ErrorAction Stop).FreePhysicalMemory / 1KB / 800)
        $Jobs = [math]::Max(1, [math]::Min($Jobs, $room))
    } catch { }  # the memory isn't known: the processors alone decide
}
$parallel = @('--parallel', "$Jobs")
$tools = Join-Path $Work 'tools'; $game = Join-Path $Work 'game'; $gen = Join-Path $Work 'gen-rt'; $symbols = Join-Path $Work 'pal_symbols.txt'

Step 'Building the recompiler (1 of 4)'
Run 'Configuring the recompiler' 'cmake' @('-S', $Repo, '-B', $tools, '-DCMAKE_BUILD_TYPE=Release')
Run 'Building the recompiler' 'cmake' (@('--build', $tools, '--config', 'Release', '--target', 'qilin') + $parallel)
$qilin = Find-Built $tools 'qilin.exe'

if ($DiscImage) {
    Step 'Reading your disc image'
    # Into the installation's folder, where the game reads it from: kept while the image is the same.
    New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
    $InstallDir = (Resolve-Path -LiteralPath $InstallDir).Path
    $extracted = Join-Path $InstallDir 'disc'
    # The disc is read onto the installation's drive, which may not be the repository's (checked
    # above): a full drive failed partway with the recompiler's raw error. The read disc is at
    # least as large as its compressed image.
    $installDrive = (Get-Item -LiteralPath $InstallDir).PSDrive
    $imageBytes = (Get-Item -LiteralPath $DiscImage).Length
    if ($installDrive -and $null -ne $installDrive.Free -and -not (Test-Path -LiteralPath $extracted) -and $installDrive.Free -lt $imageBytes) {
        Fail ("reading the disc image needs at least {0:N1} GB free on drive {1}: (it has {2:N1} GB)." -f ($imageBytes / 1GB), $installDrive.Name, ($installDrive.Free / 1GB))
    }
    $marker = Join-Path $InstallDir 'disc-image.txt'
    $image = Get-Item -LiteralPath $DiscImage
    $stamp = "$DiscImage|$($image.Length)|$($image.LastWriteTimeUtc.Ticks)"
    $kept = (Test-Path -LiteralPath $marker) -and (([string](Get-Content -LiteralPath $marker -Raw -Encoding UTF8)).Trim() -eq $stamp) -and
            (Test-Path -LiteralPath (Join-Path $extracted 'sys\main.dol'))
    if (-not $kept) {
        if (Test-Path -LiteralPath $extracted) {
            # Only a folder this installer read an image into (it wrote the marker beside it).
            if (-not (Test-Path -LiteralPath $marker)) { Fail "$extracted is already there and isn't one this installer made: move it, or choose another -InstallDir." }
            Remove-Item -LiteralPath $extracted -Recurse -Force
        }
        # Claimed first: the folder appears only whole (the recompiler renames it into place), so a
        # run stopped halfway leaves the claim and no folder, and the next one reads it again.
        [System.IO.File]::WriteAllText($marker, $stamp, (New-Object System.Text.UTF8Encoding $false))
        $code = Invoke-Logged 'Reading the disc image' $qilin @('extract', $DiscImage, '--out', $extracted)
        if ($code -eq 4) {
            Fail "$DiscImage holds an encrypted game partition, which only Dolphin reads: convert it to RVZ in Dolphin (right-click the game, Convert File), or extract it there (Properties, Filesystem, Extract Entire Disc), and choose that."
        }
        if ($code -ne 0) {
            Write-Host ''
            Get-Content -LiteralPath $Log -Tail 10 | ForEach-Object { Write-Host "    $_" }
            Fail "reading $DiscImage failed (exit code $code)."
        }
    }
    $Disc = $extracted
    $Dol = Join-Path $Disc 'sys\main.dol'
    if (-not (Test-Path -LiteralPath $Dol)) { Fail "$DiscImage was read, but it gave no sys\main.dol." }
    $hash = (Get-Sha256 $Dol).ToLower()
    if (-not $DolSha256.ContainsKey($hash)) {
        Fail "this isn't a supported disc. It must be Rhythm Heaven Fever (North America, SOME01) or Beat the Beat: Rhythm Paradise (Europe/Australia, SOMP01), revision 0; other regions and revisions aren't supported. (main.dol's SHA-256 is $hash.)"
    }
    Say "  The disc is a supported one ($($DolSha256[$hash]))."
}

Step "Reading the game's code (2 of 4)"
# (qilin's own port of the decomp's names, as the downloads use: port_symbols.py writes the same
# list, but needed Python installed for it.)
Run 'Naming the functions' $qilin @('symbols', $Dol, '--decomp', (Join-Path $Repo 'third_party\rhf\SOME01'), '-o', $symbols)
Run "Recompiling the game's code to C++" $qilin @('lift', $Dol, '--out', $gen, '--runtime', '--symbols', $symbols)

Step 'Building the game (3 of 4): this is the long step, several minutes'
$configure = @('-S', $Repo, '-B', $game, '-DCMAKE_BUILD_TYPE=Release', "-DQILIN_RUNTIME_GEN_DIR=$gen")
if (-not $Checked) { $configure += '-DQILIN_RUNTIME_CHECKED=OFF' }
else { $configure += '-DQILIN_RUNTIME_CHECKED=ON' }   # explicit: a kept build folder may hold OFF from before
Run 'Configuring the game (fetches SDL3, the Vulkan headers and Dear ImGui)' 'cmake' $configure
Run 'Building the game' 'cmake' (@('--build', $game, '--config', 'Release', '--target', 'qilin_run') + $parallel)
$built = Find-Built $game 'qilin_run.exe'

# ---- 4. the installation ----
Step 'Installing (4 of 4)'
$version = '0'
$m = Select-String -LiteralPath (Join-Path $Repo 'CMakeLists.txt') -Pattern 'project\([^)]*VERSION\s+([\d.]+)' | Select-Object -First 1
if ($m) { $version = $m.Matches[0].Groups[1].Value }
New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
# A relative -InstallDir as a full path: the shortcuts, Play.cmd's place and "Installed apps" need one.
$InstallDir = (Resolve-Path -LiteralPath $InstallDir).Path
$exe = Join-Path $InstallDir 'qilin_run.exe'
Copy-Item -LiteralPath $built -Destination $exe -Force
Copy-Item -LiteralPath (Join-Path $Repo 'third_party/romfont/LICENSE.txt') -Destination (Join-Path $InstallDir 'ROM-Font-LICENSE.txt') -Force
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'uninstall.ps1') -Destination (Join-Path $InstallDir 'uninstall.ps1') -Force
Set-Content -LiteralPath (Join-Path $InstallDir 'Uninstall.cmd') -Encoding ASCII -Value "@echo off`r`npowershell -NoProfile -ExecutionPolicy Bypass -File ""%~dp0uninstall.ps1"" %*`r`npause"
# The game is started with the disc's folder: a launcher beside it, and the shortcuts.
# A % in the folder's name is doubled (a batch file reads %...% as a variable), and the file is
# UTF-8 read as such (chcp 65001): written as ASCII, a name with an accent became '?' there.
# A disc at a drive's root ("E:\") is passed as "E:\.": quoted, "E:\" ends in \" (an escaped quote),
# and the game got E:" for its folder.
$DiscArg = $Disc; if ($DiscArg.EndsWith('\')) { $DiscArg += '.' }
$play = "@echo off`r`nchcp 65001 >nul`r`nstart """" ""%~dp0qilin_run.exe"" ""$($DiscArg -replace '%', '%%')""`r`n"
[System.IO.File]::WriteAllText((Join-Path $InstallDir 'Play.cmd'), $play, (New-Object System.Text.UTF8Encoding $false))
Set-Content -LiteralPath (Join-Path $InstallDir 'install-info.txt') -Encoding UTF8 -Value @(
    "$GameName (Qilin recompilation) $version",
    "Installed $(Get-Date -Format 'yyyy-MM-dd HH:mm') from $Repo",
    "Disc folder: $Disc$(if ($DiscImage) { " (read from $DiscImage)" })",
    "Memory checks: $(if ($Checked) { 'on (-Checked)' } else { 'off' })",
    'Saves and settings: %LOCALAPPDATA%\qilin\beatthebeat (kept when uninstalling, unless asked)')

$made = @()
if (-not $NoShortcuts -and -not $Portable) {
    $shell = New-Object -ComObject WScript.Shell
    $places = @([Environment]::GetFolderPath('Programs'))
    if (-not $NoDesktop) { $places += [Environment]::GetFolderPath('Desktop') }
    foreach ($place in $places) {
        $link = Join-Path $place "$ShortcutName.lnk"
        $s = $shell.CreateShortcut($link)
        $s.TargetPath = $exe
        $s.Arguments = '"' + $DiscArg + '"'
        $s.WorkingDirectory = $InstallDir
        $s.Description = $GameName
        $s.Save()
        $made += $link
    }
}
# UTF-8: a desktop folder's name outside the ANSI code page (a OneDrive desktop in Cyrillic) was
# written as '?', and the uninstaller couldn't find the shortcut to remove it.
Set-Content -LiteralPath (Join-Path $InstallDir 'shortcuts.txt') -Encoding UTF8 -Value $made

# "Installed apps" in Windows' settings (for this user; no administrator needed).
if (-not $Portable) {
    New-Item -Path $UninstallKey -Force | Out-Null
    Set-ItemProperty $UninstallKey -Name DisplayName -Value "$GameName (Qilin recompilation)"
    Set-ItemProperty $UninstallKey -Name DisplayVersion -Value $version
    Set-ItemProperty $UninstallKey -Name Publisher -Value 'Qilin'
    Set-ItemProperty $UninstallKey -Name InstallLocation -Value $InstallDir
    # Uninstall.cmd, which waits for a key: run from "Installed apps", the script's own window
    # closed at once, so "The game is running: close it first." flashed by and nothing was removed.
    Set-ItemProperty $UninstallKey -Name UninstallString -Value ('"' + (Join-Path $InstallDir 'Uninstall.cmd') + '"')
    Set-ItemProperty $UninstallKey -Name NoModify -Value 1 -Type DWord
    Set-ItemProperty $UninstallKey -Name NoRepair -Value 1 -Type DWord
    Set-ItemProperty $UninstallKey -Name EstimatedSize -Value ([int]((Get-Item -LiteralPath $exe).Length / 1KB)) -Type DWord
}

if (-not $KeepBuild) {
    # The build folder is several GB and only needed to build again.
    Remove-Item -LiteralPath $tools, $game, $gen -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $symbols -ErrorAction SilentlyContinue
}
Remove-Item -LiteralPath $StepDir -Recurse -Force -ErrorAction SilentlyContinue

Write-Host ''
Write-Host "$GameName is installed." -ForegroundColor Green
Say "  In:  $InstallDir"
if ($made.Count) {
    $where = 'the Start menu'; if (-not $NoDesktop) { $where = 'the Start menu or the desktop' }
    Say ("  Start it from $where (""$ShortcutName"").")
} else { Say ("  Start it with:  ""$(Join-Path $InstallDir 'Play.cmd')""") }
Say '  Keys: A = A, Right Shift, Right arrow or Space; B = B, Left Shift or Left arrow; + = Enter, - = Backspace or Tab, Home = H, d-pad = I J K L (and the Up and Down arrows); A and B together on the title.'
Say '  F1 or Esc opens the settings; a controller plays too (any gamepad).'
Say '  The disc folder must stay where it is: the game reads its files from it.'
if ($Portable) { Say '  To remove it: Uninstall.cmd in its folder.' }
else { Say "  To remove it: ""Installed apps"" in Windows' settings, or Uninstall.cmd in its folder." }
Say '  If the picture stays black after the first screen, close the game and start it again (a rare fault at start-up, not yet found).'
