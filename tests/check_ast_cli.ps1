<#
MiniC CLI 与 Graphviz 验证辅助

仅检查 Make 已构建的程序和 AST 测试已生成的 DOT，不生成或编译 C 文件。
Graphviz 未进入当前 PATH 时，保留原有的安装登记查找方式。
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$CliPath,
    [string]$GraphvizDotPath = ''
)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot

function Assert-ExitCode {
    param([int]$Expected, [string]$Description)
    if ($LASTEXITCODE -ne $Expected) { throw "$Description：预期退出码 $Expected，实际 $LASTEXITCODE" }
}

if ([string]::IsNullOrWhiteSpace($GraphvizDotPath)) {
    $command = Get-Command dot.exe -ErrorAction SilentlyContinue
    if ($null -ne $command) { $GraphvizDotPath = $command.Source }
    if ([string]::IsNullOrWhiteSpace($GraphvizDotPath)) {
        $registryLocations = @(
            'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*',
            'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*',
            'HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*'
        )
        foreach ($registryLocation in $registryLocations) {
            $installations = Get-ItemProperty -Path $registryLocation -ErrorAction SilentlyContinue |
                Where-Object { $_.DisplayName -match '^Graphviz' }
            foreach ($installation in $installations) {
                $directories = @()
                if ($installation.InstallLocation) { $directories += $installation.InstallLocation }
                if ($installation.DisplayIcon) { $directories += Split-Path -Parent ($installation.DisplayIcon.Trim('"') -replace ',\d+$', '') }
                foreach ($directory in $directories) {
                    $candidate = Join-Path $directory 'bin\dot.exe'
                    if (Test-Path -LiteralPath $candidate -PathType Leaf) { $GraphvizDotPath = $candidate; break }
                }
                if ($GraphvizDotPath) { break }
            }
            if ($GraphvizDotPath) { break }
        }
    }
}
if (-not $GraphvizDotPath -or -not (Test-Path -LiteralPath $GraphvizDotPath -PathType Leaf)) {
    throw '未找到 Graphviz；请通过 Make 变量 DOT 指定 dot.exe。'
}

Push-Location -LiteralPath $projectRoot
try {
    $cli = (Resolve-Path -LiteralPath $CliPath).Path
    $textOutput = & $cli --dump-ast examples/ast_demo.mc
    Assert-ExitCode 0 'CLI 文本输出'
    if (-not ($textOutput -match 'root: TranslationUnit')) { throw 'CLI 文本输出缺少 AST 根节点' }
    $dotOutput = & $cli --dump-ast-dot examples/ast_demo.mc
    Assert-ExitCode 0 'CLI DOT 输出'
    $dotOutput | & $GraphvizDotPath -Tsvg -o build/ast_tests/cli_demo.svg
    Assert-ExitCode 0 'Graphviz 解析 CLI 输出'
    'void main(void){}' | & $cli -
    Assert-ExitCode 0 'CLI 标准输入'
    'void main(void){' | & $cli -
    Assert-ExitCode 1 'CLI 非法语法退出码'
    & $cli --emit-asm examples/ast_demo.mc
    Assert-ExitCode 2 'CLI 拒绝未实现功能'
    & $cli --dump-ast --dump-ast-dot examples/ast_demo.mc
    Assert-ExitCode 2 'CLI 拒绝输出选项冲突'

    foreach ($name in @('ast_demo', 'escaping')) {
        & $GraphvizDotPath -Tsvg "build/ast_tests/$name.dot" -o "build/ast_tests/$name.svg"
        Assert-ExitCode 0 "Graphviz $name"
    }
    & $GraphvizDotPath -Tpng build/ast_tests/ast_demo.dot -o build/ast_tests/ast_demo.png
    Assert-ExitCode 0 'Graphviz PNG 预览'
    Write-Host "CLI 和 Graphviz 验证通过：$CliPath"
} finally {
    Pop-Location
}
