# PillNotch — Dynamic Island / Notch untuk Windows 11

Aplikasi desktop ringan berbasis **C# + .NET 8 WPF** yang menghadirkan notch / pill interaktif bergaya Dynamic Island di bagian atas layar Windows 11, lengkap dengan pemutar media + lirik tersinkronisasi, monitor hardware, timer, shortcut cepat, editor teks mini, to-do list, pusat notifikasi, OSD Volume/Brightness Windows, dan Smart Auto-Hide.

## Fitur Utama

1. **Musik & Lirik (`OverviewView`)**
   - Kontrol media terintegrasi dengan Windows SMTC (`GlobalSystemMediaTransportControlsSessionManager`) untuk Spotify, browser, VLC, dll. (album art, play/pause, previous/next, seek bar).
   - Lirik tersinkronisasi yang dapat diklik untuk loncat ke baris waktu terkait.
   - Dukungan banyak referensi sumber lirik (**LRCLIB**, **SimpMusic**, **Karalyr**, **Megalobiz**, **Lyrist**, **KuGou**, **NetEase**, **Lyrics.ovh**) dengan badge sumber yang dapat diklik.
   - Validasi kecocokan judul/artis serta guard anti-CJK untuk mencegah lirik bahasa yang tidak sesuai.
   - Auto-open panel lirik hanya ketika lirik ditemukan (auto-close jika tidak ditemukan), tetap mendukung buka/tutup manual lewat tombol panel lirik dan tombol muat ulang.

2. **Statistik PC & Suhu (`SystemStatsView`)**
   - Pemantauan penggunaan **CPU**, **RAM**, **GPU**, kecepatan **Jaringan** (upload/download), dan sensor **Suhu** menggunakan `LibreHardwareMonitorLib`.
   - *(Catatan: Beberapa sensor suhu motherboard/CPU di Windows membutuhkan aplikasi dijalankan sebagai Administrator.)*

3. **Timer & Pomodoro (`TimerView`)**
   - Dua mode: **Timer** (preset cepat `Focus 25m`, `Break 5m`, `Long 15m`, stepper waktu, dan edit durasi manual hingga 180 menit) serta **Stopwatch**.
   - Cincin progres melingkar dan indikator status aktif saat notch tertutup.

4. **Shortcut Cepat (`FileShelfView`)**
   - Dok shortcut untuk menyimpan akses cepat ke folder, file `.zip`, aplikasi `.exe`, atau dokumen penting.
   - Mendukung **drag & drop**, tombol **+ File** / **+ Folder**, serta paste path/file dengan `Ctrl+V`.
   - Klik item untuk langsung membuka file/folder tersebut. Disimpan ke `%AppData%\PillNotch\shortcuts.json`.
   - *(Catatan: Jika berjalan dalam mode Administrator, Windows UIPI membatasi drag & drop dari Explorer non-admin; gunakan `+ File`, `+ Folder`, atau `Ctrl+V`.)*

5. **Text Editor Mini (`NotesView`)**
   - Notepad minimalis di dalam notch dengan auto-save ke `%AppData%\PillNotch\notes.json` serta buka/simpan file `.txt`/teks eksternal.
   - Dilengkapi Find bar, toggle Word Wrap, zoom teks, dan status bar.
   - Pintasan keyboard:
     - `Ctrl+N` / `Ctrl+O` / `Ctrl+S` / `Ctrl+Shift+S`: Baru / Buka / Simpan / Save As
     - `Ctrl+F`, `F3` / `Shift+F3`, `Esc`: Cari teks, berikutnya/sebelumnya, tutup Find bar
     - `F5`: Sisipkan timestamp
     - `Ctrl++` / `Ctrl+-` / `Ctrl+0`: Perbesar, perkecil, reset zoom

6. **To-Do List (`TodoView`)**
   - Input quick-add minimalis (`Enter` atau `+ Tambah`), edit judul inline, penandaan selesai, pengurutan item selesai ke bawah, serta tombol **Bersihkan Selesai**.
   - Ringkasan progres di footer dan badge jumlah tugas aktif (`IdleTodoBadge`) saat notch dalam kondisi tertutup.
   - Disimpan ke `%AppData%\PillNotch\todos.json`.

7. **Pusat Notifikasi (`NotificationsView`)**
   - Listener real-time gabungan **Windows `UserNotificationListener`**, pemantauan **`wpndatabase.db` (`FileSystemWatcher` + pembacaan `winsqlite3.dll`)** untuk aplikasi desktop Win32/WPF (WhatsApp, Discord, Snipping Tool, VS Code, dll.), serta notifikasi internal PillNotch (misalnya saat Timer selesai).
   - Pop-up **Notification Peek** saat notifikasi baru masuk; klik banner untuk langsung membuka Tab 7 (`Pusat Notifikasi`).
   - Dilengkapi badge jumlah belum dibaca (`IdleNotifBadge` + titik indikator tab), tombol uji notifikasi, tandai dibaca per item / semua, hapus per item, dan bersihkan riwayat.
   - *(Catatan: Untuk game/aplikasi seperti Steam, pastikan notifikasi desktop Windows diaktifkan di pengaturan aplikasi tersebut agar masuk ke Action Center Windows.)*

8. **OSD Sistem Windows (`SystemOsdService`)**
   - Mengambil alih dan menampilkan bar **Volume & Mute** (via Windows Core Audio COM, dapat diklik/geser maupun scroll mouse wheel langsung di notch), **Brightness layar** (via WMI `WmiMonitorBrightness` + fallback DDC/CI `dxva2.dll`), indikator **Caps Lock / Num Lock / Scroll Lock**, serta status **Charger / Baterai** (`PowerLineStatus`).
   - Penangkapan tombol Volume (`WH_KEYBOARD_LL`) & penyembunyian terarah OSD bawaan Windows 10/11 (`XamlExplorerHostIslandWindow` / `NativeHWNDHost`) agar bar sistem tidak muncul ganda *(dapat diaktifkan/nonaktifkan di Settings)*.

