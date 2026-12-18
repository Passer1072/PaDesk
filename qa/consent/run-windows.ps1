[CmdletBinding()]
param(
    [string]$QtRoot = (Join-Path $PSScriptRoot '..\..\vendor\Qt'),
    [string]$BuildDirectory = (Join-Path $PSScriptRoot '..\..\build\qa-028-offers\consent'),
    [ValidateSet('1','1.25','1.5','1.75','2')]
    [string[]]$Scale = @('1','1.25','1.5','1.75','2')
)
$ErrorActionPreference = 'Stop'
$build = [IO.Path]::GetFullPath($BuildDirectory)
$temp = Join-Path $build 'tmp'
$null = New-Item -ItemType Directory -Path $temp -Force
$QtRoot = (Resolve-Path -LiteralPath $QtRoot).ProviderPath
$before = @{}
foreach ($key in 'PATH','QT_PLUGIN_PATH','QML_IMPORT_PATH','QT_SCALE_FACTOR','TMP','TEMP','TMPDIR','_CL_',
         'DOTNET_CLI_HOME','DOTNET_CLI_TELEMETRY_OPTOUT','USERPROFILE','HOME','APPDATA','LOCALAPPDATA') {
    $before[$key] = [Environment]::GetEnvironmentVariable($key)
}
try {
    $env:PATH = (Join-Path $QtRoot 'bin') + ';' + $before['PATH']
    $env:QT_PLUGIN_PATH = Join-Path $QtRoot 'plugins'
    $env:QML_IMPORT_PATH = Join-Path $QtRoot 'qml'
    $env:TEMP=$temp; $env:TMP=$temp; $env:TMPDIR=$temp
    $env:_CL_='/MP1'; $env:DOTNET_CLI_HOME=$temp; $env:DOTNET_CLI_TELEMETRY_OPTOUT='1'
    cmake -S $PSScriptRoot -B $build -G 'Visual Studio 17 2022' -A x64 "-DCMAKE_PREFIX_PATH=$QtRoot" -DCMAKE_CONFIGURATION_TYPES=Release
    if ($LASTEXITCODE) { throw 'Cannot configure consent dialog QA' }
    cmake --build $build --config Release --target padesk_consent_ui --parallel 1 -- /p:MultiProcessorCompilation=false
    if ($LASTEXITCODE) { throw 'Cannot compile consent dialog QA' }
    $env:USERPROFILE=$temp; $env:HOME=$temp; $env:APPDATA=$temp; $env:LOCALAPPDATA=$temp
    foreach ($factor in $Scale) {
        $env:QT_SCALE_FACTOR = $factor
        $log = Join-Path $build "consent-$factor.txt"
        & (Join-Path $build 'Release\padesk_consent_ui.exe') -v1 -o "$log,txt"
        $code = $LASTEXITCODE
        if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log -Encoding UTF8 }
        if ($code) { throw "Consent dialog tests failed at scale $factor ($code)" }
    }
} finally {
    foreach ($key in $before.Keys) { [Environment]::SetEnvironmentVariable($key,$before[$key]) }
}
