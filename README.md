<p align="center"><img alt="Megabonk for Nintendo Switch — animated banner" src="docs/megabonk-banner.gif" /></p>

<p align="center">
  <a href="https://ko-fi.com/banhmi93p"><img src="https://ko-fi.com/img/githubbutton_sm.svg" alt="Support me on Ko-fi"></a>
</p>

# Megabonk — Nintendo Switch Port (`megabonk_nx`)

> Compatibility loader / wrapper for running **Megabonk** (from the unofficial **OpenBonk `0.1.45-beta` Android `arm64-v8a`** Unity `2023.2.22f1` / IL2CPP v29 build) natively on **Nintendo Switch** (Atmosphère CFW) via **`deko3d` (`dkgles3` + DKPK v3 offline shader pack)**.
>
> - **Author / Maintainer:** [Bánh Mì (BanhMi93P)](https://github.com/BanhMi93P)
> - **Release Version:** `1.0.4`
> - **Download:** [GitHub Releases (`megabonk_nx-v1.0.4.zip` / `megabonk_nx.nro` + `shaders.dkpack`)](https://github.com/BanhMi93P/megabonk-nx/releases)
> - **Current Status:** `v1.0.4` — **Lossless Scaling Frame Generation (`lsfg-deko3d`)** reaching **60 FPS at stock Switch clocks**, **2.0× audio speed fix**, and **`deko3d` presentation/shader fixes** on top of `v1.0.3`'s native `deko3d` (`dkgles3` + DKPK v3) backend (`4,798` precompiled Tegra X1 Maxwell shaders, `miss_sh=0`, zero runtime shader stutter!):
>   - **Real Lossless Scaling Frame Generation (`lsfg-deko3d`, GPL-3.0-or-later)**: on-Switch shader compilation from the user's own `Lossless.dll` (`<=3.2.2` SPIR-V & `3.3.0+` DXBC) on an 8 MB-stack worker thread, Settings → Video → **`Lossless Scaling`** (`Off` / `30 -> 60` / `25 -> 50` / `20 -> 40`), wave-scheduled compute (`84 -> 41` barriers, `1.2 MiB` pyramid), async `PresentWorker`, and crisp post-copy FPS overlay (**60 FPS verified on Switch stock clock**).
>   - **2.0× Audio Speed Fix**: Catmull-Rom 4-point `24 kHz → 48 kHz` AAudio resampler in `source/wod_aaudio.c` fixing fast/high-pitched music & SFX.
>   - **Deko3D Fixes (PR #3)**: `NATIVE_WINDOW_TRANSFORM_FLIP_V` + swapchain crop fix, Video menu `fps_limit` support, and Moai/Shrine world-icon shader UBO metadata repair.
>   - Retains `v1.0.3`'s **Boehm GC `GC_unmap()` `MAP_FIXED` crash fix**, **accurate sRGB brightness**, **small-ETC2 UI button fix**, **Switch combat-trained `-O3` + 2-Pass GCC 16.1.0 PGO**, **on-Switch auto `base.apk` builder**, and **crash-only Release logging** (`log=0`, `lsfg=0` by default).

---

## ⚠️ Copyright & Legal Notice

This repository **ONLY contains the open-source loader/wrapper code** — it contains **NO** copyrighted APKs, OBBs, game binaries (`.so`), assets, audio, or proprietary data from *Megabonk* or *OpenBonk*.
To play on your Nintendo Switch, you **must supply your own legally obtained Android APKs** matching the exact versions listed below.

---

## 1. Preparing Required Game Files

### Web installer

**[Open the web installer](https://banhmi93p.github.io/megabonk-nx/)** — available after GitHub Pages is enabled for this repository and the deployment workflow succeeds.

The [browser installer](installer/) builds an SD card ZIP locally from your OpenBonk 0.1.45 runtime APK, full 0.1.37 data APK and official Megabonk NX v1.0.4 release ZIP. It verifies the OBB and release files; your game files stay on your computer. The installer supports English, Russian, Spanish, Portuguese, French and German.

To run it locally or configure GitHub Pages, see the [installer instructions](installer/README.md). Use a current desktop Chrome or Edge browser.

### Required APK Versions (Exact Match Required)
This port combines the **latest bug-fix runtime binaries/assets** from **`OpenBonk 0.1.45.apk`** with the **game data OBB** bundled inside **`OpenBonk-v0.1.37-beta-full-apkvision.apk`**:

1. **Fix APK (Runtime Binaries & Assets):**
   - **File:** **`OpenBonk 0.1.45.apk`** (`versionName: 0.1.45-beta`, `arm64-v8a`)
   - **Where to download:** Official OpenBonk GitHub Releases — **https://github.com/martin2844/OpenBonk/releases**
   - **Provides:** `libunity.so`, `libil2cpp.so`, `libmegabonk_lua.so`, and `assets/bin/Data/*`.
2. **Data APK (Full OBB Game Data):**
   - **File:** **`OpenBonk-v0.1.37-beta-full-apkvision.apk`** (`com.megabonk.nativeport.splittest`)
   - **Where to download:** **APKVision** (search for `OpenBonk v0.1.37 APKVision`)
   - **Provides:** `assets/main.39.com.megabonk.nativeport.splittest.obb` (`374,365,435 B` / `356.83 MB`, **SHA-256:** `5e57197c6ed213095b3dc66fb518b9d1cfd6318d8961baed50a7a187383e445d` — verified **byte-identical** to `0.1.45`'s expected OBB!).

> **Important:** Other APK versions or 32-bit `armeabi-v7a` builds have different `libunity.so` / `libil2cpp.so` offsets and are **not supported**. Both `megabonk_nx.nro` `v1.0.1` and `tools/stage_sd.ps1` automatically skip unused Android launcher/migration folders (`assets/dexopt/`, `assets/openbonk-diagnostic/`, `assets/openbonk-migrations/`) and `*.obb` files when building `base.apk`.

### Option A — Simple Manual Extraction (Recommended — No Python or PowerShell Required!)
Using **7-Zip**, **WinRAR**, or any archive manager on PC/phone, simply copy the extracted files directly to `sdmc:/switch/megabonk_nx/`:
- From **`OpenBonk 0.1.45.apk`**:
  - `lib/arm64-v8a/libunity.so` → `sdmc:/switch/megabonk_nx/libunity.so`
  - `lib/arm64-v8a/libil2cpp.so` → `sdmc:/switch/megabonk_nx/libil2cpp.so`
  - `lib/arm64-v8a/libmegabonk_lua.so` → `sdmc:/switch/megabonk_nx/libmegabonk_lua.so` (optional, for Lua mods)
  - `assets/` folder → `sdmc:/switch/megabonk_nx/assets/`
- From **`OpenBonk-v0.1.37-beta-full-apkvision.apk`**:
  - `assets/main.39.com.megabonk.nativeport.splittest.obb` → `sdmc:/switch/megabonk_nx/obb/main.39.com.megabonk.nativeport.splittest.obb`

> **No manual `base.apk` needed!** On first launch, **`megabonk_nx.nro` `v1.0.1`** automatically upgrades `assets/bin/Data/boot.config` for multi-threaded GLES3 and builds the required **pure `ZIP_STORED` (method 0) `base.apk`** (`~18.2 MB`) directly on your Switch SD card in `< 1s` (atomically via `base.apk.tmp`, skipping `assets/dexopt/`, `assets/openbonk-*`, and `*.obb`). Subsequent launches validate the existing `base.apk` in `< 1 ms` and skip rebuilding.

### Option B — Automated Staging Script (Optional, Windows PowerShell)
Requires **Windows PowerShell 5.1+** and **Python 3** (used to write a pure-`STORED` method-0 `base.apk` ahead of time on PC):

```powershell
.\tools\stage_sd.ps1 -FixApkPath "C:\path\to\OpenBonk 0.1.45.apk" -DataApkPath "C:\path\to\OpenBonk-v0.1.37-beta-full-apkvision.apk"
```

This script automatically:
1. Extracts the 3 runtime `arm64-v8a` libraries (`libunity.so`, `libil2cpp.so`, `libmegabonk_lua.so`).
2. Writes the optimized multi-threaded GLES3 `assets/bin/Data/boot.config` (`gfx-disable-mt-rendering=0`, `gfx-threading-mode=1`, `gfx-enable-gfx-jobs=1`, `gc-max-time-slice=3`, `background-job-worker-count=4`).
3. Repacks the 19 runtime `assets/*` entries into a **pure `ZIP_STORED` (method 0) `base.apk`** (`~18.2 MB`) required by Unity `2023.2` `ApkAddCentralDirectory`.
4. Extracts and **SHA-256 verifies** `obb/main.39.com.megabonk.nativeport.splittest.obb`.
5. Creates `files/`, `cache/`, `shader_cache/`, `logs/`, and default Release `config.txt`.

---

## 2. Nintendo Switch SD Card Directory Structure

Download `megabonk_nx-v1.0.4.zip` (extract directly to `sdmc:/`) or both `megabonk_nx.nro` + `shaders.dkpack` from [Releases](https://github.com/BanhMi93P/megabonk-nx/releases), then copy the extracted game files so your SD card looks like this:

```text
sdmc:/
└── switch/
    └── megabonk_nx/
        ├── megabonk_nx.nro       <-- Switch homebrew executable (from Release)
        ├── shaders.dkpack        <-- Precompiled deko3d shader pack (from Release, REQUIRED!)
        ├── config.txt            <-- Release settings (auto-created if missing)
        ├── base.apk              <-- Auto-generated on Switch on first launch (no PC tool needed)
        ├── libunity.so           <-- From OpenBonk 0.1.45.apk (lib/arm64-v8a/)
        ├── libil2cpp.so
        ├── libmegabonk_lua.so    <-- Optional (Lua mods)
        ├── assets/               <-- From OpenBonk 0.1.45.apk (boot.config auto-upgraded on first launch)
        │   └── bin/Data/...
        ├── obb/
        │   └── main.39.com.megabonk.nativeport.splittest.obb  <-- From v0.1.37 APK
        ├── lsfg/
        │   └── Lossless.dll      <-- Optional: user-supplied Lossless.dll (or sdmc:/config/lsfg/)
        ├── files/                <-- Local saves (auto-created)
        ├── cache/                <-- Temp cache (auto-created)
        ├── shader_cache/         <-- Shader cache dir (auto-created)
        └── logs/                 <-- Crash-only by default (crash.log on crash)
```

> **Important Runtime Notes:**
> - **Full RAM Required:** Launch in **Full RAM mode** (hold **`R`** while opening any installed title, or use your own NSP forwarder). Applet Mode (Album) does **not** have enough RAM and will refuse to launch.
> - **Offline Features:** Android launcher/online services (Steam Login/Cloud/Depot, Online Leaderboards, Mod Catalog downloads, APK auto-updater) are stubbed cleanly for offline Switch play.

### `config.txt` Options
| Key | Values | Default | Description |
|---|---|---|---|
| `log` | `0` / `1` | `0` | Normal/perf/watchdog logging (`0`=Release off; `logs/crash.log` **always** writes on crash) |
| `debug` | `0` / `1` | `0` | Verbose JNI/OpenBonk/boot trace logging |
| `fps` | `30` / `60` | `60` | Target frame rate cap |
| `vsync` | `0` / `1` | `0` | VSync (`0` avoids 20/30 FPS staircase drops) |
| `width` / `height` | e.g. `1280` / `720`, `1152` / `648`, `1072` / `603`, `960` / `540` | `1072` / `603` | Render resolution (16:9) |
| `oc_mode` | `stock` / `mild` / `high` | `stock` | Clock profile (`mild`: `1224/460.8 MHz`, `high`: `1581/768 MHz`) |
| `show_fps` | `0` / `1` | `1` | Built-in transparent green FPS HUD (`L + R + Minus` to toggle) |
| `low_perf` | `0` / `1` | `0` | OpenBonk `low_performance_mode` hint (`1` caps short side to 480p) |
| `lua_mods` | `0` / `1` | `1` | Load `libmegabonk_lua.so` for local Lua mods |
| `lsfg` | `0` / `1` / `2` / `3` | `0` | Lossless Scaling Frame Gen (`0`=Off, `1`=`30->60`, `2`=`25->50`, `3`=`20->40`; also in Settings → Video) |
| `lsfg_perf` | `0` / `1` | `1` | LSFG network (`1`=Performance, `0`=Quality) |
| `lsfg_flow` | `1` / `2` / `4` | `4` | LSFG optical-flow scale divisor (`1/4` recommended for Switch) |
| `vk_diag` | `0` / `1` | `0` | Extra diagnostics for the legacy Vulkan branch |
| `trace_files` | `0` / `1` | `0` | Extra file I/O tracing |

---

## 3. Controls

The wrapper implements OpenBonk's native **`OpenBonkGameActivity`** JNI bridge (`pollOpenBonkInput` / `getOpenBonkControllerButtons`) and forces **Controller Mode** (`megabonk_launcher_touch_mode=0`) so on-screen touch buttons stay hidden.

### Joy-Con / Pro Controller
| Switch Control | Mapping |
|---|---|
| **Left Stick** | Move (`stickX` / `stickY`) |
| **Right Stick** | Camera / Look (`lookX` / `lookY`) |
| **D-Pad** | Navigate Menus / Hat (`hatX` / `hatY`) |
| **A / B / X / Y** | Gamepad `A` / `B` / `X` / `Y` |
| **L / R** | `L1` / `R1` |
| **ZL / ZR** | `L2` / `R2` |
| **+** (Plus) / **-** (Minus) | Start / Select |
| **L + R + Minus** | Toggle built-in green FPS counter (`show_fps`) |
| **Touchscreen** | Direct multi-touch passthrough for UI |

---

## 4. Building from Source (Developers)

### Requirements (Windows)
- **devkitPro / devkitA64** (`C:\devkitPro`) with `libnx`, `deko3d` (`libdeko3d`), `switch-mesa` (optional legacy rollback), `switch-zlib`, `switch-sdl2`, and `elf2nro`.
- **Python 3** (for `tools/gen_assets.py`, `tools/build_mb_dksh_pack.py`, and `tools/stage_sd.ps1`, plus Pillow `PIL` for icon conversion).
- **Windows PowerShell 5.1+**.
- Place `icon.jpg` in the repository root before building.

> Note: Release builds include an optional private 4-second startup splash module (`startup.png`, `source/mb_startup.h`, `source/mb_startup.c`, `source/mb_startup_blob.h`) excluded from the public repository via `.gitignore`. All references are guarded by `#if __has_include("mb_startup.h")`, so cloning and building from source works cleanly out of the box.

### Build Commands (PowerShell)
```powershell
$env:TMP  = "$PWD\temp"
$env:TEMP = "$PWD\temp"
# Default native deko3d backend
make BACKEND=deko3d -j4
# Legacy switch-mesa rollback
make BACKEND=mesa -j4
# Helper script
.\tools\build.ps1
```

Optional 2-Pass GCC PGO build:
```powershell
# Pass 1: build instrumented NRO (exports 40 .gcda files on Switch via 900f auto-dump, L+R+Plus, or HOME)
make BACKEND=deko3d PGO=gen -j4
# Pass 2: copy pgo_data/*.gcda -> temp/pgo_data-deko3d/ and build final optimized NRO
make BACKEND=deko3d clean
make BACKEND=deko3d PGO=use -j4
```

---

## 5. Troubleshooting & Logs

- **Release default (`log=0`):** Zero normal/perf/watchdog log files are written during gameplay. If a crash occurs, ARM64 registers, backtrace, and `.so` RVA offsets are **still written automatically to `sdmc:/switch/megabonk_nx/logs/crash.log`**.
- **Full debug logging:** Set `log=1` (and optionally `debug=1`) in `config.txt` to enable:
  - `logs/megabonk_nx.log` (rotated to `.prev` each launch)
  - `logs/perf.log` (5-second CSV telemetry including `cpu_ms_avg`, `swap_ms_avg`, `gpua`, and live `clk_cpu/clk_gpu/clk_emc` MHz)
  - `logs/stall.log` (independent watchdog dump if a frame stalls `>= 8s`)
- **SaltyNX / NX-FPS not showing FPS?** SaltyNX only hooks retail NVN games and cannot inject into static `deko3d` / `switch-mesa` `.nro` homebrew. Use the built-in FPS counter (`show_fps=1`, toggle with **`L + R + Minus`**).
- **Upgrading from `v1.0`–`v1.0.2`?** Make sure you also copy **`shaders.dkpack`** next to `megabonk_nx.nro` in `sdmc:/switch/megabonk_nx/` (included in `megabonk_nx-v1.0.4.zip`).
- **Save Data:** Preferences are stored in `sdmc:/switch/megabonk_nx/prefs.kv`, and game saves are stored in `sdmc:/switch/megabonk_nx/files/`.

---

## 6. Optional: Lossless Scaling Frame Generation (`lsfg-deko3d`)

`megabonk_nx` supports real **Lossless Scaling Frame Generation** (based on `lsfg-deko3d`, GPL-3.0-or-later, modeled on `StevensND/nfsmw-nx` and `celosia-nx`) with **on-Switch shader compilation**:

1. Copy **your own legally purchased `Lossless.dll`** (supports both `<=3.2.2` SPIR-V and `3.3.0+` DXBC) to either:
   - `sdmc:/switch/megabonk_nx/lsfg/Lossless.dll` (per-game), OR
   - `sdmc:/config/lsfg/Lossless.dll` (shared folder across Switch LSFG ports/emulators).
2. Open **Settings → Video → Lossless Scaling** in-game and select **`30 -> 60`**, **`25 -> 50`**, or **`20 -> 40`**.
   - If `Lossless.dll` is not found, the row displays **`Not installed (put Lossless.dll in lsfg/)`** and stays Off.
   - On first enable, the port compiles 25 Maxwell `.dksh` compute shaders in the background (~20–30 s on a dedicated 8 MB-stack thread, showing **`Compiling... (i/25)`**) and saves them to `lsfg/Cache/Deko3D/{Performance,Quality}/` for instant loading on future launches.
   - Pre-built `Cache/Deko3D/{Performance,Quality}/` caches placed in `sdmc:/config/lsfg/` or `sdmc:/switch/megabonk_nx/lsfg/` are also auto-detected.

> **Legal Notice:** Never redistribute `Lossless.dll` or compiled LSFG `.dksh` caches.

---

## Credits & License
- **Sole Contributor / Maintainer:** [BanhMi93P](https://github.com/BanhMi93P).
- **Game & Android Port:** *Megabonk* & **OpenBonk** ([martin2844/OpenBonk](https://github.com/martin2844/OpenBonk)).
- **Switch Wrapper & `deko3d` (`dkgles3`) Lineage:** [BanhMi93P/9dragons-nx](https://github.com/BanhMi93P/9dragons-nx), [BanhMi93P/fate-seeker-nx](https://github.com/BanhMi93P/fate-seeker-nx), [BanhMi93P/heros-adventure-nx](https://github.com/BanhMi93P/heros-adventure-nx), [BanhMi93P/wod-nx](https://github.com/BanhMi93P/wod-nx), [BanhMi93P/miside-nx](https://github.com/BanhMi93P/miside-nx), [LaLemniscata/sd2-nx](https://github.com/LaLemniscata/sd2-nx), [simplePsyduck/cwkingdom_nx](https://github.com/simplePsyduck/cwkingdom_nx), `cloverpit_nx`, and upstream `so-loader` by Andy Nguyen (TheFloW), fgsfds, and Rinnegatamante (MIT License — see [LICENSE](LICENSE)).
- **Lossless Scaling Frame Generation (GPL-3.0-or-later):** `lsfg-deko3d` (PalindromicBreadLoaf), [StevensND/nfsmw-nx](https://github.com/StevensND/nfsmw-nx) (`lsfg_order.h`, `lsfg_dxbc` reference, Switch `uam` port), `celosia-nx` (lemasterxar5), `uam` (devkitPro), and `SPIRV-Cross` (KhronosGroup).
- **Graphics & Runtime:** `libnx` (devkitPro), **`deko3d`** (`libdeko3d` + `uam`), and `switch-mesa` (legacy rollback).
