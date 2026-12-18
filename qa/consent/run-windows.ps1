[CmdletBinding()]
param(
    [string]$QtRoot = (Join-Path $PSScriptRoot '..\..\vendor\Qt'),
    [ValidateSet('1','1.25','1.5','1.75','2')]
    [string[]]$Scale = @('1','1.25','1.5','1.75','2')
)
$ErrorActionPreference = 'Stop'
$build = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\build\qa\consent'))
$QtRoot = (Resolve-Path -LiteralPath $QtRoot).ProviderPath
$before = @{}
foreach ($key in 'PATH','QT_PLUGIN_PATH','QML_IMPORT_PATH','QT_SCALE_FACTOR') {
    $before[$key] = [Environment]::GetEnvironmentVariable($key)
}
try {
    $env:PATH = (Join-Path $QtRoot 'bin') + ';' + $before['PATH']
    $env:QT_PLUGIN_PATH = Join-Path $QtRoot 'plugins'
    $env:QML_IMPORT_PATH = Join-Path $QtRoot 'qml'
    cmake -S $PSScriptRoot -B $build -G 'Visual Studio 17 2022' -A x64 "-DCMAKE_PREFIX_PATH=$QtRoot" -DCMAKE_CONFIGURATION_TYPES=Release
    if ($LASTEXITCODE) { throw 'Cannot configure consent dialog QA' }
    cmake --build $build --config Release --target padesk_consent_ui --parallel 2
    if ($LASTEXITCODE) { throw 'Cannot compile consent dialog QA' }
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
