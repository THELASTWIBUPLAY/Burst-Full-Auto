# Burst Weapons — Full-Auto & Select-Fire (GTA VI / ViceHook)

*(English: [README.md](README.md))*

Plugin eksternal `.asi` untuk **ViceHook** pada **GTA VI (1.0.2.1)** yang membuka mode **Full-Auto** dan **Select-Fire 2 Mode** (`Full-Auto` <-> `3-Round Burst`) untuk senjata burst-fire langsung di memori runtime tanpa memodifikasi file `.rpf` asli game.

## Senjata yang Didukung

| Senjata | Spec Hash | Kategori | ROF Bawaan | Preset ROF (Full-Auto) |
| --- | --- | --- | --- | --- |
| **Hillinger Heathen** *(termasuk varian Kingpin & Vice City)* | `0x1CDD313E` | Assault Rifle | **900 RPM** (`0.0667s`) | `600 / 750 / 900 / 1000 / 1200 RPM` |
| **Deever Tech DSG** *(termasuk varian Pocketblast & Eris Fresh)* | `0x3B209582` | Submachine Gun | **900 RPM** (`0.0667s`) | `600 / 750 / 900 / 1000 / 1200 RPM` |
| **Girardi ES18** *(dengan isolasi ES9 & perbaikan audio Full-Auto)* | `0xB46F4EFE` | Machine Pistol | Full-Auto Bawaan (**1200 RPM**) | `375 / 450 / 600 / 750 / 900 / 1000 / 1200 RPM` |

> [!NOTE]
> **Girardi ES9** (`0x362C337E`), yang berbagi parent `weapon_pistol_military` dengan **Girardi ES18**, tetap dibiarkan semi-auto bawaan game melalui isolasi hook `CWeaponSetup`, `WeaponFireBurst` & `ResolveTimingEntry`.

## Fitur

- **Select-Fire 2 Mode:** Ganti mode langsung sambil membidik antara **`FULL-AUTO`** dan **`3-ROUND BURST`** (bawaan).
- **Preset ROF per Senjata (Heathen, DSG & ES18):** Atur kecepatan tembak Full-Auto secara terpisah untuk **Hillinger Heathen** & **Deever Tech DSG** (`900 RPM Stock`, `600`, `750`, `900`, `1000`, `1200 RPM`) serta **Girardi ES18** (`Stock 1200 RPM`, `375`, `450`, `600`, `750`, `900`, `1000`, `1200 RPM`) lewat ViceMenu atau `BurstFullAuto.ini` tanpa memengaruhi ES9 maupun pistol lain.
- **Audio ES18 Full-Auto Normal:** Mempertahankan flag SoundSet bawaan ES18 (`+0x9C` / `0x8000`) secara otomatis di mode Full-Auto tanpa merusak senjata lain.
- **Shortcut Lintas Platform:**
  - **Xbox Controller:** `LT + LS` (`Aim + Tekan Analog Kiri`)
  - **PlayStation DualSense / DS4:** `L2 + L3`
  - **PC Keyboard & Mouse:** `Klik Kanan (Aim) + B` (bisa diganti ke `B`, `V`, `C`, `Mouse4`, `Mouse5`, `Middle Mouse`, `Left Ctrl`, atau kode VK custom)
- **Aman untuk Dead Eye & Scope:** Mengabaikan kombinasi `L3 + R3` (Dead Eye) dan `R3` (Scope/Zoom) agar tidak bentrok.
- **Tanpa Edit `.rpf`:** Patch hanya berjalan di memori runtime dan mengembalikan nilai asli saat plugin di-unload.

## Instalasi

1. Pastikan **ViceHook** (`0.12.0+`, teruji di `0.36.0`) sudah terpasang.
2. Unduh file `.zip` dari halaman Releases lalu salin `BurstFullAuto.asi`, `BurstFullAuto.ini`, dan `BurstFullAuto.manifest.ini` ke folder `mods/` (mis. `%LOCALAPPDATA%\VODKA\mods\`).
3. Jalankan game dan buka **ViceMenu** (`F4` / kombinasi stik) -> **Burst Full-Auto Mod** untuk mengatur mode, preset ROF, tombol, dan notifikasi.

## Build dari Source

Membutuhkan MSVC (`cl.exe` x64), Windows SDK, dan ViceHook SDK (`sdk/`):

```bat
build.bat
```

Hasil kompilasi tersimpan di `build\BurstFullAuto.asi`.
