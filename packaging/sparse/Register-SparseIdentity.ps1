param(
    [string]$ExeDir = (Join-Path $PSScriptRoot "..\..\build\Release")
)

$ErrorActionPreference = "Stop"
$resolvedExeDir = (Resolve-Path $ExeDir).Path
$exePath = Join-Path $resolvedExeDir "PillNotch.exe"
if (!(Test-Path $exePath)) {
    throw "PillNotch.exe tidak ditemukan di: $resolvedExeDir. Build terlebih dahulu."
}

$assetsDir = Join-Path $PSScriptRoot "Assets"
if (!(Test-Path $assetsDir)) { New-Item -ItemType Directory -Path $assetsDir | Out-Null }

# Generate minimal crisp PNG icons from Assets\app.ico if missing
Add-Type -AssemblyName System.Drawing
$icoPath = (Resolve-Path (Join-Path $PSScriptRoot "..\..\Assets\app.ico")).Path
$ico = New-Object System.Drawing.Icon($icoPath, 128, 128)
$srcBmp = $ico.ToBitmap()

foreach ($spec in @(
    @{ Name = "StoreLogo.png"; Size = 50 },
    @{ Name = "Square44x44Logo.png"; Size = 44 },
    @{ Name = "Square150x150Logo.png"; Size = 150 }
)) {
    $outFile = Join-Path $assetsDir $spec.Name
    if (!(Test-Path $outFile)) {
        $bmp = New-Object System.Drawing.Bitmap($spec.Size, $spec.Size)
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
        $g.Clear([System.Drawing.Color]::Black)
        $pad = [int]($spec.Size * 0.14)
        $g.DrawImage($srcBmp, $pad, $pad, $spec.Size - $pad * 2, $spec.Size - $pad * 2)
        $bmp.Save($outFile, [System.Drawing.Imaging.ImageFormat]::Png)
        $g.Dispose()
        $bmp.Dispose()
    }
}
$srcBmp.Dispose()
$ico.Dispose()

$manifestPath = Join-Path $PSScriptRoot "AppxManifest.xml"

Write-Host "Mendaftarkan Sparse MSIX Identity untuk PillNotch..."
try {
    Add-AppxPackage -Register $manifestPath -ExternalLocation $resolvedExeDir
    Write-Host "Berhasil! Sekarang sinkronisasi Hapus Notifikasi Windows Action Center aktif."
    Write-Host "Catatan: Restart PillNotch.exe agar Windows memuat Package Identity yang baru."
} catch {
    Write-Warning "Registrasi langsung gagal (pastikan Developer Mode aktif atau jalankan sebagai MSIX bertanda tangan): $($_.Exception.Message)"
    exit 1
}
