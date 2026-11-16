@echo off
setlocal EnableExtensions
title PillNotch - Live Reload ^(Hot Reload^)

echo ====================================================
echo Menjalankan PillNotch dengan .NET Hot Reload...
echo Setiap kali Anda edit file XAML / C# lalu Save ^(Ctrl+S^),
echo perubahannya akan langsung tampil tanpa perlu build ulang!
echo ====================================================
echo.

set "DOTNET_WATCH_RESTART_ON_RUDE_EDIT=true"
set "DOTNET_CMD=%LOCALAPPDATA%\Microsoft\dotnet\dotnet.exe"
if not exist "%DOTNET_CMD%" set "DOTNET_CMD=dotnet"

if /I "%~1"=="release" (
    call :ensure_unlocked
    echo Menjalankan PillNotch dalam mode Release ^(hemat RAM & tanpa Hot Reload^)...
    "%DOTNET_CMD%" run -c Release --project "%~dp0PillNotch.csproj"
    goto :eof
)

:start_watch
call :ensure_unlocked
del /Q "%~dp0*_wpftmp.csproj" >nul 2>&1

"%DOTNET_CMD%" watch --no-hot-reload --project "%~dp0PillNotch.csproj" -- --project "%~dp0PillNotch.csproj"
set "WATCH_EXIT=%ERRORLEVEL%"

echo.
if not "%WATCH_EXIT%"=="0" (
    echo [PillNotch] dotnet watch berhenti dengan kode %WATCH_EXIT%.
    echo Tekan [R] untuk membersihkan lock dan menjalankan ulang, atau [K] untuk keluar.
    choice /C RK /N /M "Pilih [R/K]: "
    if errorlevel 2 goto :eof
    echo.
    goto :start_watch
)

goto :eof

:ensure_unlocked
tasklist /FI "IMAGENAME eq PillNotch.exe" 2>nul | find /I "PillNotch.exe" >nul
if errorlevel 1 goto :eof

echo Membersihkan proses PillNotch.exe lama agar file tidak terkunci...
taskkill /F /IM PillNotch.exe >nul 2>&1

for /L %%i in (1,1,8) do (
    tasklist /FI "IMAGENAME eq PillNotch.exe" 2>nul | find /I "PillNotch.exe" >nul
    if errorlevel 1 goto :eof
    ping -n 2 127.0.0.1 >nul
)

:still_locked
tasklist /FI "IMAGENAME eq PillNotch.exe" 2>nul | find /I "PillNotch.exe" >nul
if errorlevel 1 goto :eof

echo.
echo [PERINGATAN] PillNotch.exe masih berjalan ^(kemungkinan sebagai Administrator^) dan mengunci build.
echo Tutup dulu PillNotch dari ikon Tray -^> Keluar, lalu tekan tombol apa saja untuk melanjutkan...
pause >nul
taskkill /F /IM PillNotch.exe >nul 2>&1
goto :still_locked
