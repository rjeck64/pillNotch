# PillNotch `v1.0.0` — Dynamic Island / Notch untuk Windows 10 & 11 (Native C++20)

Aplikasi desktop ultra-ringan berbasis **Native C++20 + Win32 + Direct2D / DirectWrite** (~**7 MB Private RAM**, ukuran binary **~1 MB**) yang menghadirkan *Dynamic Island / notch* interaktif di bagian atas layar Windows 10/11 tanpa ketergantungan .NET Runtime atau WebView.

---

## Unduh & Instalasi Rilis

### Rilis Portable (`PillNotch.exe` Saja)
Untuk penggunaan normal, **cukup unduh dan jalankan 1 file `PillNotch.exe` saja** di [GitHub Releases](https://github.com/rjeck64/pillNotch/releases) — bersifat *standalone portable* tanpa installer, tanpa Microsoft .NET Runtime, dan tanpa file `.dll` tambahan:
- Runtime C++ (`/MT`), ikon aplikasi, manifest Windows, serta versi binary sudah tertanam (*embedded*) di dalam `PillNotch.exe`.
- Hanya memanggil pustaka bawaan sistem Windows 10/11 (Win32, Direct2D, WinRT SMTC, WinHTTP, `winsqlite3.dll`).
- Klik ganda `PillNotch.exe` -> ikon muncul di **System Tray** dan pill langsung aktif di bagian atas layar.

> *(Opsional)* Jika Anda ingin menyertakan fitur **Sinkronisasi Hapus Notifikasi Dua-Arah ke Windows Action Center (Sparse MSIX Identity)**, sertakan folder `packaging/sparse/` bersama `Assets/app.ico` (atau bagikan paket `.zip` berisi `PillNotch.exe` + `packaging/sparse/` + `Assets/app.ico`). Tanpa folder tersebut pun semua fitur aplikasi tetap berjalan normal, dan notifikasi yang dihapus tetap tersimpan aman secara lokal.

---

## Fitur Utama

### 1. Collapsed Pill Pintar & Live Activity
- **Mata Maskot Polos Reaktif**:
  - **Idle bersih**: dua mata putih lembut tepat di tengah pill.
  - **Notifikasi belum dibaca**: kedua mata menyala **biru**.
  - **To-Do aktif**: kedua mata menyala **hijau**.
  - **Keduanya aktif**: mata **kiri hijau (To-Do)** dan **kanan biru (Notifikasi)**.
- **Live Activity Timer / Stopwatch Penuh**: Saat Timer atau Stopwatch aktif, seluruh kapsul beralih menjadi *Live Activity* lengkap dengan *mini progress ring*, label mode/preset/`Lap #N`, angka besar rata kanan, dan garis progres tipis di bawahnya.
- **Mini Media Player + Auto-Revert**: Menampilkan album art, lirik tersinkronisasi/judul lagu, equalizer 5-batang, serta indikator notifikasi & timer bila berjalan bersamaan; otomatis kembali ke mata maskot setelah musik dijeda selama 15 detik.
- **Anti-Bentrok Notification Peek & System OSD**: Banner notifikasi yang masuk saat OSD Volume/Brightness sedang tampil (atau sebaliknya) masuk antrean bergantian sehingga tidak saling memutus, dan hover ke banner notifikasi akan menahan timer agar Anda sempat membaca atau menekan `×`.

### 2. 7 Modul Tab Interaktif
1. **Musik & Lirik (`TabMusic`)**: Kontrol Windows SMTC (Spotify, Browser, VLC, dll.), *seek scrubber*, dan kolom lirik otomatis yang hanya muncul ketika lirik ditemukan (bisa dibuka/tutup manual kapan saja lewat tombol balon lirik; klik baris lirik tersinkron untuk lompat waktu).
2. **Pusat Notifikasi (`TabNotifications`)**: Listener *real-time* via `UserNotificationListener` & `wpndatabase.db` + pengingat internal saat Timer selesai.
3. **To-Do List (`TabTodo`)**: Input *inline* langsung di kapsul atas, centang selesai, edit cepat, dan pembersihan tugas selesai (`%AppData%\PillNotch\todos.json`).
4. **Timer & Stopwatch (`TabTimer`)**:
   - **Timer**: format lengkap **`HH:MM:SS`**, preset cepat (`Focus 25m`, `Break 5m`, `Long 15m`), kartu tengah berisi estimasi jam selesai (`Selesai ~HH:MM`), kontrol cepat **Menit (`Mnt`: -5/-1/+1/+5)** dan **Detik (`Dtk`: -30/-10/+10/+30)**, klik angka untuk input manual (`jj:mm:dd`, `mm:ss`, atau akhiran `s`/`d`/`m`), serta scroll mouse `±10 detik`.
   - **Stopwatch**: rekam putaran (`+ Lap`) dalam daftar multi-baris yang dapat di-scroll.
5. **Shortcut Cepat (`TabShelf`)**: Simpan akses file, folder, aplikasi `.exe`, atau `.lnk`/`.url` via *drag & drop*, `+ File`, `+ Folder`, dan `Ctrl+V` (`%AppData%\PillNotch\shortcuts.json`).
6. **Catatan Cepat (`TabNotes`)**: Canvas editor hitam minimalis dengan scrollbar tipis Direct2D, auto-save (`%AppData%\PillNotch\notes.json`), indikator status tersimpan + tooltip hover, Cari (`Ctrl+F`), Baru, Buka, Simpan, Word Wrap, dan Salin.
7. **Monitor Sistem (`TabSystem`)**: Pemantauan **CPU**, **RAM**, **GPU**, kecepatan **Jaringan** (upload/download & maks puncak), serta daftar proses teratas.

### 3. System OSD, Smart Auto-Hide & Pengaturan (`v1.0.0`)
- Pengambilalihan OSD **Volume / Mute**, **Brightness**, **Lock Key**, dan **Status Charger**.
- **Smart Auto-Hide** dengan lengkungan lensa atas (*bezel curve*) beranimasi dua mata mengintip/berkedip, aturan per-aplikasi, **Global Hotkey** (default `Ctrl+Alt+N`), **Auto-Start Windows**, dan **Cek Update GitHub** langsung dari jendela *Pengaturan → Umum & Tentang*.

---

## Struktur Proyek

```text
pillNotch/
├── Assets/
│   └── app.ico                   # Ikon aplikasi (embedded di resources.rc & sparse identity)
├── packaging/
│   └── sparse/                   # AppxManifest & skrip opsional Sparse MSIX Identity
├── src/
│   ├── main.cpp                  # Entry point Win32 + single-instance & --mem-probe
│   ├── resources.rc              # Resource ikon, manifest & VS_VERSION_INFO (v1.0.0.0)
│   ├── config/                   # AppVersion.hpp & NotchSettings (.hpp/.cpp)
│   ├── core/                     # JsonLite parser/serializer (.hpp/.cpp)
│   ├── services/                 # HardwareMonitor, MediaControl, Lyrics, Notif, OSD, Tray, Persistence, Win32Helper
│   └── ui/                       # D2DRenderer, VectorIcons, OwnedTextPopup, NotchWindow, NotchTabs, SettingsWindow
├── app.manifest                  # Application manifest Windows 10/11 (v1.0.0.0)
├── build_native.bat              # Skrip build CMake + Ninja (Release / Debug)
├── CMakeLists.txt                # Definisi target PillNotch C++20 (/MT, /LTCG, /OPT:REF)
├── .gitignore
└── README.md
```

---

## Build dari Source

### Prasyarat
- **Windows 10 / Windows 11** (Windows SDK `10.0.19041.0`+)
- **Visual Studio 2022 / Build Tools** (komponen C++ / MSVC C++20, CMake, & Ninja)

### Kompilasi Release
```bat
build_native.bat Release
```

Output siap rilis berada di:
```text
build\Release\PillNotch.exe
```

Semua preferensi dan data pengguna disimpan di `%AppData%\PillNotch\` (`settings.json`, `todos.json`, `notes.json`, `shortcuts.json`, `dismissed_notifications.json`).
