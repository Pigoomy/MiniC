<#
MiniC 独立词法测试兼容入口

生成、编译和运行规则统一位于 Makefile 的 test-lexer 目标。
分别检查 Debug/Release 词法行为和公共头文件的相反包含顺序。
#>
[CmdletBinding()]
param(
    [string]$MsysRoot = 'C:\msys64'
)
$ErrorActionPreference = 'Stop'
& "$PSScriptRoot\..\scripts\invoke_make.ps1" -MsysRoot $MsysRoot -Targets @('test-lexer')
