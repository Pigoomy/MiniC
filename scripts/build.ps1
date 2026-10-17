<#
MiniC 兼容构建入口

生成、编译和链接规则统一位于 Makefile；本脚本只转换原有参数并调用 Make。
minic_full_cli.c 仍不参与当前构建。
#>
[CmdletBinding()]
param(
    [string]$MsysRoot = 'C:\msys64',
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
    [switch]$BuildTests
)
$ErrorActionPreference = 'Stop'
$targets = @('all')
if ($BuildTests) { $targets += 'build-tests' }
& "$PSScriptRoot\invoke_make.ps1" -MsysRoot $MsysRoot -Targets $targets -MakeVariables @("CONFIG=$($Configuration.ToLowerInvariant())")
