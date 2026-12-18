# Validate a locally produced Windows archive with no Qt SDK in the runtime search path.
# The test executables are copied only to a new validation directory, never to the ZIP.
[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][string]$BuildDirectory,
    [Parameter(Mandatory=$true)][string]$Archive,
    [Parameter(Mandatory=$true)][string]$TestCore,
    [Parameter(Mandatory=$true)][string]$OutputDirectory,
    [string]$QtRoot = (Join-Path $PSScriptRoot '..\vendor\Qt')
)
$ErrorActionPreference = 'Stop'
$BuildDirectory = (Resolve-Path -LiteralPath $BuildDirectory).Path
$Archive = (Resolve-Path -LiteralPath $Archive).Path
$QtRoot = (Resolve-Path -LiteralPath $QtRoot).Path
$TestCore = (Resolve-Path -LiteralPath $TestCore).Path
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new isolated validation directory.' }
$root = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$bin = Join-Path $root 'app'
$work = Join-Path $root 'work'
$profile = Join-Path $root 'profile'
$null = New-Item -ItemType Directory -Path $work,$profile
Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::ExtractToDirectory($Archive,$bin)
$files = @(Get-ChildItem -LiteralPath $bin -File -Force -Recurse)
$programs = @($files | Where-Object { $_.Extension -eq '.exe' })
if ($programs.Count -ne 1 -or $programs[0].Name -ne 'PaDesk.exe') { throw 'Expected only PaDesk.exe in the release.' }
Write-Output ("Archive {0} bytes, {1} files, SHA-256 {2}" -f (Get-Item -LiteralPath $Archive).Length, $files.Count, (Get-FileHash -LiteralPath $Archive).Hash)
Write-Output ("PaDesk {0} / PaCore fixture SHA-256 {1}" -f $programs[0].VersionInfo.ProductVersion, (Get-FileHash -LiteralPath $TestCore).Hash)
function Invoke-PaDeskValidation {
    param([string]$Program,[string]$Options,[int]$Seconds)
    $info = [System.Diagnostics.ProcessStartInfo]::new()
    $info.FileName = Join-Path $bin $Program
    $info.WorkingDirectory = $work
    $info.Arguments = $Options
    $info.UseShellExecute = $false
    $info.WindowStyle = [System.Diagnostics.ProcessWindowStyle]::Hidden
    $info.CreateNoWindow = $true
    $info.RedirectStandardError = $true
    $info.RedirectStandardOutput = $true
    $vars = $info.EnvironmentVariables
    $vars.Clear()
    foreach ($key in 'SystemRoot','WINDIR','SystemDrive','ComSpec','NUMBER_OF_PROCESSORS','PROCESSOR_ARCHITECTURE') {
        $vars[$key] = [Environment]::GetEnvironmentVariable($key)
    }
    $vars['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
    foreach ($key in 'LOCALAPPDATA','APPDATA','USERPROFILE','HOME') { $vars[$key] = $profile }
    foreach ($key in 'TEMP','TMP') { $vars[$key] = $work }
    $vars['QML_DISABLE_DISK_CACHE'] = '1'
    $vars['QT_FORCE_STDERR_LOGGING'] = '1'
    $vars['QT_QPA_PLATFORM'] = 'offscreen'
    # Unlike the Windows platform plugin, the offscreen plugin needs an explicit font directory.
    $vars['QT_QPA_FONTDIR'] = Join-Path $env:SystemRoot 'Fonts'
    if ($Program -in 'desk_tests.exe','network_tests.exe') {
        $vars['PADESK_TEST_CORE'] = $TestCore
        $vars['QT_QUICK_BACKEND'] = 'software'
        $vars['QT_QUICK_CONTROLS_STYLE'] = 'Basic'
    }
    $child = [System.Diagnostics.Process]::Start($info)
    $output = $child.StandardOutput.ReadToEndAsync()
    $errors = $child.StandardError.ReadToEndAsync()
    if (!$child.WaitForExit($Seconds * 1000)) {
        $child.Kill()
        throw "$Program validation timed out."
    }
    $report = ($output.Result + [Environment]::NewLine + $errors.Result).Trim()
    $report | Set-Content -LiteralPath (Join-Path $root "$Program.txt") -Encoding utf8
    Write-Output ("{0} {1} exit {2}" -f $Program,$Options,$child.ExitCode)
    if ($report) { Write-Output $report }
    if ($child.ExitCode -ne 0 -or $report -match '(?m)^SKIP\s+:') {
        throw "$Program validation failed or skipped."
    }
}
# Run the unmodified archive first, before adding QtTest or any build resources.
Invoke-PaDeskValidation 'PaDesk.exe' '--self-check' 30
foreach ($program in 'desk_tests.exe','network_tests.exe','video_bench.exe','video_rtp.exe') {
    Copy-Item -LiteralPath (Join-Path $BuildDirectory "Release\$program") -Destination $bin
}
Copy-Item -LiteralPath (Join-Path $QtRoot 'bin\Qt6Test.dll') -Destination $bin
Invoke-PaDeskValidation 'desk_tests.exe' '-o -,txt' 210
Invoke-PaDeskValidation 'network_tests.exe' '-o -,txt' 260
Invoke-PaDeskValidation 'video_bench.exe' '' 100
Invoke-PaDeskValidation 'video_rtp.exe' '--gpu-render' 50
Write-Output "Portable validation passed in $root"