9. **Notch Shell, Smart Auto-Hide & Settings (`SettingsWindow`)**
   - **Smart Auto-Hide, Top-Bar Cursor Dodge & Aturan Per-Aplikasi** dengan 4 mode tampilan (`SmartAutoHide`, `TriggerOnly`, `HideFullscreenOnly`, `AlwaysVisible`): pada jendela **Maximized**, notch tetap santai terlihat selama Anda bekerja di area konten lalu melipat otomatis (**Top-Bar Dodge**, `AutoDodgeMaximizedTopBar`) begitu kursor naik mendekati baris tab/titlebar atas, menghilang total 100% di aplikasi **Fullscreen**, serta mendukung daftar pengecualian per aplikasi (**Jangan Sembunyikan** / **Selalu Sembunyikan**) via klik kanan notch atau Settings.
   - **Animasi Morphing Kurva Bezel Terpadu (`NotchBodyPath`)**: saat bersembunyi di mode non-fullscreen, bentuk notch menyusut kontinu menjadi kurva lensa hitam tipis rata bezel atas disertai rim tipis (`AutoHideLensRim`) dan titik status aktivitas (`AutoHideDotsPanel`); menyentuh lengkungan bezel atau hotkey langsung memekarkannya mulus kembali ke mode `Expanded`.
   - **Tab & Urutan Kustom (`TabOrder`)**: atur urutan ikon tab pada dock bawah notch, aktif/nonaktifkan modul sesuai kebutuhan, lihat pratinjau langsung urutan dock, dan pilih preset **Urutan Saran** (`Musik → Notifikasi → To-Do → Timer → Shortcut → Catatan → Monitor Sistem`) atau **Urutan Klasik**.
   - **Jendela Settings Minimalis & Pencarian Live**: terbagi menjadi 6 kategori ringkas (**Tampilan & Sistem**, **Auto-Hide & Aplikasi**, **Tab & Urutan**, **Modul & Fitur**, **Notifikasi & OSD**, **Tentang**), dilengkapi bar pencarian real-time (`Ctrl+F`), akses langsung toggle **Windows Startup**, sorotan pilihan aktif, dan tooltip penjelasan di setiap pengaturan.
   - **Hotkey Global** yang dapat dikonfigurasi (default `Ctrl+Alt+N`, pilihan lain `Ctrl+Shift+Space`, `` Alt+` ``, atau Nonaktif).
   - Menu **System Tray** menyertakan toggle cepat **Auto-Hide Cerdas**, dan jendela **Settings** terpisah menyimpan preferensi ke `%AppData%\PillNotch\settings.json`.

## Prasyarat

- **Windows 10 / Windows 11** (Target Framework: `net8.0-windows10.0.19041.0`)
- **.NET 8 SDK**

## Struktur Proyek

```text
pillNotch/
├── Assets/                  # Ikon aplikasi (app.ico) & aset logo (logo.png)
├── Config/
│   └── NotchSettings.cs     # Model pengaturan & persistensi %AppData%\PillNotch\settings.json
├── Interop/
│   └── Win32Helper.cs       # Helper Win32 (WS_EX_TOOLWINDOW, click-through, deteksi fullscreen/window, hotkey)
├── Services/
│   ├── AutoStartService.cs
│   ├── HardwareMonitorService.cs
│   ├── LyricsService.cs
│   ├── MediaControlService.cs
│   ├── NotesService.cs
│   ├── NotificationListenerService.cs
│   ├── ShortcutsService.cs
│   ├── SystemOsdService.cs
│   ├── TodoService.cs
│   └── TrayService.cs
├── Views/
│   ├── OverviewView.xaml(.cs)      # TabMusic: Musik & Lirik (Saran #1)
│   ├── NotificationsView.xaml(.cs) # TabNotifications: Pusat Notifikasi (Saran #2)
│   ├── TodoView.xaml(.cs)          # TabTodo: To-Do List (Saran #3)
│   ├── TimerView.xaml(.cs)         # TabTimer: Timer & Pomodoro (Saran #4)
│   ├── FileShelfView.xaml(.cs)     # TabShelf: Shortcut Cepat (Saran #5)
│   ├── NotesView.xaml(.cs)         # TabNotes: Text Editor Mini (Saran #6)
│   └── SystemStatsView.xaml(.cs)   # TabSystem: Statistik PC & Suhu (Saran #7)
├── App.xaml(.cs)
├── MainWindow.xaml(.cs)
├── SettingsWindow.xaml(.cs)
├── PillNotch.csproj
├── app.manifest
├── dev.bat
├── .gitignore
└── README.md
```

## Penyimpanan Data Pengguna

Semua data & konfigurasi pengguna disimpan di folder `%AppData%\PillNotch\`:
- `settings.json` — Konfigurasi notch & preferensi fitur
- `shortcuts.json` — Daftar shortcut pada Tab 4
- `notes.json` — Catatan scratchpad pada Tab 5
- `todos.json` — Daftar tugas pada Tab 6

## Cara Menjalankan

### Mode Pengembangan (Hot Reload)
Jalankan `dev.bat` langsung, atau jalankan perintah berikut di PowerShell:

```powershell
dotnet watch run --project .\PillNotch.csproj
```

### Mode Harian / Hemat RAM (Release)
Jalankan `dev.bat release`, atau jalankan perintah berikut di PowerShell:

```powershell
dotnet run -c Release --project .\PillNotch.csproj
```
