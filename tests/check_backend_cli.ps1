<#
MiniC RV32 后端、汇编器与链接器 CLI 集成检查（Windows PowerShell）
#>
[CmdletBinding()]
param([Parameter(Mandatory)][string]$CliPath)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$projectRoot = Split-Path -Parent $PSScriptRoot

Push-Location -LiteralPath $projectRoot
try {
    $cli = (Resolve-Path -LiteralPath $CliPath).Path
    $tmpDir = 'build/backend_cli_tmp'
    New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null

    $asmOut = & $cli --opt --opt-stats --emit-asm --data-base=0x100 examples/semantic_demo.mc | Out-String
    if ($LASTEXITCODE -ne 0 -or $asmOut -notmatch '\.globl main' -or $asmOut -notmatch 'sh' -or
        $asmOut -notmatch '; ttac-opt:' -or $asmOut -notmatch '; rv32-codegen:') {
        throw "独立汇编或优化统计生成失败：`n$asmOut"
    }

    $sysAsmPath = "$tmpDir/demo_sys.s"
    $binPath    = "$tmpDir/demo_sys.bin"
    $metaPath   = "$tmpDir/demo_sys.meta"
    $prgmCoe    = "$tmpDir/prgm.coe"
    $dmemCoe    = "$tmpDir/dmem.coe"

    $sysAsm = & $cli --opt --emit-system-asm examples/semantic_demo.mc | Out-String
    if ($LASTEXITCODE -ne 0 -or $sysAsm -notmatch '_trap_entry:') {
        throw '系统汇编生成失败'
    }
    Set-Content -LiteralPath $sysAsmPath -Value $sysAsm -Encoding ascii

    & $cli --assemble --rvc "--metadata=$metaPath" "--output=$binPath" $sysAsmPath
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $binPath)) {
        throw 'RV32IMC 汇编器 CLI 执行失败'
    }

    & $cli --link "--metadata=$metaPath" "--prgmip32=$prgmCoe" "--dmem32=$dmemCoe" $binPath
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $prgmCoe) -or -not (Test-Path -LiteralPath $dmemCoe)) {
        throw '链接器 CLI 执行失败'
    }

    & $cli --opt --emit-coe "--prgmip32=$tmpDir/one_prgm.coe" "--dmem32=$tmpDir/one_dmem.coe" examples/semantic_demo.mc
    if ($LASTEXITCODE -ne 0) {
        throw '一站式 --emit-coe 执行失败'
    }

    Remove-Item -Recurse -Force -LiteralPath $tmpDir
    Write-Host "RV32 后端、汇编器与链接器 CLI 验证通过：$CliPath"
} finally {
    Pop-Location
}
