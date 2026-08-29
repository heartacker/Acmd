param(
    [string]$TargetHeader = ""
)

$ErrorActionPreference = "SilentlyContinue"

$repoRoot = Split-Path -Parent $PSScriptRoot
Set-Location $repoRoot

# 1. 获取最近的 tag
$tag = (git describe --tags --abbrev=0 2>$null)
if (-not $tag) {
    $tag = (git describe --tags --always 2>$null)
}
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

$versionDigits = "$v0.$v1.$v2.$v3"
$versionStr = $versionDigits

# 2. 判断当前提交是否精准为 tag 点
$isExactTag = $false
$exactTag = (git describe --tags --exact-match HEAD 2>$null)
if ($LASTEXITCODE -eq 0 -and $exactTag) {
    $isExactTag = $true
} else {
    # 不是 tag 点，追加 -dev 标志
    $versionStr += "-dev"
}

# 3. 判断工作区是否为 dirty
$dirtyStatus = (git status --porcelain 2>$null)
if ($dirtyStatus) {
    # 存在未提交修改，追加 -dirty 标志
    $versionStr += "-dirty"
}

if (-not $TargetHeader) {
    $TargetHeader = Join-Path $repoRoot "obj\version.h"
}

$parentDir = Split-Path -Parent $TargetHeader
if (-not (Test-Path $parentDir)) {
    New-Item -ItemType Directory -Path $parentDir -Force | Out-Null
}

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
[System.IO.File]::WriteAllText($TargetHeader, $content + "`r`n", [System.Text.Encoding]::ASCII)
Write-Host "[ACMD] Generated version.h ($versionStr) at $TargetHeader"
