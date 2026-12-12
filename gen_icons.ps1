# 生成三个形态主题图标(多尺寸 ICO:256/48/32/16,256 用 PNG 压缩)
Add-Type -AssemblyName System.Drawing

function New-FlavorPng([int]$size, [string]$bgHex, [string]$fgHex, [string]$text, [string]$accentHex) {
    $bmp = New-Object System.Drawing.Bitmap($size, $size)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'
    $g.TextRenderingHint = 'AntiAliasGridFit'
    try {
        # 圆角背景
        $bg = [System.Drawing.ColorTranslator]::FromHtml($bgHex)
        $brush = New-Object System.Drawing.SolidBrush($bg)
        $r = [int]($size * 0.18)
        $path = New-Object System.Drawing.Drawing2D.GraphicsPath
        $path.AddArc(0, 0, $r, $r, 180, 90)
        $path.AddArc($size - $r, 0, $r, $r, 270, 90)
        $path.AddArc($size - $r, $size - $r, $r, $r, 0, 90)
        $path.AddArc(0, $size - $r, $r, $r, 90, 90)
        $path.CloseFigure()
        $g.FillPath($brush, $path)

        # 顶部装饰条(accent 色,像终端标题栏)
        $accent = [System.Drawing.ColorTranslator]::FromHtml($accentHex)
        $aBrush = New-Object System.Drawing.SolidBrush($accent)
        $barPath = New-Object System.Drawing.Drawing2D.GraphicsPath
        $barH = [int]($size * 0.14)
        $barPath.AddArc(0, 0, $r, $r, 180, 90)
        $barPath.AddArc($size - $r, 0, $r, $r, 270, 90)
        $barPath.AddLine($size, $barH, 0, $barH)
        $barPath.CloseFigure()
        $g.FillPath($aBrush, $barPath)
        # 标题栏三个圆点
        $dotR = [Math]::Max(1, [int]($size * 0.028))
        foreach ($i in 0..2) {
            $dx = [int]($size * (0.08 + $i * 0.075))
            $dy = [int]($barH / 2)
            $g.FillEllipse([System.Drawing.Brushes]::White, ($dx - $dotR), ($dy - $dotR), ($dotR * 2), ($dotR * 2))
        }

        # 提示符文字(下半区)
        $fg = [System.Drawing.ColorTranslator]::FromHtml($fgHex)
        $font = New-Object System.Drawing.Font('Consolas', [float]($size * 0.30), [System.Drawing.FontStyle]::Bold, [System.Drawing.GraphicsUnit]::Pixel)
        $fBrush = New-Object System.Drawing.SolidBrush($fg)
        $fmt = New-Object System.Drawing.StringFormat
        $fmt.Alignment = 'Center'
        $fmt.LineAlignment = 'Center'
        $rect = New-Object System.Drawing.RectangleF(0, ($size * 0.42), $size, ($size * 0.5))
        $g.DrawString($text, $font, $fBrush, $rect, $fmt)
    } finally { $g.Dispose() }
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    return ,$ms.ToArray()
}

function New-MultiIco([string]$path, [string]$bgHex, [string]$fgHex, [string]$text, [string]$accentHex) {
    $sizes = @(256, 48, 32, 16)
    $pngs = @()
    foreach ($s in $sizes) { $pngs += ,(New-FlavorPng $s $bgHex $fgHex $text $accentHex) }

    $ms = New-Object System.IO.MemoryStream
    $bw = New-Object System.IO.BinaryWriter($ms)
    # ICONDIR
    $bw.Write([UInt16]0); $bw.Write([UInt16]1); $bw.Write([UInt16]$sizes.Count)
    # 目录
    $offset = 6 + 16 * $sizes.Count
    for ($i = 0; $i -lt $sizes.Count; $i++) {
        $s = $sizes[$i]; $len = $pngs[$i].Length
        $bw.Write([byte]($(if ($s -ge 256) { 0 } else { $s })))          # width
        $bw.Write([byte]($(if ($s -ge 256) { 0 } else { $s })))          # height
        $bw.Write([byte]0)      # colors
        $bw.Write([byte]0)      # reserved
        $bw.Write([UInt16]1)    # planes
        $bw.Write([UInt16]32)   # bitcount
        $bw.Write([UInt32]$len)
        $bw.Write([UInt32]$offset)
        $offset += $len
    }
    foreach ($p in $pngs) { $bw.Write($p) }
    $bw.Flush()
    [IO.File]::WriteAllBytes($path, $ms.ToArray())
    $bw.Dispose()
    "$path → $([Math]::Round((Get-Item $path).Length / 1KB)) KB"
}

$res = 'D:\Users\heart\Source\Repos\windhawk\Acmd\resources'
New-MultiIco "$res\flavor-cmd.ico"  '#0C0C0C' '#FFFFFF' 'C:\' '#3A3A3A'   # CMD:黑底白字
New-MultiIco "$res\flavor-pwsh.ico" '#012456' '#FFFFFF' 'PS>' '#2E5E9E'   # PowerShell:深蓝底
New-MultiIco "$res\flavor-bash.ico" '#2B2B2B' '#4EAA25' '$_'  '#3D3D3D'   # Bash:暗底绿字
