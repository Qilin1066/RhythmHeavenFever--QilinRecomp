# Removes Beat the Beat: Rhythm Paradise (the Qilin recompilation) as
# install.ps1 installed it: the shortcuts, the entry in Windows' "Installed
# apps" and the game's folder. Saves and settings stay unless -RemoveData is
# given. The installer copies this file beside the game; it removes the
# folder it is in.
[CmdletBinding()]
param(
    # Also removes the saves and settings (%LOCALAPPDATA%\qilin\beatthebeat).
    [switch]$RemoveData
)

$ErrorActionPreference = 'Stop'
$UninstallKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\BeatTheBeat-QilinRecomp'
$InstallDir = $PSScriptRoot
$exe = Join-Path $InstallDir 'qilin_run.exe'

# Only a folder the installer made: it holds the game and the installer's own notes.
if (-not (Test-Path -LiteralPath $exe) -or -not (Test-Path -LiteralPath (Join-Path $InstallDir 'install-info.txt'))) {
    Write-Host "This folder ($InstallDir) isn't an installed Beat the Beat: nothing was removed." -ForegroundColor Red
    exit 1
}
if (Get-Process qilin_run -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe }) {
    Write-Host 'The game is running: close it first.' -ForegroundColor Red
    exit 1
}

$list = Join-Path $InstallDir 'shortcuts.txt'
if (Test-Path -LiteralPath $list) {
    foreach ($link in (Get-Content -LiteralPath $list)) {
        # Only shortcuts, and only the ones the installer recorded.
        if ($link -and $link.EndsWith('.lnk') -and (Test-Path -LiteralPath $link)) { Remove-Item -LiteralPath $link -Force; Write-Host "Removed $link" }
    }
}
# Only this copy's entry: a portable copy or a second -InstallDir removed the main install's entry
# from "Installed apps", leaving it with no way to be removed there.
if (Test-Path $UninstallKey) {
    $registered = (Get-ItemProperty $UninstallKey -ErrorAction SilentlyContinue).InstallLocation
    if ($registered -and ($registered.TrimEnd('\') -eq $InstallDir.TrimEnd('\'))) { Remove-Item $UninstallKey -Recurse -Force }
}

if ($RemoveData) {
    $data = Join-Path $env:LOCALAPPDATA 'qilin\beatthebeat'
    if (Test-Path -LiteralPath $data) { Remove-Item -LiteralPath $data -Recurse -Force; Write-Host "Removed the saves and settings ($data)" }
} else {
    Write-Host 'Saves and settings are kept (%LOCALAPPDATA%\qilin\beatthebeat); -RemoveData removes them too.'
}

# The folder this script is in: remove what the installer put there, then
# the folder itself from outside it (a script can't delete its own folder
# while it runs in it).
# (Not Uninstall.cmd: it may be the batch file running this, which cmd reads line by line, so
# deleting it lost the closing "pause" and the window closed on the player. The cleanup below
# removes it.)
foreach ($name in 'qilin_run.exe', 'Play.cmd', 'install-info.txt', 'shortcuts.txt', 'ROM-Font-LICENSE.txt') {
    Remove-Item -LiteralPath (Join-Path $InstallDir $name) -Force -ErrorAction SilentlyContinue
}
# The disc read from an RVZ or WIA image (gigabytes): only the one the installer marked as its own.
if (Test-Path -LiteralPath (Join-Path $InstallDir 'disc-image.txt')) {
    Remove-Item -LiteralPath (Join-Path $InstallDir 'disc') -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath (Join-Path $InstallDir 'disc-image.txt') -Force -ErrorAction SilentlyContinue
}
Set-Location $env:TEMP
$self = Join-Path $InstallDir 'uninstall.ps1'
# Encoded: Windows PowerShell joins -ArgumentList with single spaces and quotes nothing, so the
# command reached the new powershell as many words, joined again with one space each: a folder
# name with two spaces in a row was changed, and the folder was left behind.
$cleanup = "Start-Sleep -Seconds 2; Remove-Item -LiteralPath '$($self -replace "'", "''")' -Force; Remove-Item -LiteralPath '$((Join-Path $InstallDir 'Uninstall.cmd') -replace "'", "''")' -Force -ErrorAction SilentlyContinue; if (-not (Get-ChildItem -LiteralPath '$($InstallDir -replace "'", "''")' -Force)) { Remove-Item -LiteralPath '$($InstallDir -replace "'", "''")' -Force }"
Start-Process powershell -WindowStyle Hidden -ArgumentList @('-NoProfile', '-EncodedCommand',
    [Convert]::ToBase64String([System.Text.Encoding]::Unicode.GetBytes($cleanup)))
Write-Host 'Beat the Beat: Rhythm Paradise is removed.' -ForegroundColor Green
