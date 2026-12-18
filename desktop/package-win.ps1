[CmdletBinding()]
param(
    [string]$BuildDirectory = (Join-Path $PSScriptRoot '..\build\desktop'),
    [string]$QtRoot = (Join-Path $PSScriptRoot '..\vendor\Qt'),
    [string]$Destination,
    [string]$RtcRoot = (Join-Path $PSScriptRoot '..\vendor\rtc\libdatachannel-v0.25.0-windows-x64'),
    [switch]$PrivateBuild
)
$ErrorActionPreference = 'Stop'
$BuildDirectory = (Resolve-Path -LiteralPath $BuildDirectory).Path
$cache = Get-Content -LiteralPath (Join-Path $BuildDirectory 'CMakeCache.txt') -Raw
if (!$PrivateBuild) {
    # Do not package data left in an old build directory or a pinned home deployment.
    foreach ($key in 'PUBLIC_URL','LAN_URL','WIFI_URL','LAN_CERT_SHA256','KNOWN_HOSTS_FILE','LAB_LOCAL_IPV4','LAB_PEER_IPV4') {
        if ($cache -notmatch "(?m)^PADESK_${key}:[A-Z_]+=\r?$") {
            throw "Unexpected or missing $key in build cache. Use a clean public build or pass -PrivateBuild for local use only."
        }
    }
    if ($cache -notmatch '(?m)^PADESK_LOCAL_BOOTSTRAP:BOOL=OFF\r?$') {
        throw 'Local registration must be disabled for public packages.'
    }
}
$QtRoot = (Resolve-Path -LiteralPath $QtRoot).Path
if (!$Destination) { $Destination = Join-Path $BuildDirectory 'dist' }
$null = New-Item -ItemType Directory -Path $Destination -Force
$Destination = (Resolve-Path -LiteralPath $Destination).Path
$release = Join-Path $BuildDirectory 'Release'
$env:Path = (Join-Path $QtRoot 'bin') + ';' + $env:Path
foreach ($name in 'PaDesk.exe','libsodium.dll','datachannel.dll') {
    $path = Join-Path $release $name
    if ((Test-Path -LiteralPath $path -PathType Leaf)) {
        Copy-Item -LiteralPath $path -Destination $Destination -Force
    } elseif ($name -eq 'PaDesk.exe') { throw 'Build the Release target PaDesk first.' }
}
$exe = Join-Path $Destination 'PaDesk.exe'
# Prevent development paths compiled into Qt from supplying missing plugins.
@('[Paths]', 'Prefix=.', 'Libraries=.', 'Plugins=.', 'QmlImports=qml', 'Translations=translations') |
    Set-Content -LiteralPath (Join-Path $Destination 'qt.conf') -Encoding ascii
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'windows\START.md') -Destination $Destination -Force
Copy-Item -LiteralPath (Join-Path $PSScriptRoot '..\LICENSE') -Destination $Destination -Force
$notices = Join-Path $Destination 'licenses'
$null = New-Item -ItemType Directory -Path $notices -Force
Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot 'licenses') -File |
    ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination $notices -Force }
