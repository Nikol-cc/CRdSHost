$ErrorActionPreference = 'Stop'
$projectRoot = $PSScriptRoot
$projectRootForTd = $projectRoot.Replace('\', '/')
$tdCommand = 'D:\Anlogic\TD_6.2.1_Release_6.2.175.876\bin\td_commands_prompt.exe'

if (-not (Test-Path -LiteralPath $tdCommand)) {
    throw "Anlogic TD command line was not found at $tdCommand"
}

$sourceFiles = "$projectRootForTd/SRC/rtl/crds_adc16_to_q20.v " +
    "$projectRootForTd/SRC/rtl/crds_exp_lut.v " +
    "$projectRootForTd/SRC/rtl/crds_signed_divider.v " +
    "$projectRootForTd/SRC/rtl/crds_objective.v " +
    "$projectRootForTd/SRC/rtl/crds_nelder_mead.v " +
    "$projectRootForTd/SRC/rtl/crds_lambda_calc.v " +
    "$projectRootForTd/SRC/rtl/crds_lambda_accum.v " +
    "$projectRootForTd/SRC/rtl/crds_trace_buffer.v " +
    "$projectRootForTd/SRC/rtl/crds_stream_top.v " +
    "$projectRootForTd/SRC/rtl/crds_adc16_stream_top.v"

$commands = @(
    'import_device ph1_90.db -package PH1A90SBG484',
    "analyze -file {$sourceFiles}",
    'elaborate -top crds_adc16_stream_top',
    'commit_param -step rtl',
    'optimize_rtl',
    "report_area -file {$projectRootForTd/crds_adc16_stream_top_rtl.area}",
    'commit_param -step gate',
    "optimize_gate -packarea {$projectRootForTd/crds_adc16_stream_top_gate.area}",
    "report_area -file {$projectRootForTd/crds_adc16_stream_top_gate.area}",
    'exit'
)

$checkDirectory = Join-Path $env:TEMP 'crds_adc16_stream_top_gate_check'
New-Item -ItemType Directory -Path $checkDirectory -Force | Out-Null
Push-Location $checkDirectory
try {
    $log = $commands | & $tdCommand 2>&1
} finally {
    Pop-Location
}

$log | Set-Content -LiteralPath (Join-Path $projectRoot 'td_adc16_gate_check.log') -Encoding utf8
$log | Write-Host
if ($LASTEXITCODE -ne 0 -or ($log -match ' ERROR:') -or
    ($log -match 'Assertion failed')) {
    throw 'Anlogic TD ADC16 gate synthesis failed. See td_adc16_gate_check.log.'
}
Write-Host 'Anlogic TD ADC16 gate synthesis passed.'
