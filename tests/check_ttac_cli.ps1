<#
MiniC TTAC 与局部优化 CLI 集成检查（Windows PowerShell）

验证 --dump-ttac、--opt / -O1 / -O0 / --opt=LIST、--opt-stats、--ports 联动及退出码。
#>
[CmdletBinding()]
param([Parameter(Mandatory)][string]$CliPath)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$projectRoot = Split-Path -Parent $PSScriptRoot

function Invoke-Source {
    param([string]$Source, [string[]]$Options = @(), [int]$Expected = 0)
    $output = $Source | & $script:cli @Options - 2>&1 | Out-String
    if ($LASTEXITCODE -ne $Expected) {
        throw "CLI 预期退出码 $Expected，实际 $LASTEXITCODE；源程序：$Source；输出：$output"
    }
    return $output
}

Push-Location -LiteralPath $projectRoot
try {
    $script:cli = (Resolve-Path -LiteralPath $CliPath).Path

    $ttac = Invoke-Source 'int g; int inc(short x){return x + 1;} void main(void){g = inc(5);}' @('--dump-ttac')
    foreach ($fragment in @('module minic', 'global @g : i32, zero', 'define func @inc(%arg.x:i16) -> i32',
                           'store.i16 %arg.x:i16, &x:addr<i16>', 'sext.i16.i32', 'trunc.i32.i16 5:i32',
                           'param.1 i16', 'call.i32 @inc, argc=1', 'retvoid')) {
        if ($ttac -notmatch [regex]::Escape($fragment)) {
            throw "规范化 TTAC 输出缺少片段：$fragment`n实际输出：$ttac"
        }
    }

    $optOut = Invoke-Source 'void main(void){int x; x = (2 + 3) * 8; $0xfffffc60 = x;}' @('--dump-ttac', '--opt', '--opt-stats')
    if ($optOut -notmatch '; ttac-opt:' -or $optOut -notmatch '40:i32' -or $optOut -notmatch 'volatile_store16 -928:i32, 40:i32') {
        throw "TTAC 全量优化或十进制补码地址输出不符：`n$optOut"
    }
    if ($optOut -match '0x') {
        throw "TTAC 输出中出现了非法十六进制字面量：`n$optOut"
    }

    $portOut = Invoke-Source 'void main(void){$LED_LOW = $SW_LOW;}' @('--ports=docs/ports_minisys_rv.txt', '--dump-ttac', '--opt')
    if ($portOut -notmatch 'volatile_load16 -912:i32' -or $portOut -notmatch 'volatile_store16 -928:i32') {
        throw "Minisys-RV 冻结端口目录 TTAC 降级输出不符：`n$portOut"
    }

    $null = Invoke-Source 'void main(void){}' @('--opt=mem-forward,const-fold,copy-prop,cse,dce') 0
    $null = Invoke-Source 'void main(void){}' @('--opt=unknown-pass') 2
    $null = Invoke-Source 'void main(void){}' @('--check-syntax', '--dump-ttac') 2
    $null = Invoke-Source 'void main(void){}' @('--dump-ast', '--opt') 2
    $null = Invoke-Source 'int only_global;' @('--dump-ttac') 1

    $demoOut = & $script:cli --dump-ttac --opt examples/semantic_demo.mc | Out-String
    if ($LASTEXITCODE -ne 0 -or $demoOut -notmatch 'define func @sum' -or $demoOut -notmatch 'volatile_store16') {
        throw 'semantic_demo.mc TTAC 编译优化失败'
    }

    Write-Host "TTAC 与局部优化 CLI 验证通过：$CliPath"
} finally {
    Pop-Location
}
