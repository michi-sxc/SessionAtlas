param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$OutDir = Join-Path $Root "build\msvc\$Configuration"
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$cl = Get-Command cl.exe -ErrorAction SilentlyContinue
if (-not $cl) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere) {
        $vsInstall = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($vsInstall) {
            $devCmd = Join-Path $vsInstall 'Common7\Tools\VsDevCmd.bat'
            if (Test-Path $devCmd) {
                $script = "`"$devCmd`" -arch=x64 && powershell -NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`" -Configuration $Configuration"
                cmd /c $script
                exit $LASTEXITCODE
            }
        }
    }
    throw 'cl.exe was not found. Install Visual Studio Build Tools with the C++ workload, or run this script from a Developer PowerShell.'
}

$common = @(
    '/std:c++20',
    '/EHsc',
    '/W4',
    '/permissive-',
    '/DUNICODE',
    '/D_UNICODE',
    '/DNOMINMAX',
    '/DWIN32_LEAN_AND_MEAN'
)

if ($Configuration -eq 'Release') {
    $common += @('/O2', '/DNDEBUG')
} else {
    $common += @('/Zi', '/Od')
}

$coreSources = @(
    (Join-Path $Root 'src\flp_parser.cpp'),
    (Join-Path $Root 'src\flp_repair.cpp'),
    (Join-Path $Root 'src\flp_utils.cpp'),
    (Join-Path $Root 'src\json_writer.cpp'),
    (Join-Path $Root 'src\midi_export.cpp'),
    (Join-Path $Root 'src\midi_similarity.cpp'),
    (Join-Path $Root 'src\playlist_preview.cpp'),
    (Join-Path $Root 'src\sample_similarity.cpp'),
    (Join-Path $Root 'src\score_export.cpp'),
    (Join-Path $Root 'src\text_encoding.cpp')
)

$flpSources = @(
    (Join-Path $Root 'src\main.cpp')
) + $coreSources

$flpRepairSources = @(
    (Join-Path $Root 'src\flp_repair_cli.cpp')
) + $coreSources

$midiExportSources = @(
    (Join-Path $Root 'src\midi_export_cli.cpp')
) + $coreSources

$midiSimilarityProbeSources = @(
    (Join-Path $Root 'src\midi_similarity_probe.cpp')
) + $coreSources

$sampleSimilarityProbeSources = @(
    (Join-Path $Root 'src\sample_similarity_probe.cpp')
) + $coreSources

$catalogSources = @(
    (Join-Path $Root 'src\catalog_probe.cpp'),
    (Join-Path $Root 'src\catalog_actions.cpp'),
    (Join-Path $Root 'src\catalog_builder.cpp'),
    (Join-Path $Root 'src\catalog_service.cpp'),
    (Join-Path $Root 'src\catalog_schema.cpp'),
    (Join-Path $Root 'src\sqlite_store.cpp')
) + $coreSources

$scanSources = @(
    (Join-Path $Root 'src\catalog_scan.cpp'),
    (Join-Path $Root 'src\catalog_actions.cpp'),
    (Join-Path $Root 'src\catalog_builder.cpp'),
    (Join-Path $Root 'src\catalog_service.cpp'),
    (Join-Path $Root 'src\catalog_schema.cpp'),
    (Join-Path $Root 'src\sqlite_store.cpp')
) + $coreSources

$querySources = @(
    (Join-Path $Root 'src\catalog_query.cpp'),
    (Join-Path $Root 'src\catalog_actions.cpp'),
    (Join-Path $Root 'src\catalog_builder.cpp'),
    (Join-Path $Root 'src\catalog_service.cpp'),
    (Join-Path $Root 'src\catalog_schema.cpp'),
    (Join-Path $Root 'src\sqlite_store.cpp')
) + $coreSources

$jobProbeSources = @(
    (Join-Path $Root 'src\catalog_job_probe.cpp'),
    (Join-Path $Root 'src\catalog_actions.cpp'),
    (Join-Path $Root 'src\catalog_builder.cpp'),
    (Join-Path $Root 'src\catalog_service.cpp'),
    (Join-Path $Root 'src\catalog_schema.cpp'),
    (Join-Path $Root 'src\sqlite_store.cpp')
) + $coreSources

$perfBenchSources = @(
    (Join-Path $Root 'src\perf_bench.cpp'),
    (Join-Path $Root 'src\catalog_actions.cpp'),
    (Join-Path $Root 'src\catalog_builder.cpp'),
    (Join-Path $Root 'src\catalog_service.cpp'),
    (Join-Path $Root 'src\catalog_schema.cpp'),
    (Join-Path $Root 'src\sqlite_store.cpp')
) + $coreSources

function Convert-CompilerPath([string]$Path) {
    return $Path.Replace('\', '/')
}

function Invoke-Compiler([string]$Name, [string[]]$Sources) {
    $ObjDir = Join-Path $OutDir "obj_$Name"
    New-Item -ItemType Directory -Force -Path $ObjDir | Out-Null
    $Exe = Join-Path $OutDir "$Name.exe"
    $Rsp = Join-Path $OutDir "$Name.rsp"
    $lines = @()
    $lines += $common
    $lines += '/Fe"' + (Convert-CompilerPath $Exe) + '"'
    $lines += '/Fo"' + (Convert-CompilerPath $ObjDir) + '/"'
    foreach ($source in $Sources) {
        $lines += '"' + (Convert-CompilerPath $source) + '"'
    }
    $lines += 'Bcrypt.lib'
    $lines += 'Shell32.lib'
    $lines += 'User32.lib'
    Set-Content -LiteralPath $Rsp -Value $lines -Encoding ASCII
    & cl.exe "@$Rsp"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

Invoke-Compiler 'session_atlas_flp_probe' $flpSources
Invoke-Compiler 'session_atlas_flp_repair' $flpRepairSources
Invoke-Compiler 'session_atlas_midi_export' $midiExportSources
Invoke-Compiler 'session_atlas_midi_similarity_probe' $midiSimilarityProbeSources
Invoke-Compiler 'session_atlas_sample_similarity_probe' $sampleSimilarityProbeSources
Invoke-Compiler 'session_atlas_catalog_probe' $catalogSources
Invoke-Compiler 'session_atlas_scan' $scanSources
Invoke-Compiler 'session_atlas_query' $querySources
Invoke-Compiler 'session_atlas_job_probe' $jobProbeSources
Invoke-Compiler 'session_atlas_perf_bench' $perfBenchSources

Write-Host "Built $OutDir\session_atlas_flp_probe.exe"
Write-Host "Built $OutDir\session_atlas_flp_repair.exe"
Write-Host "Built $OutDir\session_atlas_midi_export.exe"
Write-Host "Built $OutDir\session_atlas_midi_similarity_probe.exe"
Write-Host "Built $OutDir\session_atlas_sample_similarity_probe.exe"
Write-Host "Built $OutDir\session_atlas_catalog_probe.exe"
Write-Host "Built $OutDir\session_atlas_scan.exe"
Write-Host "Built $OutDir\session_atlas_query.exe"
Write-Host "Built $OutDir\session_atlas_job_probe.exe"
Write-Host "Built $OutDir\session_atlas_perf_bench.exe"
