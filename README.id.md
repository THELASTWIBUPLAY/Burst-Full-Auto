# Burst Weapons — Full-Auto & Select-Fire (GTA VI / ViceHook)

*(English: [README.md](README.md))*

Plugin eksternal `.asi` untuk **ViceHook** pada **GTA VI (1.0.2.1)** yang membuka mode **Full-Auto** dan **Select-Fire 2 Mode** (`Full-Auto` <-> `3-Round Burst`) untuk senjata burst-fire langsung di memori runtime tanpa memodifikasi file `.rpf` asli game.

## Senjata yang Didukung

| Senjata | Spec Hash | Kategori | ROF Bawaan | Preset ROF (Full-Auto) |
| --- | --- | --- | --- | --- |
| **Hillinger Heathen** *(termasuk varian Kingpin & Vice City)* | `0x1CDD313E` | Assault Rifle | **900 RPM** (`0.0667s`) | `600 / 750 / 900 / 1000 / 1200 RPM` |
| **Deever Tech DSG** *(termasuk varian Pocketblast & Eris Fresh)* | `0x3B209582` | Submachine Gun | **900 RPM** (`0.0667s`) | `600 / 750 / 900 / 1000 / 1200 RPM` |

> [!NOTE]
> **Girardi ES18** sengaja dibiarkan bawaan game (3-round burst) karena berbagi template induk `weapon_pistol_military` dengan **Girardi ES9** (semi-auto) dan memakai control graph pistol (`Pistol_C6A1DCCC`).

## Fitur

- **Select-Fire 2 Mode:** Ganti mode langsung sambil membidik antara **`FULL-AUTO`** dan **`3-ROUND BURST`** (bawaan).
- **Preset ROF per Senjata:** Atur kecepatan tembak Full-Auto secara terpisah untuk **Hillinger Heathen** dan **Deever Tech DSG** (`900 RPM Stock`, `600`, `750`, `1000`, `1200 RPM`) lewat ViceMenu atau `BurstFullAuto.ini`.
- **Shortcut Lintas Platform:**
  - **Xbox Controller:** `LT + LS` (`Aim + Tekan Analog Kiri`)
  - **PlayStation DualSense / DS4:** `L2 + L3`
  - **PC Keyboard & Mouse:** `Klik Kanan (Aim) + B` (bisa diganti ke `B`, `V`, `C`, `Mouse4`, `Mouse5`, `Middle Mouse`, `Left Ctrl`, atau kode VK custom)
- **Aman untuk Dead Eye & Scope:** Mengabaikan kombinasi `L3 + R3` (Dead Eye) dan `R3` (Scope/Zoom) agar tidak bentrok.
- **Tanpa Edit `.rpf`:** Patch hanya berjalan di memori runtime dan mengembalikan nilai asli saat plugin di-unload.

## Instalasi

1. Pastikan **ViceHook** (`0.12.0+`, teruji di `0.34.0`) sudah terpasang.
2. Unduh file `.zip` dari halaman Releases lalu salin `BurstFullAuto.asi`, `BurstFullAuto.ini`, dan `BurstFullAuto.manifest.ini` ke folder `mods/` (mis. `%LOCALAPPDATA%\VODKA\mods\`).
3. Jalankan game dan buka **ViceMenu** (`F4` / kombinasi stik) -> **Burst Full-Auto Mod** untuk mengatur mode, preset ROF, tombol, dan notifikasi.

## Build dari Source

Membutuhkan MSVC (`cl.exe` x64), Windows SDK, dan ViceHook SDK (`sdk/`):

```bat
build.bat
```

Hasil kompilasi tersimpan di `build\BurstFullAuto.asi`.
