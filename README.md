# PillNotch — Dynamic Island / Notch Ringan untuk Windows 10/11 (Native C++20)

Aplikasi desktop ultra-ringan berbasis **Native C++20 + Win32 + Direct2D / DirectWrite** (~7–8 MB Private RAM saat idle) yang menghadirkan Dynamic Island / notch interaktif di bagian atas layar Windows 10/11 tanpa runtime .NET atau WebView.

## Fitur Utama

1. **Musik & Lirik (`TabMusic`)**
   - Kontrol media terintegrasi dengan Windows SMTC (`GlobalSystemMediaTransportControlsSessionManager`) untuk Spotify, browser, VLC, dll. (album art, play/pause, previous/next, scrubber seek bar).
   - Kolom lirik tersinkronisasi yang muncul otomatis hanya saat lirik ditemukan (tetap mendukung tombol toggle manual dan muat ulang saat hover).
   - Klik baris lirik untuk melompat ke timestamp terkait, serta fallback otomatis ke tampilan awal setelah media lama dijeda.

2. **Pusat Notifikasi (`TabNotifications`)**
   - Pemantauan notifikasi real-time melalui **Windows `UserNotificationListener`** (dengan dukungan Sparse MSIX Identity) dan **`wpndatabase.db`** (`winsqlite3`), plus banner *Notification Peek* anti-bentrok terhadap OSD Volume/Brightness dan notifikasi Timer selesai.
   - Mendukung pratinjau notifikasi, tandai dibaca, hapus item, dan bersihkan riwayat.

3. **To-Do List (`TabTodo`)**
   - Input quick-add inline di kapsul atas, penandaan selesai, edit inline, pembersihan tugas selesai, dan badge jumlah tugas aktif di collapsed pill (`%AppData%\PillNotch\todos.json`).

4. **Timer & Stopwatch (`TabTimer`)**
   - **Timer** dengan tampilan `HH:MM:SS` lengkap, preset cepat (`Focus 25m`, `Break 5m`, `Long 15m`), kontrol stepper **Menit (`Mnt`)** & **Detik (`Dtk`)** (`-30`, `-10`, `+10`, `+30` dtk), estimasi waktu selesai real-time, input kustom klik angka, serta pengingat selesai ke Pusat Notifikasi.
   - **Stopwatch** dengan pencatatan multi-baris lap yang dapat di-scroll.

5. **Shortcut Cepat (`TabShelf`)**
   - Dok shortcut untuk file, folder, aplikasi `.exe`, dan `.lnk`/`.url` (mendukung *drag & drop*, `+ File`, `+ Folder`, serta paste `Ctrl+V`), tersimpan di `%AppData%\PillNotch\shortcuts.json`.

6. **Catatan Cepat (`TabNotes`)**
   - Editor catatan minimalis hitam penuh dengan scrollbar tipis custom Direct2D, auto-save ke `%AppData%\PillNotch\notes.json`, indikator tersimpan + tooltip hover, Cari (`Ctrl+F`), Baru, Buka, Simpan, Word Wrap, dan Salin.

7. **Monitor Sistem (`TabSystem`)**
   - Pemantauan ringan penggunaan **CPU**, **RAM**, **GPU**, dan kecepatan **Jaringan** (upload/download & maks puncak), plus daftar proses teratas.

8. **OSD Sistem Windows, Smart Auto-Hide & Settings**
   - *Takeover* OSD **Volume / Mute**, **Brightness**, **Lock Key**, dan **Power**, serta mode **Smart Auto-Hide** dengan lensa atas animasi dua mata mengintip/berkedip, aturan per-aplikasi, **Global Hotkey** (default `Ctrl+Alt+N`), ikon **System Tray**, dan jendela **Settings** native Win32/Direct2D.

## Prasyarat Build

- **Windows 10 / Windows 11** (Windows SDK `10.0.19041.0`+)
- **Visual Studio 2022 / Build Tools** (MSVC C++20)
- **CMake 3.24+** & **Ninja** (sudah dibundel oleh Visual Studio Build Tools)

## Struktur Proyek

```text
pillNotch/
├── Assets/
│   └── app.ico                   # Ikon aplikasi (resources.rc & sparse identity)
├── packaging/
│   └── sparse/                   # AppxManifest & skrip PowerShell Sparse MSIX Identity
├── src/
│   ├── main.cpp                  # Entry point Win32 + single-instance & --mem-probe
│   ├── resources.rc              # Resource ikon & manifest Win32
│   ├── config/                   # NotchSettings (.hpp/.cpp)
│   ├── core/                     # JsonLite parser/serializer (.hpp/.cpp)
│   ├── services/                 # HardwareMonitor, MediaControl, Lyrics, Notif, OSD, Tray, Persistence, Win32Helper
│   └── ui/                       # D2DRenderer, VectorIcons, OwnedTextPopup, NotchWindow, NotchTabs, SettingsWindow
├── app.manifest                  # Application manifest Windows 10/11
├── build_native.bat              # Skrip konfigurasi & build Release/Debug (CMake + Ninja)
├── CMakeLists.txt                # Definisi target executable PillNotch (C++20)
├── .gitignore
└── README.md
```

## Cara Build & Menjalankan

Jalankan build `Release`:

```bat
build_native.bat Release
```

Lalu jalankan aplikasi hasil build:

```bat
build\Release\PillNotch.exe
```

*(Opsional)* Untuk mengaktifkan sinkronisasi hapus notifikasi dua arah ke Windows Action Center, jalankan tombol aktivasi di tab Notifikasi/Settings atau skrip [`Register-SparseIdentity.ps1`](packaging/sparse/Register-SparseIdentity.ps1).