$deploy = Join-Path $QtRoot 'bin\windeployqt.exe'
& $deploy --release --verbose 0 --qmldir (Join-Path $PSScriptRoot 'qml') --translations zh_CN --no-compiler-runtime --include-plugins 'qsvg,qsvgicon,qsqlite,qschannelbackend,qjpeg,qoffscreen' --exclude-plugins 'qsqlibase,qsqlmimer,qsqloci,qsqlodbc,qsqlpsql,qopensslbackend' $exe
if ($LASTEXITCODE -ne 0) { throw "Qt deployment failed with code $LASTEXITCODE" }
# Keep the Microsoft CRT app-local when Visual Studio's redistributable is present.
$cl = Get-Command cl.exe -ErrorAction SilentlyContinue
$crt = $null
if ($cl -and $cl.Source -match '^(.*\\VC)\\Tools\\MSVC\\') {
    $redistRoot = Join-Path $Matches[1] 'Redist\MSVC'
    if (Test-Path -LiteralPath $redistRoot) {
        $crt = Get-ChildItem -LiteralPath $redistRoot -Directory |
            Sort-Object Name -Descending |
            ForEach-Object { Join-Path $_.FullName 'x64\Microsoft.VC143.CRT' } |
            Where-Object { Test-Path -LiteralPath $_ -PathType Container } |
            Select-Object -First 1
    }
}
if ($crt) {
    Get-ChildItem -LiteralPath $crt -Filter '*.dll' -File |
        ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination $Destination -Force }
} else {
    Write-Warning 'Install the current x64 Microsoft Visual C++ Redistributable on the target system.'
}
if ((Test-Path -LiteralPath (Join-Path $release 'datachannel.dll'))) {
    $notices = Join-Path $Destination 'licenses\libdatachannel'
    $null = New-Item -ItemType Directory -Path $notices -Force
    Copy-Item -LiteralPath (Join-Path $RtcRoot 'LICENSE') -Destination $notices -Force
    Get-ChildItem -LiteralPath (Join-Path $RtcRoot 'share\licenses') -File |
        ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination $notices -Force }
}
foreach ($required in 'PaDesk.exe','Qt6Quick.dll','Qt6Network.dll','Qt6WebSockets.dll','Qt6Sql.dll','Qt6Multimedia.dll',
    'platforms\qwindows.dll','sqldrivers\qsqlite.dll','tls\qschannelbackend.dll','imageformats\qsvg.dll',
    'qml\QtQuick\Controls\Basic\qmldir','qml\QtMultimedia\qmldir','multimedia\ffmpegmediaplugin.dll',
    'platforms\qoffscreen.dll','imageformats\qjpeg.dll','licenses\README.md','qt.conf','START.md') {
    if (!(Test-Path -LiteralPath (Join-Path $Destination $required) -PathType Leaf)) {
        throw "Missing deployed component $required"
    }
}
foreach ($library in 'avcodec','avutil','avformat','swresample','swscale') {
    if (!(Get-ChildItem -LiteralPath $Destination -File -Filter "$library-*.dll")) {
        throw "Missing FFmpeg dependency $library"
    }
}
if ($cache -match 'PADESK_RTC:BOOL=ON' -and $cache -match 'LibDataChannel_DIR:PATH=[^\r\n]+libdatachannel' -and
    !(Test-Path -LiteralPath (Join-Path $Destination 'datachannel.dll'))) {
    throw 'Missing requested WebRTC implementation'
}
# Only the shipped application and its dependencies belong in a release.
$unexpected = Get-ChildItem -LiteralPath $Destination -File -Recurse -Force |
    Where-Object { ($_.Extension -eq '.exe' -and $_.Name -ne 'PaDesk.exe') -or
                   $_.Extension -in '.pdb','.key','.pem','.db','.sqlite','.ini','.bin','.log','.known_hosts','.crt','.env' }
if ($unexpected) { throw ('Unexpected deployment file: ' + $unexpected[0].Name) }
# Run in an offscreen process with the SDK deliberately absent from PATH.
$check = New-Object System.Diagnostics.ProcessStartInfo
$check.FileName = $exe
$check.Arguments = '--self-check'
$check.WorkingDirectory = $BuildDirectory
$check.UseShellExecute = $false
$check.CreateNoWindow = $true
$check.WindowStyle = [System.Diagnostics.ProcessWindowStyle]::Hidden
$check.EnvironmentVariables['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
foreach ($key in 'QT_PLUGIN_PATH','QML2_IMPORT_PATH','QML_IMPORT_PATH','QT_QPA_PLATFORM_PLUGIN_PATH',
    'QTDIR','QT_ROOT_DIR','QT_HOST_PATH','QT_QPA_PLATFORM','QT_QUICK_BACKEND','QT_MEDIA_BACKEND','QML_DISK_CACHE_PATH') {
    $check.EnvironmentVariables.Remove($key)
}
$check.RedirectStandardError = $true
$check.EnvironmentVariables['QML_DISABLE_DISK_CACHE'] = '1'
$check.EnvironmentVariables['QT_FORCE_STDERR_LOGGING'] = '1'
$process = [System.Diagnostics.Process]::Start($check)
$diagnostics = $process.StandardError.ReadToEndAsync()
if (!$process.WaitForExit(20000)) {
    $process.Kill()
    throw 'PaDesk offscreen self-check timed out'
}
if ($process.ExitCode -ne 0) { throw "PaDesk offscreen self-check failed with exit code $($process.ExitCode) $($diagnostics.Result)" }
Write-Output "PaDesk Release and offscreen self-check succeeded at $Destination"

