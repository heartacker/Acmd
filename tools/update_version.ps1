# tools/update_version.ps1
# 从 git tag 动态提取版本号并生成 resources/version.h

$ErrorActionPreference = "SilentlyContinue"

$repoRoot = Split-Path -Parent $PSScriptRoot
Set-Location $repoRoot

$tag = (git describe --tags --always 2>$null)
if (-not $tag) {
    $tag = "v1.0.0.0"
}

# 清理前缀 'v' 或其他非数字前缀
$cleanTag = $tag -replace '^[^\d]*', ''
# 分割版本段落
$parts = $cleanTag.Split('.')
$v0 = if ($parts.Length -gt 0 -and $parts[0] -match '^\d+$') { [int]$parts[0] } else { 1 }
$v1 = if ($parts.Length -gt 1 -and $parts[1] -match '^\d+$') { [int]$parts[1] } else { 0 }
$v2 = if ($parts.Length -gt 2 -and $parts[2] -match '^\d+$') { [int]$parts[2] } else { 0 }
$v3 = if ($parts.Length -gt 3 -and $parts[3] -match '^\d+$') { [int]$parts[3] } else { 0 }

$versionStr = "$v0.$v1.$v2.$v3"

$headerPath = Join-Path $repoRoot "resources\version.h"
$content = @"
#ifndef ACMD_VERSION_H
#define ACMD_VERSION_H

#define ACMD_VERSION_MAJOR $v0
#define ACMD_VERSION_MINOR $v1
#define ACMD_VERSION_BUILD $v2
#define ACMD_VERSION_REVISION $v3

#define ACMD_VERSION_STRING "$versionStr"
#define ACMD_VERSION_WIDE_STRING L"$versionStr"

#endif // ACMD_VERSION_H
"@

# 强制以 ASCII/ANSI 编码写入，确保 rc.exe 完美解析
[System.IO.File]::WriteAllText($headerPath, $content + "`r`n", [System.Text.Encoding]::ASCII)
Write-Host "[ACMD] Generated version.h for Git tag version: $versionStr"
