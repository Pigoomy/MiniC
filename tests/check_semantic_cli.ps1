<#
MiniC 静态语义 CLI 集成检查

检查默认阶段、显式语法模式、旁表输出、端口配置与退出码；不重复编译。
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
    $null = Invoke-Source 'void main(void){}'
    $null = Invoke-Source 'int x;' @('--check-syntax')
    $output = Invoke-Source 'int x;' @() 1
    if ($output -notmatch 'SS-FUNC-02') { throw '默认模式未检查 main 入口' }
    $output = Invoke-Source 'void main(void){if(0){missing=1;break;}return 1;}' @() 1
    foreach ($rule in @('SS-NAME-01', 'SS-STMT-03', 'SS-STMT-04')) {
        if ($output -notmatch $rule) { throw "缺少不可达代码诊断：$rule" }
    }
    $output = Invoke-Source 'int x;' @('--dump-ast')
    if ($output -notmatch 'TranslationUnit') { throw 'AST 输出不应强制要求语义合法' }
    $null = Invoke-Source 'int x;' @('--check-semantics', '--dump-ast') 1
    $output = Invoke-Source 'int x;' @('--dump-symbols')
    if ($output -notmatch 'object x') { throw '名称阶段符号输出错误' }
    $null = Invoke-Source 'int x;' @('--check-semantics', '--dump-symbols') 1
    $output = Invoke-Source 'void main(void){int x;x=1;}' @('--dump-bindings')
    if ($output -notmatch 'NameExpr.*-> s1 x') { throw '缺少名称使用点绑定' }
    $output = Invoke-Source 'void main(void){short s;int x;x=s;s=x;}' @('--dump-types')
    foreach ($conversion in @('sext.i16.i32', 'trunc.i32.i16', 'read.i32')) {
        if ($output -notmatch [regex]::Escape($conversion)) { throw "缺少转换：$conversion" }
    }
    $output = Invoke-Source 'int f(void){while(1){}} void main(void){}' @('--dump-flow')
    if ($output -notmatch 'FunctionDef fallthrough=no' -or $output -notmatch 'implicit-retvoid=yes') {
        throw '函数流摘要错误'
    }
    $options = @('--ports=examples/ports_demo.txt')
    $null = Invoke-Source 'void main(void){$EXAMPLE_OUTPUT=$EXAMPLE_INPUT;}' $options
    $output = Invoke-Source 'void main(void){$EXAMPLE_INPUT=1;}' $options 1
    if ($output -notmatch 'SS-MMIO-03') { throw '未检查配置端口写权限' }
    $output = Invoke-Source 'int EXAMPLE_INPUT;void main(void){}' $options 1
    if ($output -notmatch 'SS-NAME-04') { throw '未检查配置端口保留名' }
    $null = Invoke-Source 'void main(void){$EXAMPLE_INPUT;}' @() 1
    $null = Invoke-Source 'void main(void){}' @('--ports=build/nonexistent-semantic-ports.txt') 2
    $null = Invoke-Source 'void main(void){}' @('--ports=') 2
    $null = Invoke-Source 'void main(void){}' @('--check-syntax', '--dump-types') 2
    $null = Invoke-Source 'void main(void){}' @('--check-syntax', '--check-semantics') 2
    $null = Invoke-Source 'void main(void){}' @('--dump-types', '--dump-flow') 2
    & $script:cli --check-semantics examples/semantic_demo.mc
    if ($LASTEXITCODE -ne 0) { throw '静态语义示例未通过' }
    Write-Host "静态语义 CLI 验证通过：$CliPath"
} finally {
    Pop-Location
}
