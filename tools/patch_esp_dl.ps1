<#
    patch_esp_dl.ps1
    ----------------
    esp-sr 2.6.x 依赖的 esp-dl 3.3.13 使用了 IDF 5.4+ 才有的 MALLOC_CAP_SIMD，
    在 ESP-IDF 5.3.x 下会编译失败：

        error: 'MALLOC_CAP_SIMD' was not declared in this scope

    本脚本给 esp-dl 的两处源码补上兼容宏（未定义时退化为 0）。
    managed_components/ 被重新解压（删目录、换组件版本）后需要重新执行。

    用法： powershell -ExecutionPolicy Bypass -File tools\patch_esp_dl.ps1
#>

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$espDl = Join-Path $root 'managed_components\espressif__esp-dl'
if (-not (Test-Path $espDl)) {
    Write-Host "[!] 找不到 $espDl —— 先执行一次 idf.py reconfigure 把组件拉下来" -ForegroundColor Yellow
    exit 1
}

$targets = @(
    @{ Path = Join-Path $espDl 'dl\tool\src\dl_tool.cpp';             Anchor = '#include "soc/soc_caps.h"' },
    @{ Path = Join-Path $espDl 'vision\image\dl_image_process.cpp';   Anchor = '#include "esp_log.h"' }
)

$snippet = @'
/* IDF < 5.4 没有 MALLOC_CAP_SIMD（ESP32-P4 SIMD 专用），退化为 0 */
#ifndef MALLOC_CAP_SIMD
#define MALLOC_CAP_SIMD (0)
#endif
'@

$patched = 0
foreach ($t in $targets) {
    if (-not (Test-Path $t.Path)) { Write-Host "[!] 跳过（不存在）：$($t.Path)" -ForegroundColor Yellow; continue }
    $text = [System.IO.File]::ReadAllText($t.Path)
    if ($text -match 'MALLOC_CAP_SIMD\s*\(0\)') { Write-Host "[=] 已打过补丁：$($t.Path)"; continue }

    $anchor = $t.Anchor
    $idx = $text.IndexOf($anchor)
    if ($idx -lt 0) { Write-Host "[!] 找不到锚点 $anchor：$($t.Path)" -ForegroundColor Yellow; continue }

    $insertAt = $text.IndexOf("`n", $idx) + 1
    $new = $text.Insert($insertAt, $snippet + "`n")
    [System.IO.File]::WriteAllText($t.Path, $new, (New-Object System.Text.UTF8Encoding($false)))
    Write-Host "[+] 已补丁：$($t.Path)" -ForegroundColor Green
    $patched++
}

Write-Host ""
if ($patched -gt 0) { Write-Host "完成，共修改 $patched 个文件。现在可以 idf.py build" -ForegroundColor Green }
else { Write-Host "没有需要修改的文件（可能已经打过补丁）。" }
