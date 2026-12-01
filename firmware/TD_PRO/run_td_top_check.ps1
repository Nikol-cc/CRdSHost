$ErrorActionPreference = 'Stop'
$projectRoot = $PSScriptRoot
$projectRootForTd = $projectRoot.Replace('\', '/')
$tdCommand = 'D:\Anlogic\TD_6.2.1_Release_6.2.175.876\bin\td_commands_prompt.exe'

if (-not (Test-Path -LiteralPath $tdCommand)) {
    throw "Anlogic TD command line was not found at $tdCommand"
}

$commands = @(
    'import_device ph1_90.db -package PH1A90SBG484',
    "analyze -file {$projectRootForTd/SRC/rtl/crds_exp_lut.v $projectRootForTd/SRC/rtl/crds_signed_divider.v $projectRootForTd/SRC/rtl/crds_objective.v $projectRootForTd/SRC/rtl/crds_nelder_mead.v $projectRootForTd/SRC/rtl/crds_lambda_calc.v $projectRootForTd/SRC/rtl/crds_lambda_accum.v $projectRootForTd/SRC/rtl/crds_preset_rom.v $projectRootForTd/SRC/rtl/crds_fpga_top.v $projectRootForTd/SRC/rtl/crds_synthesis_top.v}",
    'elaborate -top crds_synthesis_top',
    'exit'
)

$checkDirectory = Join-Path $env:TEMP 'crds_fpga_top_td_check'
New-Item -ItemType Directory -Path $checkDirectory -Force | Out-Null
Push-Location $checkDirectory
try {
    $log = $commands | & $tdCommand 2>&1
} finally {
    Pop-Location
}

$log | Set-Content -LiteralPath (Join-Path $projectRoot 'td_top_check.log') -Encoding utf8
$log | Write-Host
if ($LASTEXITCODE -ne 0 -or ($log -match ' ERROR:') -or
    ($log -match 'Assertion failed')) {
    throw 'Anlogic TD top-level RTL check failed. See td_top_check.log.'
}
Write-Host 'Anlogic TD top-level RTL check passed.'
