<#
MiniC PowerShell 入口共用的 Make 调用封装

只定位 MSYS2 Make 并转发目标、变量；不维护第二套构建规则，也不修改系统 PATH。
#>
[CmdletBinding()]
param(
    [string]$MsysRoot = 'C:\msys64',
    [Parameter(Mandatory)][string[]]$Targets,
    [string[]]$MakeVariables = @()
)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$makePath = Join-Path $MsysRoot 'usr\bin\make.exe'
if (-not (Test-Path -LiteralPath $makePath -PathType Leaf)) {
    throw "未找到 MSYS2 Make：$makePath；请通过 -MsysRoot 指定 MSYS2 根目录。"
}
$makeArguments = @('--no-print-directory', '-C', $projectRoot, "MSYS_ROOT=$($MsysRoot.Replace('\', '/'))")
$makeArguments += $MakeVariables
$makeArguments += $Targets
& $makePath @makeArguments
if ($LASTEXITCODE -ne 0) { throw "Make 执行失败（退出码 $LASTEXITCODE）。" }
