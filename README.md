# PillNotch `v2.1.0` — Dynamic Island / Notch untuk Windows 10 & 11 (Native C++20)

Aplikasi desktop ultra-ringan berbasis **Native C++20 + Win32 + Direct2D / DirectWrite** yang menghadirkan *Dynamic Island / notch* interaktif di bagian atas layar Windows 10/11 tanpa ketergantungan .NET Runtime atau WebView.

---

## Unduh & Instalasi Rilis

### Rilis Portable (`PillNotch.exe` Saja)
Untuk penggunaan normal, **cukup unduh dan jalankan 1 file `PillNotch.exe` saja** di [GitHub Releases](https://github.com/rjeck64/pillNotch/releases) — bersifat *standalone portable* tanpa installer, tanpa Microsoft .NET Runtime, dan tanpa file `.dll` tambahan:
- Runtime C++ (`/MT`), ikon aplikasi, manifest Windows, serta versi binary sudah tertanam (*embedded*) di dalam `PillNotch.exe`.
- Hanya memanggil pustaka bawaan sistem Windows 10/11 (Win32, Direct2D, WinRT SMTC/Bluetooth/Notifications, WinHTTP, `hid.dll`, `cfgmgr32.dll`, `winsqlite3.dll`).
- Klik ganda `PillNotch.exe` -> ikon muncul di **System Tray** dan pill langsung aktif di bagian atas layar.

> *(Opsional)* Jika Anda ingin menyertakan fitur **Sinkronisasi Hapus Notifikasi Dua-Arah ke Windows Action Center (Sparse MSIX Identity)**, sertakan folder `packaging/sparse/` bersama `Assets/app.ico` (atau bagikan paket `.zip` berisi `PillNotch.exe` + `packaging/sparse/` + `Assets/app.ico`). Tanpa folder tersebut pun semua fitur aplikasi tetap berjalan normal, dan notifikasi yang dihapus tetap tersimpan aman secara lokal.

---

## Fitur Utama

### 1. Animasi Gelembung (*Liquid-Bubble Spring*) & Collapsed Pill Pintar
- **Fisika Pegas Membal (*Liquid-Bubble Spring*)**: Transisi buka-tutup, ganti tab, dock bawah, dan kemunculan maskot memakai pegas *underdamped* dengan efek *squash & stretch*, kelengkungan sudut dinamis terhadap kecepatan, ayunan halus pada mode *Floating Pill*, serta *bubble micro-pulse* saat mengganti tab, menekan kontrol utama, ganti lagu, atau menerima OSD/notifikasi beruntun.
- **Mata Maskot Polos Reaktif**:
  - **Idle bersih**: dua mata putih lembut tepat di tengah pill.
  - **Notifikasi belum dibaca**: kedua mata menyala **biru**.
  - **To-Do aktif**: kedua mata menyala **hijau**.
  - **Keduanya aktif**: mata **kiri hijau (To-Do)** dan **kanan biru (Notifikasi)**.
- **Live Activity Timer / Stopwatch Penuh**: Saat Timer atau Stopwatch aktif, seluruh kapsul beralih menjadi *Live Activity* lengkap dengan *mini progress ring*, label mode/preset/`Lap #N`, angka besar rata kanan, dan garis progres tipis di bawahnya.
- **Mini Media Player Auto-Fit & Auto-Revert**: Lebar kapsul otomatis menyesuaikan panjang baris lirik tersinkronisasi/judul lagu secara presisi (tanpa terpotong `...`), menampilkan album art, equalizer 5-batang, serta indikator notifikasi & timer bila berjalan bersamaan; otomatis kembali ke mata maskot setelah musik dijeda.
- **Notification Peek Interaktif & Anti-Bentrok**: Banner notifikasi tampil lebih mencolok dengan gradasi & rim warna khas aplikasi, *entrance pulse*, foto profil / thumbnail asli (termasuk `ms-appdata://` WhatsApp & aplikasi Store), serta countdown bar tipis di tepi bawah. Antrean otomatis mencegah bentrok dengan System OSD, dan hover ke banner akan menahan timer agar Anda sempat membaca atau menekan `×`.

### 2. 8 Modul Tab Interaktif
1. **Musik & Lirik (`TabMusic`)**: Kontrol Windows SMTC dengan kompensasi `LastUpdatedTime` & `PlaybackRate`, *seek scrubber*, animasi spring buka-tutup kolom lirik, dan multi-sumber lirik tersinkronisasi (BetterLyrics Apple Music TTML, LRCLIB, Megalobiz, QQ Music, KuGou, NetEase) dengan pencocokan durasi ketat; klik baris lirik tersinkron untuk lompat waktu.
2. **Perangkat & Baterai (`TabDevices`)**: Monitor baterai universal multi-transport untuk semua perangkat yang terhubung ke laptop:
   - **Laptop (`PC`)**, **Bluetooth Classic & BLE (`BT`)** (PnP `DEVPKEY_Bluetooth_Battery`, WinRT BLE GATT Battery Service `0x180F` multi-cell + fallback `Uncached`), **Standard HID Battery** (`Feature Report` & `Input Report` di semua koleksi HID termasuk `0x000C` dengan penggabungan `ContainerId`), **Dongle 2.4 GHz (`2.4G`)** (Royuan/Ajazz, Compx/Nordic, serta status aktif untuk headset/soundbar wireless), dan **Gamepad XInput (`PAD`)**.
   - Klasifikasi ikon otomatis via metadata Windows (`DEVPKEY_DeviceContainer_Category`), Bluetooth `ClassOfDevice`, dan koleksi HID — termasuk ikon **Keyboard**, **Mouse**, **Headset**, **Earbuds/TWS**, **Speaker/Soundbar**, **Gamepad**, dan **Laptop**.
   - **Tampilan Grid Otomatis (Default)**: 1–3 perangkat tampil 1 baris kartu cincin besar, 4 menjadi **2×2**, 5–6 menjadi **3×2**, 7–8 menjadi **4×2** tanpa perlu scroll (dan scroll vertikal otomatis jika > 8), ditambah pilihan **Kartu Scroll** & **Daftar Baris** di Pengaturan.
   - Mendukung **OSD saat perangkat terhubung** serta **Peringatan baterai lemah (≤ 15%)**.
3. **Monitor Sistem (`TabSystem`)**: Pemantauan **CPU**, **RAM**, **GPU**, dan kecepatan **Jaringan** (upload/download) dalam beberapa gaya tampilan.
4. **Timer & Stopwatch (`TabTimer`)**:
   - **Timer**: format lengkap **`HH:MM:SS`**, preset cepat (`Focus 25m`, `Break 5m`, `Long 15m`), estimasi jam selesai (`Selesai ~HH:MM`), kontrol cepat **Menit** dan **Detik**, input manual inline, serta scroll mouse `±10 detik`.
   - **Stopwatch**: rekam putaran (`+ Lap`) dalam daftar multi-baris yang dapat di-scroll.
5. **File Shelf / Shortcut Cepat (`TabShelf`)**: Simpan akses file, folder, aplikasi `.exe`, atau `.lnk`/`.url` via *drag & drop*, `+ File`, `+ Folder`, dan `Ctrl+V` (`%AppData%\PillNotch\shortcuts.json`).
6. **Catatan Cepat (`TabNotes`)**: Canvas editor minimalis dengan scrollbar tipis Direct2D, auto-save (`%AppData%\PillNotch\notes.json`), indikator status tersimpan, Cari (`Ctrl+F`), Baru, Buka, Simpan, Word Wrap, dan Salin.
7. **To-Do List (`TabTodo`)**: Input *inline* langsung di kapsul atas, centang selesai, edit cepat, dan pembersihan tugas selesai (`%AppData%\PillNotch\todos.json`).
8. **Pusat Notifikasi (`TabNotifications`)**: Listener *real-time* via `UserNotificationListener` & SQLite WAL-safe probe (`wpndatabase.db`) dengan deteksi pembaruan pesan, dukungan avatar/thumbnail toast, baca per-item, serta pengingat internal saat Timer selesai.

### 3. Multi-Monitor, System OSD, Smart Auto-Hide & Optimasi Memori (`v2.1.0`)
- **Dukungan Multi-Monitor (Halaman Layar)**: Pindahkan notch ke monitor pilihan Anda, atau aktifkan mode **Ikuti Kursor** / **Ikuti Jendela Aktif**.
- **Tema Obsidian Blue & Kustomisasi Gaya**: Preset warna **Obsidian Blue** (default), preview visual langsung di Pengaturan untuk tiap modul, serta pengaturan urutan tab.
- **Pengambilalihan System OSD**: Volume/Mute, Brightness, Lock Key, Status Charger, dan Koneksi/Baterai Perangkat.
- **Smart Auto-Hide**: Lengkungan lensa atas (*bezel curve*) beranimasi mata mengintip, aturan pengecualian per-aplikasi, **Global Hotkey** (default `Ctrl+Alt+N`), **Auto-Start Windows**, dan **Cek Update GitHub**.
- **Optimasi RAM & Performa Native**: Caching `ID2D1SolidColorBrush` per-slot, pemangkasan ukuran DIB surface dinamis saat mode tertutup/*auto-hide*, pengurangan duplikasi kode, dan penjadwalan working-set trim ringan saat idle.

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
│   ├── resources.rc              # Resource ikon, manifest & VS_VERSION_INFO (v2.1.0.0)
│   ├── config/                   # AppVersion.hpp & NotchSettings (.hpp/.cpp)
│   ├── core/                     # JsonLite parser/serializer & StringUtil.hpp
│   ├── services/                 # DeviceBattery, HardwareMonitor, MediaControl, Lyrics, Notif, OSD, Tray, Persistence, Win32Helper
│   └── ui/                       # D2DRenderer, VectorIcons, OwnedTextPopup, NotchWindow, NotchTabs, SettingsWindow
├── app.manifest                  # Application manifest Windows 10/11 (v2.1.0.0)
├── build_native.bat              # Skrip build CMake + Ninja (Release / Debug)
├── CMakeLists.txt                # Definisi target PillNotch C++20 (/MT, /LTCG, /OPT:REF)
├── .gitignore
└── README.md
```

---

## Build dari Source

### Prasyarat
- **Windows 10 / Windows 11** (Windows SDK `10.0.26100.0` / `10.0.19041.0`+)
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
