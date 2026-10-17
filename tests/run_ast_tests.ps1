<#
MiniC AST 端到端验证兼容入口

实际依赖和测试顺序由 Makefile 的 test 目标管理，包括 Debug/Release AST、
词法回归、CLI 和 Graphviz。本脚本只保留原有参数与调用方式。
#>
[CmdletBinding()]
param(
    [string]$MsysRoot = 'C:\msys64',
    [string]$GraphvizDotPath = ''
)
$ErrorActionPreference = 'Stop'
& "$PSScriptRoot\..\scripts\invoke_make.ps1" -MsysRoot $MsysRoot -Targets @('test') -MakeVariables @("DOT=$($GraphvizDotPath.Replace('\', '/'))")
