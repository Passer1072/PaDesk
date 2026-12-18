# PaDesk native interaction tests. Each case launches a disposable loopback-only PaCore.
[CmdletBinding()]
param(
    [string]$Core = $env:PADESK_TEST_CORE,
    [string]$QtRoot = (Join-Path $PSScriptRoot '..\vendor\Qt'),
    [string]$SodiumRoot = (Join-Path $PSScriptRoot '..\vendor\libsodium'),
    [ValidateSet('1', '1.25', '1.5', '1.75', '2')]
    [string[]]$Scale = @('1'),
    [string[]]$Cases = @(),
    [ValidateRange(1,5)]
    [int]$Workers = 1
)
$ErrorActionPreference = 'Stop'
if ($Workers -gt 1 -and $PSVersionTable.PSVersion.Major -lt 7) { throw 'Parallel QA runs require PowerShell 7.' }
if (@($Scale | Select-Object -Unique).Count -ne $Scale.Count) { throw 'Duplicate screen scales would overwrite log files.' }
if (!$Core) { throw 'Set PADESK_TEST_CORE or pass -Core with a local test server binary.' }
$Core = (Resolve-Path -LiteralPath $Core).ProviderPath
$QtRoot = (Resolve-Path -LiteralPath $QtRoot).ProviderPath
$SodiumRoot = (Resolve-Path -LiteralPath $SodiumRoot).ProviderPath
$build = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\build\qa'))
$before = @{}
foreach ($key in 'PATH','QT_PLUGIN_PATH','QML_IMPORT_PATH','PADESK_TEST_CORE','QT_SCALE_FACTOR') {
    $before[$key] = [Environment]::GetEnvironmentVariable($key)
}
try {
    $env:PATH = (Join-Path $QtRoot 'bin') + ';' + $before['PATH']
    $env:QT_PLUGIN_PATH = Join-Path $QtRoot 'plugins'
    $env:QML_IMPORT_PATH = Join-Path $QtRoot 'qml'
    $env:PADESK_TEST_CORE = $Core
    cmake -S $PSScriptRoot -B $build -G 'Visual Studio 17 2022' -A x64 "-DCMAKE_PREFIX_PATH=$QtRoot" "-DSODIUM_ROOT=$SodiumRoot" -DPADESK_RTC=OFF -DCMAKE_CONFIGURATION_TYPES=Release
    if ($LASTEXITCODE) { throw "Cannot configure QA project ($LASTEXITCODE)" }
    cmake --build $build --config Release --target padesk_ui_qa --parallel 3
    if ($LASTEXITCODE) { throw "Cannot build QA project ($LASTEXITCODE)" }
    $exe = Join-Path $build 'Release\padesk_ui_qa.exe'
    if ($Workers -eq 1) {
        foreach ($factor in $Scale) {
            $env:QT_SCALE_FACTOR = $factor
            $report = Join-Path $build "ui-$factor.txt"
            & $exe @Cases -v1 -o "$report,txt"
            $result = $LASTEXITCODE
            if (Test-Path -LiteralPath $report) { Get-Content -LiteralPath $report -Encoding UTF8 }
            if ($result) { throw "Interaction tests failed at QT_SCALE_FACTOR=$factor ($result)" }
        }
    } else {
        # Child environment and evidence directory are per DPR. Parallel
        # runspaces changing process-wide QT_SCALE_FACTOR would race here.
        for ($index = 0; $index -lt $Scale.Count; $index += $Workers) {
            $batch = @()
            $failed = @()
            try {
                foreach ($factor in ($Scale | Select-Object -Skip $index -First $Workers)) {
                    $report = Join-Path $build "ui-$factor.txt"
                    $start = [Diagnostics.ProcessStartInfo]::new($exe)
                    $start.WorkingDirectory = $build
                    $start.UseShellExecute = $false
                    $start.CreateNoWindow = $true
                    $start.Environment['QT_SCALE_FACTOR'] = $factor
                    foreach ($arg in ($Cases + @('-v1','-o',"$report,txt"))) { $start.ArgumentList.Add($arg) }
                    $process = [Diagnostics.Process]::Start($start)
                    $batch += [pscustomobject]@{ Process = $process; Label = $factor; Log = $report }
                }
            } finally {
                foreach ($run in $batch) {
                    $run.Process.WaitForExit()
                    if ($run.Process.ExitCode -or !(Test-Path -LiteralPath $run.Log)) { $failed += $run.Label }
                    $run.Process.Dispose()
                    Write-Output "QT_SCALE_FACTOR=$($run.Label)"
                    if (Test-Path -LiteralPath $run.Log) { Get-Content -LiteralPath $run.Log -Encoding UTF8 }
                }
            }
            if ($failed) { throw "Interaction tests failed at QT_SCALE_FACTOR=$($failed -join ', ')" }
        }
    }
} finally {
    foreach ($key in $before.Keys) { [Environment]::SetEnvironmentVariable($key, $before[$key]) }
}
