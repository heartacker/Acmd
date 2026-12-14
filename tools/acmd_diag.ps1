# acmd_diag.ps1 — 在出问题的电脑上,普通 PowerShell 窗口直接运行(无需管理员)
# 只读取信息 + 做一次管道实测,不改任何配置。把全部输出发回来即可。
$ErrorActionPreference = 'SilentlyContinue'
$r = @()
$r += '=== 1. 账户与权限 ==='
$r += 'user: ' + (whoami)
$g = whoami /groups | Select-String 'S-1-5-32-544'
if ($g) { $r += 'Administrators: ' + (($g -join ' ') -replace '\s+', ' ') } else { $r += 'Administrators: 不在管理员组' }
$r += ((whoami /groups | Select-String 'Mandatory Label') -join ' ')
$r += ''
$r += '=== 2. 已安装二进制版本(新=0.0.3.0-dirty, 旧=0.0.2.0-*) ==='
foreach ($f in 'C:\Program Files\ACMD\acmd.exe', 'C:\Program Files\APWSH\apwsh.exe', 'C:\Program Files\ABASH\abash.exe') {
    if (Test-Path $f) { $i = Get-Item $f; $r += ('{0}  {1}  {2}' -f $f, $i.LastWriteTime, $i.VersionInfo.FileVersion) }
    else { $r += "$f  不存在" }
}
$r += ''
$r += '=== 3. 服务状态与二进制路径 ==='
foreach ($s in 'ACMDService', 'APWSHService', 'ABASHService') {
    $q = (sc.exe qc $s | Select-String 'BINARY_PATH_NAME') -replace '\s+', ' '
    $st = (sc.exe query $s | Select-String 'STATE') -replace '\s+', ' '
    $r += "$s | $st | $q"
}
$r += ''
$r += '=== 4. 终端与 shell 可用性(用户上下文) ==='
$r += 'wt 别名: ' + (Test-Path "$env:LOCALAPPDATA\Microsoft\WindowsApps\wt.exe")
$r += 'wt PATH: ' + ((Get-Command wt.exe -ErrorAction SilentlyContinue).Source)
$r += 'Terminal 包: ' + ((Get-AppxPackage -Name '*WindowsTerminal*' -ErrorAction SilentlyContinue | Select-Object -First 1 | ForEach-Object { $_.Name + ' ' + $_.Version }))
$r += 'git bash: ' + (Test-Path 'C:\Program Files\Git\bin\bash.exe')
$r += 'bash PATH: ' + ((Get-Command bash.exe -ErrorAction SilentlyContinue).Source)
$r += 'pwsh: ' + ((Get-Command pwsh.exe -ErrorAction SilentlyContinue).Source)
$r += ''
   $r += '=== 5. 管道路径实测(正常=不弹UAC直接出结果) ==='
   $out = "$env:TEMP\acmd_diag_out.txt"
   Remove-Item $out -ErrorAction SilentlyContinue
    if (Test-Path 'C:\Program Files\ACMD\acmd.exe') {
        # 重定向放在 acmd 参数内部:由提权 cmd 自己写文件(pwsh 的 > 会截获 GUI 进程空输出)
        & 'C:\Program Files\ACMD\acmd.exe' '/c' ('whoami > ' + $out)
        Start-Sleep -Seconds 12
        if (Test-Path $out) {
            $c = Get-Content $out -Raw
            if ($c) { $r += '管道成功: ' + $c.Trim() } else { $r += '标记文件存在但为空(异常)' }
        } else {
            $r += '管道失败:无标记文件。若刚才弹了UAC/密码框 → 走了runas回退;若什么都没发生 → 服务异常'
        }
    } else {
        $r += 'C:\Program Files\ACMD\acmd.exe 不存在,跳过实测'
    }
$r += ''
$r += '=== 6. UAC 策略(2=确认弹窗,1=凭据框,0=静默) ==='
   $sys = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System'
   $r += 'EnableLUA = ' + $sys.EnableLUA + '   ConsentPromptBehaviorAdmin = ' + $sys.ConsentPromptBehaviorAdmin + '   PromptOnSecureDesktop = ' + $sys.PromptOnSecureDesktop
    $r += 'ConsentPromptBehaviorUser = ' + $sys.ConsentPromptBehaviorUser
    $r += ''
    $r += '=== 7. 服务日志(最近 30 行) ==='
    $log = 'C:\ProgramData\ACMD\service.log'
    if (Test-Path $log) {
        $r += (Get-Content $log -Tail 30)
    } else {
        $r += 'service.log 不存在(服务未产生日志,可能服务二进制不是带日志的版本或从未收到请求)'
    }
    $txt = $r -join "`n"
$txt | Set-Content "$env:TEMP\acmd_diag.txt" -Encoding UTF8
Write-Host $txt
Write-Host ''
Write-Host ('完整报告已存: ' + "$env:TEMP\acmd_diag.txt")
