# Burst Weapons — Full-Auto & Select-Fire (GTA VI / ViceHook)

*(Bahasa Indonesia: [README.id.md](README.id.md))*

External ViceHook `.asi` plugin for **GTA VI (1.0.2.1)** that unlocks **Full-Auto** and live **2-Mode Select-Fire** (`Full-Auto` <-> `3-Round Burst`) for burst-fire rifles and SMGs cleanly in runtime memory without modifying original `.rpf` game files.

## Supported Weapons

| Weapon | Spec Hash | Category | Stock ROF | ROF Presets (Full-Auto) |
| --- | --- | --- | --- | --- |
| **Hillinger Heathen** *(incl. Kingpin & Vice City variants)* | `0x1CDD313E` | Assault Rifle | **900 RPM** (`0.0667s`) | `600 / 750 / 900 / 1000 / 1200 RPM` |
| **Deever Tech DSG** *(incl. Pocketblast & Eris Fresh variants)* | `0x3B209582` | Submachine Gun | **900 RPM** (`0.0667s`) | `600 / 750 / 900 / 1000 / 1200 RPM` |

> [!NOTE]
> **Girardi ES18** is intentionally left stock (3-round burst) because it shares its `weapon_pistol_military` parent template with the semi-auto **Girardi ES9** and uses the pistol control graph (`Pistol_C6A1DCCC`).

## Features

- **2-Mode Select-Fire:** Toggle live while aiming between **`FULL-AUTO`** and **`3-ROUND BURST`** (stock burst).
- **Per-Weapon ROF Presets:** Adjust Full-Auto fire rate independently for **Hillinger Heathen** and **Deever Tech DSG** (`900 RPM Stock`, `600`, `750`, `1000`, `1200 RPM`) in ViceMenu or via `BurstFullAuto.ini`.
- **Cross-Platform Aim Toggle:**
  - **Xbox Controller:** `LT + LS` (`Aim + Left Stick Click`)
  - **PlayStation DualSense / DS4:** `L2 + L3`
  - **PC Keyboard & Mouse:** `Right Click (Aim) + B` (configurable: `B`, `V`, `C`, `Mouse4`, `Mouse5`, `Middle Mouse`, `Left Ctrl`, or custom VK)
- **Dead Eye & Scope Safe:** Built-in chord guard ignores `L3 + R3` (Dead Eye) and `R3` (Scope/Zoom) so toggling firing mode never clashes with game controls.
- **Zero `.rpf` Edits:** Patches runtime memory and restores original flags/burst counters/timings on unload.

## Installation

1. Install **ViceHook** (`0.12.0+`, tested on `0.34.0`).
2. Download the release `.zip` and copy `BurstFullAuto.asi`, `BurstFullAuto.ini`, and `BurstFullAuto.manifest.ini` into your `mods/` folder (e.g. `%LOCALAPPDATA%\VODKA\mods\`).
3. Launch the game and open **ViceMenu** (`F4` / controller combo) -> **Burst Full-Auto Mod** to customize modes, ROF presets, keybinds, and notifications.

## Configuration (`BurstFullAuto.ini`)

- `HeathenMode`, `DsgMode`: `0 = Full-Auto` (default), `1 = 3-Round Burst`
- `HeathenRpmPreset`, `DsgRpmPreset`: `0 = 900 RPM (Stock)`, `1 = 600 RPM`, `2 = 750 RPM`, `3 = 1000 RPM`, `4 = 1200 RPM`
- `HeathenCustomShotDelaySec`, `DsgCustomShotDelaySec`: optional custom shot delay in seconds (`0.0` = use preset)
- `Notify`, `NotifyStyle`: `0 = Corner Toast`, `1 = Game HUD Toast`, `2 = HUD Banner`, `3 = Banner + Toast`
- `AimToggle`, `RequireTargetEquipped`, `PcRequireAim`, `PcKeyPreset`, `PcCustomKey`

## Building from Source

Requires MSVC (`cl.exe` x64) and Windows SDK (via Visual Studio / Build Tools) + ViceHook SDK (`sdk/`):

```bat
build.bat
```

Output is written to `build\BurstFullAuto.asi`.
