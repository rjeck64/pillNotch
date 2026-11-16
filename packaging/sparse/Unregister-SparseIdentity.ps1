$pkg = Get-AppxPackage -Name "PillNotch.NativeCompanion" -ErrorAction SilentlyContinue
if ($pkg) {
    Remove-AppxPackage -Package $pkg.PackageFullName
    Write-Host "Sparse identity PillNotch berhasil dilepas."
} else {
    Write-Host "Sparse identity PillNotch tidak terdaftar."
}
