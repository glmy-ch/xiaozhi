<#
    regen_font.ps1
    --------------
    重新生成中文字库子集 main/display/font_ui_16_4.c

    流程：
      1. 扫描 main/ 下所有 .c/.h（不含生成物本身），收集用到的非 ASCII 字符；
      2. 用 TTF 的 cmap 过滤掉字库里没有的码点；
      3. lv_font_conv 生成 16px / 4bpp / 不压缩 的 LVGL 字体文件。

    要点：必须带 --no-compress。默认的压缩点阵格式（.bitmap_format = 1）
    需要 CONFIG_LV_USE_FONT_COMPRESSED，本项目没开，否则屏幕上一个字都没有。

    用法： powershell -ExecutionPolicy Bypass -File tools\regen_font.ps1
#>

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$outC  = Join-Path $root 'main\display\font_ui_16_4.c'
$ttf   = Join-Path $root 'managed_components\78__xiaozhi-fonts\ttf\puhui-common.ttf'
$lvfc  = Join-Path $env:TEMP 'lvfc'

foreach ($p in @($ttf, (Join-Path $root 'main'))) {
    if (-not (Test-Path $p)) { throw "找不到 $p —— 先执行 idf.py reconfigure，或在项目根目录运行" }
}

if (-not (Get-Command node -ErrorAction SilentlyContinue)) { throw '需要 Node.js（https://nodejs.org）' }

# 1) 准备 lv_font_conv
$lvconv = Join-Path $lvfc 'node_modules\lv_font_conv\lv_font_conv.js'
if (-not (Test-Path $lvconv)) {
    Write-Host '[*] 首次运行：安装 lv_font_conv 到 ' $lvfc
    New-Item -ItemType Directory -Force -Path $lvfc | Out-Null
    Push-Location $lvfc
    npm install lv_font_conv --no-audit --no-fund | Out-Host
    Pop-Location
}

# 2) 收集源码里用到的字符
$files = Get-ChildItem -Path (Join-Path $root 'main') -Recurse -Include *.c,*.h |
         Where-Object { $_.Name -ne 'font_ui_16_4.c' }

$cps = New-Object 'System.Collections.Generic.HashSet[int]'
for ($c = 0x20; $c -le 0x7e; $c++) { [void]$cps.Add($c) }   # 可打印 ASCII

# 只扫字符串字面量（"..."），跳过注释里的中文，避免字库被注释文字撑大
$rxString = [regex]'"((?:[^"\\\r\n]|\\.)*)"'

foreach ($f in $files) {
    $text = [System.IO.File]::ReadAllText($f.FullName)
    foreach ($m in $rxString.Matches($text)) {
        foreach ($ch in $m.Groups[1].Value.ToCharArray()) {
            $cp = [int][char]$ch
            if ($cp -gt 0x7e -and -not ($cp -ge 0xd800 -and $cp -le 0xdfff)) { [void]$cps.Add($cp) }
        }
    }
}

# 常用中文标点（文案里可能临时用到）
foreach ($ch in '，。！？、：；“”‘’（）《》【】…—·℃±×÷'.ToCharArray()) {
    [void]$cps.Add([int]$ch)
}

$cpFile = Join-Path $env:TEMP 'xiaozhi_font_cps.json'
[System.IO.File]::WriteAllText($cpFile, (ConvertTo-Json @($cps) -Compress), (New-Object System.Text.UTF8Encoding($false)))
Write-Host "[*] 源码字符共 $($cps.Count) 个（含 ASCII）"

# 3) 按 TTF 实际 cmap 过滤 + 生成 -r 规格
$env:LVFC_DIR = $lvfc
$env:TTF_PATH = $ttf
$env:CP_FILE  = $cpFile
$ranges = & node (Join-Path $PSScriptRoot 'gen_ranges.js')
if ($LASTEXITCODE -ne 0 -or [string]::IsNullOrWhiteSpace($ranges)) { throw '码点过滤失败，看上面的报错' }
Write-Host "[*] 字库可提供的码点范围：$($ranges.Substring(0, [Math]::Min(120, $ranges.Length)))..."

# 4) 生成字体
& node $lvconv `
    --font $ttf `
    -r $ranges `
    --size 16 `
    --bpp 4 `
    --no-compress `
    --format lvgl `
    --lv-font-name font_ui_16_4 `
    -o $outC
if ($LASTEXITCODE -ne 0) { throw 'lv_font_conv 生成失败' }

$size = (Get-Item $outC).Length
Write-Host ""
Write-Host "[+] 已生成 $outC ($([Math]::Round($size/1KB,1)) KB)" -ForegroundColor Green
Write-Host "[+] 检查文件里应含 .bitmap_format = 0 （不压缩）" -ForegroundColor Green
Write-Host "    接着执行： idf.py build"
