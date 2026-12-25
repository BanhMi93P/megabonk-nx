# Technical Specification — Megabonk Nintendo Switch Port (`megabonk_nx`)

> Tài liệu kỹ thuật chính thức của dự án port **Megabonk (OpenBonk `0.1.45-beta`, Android `arm64-v8a`)** lên **Nintendo Switch (Horizon OS / Atmosphère `.nro`)**.
> Mọi thông số dưới đây đều được kiểm chứng trực tiếp từ binary APK/OBB và toolchain cục bộ.

---

## 1. Metadata & Quy ước dự án

| Hạng mục | Giá trị |
|---|---|
| Target NRO | `megabonk_nx.nro` |
| App Title (NACP) | `Megabonk` |
| Author / Dev (NACP) | `Bánh Mì` (ghi trực tiếp UTF-8 `B\xc3\xa1nh M\xc3\xac` vào cả 16 slot ngôn ngữ `.nacp`) |
| Version (NACP) | `1.0` |
| Icon nhúng NRO | `icon.jpg` (`1024×1024` SOF0) → `resources/icon_256.jpg` (`256×256` Baseline SOF0 RGB JPEG, `52,009 B`) |
| Startup Splash | `startup.png` (`1280×720` RGBA PNG) → `source/mb_startup_blob.h` (RGB565 raw deflate, `raw=1,843,200 B`, `comp=664,264 B`), hiển thị `4000 ms` (fade-in `300 ms`, hold `3400 ms`, fade-out `300 ms`) |
| Thư mục dự án | `e:\!port\Megabonk` |
| Thư mục tạm (bắt buộc) | `e:\!port\Megabonk\temp` (`TEMP`/`TMP`/`TMPDIR` trỏ vào đây, không ghi ổ `C:`) |
| Shell thực thi | PowerShell (không dùng `cmd`) |
| Thư mục cài trên SD Switch | `sdmc:/switch/megabonk_nx/` |
| Chế độ chạy Switch | **Title Override (Full RAM)** — KHÔNG chạy ở Applet Mode (Album) |
| Graphics Backend | **OpenGLES3 (`devkitPro` `switch-mesa`: `-lEGL -lGLESv2 -lglapi -ldrm_nouveau`)** (`MISIDE_USE_VULKAN 0` — tương thích đầy đủ cả Switch thật lẫn Ryujinx Canary `1.4.18`; nhánh Vulkan NVK cũ giữ sau `#if MISIDE_USE_VULKAN`) |

---

## 2. Kết quả Reverse / Recon APK (`OpenBonk 0.1.45.apk` + `OpenBonk-v0.1.37-beta-full-apkvision.apk`)

### 2.1. Thông tin chung & Đối chiếu 2 APK
- **Fix APK**: `OpenBonk 0.1.45.apk` (`64,980,708 B`, `529` entries)
  - `package`: `com.megabonk.nativeport.splittest`
  - `versionName`: `0.1.45-beta`, `versionCode`: `47` (trong `AndroidManifest.xml`)
  - `assets/unity_obb_guid`: `b1d4dd6d-a9b1-4a57-871a-bb9735a306a9`
  - `assets/bin/Data/unity_app_guid`: `242680f0-8a23-4f8b-87ec-fe6838b0a882`
- **Data APK**: `OpenBonk-v0.1.37-beta-full-apkvision.apk` (`441,227,215 B`, `532` entries)
  - `assets/unity_obb_guid`: `b1d4dd6d-a9b1-4a57-871a-bb9735a306a9` (**TRÙNG 100%**)
  - Embedded OBB: `assets/main.39.com.megabonk.nativeport.splittest.obb` (`374,365,435 B`, stored ZIP `compress=0`, `1,072` entries, `356.83 MB` giải nén)
  - **OBB SHA-256**: `5e57197c6ed213095b3dc66fb518b9d1cfd6318d8961baed50a7a187383e445d` (**KHỚP 100% BYTE-FOR-BYTE** với target OBB của `OpenBonk 0.1.45` trong `LauncherObbMigration.java`!)
  - `libAPKVISION.so`, `libstub.so`: bị loại bỏ hoàn toàn khi stage.
- **OBB Path Mapping**:
  - `libunity.so` tạo đường dẫn OBB theo `%s/main.%d.%s.obb` (`getObbDir()` + `PackageInfo.versionCode` + `packageName`).
  - Wrapper đặt `CS_VERSION_CODE = 39` và map mọi đường dẫn `Android/obb/.../*.obb` / `*.obb` về `<game_root>/obb/main.39.com.megabonk.nativeport.splittest.obb`.

### 2.2. Engine, Render Pipeline & Metadata
- **Unity Version**: **`2023.2.22f1`** (`arm64-v8a` IL2CPP)
- **Graphics APIs (`globalgamemanagers` → `BuildSettings` classID `141` @ `+260`)**: **`[21, 11]` = `[Vulkan, OpenGLES3]`** (Vulkan ưu tiên #1, không cần patch `globalgamemanagers`).
- **`boot.config`**: `gfx-disable-mt-rendering=1`, `gfx-threading-mode=4`, `hdr-display-enabled=0`.
- **Scenes**: `BootScene`, `MainMenu`, `GeneratedMap`, `LoadingScreen`, `FinalBossMap`.
- **Metadata (`global-metadata.dat`)**: `10,344,424 B`, magic `0xFAB11BAF`, **version `29`** (không mã hóa).
- **Render Pipeline**: Built-in + `Unity.Postprocessing.Runtime` + `MK.Toon` + `Unity.Addressables` + `Unity.Localization`.

### 2.3. Phân tích ELF `.so` Runtime (`OpenBonk 0.1.45.apk`)

| Module | File Size | VMem Size | `PT_TLS` | Raw `SVC#0` | UND Imports | Exports | Trạng thái Audit |
|---|---|---|---|---|---|---|---|
| `libunity.so` | `24,432,416 B` | `24.28 MB` | `0 B` | `0` | `425` | `483` | **425/425 (0 missing)** |
| `libil2cpp.so` | `63,121,720 B` | `62.35 MB` | `0 B` | `0` | `295` | `2,359` | **295/295 (0 missing)** |
| `libmegabonk_lua.so` | `313,672 B` | `0.27 MB` | `0 B` | `0` | `79` | `18` | **79/79 (0 missing)** |

- Tổng VMem ≈ `86.9 MB` (cấp vùng `SO_REGION_BYTES = 112 MB` trong `source/main.c`).
- Các `.so` **KHÔNG dùng ở runtime**: `libgame.so`, `libswappywrapper.so`, `libopenbonk_texture.so`, `libopenbonk_migration.so`, `libzstd-jni-1.5.7-6.so`, `libc++_shared.so`, `libmain.so`.
- **8 symbols mới bổ sung trong `source/mb_imports.c`**:
  - `libunity.so` (+3): `AConfiguration_getSdkVersion` (`34`), `__android_log_buf_write`, `writev`.
  - `libmegabonk_lua.so` (+5): `freopen`, `frexp`, `system` (`-1`), `tmpfile` (`cache/tmpf_*.bin`), `tmpnam` (`cache/tmp_*.bin`).

### 2.4. Unity `2023.2.22f1` `RegisterNatives` RVAs (`source/mb_entrypoints.h`)

Trích xuất từ bảng `R_AARCH64_RELATIVE` trong `libunity.so` (runtime resolve theo tên; RVA dùng đối chiếu):

| Method | JNI Signature | RVA | Ghi chú ABI |
|---|---|---|---|
| `initJni` | `(Landroid/content/Context;I)V` | `0x009203a8` | **4 C args** `(env, thiz, ctx, 0)` (khác 2020.3=3, Unity 6=5!) |
| `nativeDone` | `()Z` | `0x0092041c` | |
| `nativeMemoryUsageChanged` | `(I)V` | `0x009204ac` | |
| `nativePause` | `()Z` | `0x00920500` | |
| `nativeResume` | `()V` | `0x00920564` | |
| `nativeApplicationUnload` | `()V` | `0x009205c4` | |
| `nativeFocusChanged` | `(Z)V` | `0x00920614` | |
| `nativeRecreateGfxState` | `(ILandroid/view/Surface;)V` | `0x00920678` | |
| `nativeSendSurfaceChangedEvent` | `()V` | `0x009206e0` | |
| `nativeOnApplyWindowInsets` | `(Landroid/view/WindowInsets;)V` | `0x00920738` | |
| `nativeRender` | `()Z` | `0x009208a4` | |
| `nativeInjectEvent` | `(Landroid/view/InputEvent;)Z` | `0x00920904` | **3 C args** `(env, thiz, ev)` (khác Unity 6=4!) |
| `nativeMuteMasterAudio` | `(Z)V` | `0x00921154` | |
| `nativeOrientationChanged` | `(II)V` | `0x00921408` | |
| `nativeUnityPlayerSetRunning` | `(Z)V` | `0x00921468` | **Bắt buộc gọi với `1` trước render loop!** |

---

## 3. OpenBonk JNI & Switch Controller Bridge (`source/mb_jni.c`)

Từ `martin2844/OpenBonk` (`OpenBonkGameActivity.java`, `AndroidLauncherControlChoice.cs`, `AndroidPerformanceSettings.cs`, `OpenBonkLeaderboard.cs`):

- `pollOpenBonkInput() -> float[12]`:
  `[0]=stickX, [1]=stickY, [2]=hatX, [3]=hatY, [4]=mouseX, [5]=mouseY, [6]=pointerCaptured, [7]=rightMouseDown, [8]=lookX, [9]=lookY, [10]=1.0f (controllerAxes), [11]=1.0f (controllerLookAxes)`.
- `getOpenBonkControllerButtons() -> int`:
  `bit0=A, bit1=B, bit2=X, bit3=Y, bit4=L, bit5=R, bit6=ZL, bit7=ZR`.
- `getOpenBonkControllerRevision() -> int`: trả về `1`.
- `setOpenBonkPointerCapture(boolean)` / `markMenuReady()`: no-op.
- `Intent.getIntExtra("megabonk_launcher_touch_mode", def)`: trả về `0` (**Controller Mode**, tự ẩn nút cảm ứng ảo).
- `Intent.getStringExtra("openbonk_player_name")`: trả về `"Bánh Mì"`.
- `SplitDataLauncher.acknowledgeControlChoice(int)`: trả về `1`.
- `SharedPreferences` (`openbonk_launcher`) trong `unity_jni.c` đọc qua `mb_pref_get_int()`:
  - `render_resolution_percent` → `-sd2_config.height` (mã hóa cạnh ngắn theo pixel)
  - `render_aspect` → `16` (16:9)
  - `low_performance_mode` → `sd2_config.low_perf`
- Offline stub: `ModPickerActivity`, `OpenBonkLeaderboard`, Steamworks.

---

## 4. Hệ thống Debug, Crash Log & Đo hiệu năng

Tất cả log lưu tại `sdmc:/switch/megabonk_nx/logs/`:
- `megabonk_nx.log` (rotate sang `.prev` mỗi lần chạy): boot stage timestamps, config, module load addresses, JNI/OpenBonk/Vulkan/Unity logs. Flush ngay với các dòng `[boot]`, `[openbonk]`, `[perf]`, `[splash]`, `[crash]`, `[wd]`, `[gfx]`, `[jni]`, `[io]`, `[fmod]`, `ERROR`/`FATAL`.
- `perf.log`: CSV mỗi 5 giây: `t_s,frame,fps_avg,frame_ms_avg,frame_ms_max,heap_used_mb,gpua_live_mb,gpua_peak_mb,res`.
- `crash.log`: dump registers ARM64 + backtrace 24 frame + module offset (`libunity.so`, `libil2cpp.so`, `libmegabonk_lua.so`).
- `stall.log`: file riêng cho watchdog thread (không dùng chung mutex/buffer với log chính).
- HUD FPS xanh lá không khung (`show_fps=1`, bật/tắt nóng bằng `L + R + Minus`).

---

## 5. Kết quả Kiểm thử Ryujinx Canary `1.4.18` (Tests #1 → #15)

> Môi trường test: Ryujinx Canary `1.4.18`, FW `22.5.0`, Vulkan, Docked, VSync False, `HostMappedUnsafe`, junction `AppData\Roaming\Ryujinx\sdcard\switch\megabonk_nx -> E:\!port\Megabonk\megabonk_nx` (0 byte copy vào ổ `C:`).

### 5.1. Các lỗi đã phát hiện và sửa dứt điểm
1. **Ryujinx direct `.nro` không có `envGetOwnProcessHandle()` (`Own process handle is unavailable.`)**
   - Sửa: port fallback `svcCreateCodeMemory` / `svcControlCodeMemory` (giữ nguyên Path A cho Switch thật) từ `Heros-Adventure` vào `source/{so_util.h, so_util.c, main.c}`.
2. **Treo tại `libunity.so` ctor `16/444` (`pthread_key_create` trả `EAGAIN`)**
   - Nguyên nhân: `hos21_reserve_tls_slots()` chiếm hết `12/12` TLS slot trên `libnx 4.12.0-1` (đã dùng ABI TLS HOS 21+ sẵn).
   - Sửa: bỏ vòng lặp chiếm slot trong `source/main.c`.
3. **Tràn `OC` window và `mmap` OOM (crash `0x40000`)**
   - Nguyên nhân: Unity `2023.2.22f1` reserve nhiều khối `511 MB` `PROT_NONE` căn biên `256 MB`.
   - Sửa: giảm `stack_headroom` xuống `64 MB`, căn biên `win_start` theo `0x10000000` (`1,792 MB` = 7 slot `256 MB`) trong `source/main.c`; hoàn tác bản thử clamp `511 MB -> 128 MB` (Test #9) vì làm hỏng phép căn biên `256 MB` của Unity; đổi `mmap_fallback` cấp `256 MB` căn biên `256 MB` cho request `500..512 MB` (`source/libc_shim.c`).
4. **Đệ quy copy toàn bộ thư mục game vào `il2cpp/il2cpp.usym/` & thiếu `base.apk`**
   - Sửa: tách riêng `getObbDir()` / `getCacheDir()` / `getFilesDir()` / `getPackageCodePath()` và thêm `java/io/File` (trừ `FileDescriptor`) vào `unity_owns_class()` (`source/unity_jni.c`); chặn mở/tạo `il2cpp.usym` trong `source/libc_shim.c`; đóng gói `megabonk_nx/base.apk` (`18.20 MB`, pure STORED, 19 file `assets/`) tự động trong `tools/stage_sd.ps1`.
5. **Stall tại `libunity.so+0x9001c8` (`Background Job.worker`)**
   - Nguyên nhân: Unity tạo `16` thread `Background Job.worker`, `pthread_create` fail sau worker #9 (không kiểm tra mã lỗi) rồi kẹt ở `pthread_cond_wait`.
   - Sửa: thêm `background-job-worker-count=4` vào `boot.config` (cả trong `base.apk` và `tools/stage_sd.ps1`) + giảm `min_stack` worker từ `1 MB` xuống `256 KB` (`source/imports.c`).
6. **Thu hồi ~1.1 GB heap (Test #15)**
   - `source/config.h`: `OC_POOL_BYTES` `512 MB → 320 MB`.
   - `source/sd2_gpuarena.c`: `GPUA_BYTES` `640 MB → 192 MB`, `GPUA_FLOOR` `96 MB → 64 MB`.
   - `source/libc_shim.c`: `mmap_fallback` cấp `256 MB` căn biên `256 MB` thay vì `511 MB`.

### 5.2. Cột mốc đạt được trong Test #15
- `startup.png` (4s) hiển thị đúng (`temp/ryujinx_test15.png`).
- `libunity.so` (`444` ctors) + `libil2cpp.so` (`20` ctors) + `libmegabonk_lua.so` chạy sạch trong `~0.26s`.
- `JNI_OnLoad` bắt đủ **`56` UnityPlayer/Reflection natives**; `initJni(env, thiz, ctx, 0)` OK.
- Mở đúng `boot.config`, `base.apk` (`19,085,391 B`), `main.39.com.megabonk.nativeport.splittest.obb` (`374,365,435 B`), `Company Name: Ved`, `Product Name: OpenBonk`, `Screenmanager Resolution 1280×720`.
- Mesa 26.2.4 NVK:
  - `vkCreateInstance(app=OpenBonk, api=1.1.0, exts=7) -> 0` (ánh xạ `VK_KHR_android_surface` → `VK_NN_vi_surface`).
  - `EnumeratePhysicalDevices -> 1 device: NVIDIA Tegra X1 (GM20B) (NVK GM20B) (vendor=0x10de dev=0xfe0 api=1.4.354 drv=0x6802004)`.
  - `[gpua] GPU arena reserved: 192 MB contiguous`.

### 5.3. Nguyên nhân gốc rễ `vkCreateDevice -> -2` trên Ryujinx (KHÔNG phải OOM)
Log Ryujinx Canary `1.4.18` xác nhận:
```text
ServiceNv InitializeEx: Stubbed.
ServiceNv MapBufferEx: Failed to map fixed buffer with offset 0x0000001fffff0000, size 0x0000000000010000 and alignment 0x0000000000010000!
ServiceNv FreeSpace: Failed to free offset 0x0000001fffff0000 size 0x0000000000010000!
ServiceNv MapBufferEx: Failed to map fixed buffer with offset 0x0000001ffff80000, size 0x0000000000080000 and alignment 0x0000000000010000!
nouveau/horizon: VA bind addr=0x1ffff80000, range=0x80000, mem-offset=0x0, kind=0 failed: 0x195c
nouveau/horizon: VA teardown free 0x1ffff80000 failed: 0x195c; quarantining VA range
```
- `0x195c` = `MAKERESULT(Module_LibnxNvidia=348, 12)`.
- Backend `libnouveau_horizon.a` (Mesa 26.2.4 NVK) yêu cầu map buffer cố định sát đỉnh vùng GPU VA 37-bit (`0x1fffff0000` / `0x1ffff80000`, dưới `0x2000000000` = `128 GiB`). Trên Nintendo Switch thật (`wod-nx`, `miside-nx`), `nvhost-as-gpu` hỗ trợ đầy đủ nên `vkCreateDevice` thành công ngay (`31–55 FPS`). Ryujinx Canary `1.4.18` stub `InitializeEx` và từ chối fixed `MapBufferEx`/`FreeSpace` tại địa chỉ đó → `nouveau/horizon` quarantine vùng VA → `vkCreateDevice -> -2` (`VK_ERROR_OUT_OF_DEVICE_MEMORY`).
- Khi Vulkan fail, Unity `2023.2.22f1` tự rơi về API phụ OpenGLES3 (`[21, 11]`), in `Unity: Unable to initialize EGL!` (chưa bridge `libEGL.so`), rồi treo ở `AlertDialog.Builder.setTitle`.

### 5.4. Ghi chú RAM & Kế hoạch đo hiệu năng (Mục tiêu `40–5x FPS`)
- Trong Test #15 (`newlib=2498 MB`): `OC` window `1,792 MB` (`7` slot `256 MB`) dùng `1,536/1,792 MB` (`6` slot) cho các reservation `511 MB` đầu, còn `3` reservation `511 MB` sau rơi sang `fb alloc 256 MB × 3 = 768 MB`; `OC` physical peak mới `43/320 MB`.
- `MMAP_ARENA_RESERVE` (`192 MB`) gần như không dùng khi OC bật; cần theo dõi khi Test #1 trên Switch thật để quyết định trả bớt về newlib và tăng `OC_POOL_BYTES` lên `448–512 MB` nếu cảnh gameplay lớn cần thêm.
- **Hiện chưa có số liệu FPS CPU/GPU từ `perf.log`** vì Ryujinx chưa vượt qua `vkCreateDevice`. Cần chạy Test #1 trên Switch thật (`vk_diag=1` tạm bật để thu full log Vulkan; tắt về `0` sau khi xác nhận render), rồi dùng `perf.log` CSV đối chiếu cấu hình hướng tới **40–5x FPS**:
  - `stock` (`1020 MHz` CPU / `384 MHz` GPU): thử `1152×648` hoặc `1066×600` (hoặc `960×540` khi đông quái).
  - `mild` OC (`1224 MHz` CPU / `460.8 MHz` GPU): thử `1280×720` / `1152×648` để ổn định `40–5x FPS`.

---

## 6. Kết quả Switch Thật Test #1 & Bản Vá Cho Test #2

> Log gốc Switch thật Test #1 được sao lưu tại `temp/hw_test1_logs/` (Handheld, Title Override, `1280×720`, `oc_mode=stock`, `vk_diag=1`).

### 6.1. Cột mốc đạt được trên phần cứng thật (Test #1)
- `svcMapProcessCodeMemory` (real process handle) OK; `newlib=2591 MB`, `mmap arena=192 MB`, `phys total=3189 MB`.
- Splash `startup.png` (4s), `444+20` ctors, `56` JNI natives, `boot.config`, `base.apk`, `main.39.com.megabonk.nativeport.splittest.obb`, `Company Name: Ved`, `Product Name: OpenBonk` đều OK.
- **Mesa 26.2.4 NVK khởi tạo thành công trên Switch thật** (chứng minh lỗi `-2` trên Ryujinx đúng là do emulator `ServiceNv`):
  - `vkCreateInstance -> 0` (`NVIDIA Tegra X1 GM20B / NVK GM20B api=1.4.354`).
  - `[gpua] GPU arena reserved: 192 MB contiguous`.
  - **`vkCreateDevice(exts=35) -> 0 (dev=0x59593def00)`**.
  - **`vkCreateViSurfaceNN(1280×720) -> 0`**, `SurfaceCaps: minImg=3 maxImg=3 cur=1280×720`.

### 6.2. Ba lỗi gốc rễ & Bản vá (Build HW Test #2)
1. **`vkCreateSwapchainKHR: fmt=0 colorSpace=0 presentMode=2 -> -11` (`VK_ERROR_FORMAT_NOT_SUPPORTED`)**
   - Nguyên nhân: Unity `2023.2.22f1` truyền `VK_FORMAT_UNDEFINED (0)` khi tạo swapchain.
   - Sửa (`source/vk_bridge.c`): thêm `shim_GetPhysicalDeviceSurfaceFormatsKHR` (log toàn bộ cặp `(format, colorSpace)`), helper `vk_pick_swapchain_format()` ưu tiên `R8G8B8A8_SRGB` → `B8G8R8A8_SRGB` → `R8G8B8A8_UNORM` → `B8G8R8A8_UNORM` (`SRGB_NONLINEAR_KHR`). Trong `shim_CreateSwapchainKHR`, log thêm `flags`/`pNext`; nếu `imageFormat == 0` thì override format, xóa `VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR` và đặt `pNext = NULL` (và retry 1 lần nếu format khác trả `-11`).
2. **FMOD audio fail: `Error initializing output device (60)`**
   - Nguyên nhân: `dlopen("libaaudio.so")` trả stub từ `wod_aaudio.c` có `AAudio_createStreamBuilder` nhưng thiếu `AAudioStreamBuilder_setDirection` → FMOD không rơi về `libOpenSLES.so`.
   - Sửa (`source/libc_shim.c`): thêm `"libaaudio.so"` vào danh sách `refuse[]` trong `dlopen_fake()` (giống `miside-nx`), buộc FMOD dùng `opensles.c` (`24000 Hz` khớp `jni_fake.c`).
3. **Lệch căn biên `OC` window + `fb head-trim` còn `4 KB` → OOM crash `libunity.so+0x65bb40` (`far=0x50`)**
   - Nguyên nhân: trên Switch thật (`sbase >= 256 MB`), `oc_find_stack_window()` chỉ căn biên `64 MB` (`0x337c000000`) và `MMAP_BIG_ALIGN=64 MB` → chỉ 4/9 yêu cầu `511 MB` vào OC window, 5 cái tràn sang `fb` (`1,280 MB`), cái thứ 5 rơi xuống `0x59d0001000` (bị `fb head-trim` còn `4 KB`) rồi các yêu cầu sau `ENOMEM` → NULL deref tại `libunity.so+0x65bb40`.
   - Sửa:
     - `source/main.c`: luôn căn biên `win_start` lên `256 MB` (`align256`).
     - `source/config.h`: `MMAP_ARENA_RESERVE` `192 MB → 64 MB` (+128 MB về newlib), `OC_POOL_BYTES` `320 MB → 384 MB`.
     - `source/libc_shim.c`: thêm `oc_pinned[]` (không bao giờ giải phóng `oc_used` trên stack thật), `OC_CLAMP_MAX=32` + `tail_pending`, `oc_alloc_aligned256_locked()` để cấp đúng slot `256 MB` cho mỗi over-map `500..512 MB`; chặn `tail_pending` trước khi kiểm tra owned/live trong cả `munmap_fake()` lẫn `mmap_fallback_free()`; cấm hạ cấp bản thu gọn `256 MB` trong `mmap_fallback()` xuống căn biên `4 KB`.

### 6.3. Xác nhận Smoke Test sau khi vá (`megabonk_nx.nro`, `23.98 MB`)
- Build sạch: `0` error, `0` warning mới, NACP `Megabonk` / `Bánh Mì` / `1.0`.
- Smoke test 25s trên Ryujinx: `newlib=2626 MB`, `mmap arena=64 MB`, **`7/7` slot `OC 256MB-aligned` (`0x10000000`..`0x70000000`, `virt=1792/1792 MB`)**, `phys=47/384 MB`, `0` `[oc] ERROR`, `0` `fb head-trim`, chỉ tràn 2× `256 MB` (`512 MB`). Thư mục `megabonk_nx/logs/` đã được làm sạch sẵn sàng cho **HW Test #2**.

---

## 7. Kết quả Switch Thật Test #2 (Swapchain + HUD OK!) & Bản Vá Cho Test #3

> Log gốc Switch thật Test #2 được sao lưu tại `temp/hw_test2_logs/`.

### 7.1. Cột mốc đạt được (Test #2)
- `SurfaceFormats (2)`: NVK trả về `fmt=37` (`VK_FORMAT_R8G8B8A8_UNORM`) và `fmt=44` (`VK_FORMAT_B8G8R8A8_UNORM`), `colorSpace=0`.
- `CreateSwapchainKHR: overriding fmt=0 -> fmt=37 colorSpace=0` → **`CreateSwapchainKHR -> 0 (swap=0x5bfaa12320)`**.
- **`[hud] Vulkan FPS overlay ready (1280x720 fmt=37 imgs=3, toggle L+R+Minus)`** và `nwindow post-swap: buffers=3 behind=0`.
- `OC` window căn biên `256 MB` (`0x5380000000`) cấp sạch `6/6` slot (`0x5380`, `0x5390`, `0x53b0`, `0x53c0`, `0x53d0`, `0x53e0`; `phys=59/384 MB`).

### 7.2. Hai nguyên nhân gốc rễ & Bản vá (Build HW Test #3)
1. **OOM ở Dynamic Heap pool #11 (`libunity.so+0x65bb40`, `far=0x50`) do phân mảnh khoảng trống `256 MB` của `dlmalloc`**
   - Nguyên nhân: 4 lần gọi `__real_memalign(256MB, 256MB)` riêng lẻ rơi vào `0x5c00`, `0x5c20`, `0x5c40`, `0x5c60` (mỗi header 16 byte làm bỏ trống nguyên `256 MB` xen kẽ = lãng phí `1 GB`), nên pool #11 không đủ chỗ dù còn >1 GB RAM trống.
   - Sửa (`source/libc_shim.c`, `source/config.h`):
     - Thêm slab liền mạch `fb256` (`fb256_alloc()`): gọi **một lần duy nhất** `__real_memalign(256MB, n * 256MB)` (thử `n = 6..2`), cấp các slot sát nhau không khoảng trống (`0x220000000`, `0x230000000`, ...), bảo vệ `tail_pending` trước khi xử lý `munmap_fake` / `mmap_fallback_free`. Tổng dung lượng = `6` OC + `6` `fb256` = **`12` pool `256 MB` (`3,072 MB` virtual)** + vẫn dư ~660 MB heap cho `gpua` (`192 MB`) và runtime.
     - Hạ `OC_POOL_BYTES` từ `384 MB` về `320 MB` (peak vật lý mới `59 MB`).
2. **FMOD audio lỗi `60`: Unity `2023.2.22f1` API 33 không rơi về `OpenSLES` khi `libaaudio.so` trả `NULL`**
   - Sửa (`source/wod_aaudio.c`, `source/libc_shim.c`, `source/jni_fake.c`):
     - Bổ sung đủ `10` hàm `AAudio*` còn thiếu (`setDirection`, `setDeviceId`, `setBufferCapacityInFrames`, `setFramesPerDataCallback`, `getBufferCapacityInFrames`, `getBufferSizeInFrames`, `setBufferSizeInFrames`, `getDeviceId`, `getXRunCount`, `isMMapUsed`) → phủ **`25/25`** (100%) ký hiệu `AAudio*` trong `libunity.so`.
     - Gỡ `"libaaudio.so"` khỏi `refuse[]` trong `dlopen_fake()` và đổi `OUTPUT_SAMPLE_RATE` trong `jni_fake.c` sang `"48000"` khớp `WOD_AAUDIO_RATE = 48000` (`libnx audout`).

### 7.3. Xác nhận Smoke Test (Build HW Test #3)
- `megabonk_nx.nro` (`23.98 MB`, 0 lỗi, 0 warning mới, NACP OK).
- Smoke test Ryujinx xác nhận: `fb256 slab reserved: 6 x 256 MB (1536 MB) @ 0x220000000`, `slot 1 -> 0x220000000`, `slot 2 -> 0x230000000` (**0 khoảng trống!**), `[gpua] GPU arena reserved: 192 MB contiguous` OK. Logs đã dọn sạch cho **HW Test #3**.

---

## 8. Kết quả Switch Thật Test #3 (Render + Audio OK!) & Bản Vá Cho Test #4

> Log gốc Switch thật Test #3 được sao lưu tại `temp/hw_test3_logs/`.

### 8.1. Cột mốc lớn đạt được (Test #3)
- **Vulkan NVK render thật 30+ frame trên Switch**:
  - `QueuePresentKHR #1..#10 -> 0` (swapchain `1280×720 fmt=37`, `3` ảnh, HUD ready).
  - `frame 0` (`5308.4 ms`, init scene/shader), `frame 1` (`730.6 ms`), `frame 2..10` (`28.3–40.2 ms`), từ `frame 11..19` sau khi tắt FastLoad chỉ còn **`3.6–5.0 ms/frame`**!
  - `perf.log`: `5.4,1,0.19,5308.43,5308.43,2086,40,40,1280x720`.
- **Âm thanh native AAudio 48 kHz + FMOD hoạt động sạch (`0` lỗi FMOD)**:
  - Phủ đủ `25/25` ký hiệu `AAudio*` (`wod_aaudio.c`).
  - `[aaudio] openStream: asked 24000 Hz 2 ch fmt=2 -> granted 48000 Hz burst=1024 audout=1`
  - `[aaudio] pump thread started (48000 Hz, 2 ch, fmt=2, burst=1024)`.
- **Bộ nhớ**: `7/7` OC slot (`virt=1792/1792 MB`, `phys=84/320 MB`) + `6/6` `fb256` slot (`0x7900..0x7950`, 0 gap) = `13` pool `256 MB` chạy thông đến qua frame 20+.

### 8.2. Hai lỗi cuối & Bản vá (Build HW Test #4)
1. **OOM khi Unity xin pool `256 MB` thứ #14 lúc nạp `TYPETREE` (`7.1 MB`, crash `far=0`, `lr=libunity.so+0x6431dc`)**
   - Sửa (`source/config.h`, `source/sd2_gpuarena.c`, `source/libc_shim.c`):
     - `MMAP_ARENA_RESERVE`: `64 MB → 16 MB`, `OC_POOL_BYTES`: `320 MB → 256 MB` (peak vật lý mới `84 MB`).
     - `GPUA_BYTES`: `192 MB → 160 MB` và **pre-warm `gpua_init()` ngay trong `cp_gpua_enable()`** trước khi `fb256` chiếm vùng cao.
     - Thêm pass 2 cho `oc_alloc_aligned256_locked()` cho phép lấy tail slot `>= 128 MB` khi ASLR chia đôi `StackRegion`.
     - Đổi `fb256_alloc()` sang `malloc` đo chính xác khoảng cách tới biên `256 MB` kế tiếp (`exact-pad`) để không lãng phí `256 MB` padding của `dlmalloc`, nâng tối đa lên `8 × 256 MB` (`14–15` pool tổng cộng).
2. **`IL2CPP: Java VM not initialized`**
   - Sửa (`source/main.c`): gọi thêm `libil2cpp.so` `JNI_OnLoad(fake_vm, NULL)` ngay sau `libunity.so` `JNI_OnLoad` và in thêm `[boot] oc_probe: alias=... sysres=...`.
3. **Giảm log spam**: đặt `vk_diag=0` trong `megabonk_nx/config.txt`.

### 8.3. Xác nhận Smoke Test (Build HW Test #4)
- Build sạch `megabonk_nx.nro` (`23.98 MB`, 0 lỗi, 0 warning mới, NACP OK).
- Smoke test Ryujinx xác nhận:
  - `[boot] mem: newlib=2674 MB, mmap arena=16 MB`
  - `[boot] oc_probe: alias=6144 MB sysres=0 MB hint_map=1 hint_unmap=1`
  - `[boot] libunity JNI_OnLoad returned 0x10006` / `[boot] libil2cpp JNI_OnLoad returned 0x10006`
  - `[gpua] GPU arena reserved: 160 MB contiguous`
  - **`[mmap] fb256 slab reserved: 7 x 256 MB (1792 MB) @ 0x220000000`** (`slot 1 -> 0x220000000`, `slot 2 -> 0x230000000`).
- Đã dọn sạch `megabonk_nx/logs/` sẵn sàng cho **HW Test #4**.

---

## 9. Chuyển sang OpenGLES3 (`switch-mesa`) + `23/23` `64 MB` Region Patch + Boehm GC Bridge (Ryujinx GLES3 Runs #1 → #4)

### 9.1. Kết quả HW Test #4 (Vulkan NVK) & Lý do chuyển sang `switch-mesa` OpenGLES3
- **HW Test #4** (`temp/hw_test4_logs/`) vẫn OOM tại `libunity.so+0x65bb40` (`far=0x50`) ở pool #14/#15 vì Unity `2023.2.22f1` giữ granularity `256 MB`/pool khi chưa patch allocator region.
- Ngoài ra `mesa-switch-sdk` NVK (`libnouveau_horizon.a`) bị Ryujinx Canary `1.4.18` từ chối ở `vkCreateDevice -> -2` (`0x195c`), trong khi `E:\!port\Heros-Adventure` (`59.87 FPS` trên Ryujinx) và các port khác dùng **`devkitPro` `switch-mesa` OpenGLES3**.
- Đã chuyển `megabonk_nx` sang **`switch-mesa` OpenGLES3** (`MISIDE_USE_VULKAN 0` trong `source/config.h`, `Makefile`, bọc `source/vk_bridge.c` trong `#if MISIDE_USE_VULKAN`, đóng gói lại pure-STORED `megabonk_nx/base.apk` với `gfx-threading-mode=0` + `background-job-worker-count=4`).

### 9.2. Các bản vá cố định đã kiểm chứng trên OpenBonk `0.1.45` (`libunity.so` & `libil2cpp.so`)
1. **`23/23` Allocator Region Patch (`256 MB -> 64 MB`)** — `source/mb_region_patch.h`, gọi từ `source/main.c` trước `so_finalize`:
   - Vá toàn bộ `23` site (`0x6566f4 .. 0x65fb10`), khớp 100% mẫu `Heros-Adventure/source/ha_region_patch.h`.
   - Đưa `MMAP_ARENA_ALIGN=64 MB`, `MMAP_ARENA_RESERVE=64 MB`, `OC_POOL_BYTES=768 MB` (`win_start` căn `64 MB` → `1,856 MB` / `29` slots), `GPUA_BYTES=384 MB` (`source/sd2_gpuarena.c`).
   - Kết quả: **`0` OOM**, `OC` peak chỉ `466/768 MB` (`virt=1216/1856 MB`)!
2. **`ChoreographerBase::Get()` → `NULL`** (`libunity.so+0x0090d6d8`):
   - `0xd10343ff, 0xf90053fe` → `0xd2800000, 0xd65f03c0` (`mov x0, #0; ret`). Khắc phục stall frame 16 trong Run #1.
3. **`WaitVSync` bypass** (`libunity.so+0x0090d508`, branch tại `+0x0090d534`):
   - `0x540000aa` → `0x14000005` (`b.ge +20 -> b +20`). Khắc phục stall frame 21 trong Run #2.
4. **Boehm GC Stop-the-World Bridge (`libil2cpp.so`)** — `source/libc_shim.c`:
   - Cập nhật đúng offset cho OpenBonk `0.1.45` (verified qua `objdump` tại `0x1833ba4..0x1833c98`, delta `0`):
     - `GC_START_ACK_OFF   = 0x3c34eb8`
     - `GC_SUSPEND_SIG_OFF = 0x3c34ebc` (`SIGPWR = 30`)
     - `GC_RESTART_SIG_OFF = 0x3c34ec0` (`SIGXCPU = 24`)
     - `GC_ACK_SEM_OFF     = 0x3e56e98`
   - 8 instruction guard words (`0x1833ba4`, `0x1833bc0`, `0x1833c5c`, `0x1833c60`, `0x1833c74`, `0x1833c78`, `0x1833c94`, `0x1833c98`).
5. **Chẩn đoán `abort_fake` / `exit_fake` & Vá Watchdog Teardown** — `source/{libc_shim.c, libc_shim.h, diag.c, diag.h, util.c, imports.c, unity_imports.c, main.c}`:
   - Run #3 crash ở `GuestThread.232` (`PC=strlen`, `LR=mkdir` sau `FindDevice=-1`, `X0=0xffffffff`) xảy ra 1s sau `ServiceAm Exit` do `abort()`/`exit()` chạy `fsdevUnmountAll()` mà không flush log hay dừng watchdog.
   - Đã thêm `abort_fake()` / `exit_fake()` (ghi `module+offset` từ `__builtin_return_address(0)`, dừng watchdog, gọi `debug_log_flush()`), thêm `diag_watchdog_stop()`, và guard `ensure_logs_dir()` chạy duy nhất 1 lần.

### 9.3. Kết quả xác minh Ryujinx Canary `1.4.18` OpenGLES3 Run #4
- **Build**: `megabonk_nx.nro` (`7,281,505 B` / `6.94 MB`), `0` error, NACP `Megabonk` / `Bánh Mì` / `1.0`.
- **Hiển thị thực tế** (`temp/ryujinx_gles3_run4_75s.png`, `temp/ryujinx_gles3_run4_100s.png`):
  - Vượt qua `Loading...` vào đầy đủ **3D `MEGABONK (real)` `MainMenu` (`version 0.1.45-beta`)** — hiển thị logo, các nút `PLAY`/`SETTINGS`/`English`/`DISCORD`/`CREDITS`/`EXIT`, tượng Moai, tháp đá, cây, rương, ngọn đuốc cháy, bầu trời mây.
  - Lưu ý quan sát hình ảnh: khu vực đồi tiền cảnh và nền các nút trên `MainMenu` hơi tối; cần đối chiếu trên Switch thật (kiểm tra lighting/gamma `MK.Toon` trên GLES3 nếu cần chỉnh).
- **Âm thanh**: `[aaudio] openStream: asked 24000 Hz 2 ch fmt=2 -> granted 48000 Hz burst=1024 audout=1`, `pump thread started`.
- **GC Bridge**:
  - `[gc] bridge guards OK (8 instruction words matched)`
  - `[gc] bridge offsets look VALID: suspend_sig=30 restart_sig=24 (il2cpp+0x3c34ebc / 0x3c34ec0) -- expected 30/24`
  - `[gc] stop-world suspend sig=30 -> acking via sem@il2cpp+0x3e56e98 (first time)`
  - `[gc] start-world restart sig=24 gate=1 (first time)`
- **Hiệu năng & Bộ nhớ (`perf.log`, `1280×720`, Docked)**:
  - `t=5.1s` frame `1`: `5046.2 ms`, `heap=1255 MB`, `gpua=45/45 MB`
  - `t=14.1s` frame `20`: `2.1 FPS`, `heap=1529 MB`, `gpua=245/380 MB`
  - `t=31.9s` frame `82`: load scene `14.4s`, `heap=1906 MB`, `gpua=356/380 MB`
  - `t=36.9s` frame `341`: `51.6 FPS` (`13.2 ms/frame`)
  - **`t=41.9s .. 87.0s` (frames `640 .. 3331`): khóa cứng `59.64–59.73 FPS` (`8.80–9.17 ms/frame`), `heap=1875–1905 MB`, `gpua=356–358 / 380 MB` (`384 MB` cap — còn dư `4 MB`!)**
  - `fb alloc`: `47 MB` tổng cộng (`7.6 + 10.1 + 13.5 + 16.0 MB`).
- **Ổn định**: **`0` `crash.log`**, **`0` `|E|` / `TryCrashEmulation` / `ServiceAm Exit`** trong log Ryujinx. Log đã lưu tại `temp/ryujinx_gles3_run4_logs/` và đã dọn sạch `megabonk_nx/logs/`.
- **Lưu ý tối ưu Switch thật**:
  - `gpua` peak `380/384 MB` (sát trần 99% ngay tại `MainMenu`) — nếu gameplay (`GeneratedMap`/`FinalBossMap`) spill/OOM, cân nhắc tăng `GPUA_BYTES` lên `448 MB` (`OC_POOL_BYTES` giảm về `704 MB`).
  - Mục tiêu **40–5x FPS** trên Tegra X1: `stock` thử `1152×648` hoặc `960×540` (+ `low_perf=1` nếu đông quái); `mild` OC (`1224/460.8 MHz`) thử `1280×720` hoặc `1152×648`.

---

## 10. Kết quả HW Test #5 (Switch Thật — GLES3) & Bản Vá Tối Ưu Tốc Độ Load + Độ Sáng Menu (Run #5 → #6)

### 10.1. Phát hiện từ HW Test #5 (`temp/hw_test5_gles3_logs/`)
- Trên Switch thật (`HANDHELD`, `stock`, `1280×720`), game chạy ổn định **2,700+ frame (`30–32.6 FPS` ở menu, `OC` peak `480/768 MB`, `gpua` peak `380/384 MB`, `0` crash)** và vào được tới `MapController requesting GeneratedMap scene`.
- **Nguyên nhân boot 83s & âm thanh trễ**:
  - Timeline gap lớn nhất: `+28.97s` tại frame 27 và `+54.07s` tại frame 86 (`stall.log`: **9/12 stall** nằm trong `_mesa_unpack_etc2_format <- st_UnmapTextureImage <- _mesa_CompressedTexSubImage2D` chạy đơn luồng).
  - `FastLoad` (`1785 MHz`) bị tắt sớm ở frame 25 trước 2 đợt load lớn nhất.
- **Nguyên nhân title menu tối (`max=53/255 → 64/255`)**:
  - Probe `UnityEngine.Time::get_*` qua `il2cpp_resolve_icall` xác nhận ở Run #5: `fc` tăng bình thường (`0 → 1214`), `ts=1.00`, nhưng **`dt = 0.00001s` và `udt = 0.00001s`** (`t` chỉ nhích `0.02 → 0.05s` sau 25 giây thực!) vì nhánh `libunity.so+0x8ec5d0` đọc đồng hồ VSync đóng băng (do `ChoreographerBase::Get() -> NULL` + bypass `WaitVSync`).
  - Hệ quả: fade-in màn hình `Photosensitivity Warning` / `MainMenu` chạy chậm ~**1,667 lần** (bị kẹt ở mức tối 20–25%).
  - Đã xác nhận EGL/GL **không** lỗi: `eglCreateWindowSurface attribs: 0x3086=0x3084 (LINEAR) | RGBA=8/8/8/8`, `0` lỗi compile shader, `0` lỗi link program, `GL_FRAMEBUFFER_SRGB` không hề được bật.

### 10.2. Các bản vá đã áp dụng (Build HW Test #6)
1. **3-core Fast ETC2/EAC Decoder** — `source/mb_etc2_fast.c` + `-Wl,--wrap,_mesa_unpack_etc2_format` trong `Makefile`:
   - Giải mã nhanh theo từng block 4×4 (1 pass, không re-parse 16×) cho 4 format nóng `0x12a` (`RGB8`), `0x12b` (`SRGB8`), `0x12e` (`RGBA8_EAC`), `0x12f` (`SRGB8_ALPHA8_EAC`), kèm self-check bit-exact với `__real__mesa_unpack_etc2_format` (nếu mismatch tự động fallback).
   - Chia strip theo 3 core (caller core 0 + 2 libnx persistent worker trên core 1 & 2, đồng bộ bằng `Semaphore`).
   - Đã sửa bug Planar-mode `bo` (`((b2 >> 3) & 0x18)` → `(b2 & 0x18)`) phát hiện bởi self-check Run #5.
2. **Smart `FastLoad` (`1785 MHz`)** — `source/sd2_boot.c`:
   - Giữ `FastLoad` bật đến `(frame_no >= 120 && fast_frames >= 30) || frame_no >= 300`, và tự bật lại nếu gặp frame load `> 500 ms`.
   - Thêm probe `UnityEngine.Time.*` vào dòng `[perf]` và gọi `mb_etc2_log_stats()`.
3. **`FrameTime` VSync-clock Patch** — `source/main.c` (`libunity.so+0x8ec5d0`):
   - Guarded 1-word patch: `0x1e281920` → `0x17fffffd` (`b 0x8ec5c4`, gọi `GetTimeSinceStartup()` trực tiếp để `TimeManager::SetTime` nhận wall-clock tiến thực sự).
4. **Cân đối `GPUA` / `OC_POOL`** — `source/sd2_gpuarena.c`, `source/config.h`:
   - `GPUA_BYTES`: `384 MB → 448 MB`; `OC_POOL_BYTES`: `768 MB → 704 MB` (giữ nguyên tổng RAM, dư +224 MB trên `OC` peak `480 MB`).
5. **Diagnostic wrappers** — `source/imports.c`: log `eglCreateWindowSurface` attribs / `EGL_GL_COLORSPACE`, shader compile / program link failures, và `glEnable(GL_FRAMEBUFFER_SRGB)`.

### 10.3. Kết quả xác minh Ryujinx Canary `1.4.18` Run #6 (`temp/ryujinx_gles3_run6_logs/`)
- **Build**: `megabonk_nx.nro` (`7,285,601 B` / `6.95 MB`), `0` error / `0` warning mới; `st_UnmapTextureImage` xác nhận gọi thẳng `__wrap__mesa_unpack_etc2_format`.
- **ETC2 Fast Path**:
  - `VERIFIED bit-exact` cho cả **4/4 format** (`0x12a`, `0x12b`, `0x12e`, `0x12f`), **`0` MISMATCH**.
  - `calls=3120 (fast=3120 real=0) mpix=175.76 total_ms=2314.0` (**100% fast path**).
- **`UnityEngine.Time` & Độ sáng UI**:
  - `t=1.51` (`frame=92`) → `t=6.08` (`frame=349`, `dt=0.01668`) → `t=11.09` (`frame=648`, `dt=0.01674`) → `t=16.10` (`frame=947`, `dt=0.01669`).
  - `temp/ryujinx_gles3_run6_50s.png` (`max=253`): `Photosensitivity Warning` đỏ + trắng rõ nét.
  - `temp/ryujinx_gles3_run6_65s.png` (`max=254`, trắng **`(254, 254, 254)`**, đỏ **`(253, 75, 75)`**): nút **`CONFIRM`** tự fade-in đúng thời gian thực ở **`59.65 FPS`**.
- **Hiệu năng & Bộ nhớ**: khóa **`59.6–59.7 FPS` (`9.2–9.4 ms/frame`)**, `gpua=418/445 MB` (`448 MB` cap), `heap=1815–1855 MB`, **`0` crash / `0` lỗi `|E|`**.
- Đã dọn sạch `megabonk_nx/logs/`, sẵn sàng cho **HW Test #6** trên Switch thật.

---

## 11. Phân tích HW Test #6 (Gameplay `GeneratedMap`), FPS Counter Không Nền & Tối ưu Bước 1 (Run #7)

### 11.1. Số liệu thực tế HW Test #6 (`temp/hw_test6_gles3_logs/`, `HANDHELD`, `stock`, `1280×720`, `vsync=1`)
- **Tốc độ load cải thiện 2.7×**:
  - `MainMenu` ready: **`99s → 36.3s`** (`frame 98 = 18.2s`, `ETC2` `3,120/3,120` fast bit-exact **`1,332.3 ms`** cho `175.76 MPix`).
  - `GeneratedMap` (`MapForest`, `StageForest1`) load: `16.9s` (`frame 509`), tạo thêm RT `MinimapTexture` (`256×256`), `ChestOpening` (`1920×1080`), `MapTexture` (`1024×1024`), spawn `14` shrines.
- **FPS thực tế (0 crash)**:
  - `MainMenu`: **`24.6–29.0 FPS`** (`34.2–40.0 ms/frame`).
  - `GeneratedMap`: **`14.1–19.9 FPS`** (`49.8–70.5 ms/frame`).
- **Bộ nhớ**: `OC` peak `469/704 MB` (`virt=1537/1920 MB`), `gpua` peak `444/448 MB`, `heap=1857–1978 MB`, `fb alloc 63 MB`.
- **4 điểm nghẽn hiệu năng phát hiện**:
  1. **Bậc thang VSync 3-VBlank**: `perf.log` khóa cứng ở **`49.81 ms` (`19.93–19.94 FPS`)** vì `swap_interval=1` làm mọi frame > `33.3 ms` bị nhảy xuống `50 ms` (`20 FPS`).
  2. **Quá tải GPU Handheld Stock (`307.2 MHz`)**: đang render full `1280×720` kèm nguyên bộ hiệu ứng PC trong `config.json` (`ambient_occlusion=1`, `bloom=1`, `soft_particles=1`, `shadow_quality=1`, `grass_quality=1`) + RT `ChestOpening` `1920×1080`.
  3. **Bug `FastLoad` re-boost tắt ngay sau 1 frame**: ở frame `509` bật lại boost nhưng `frame_no >= 120` + `fast_frames` khiến nó tắt ngay ở frame `510`.
  4. **Overhead driver & diagnostic**: `glGetShaderiv`/`glGetProgramiv` đồng bộ ở Run #5–#6 và Mesa GL error checking mặc định.

### 11.2. Thay đổi đã áp dụng (Build HW Test #7 — `megabonk_nx.nro` `7,289,697 B`)
- **FPS counter góc trái không nền** — `source/mb_overlay.{h,c}`, gọi từ `egl_SwapBuffers_log()` (`source/imports.c`):
  - Dùng `glScissor` + `glClear` trên FBO 0 (0 shader/texture/VAO side effect, **không có khung nền**), font 5×7 scale 2 tại `(16, 16)` xanh lá `(0.25, 1.0, 0.25)` + bóng đen `(17, 17)`. Bật/tắt nóng bằng `L + R + Minus` (`show_fps=1`).
- **`MESA_NO_ERROR=1`** (`source/main.c`) & gỡ wrapper `glGetShaderiv`/`glGetProgramiv`/`glEnable` đồng bộ (`source/imports.c`).
- **`vsync=1|0`** (`source/sd2_config.{h,c}`, `megabonk_nx/config.txt`, `source/android_native_unity.c`, `egl_SwapInterval_log` trong `source/imports.c` & `source/unity_imports.c`).
- **Fix `FastLoad` re-boost** (`source/sd2_boot.c`): dùng `boost_start_frame` so với frame bắt đầu re-boost (`fast_frames >= 15 || bf >= 120`).
- **Tách đo `cpu_ms_avg` / `swap_ms_avg`** trong `perf.log` và `[perf]` (`mb_perf_record_swap` đo `eglSwapBuffers`).

### 11.3. Xác minh Ryujinx Canary `1.4.18` Run #7 (`temp/ryujinx_gles3_run7_logs/`)
- **Overlay**: `temp/ryujinx_gles3_run7_60s.png` và `temp/ryujinx_gles3_run7_fps_crop.png` xác nhận chữ **`60 FPS`** xanh lá sắc nét ở góc trên trái, **không nền** (`160` pixel xanh lá sáng).
- **Telemetry**: `perf.log` ghi đúng `cpu_ms_avg` & `swap_ms_avg`: `59.64 FPS`, `frame_ms=10.80ms` (`cpu=10.57ms`, `swap=0.23ms`), `MESA_NO_ERROR=1`, `eglSwapInterval req=1 -> applied=1`, `ETC2` `3,120/3,120` fast (`0` mismatch), `0` crash / `0` `|E|`.

---

## 12. Phân tích HW Test #7 & Tối ưu Thuần Code (MT GLES3 — Build HW Test #8)

### 12.1. Phát hiện từ HW Test #7 (`temp/hw_test7_gles3_logs/`, `HANDHELD`, `stock`, `1280×720`, `vsync=1`, `0` crash)
- **Screenshot Settings → Video mặc định** (`31 FPS` xanh lá góc trái): `Low performance mode=Off`, `Grass=Medium`, `Shadow=Soft`, `Shadow Res=Low`, `AA=x2`, `Soft Particles=On`, `Bloom=Fast`, `Motion Blur=Off`, `Ambient Occlusion=On`. Toàn bộ thiết lập đồ họa, `1280×720`, `oc_mode=stock`, `low_perf=0` được giữ nguyên 100%.
- **Smoking gun #1 — `ApmCpuBoostMode_FastLoad` bóp GPU về `76.8 MHz`**:
  - `MainMenu` (`FastLoad` ON, `t=39.9..44.9s`): **`59.42–59.58 FPS`** (`13.71–15.18 ms`, `swap=0.28 ms`).
  - `MainMenu` (`FastLoad` OFF, `t=49.9..100.0s`): **`29.60–36.28 FPS`** (`26.58–33.43 ms`, `swap=0.33–0.34 ms`).
  - `GeneratedMap` ngay sau load `14.4s` (`frame 3071`, `FastLoad` re-boost ON): **`8.89–9.52 FPS`** (`101.65–109.08 ms`, `swap=0.20–0.22 ms`).
  - Ngay khi `FastLoad` tắt (`frame 3297..3967`, `t=151..186.7s`): nhảy thẳng từ **`9.5 → 15.68–24.57 FPS`** (`40.41–63.22 ms`, `swap=0.29–0.33 ms`).
- **Smoking gun #2 — `gpua` chạm trần `444/448 MB` (99.1%)** gây quét bitmap chậm và tràn allocation sang newlib.
- **CPU+GPU tuần tự**: đơn luồng GLES3 (`gfx-threading-mode=0`, `gfx-disable-mt-rendering=1`) làm `UnityMain` phải gánh cả render submission và game logic.

### 12.2. Các tối ưu thuần code đã áp dụng (Build HW Test #8)
1. **Boot-only `FastLoad` & Atomic Swap Counter** — `source/sd2_boot.c`:
   - Xóa hẳn nhánh `FastLoad` re-boost giữa game; tắt boot boost khi `(frame_no >= 100 && fast_frames >= 5) || frame_no >= 140`.
   - Chuyển `g_swap_ns_sum`/`g_swap_count` sang `__atomic_fetch_add`/`__atomic_exchange_n` để an toàn khi `UnityGfxDeviceWorker` gọi `eglSwapBuffers` từ Core 1.
2. **Multi-Threaded GLES3 & Pure `ZIP_STORED` `base.apk`** — `megabonk_nx/assets/bin/Data/boot.config`, `tools/stage_sd.ps1`, `megabonk_nx/base.apk`:
   - Bật `gfx-disable-mt-rendering=0`, `gfx-threading-mode=1`, `gfx-enable-gfx-jobs=1`, `gc-max-time-slice=3` (`background-job-worker-count=4`).
   - **Phát hiện bug đóng gói**: `.NET Framework` `ZipArchive` `CompressionLevel.NoCompression` vẫn ghi method `8` (DEFLATE); đã chuyển `tools/stage_sd.ps1` sang Python `zipfile.ZIP_STORED` (`19` entries, `bad_non_stored=0`, `19,082,453 B`).
3. **Ghim Core, Tăng Worker Stack & Giảm Wakeup Rảnh** — `source/diag.c`, `source/imports.c`, `source/libc_shim.c`:
   - `diag_set_name()` ghim `UnityGfxDevice`/`Job.worker 0` → `ideal_core=1`, `Job.worker 1`/`Background Job`/`Loading.`/`FMOD` → `ideal_core=2` (`mask=0x7`).
   - Tăng non-main worker `min_stack` từ `256 KB` → `512 KB` (cho `UnityGfxDeviceWorker` chạy Mesa GLSL/NIR compiler).
   - Tăng `COND_WAIT_CAP_MS` `16 → 250` và `futex_impl` cap `16 ms → 100 ms`.
   - Gỡ wrapper `gl_ShaderSource_log` / `shader_fixups` (MVGL cũ), gọi thẳng `glShaderSource`.
4. **Cache FPS Overlay Rects** — `source/mb_overlay.c`: cache `g_rects[96]`, chỉ rebuild khi `g_fps_val`/`fb_w`/`fb_h` đổi; chỉ gọi `glClearColor` 2 lần/frame (giữ nguyên giao diện xanh lá không nền).
5. **Cân đối `GPUA` / `OC_POOL` & VSync Mặc Định** — `source/sd2_gpuarena.c`, `source/config.h`, `source/sd2_config.c`, `megabonk_nx/config.txt`, `config.txt.example`:
   - `GPUA_BYTES`: `448 MB → 480 MB`; `OC_POOL_BYTES`: `704 MB → 672 MB`.
   - `vsync=0` mặc định (xóa bậc thang VSync 20/30 FPS; giữ nguyên `1280×720`, `oc_mode=stock`, `low_perf=0`).

### 12.3. Xác minh Ryujinx Canary `1.4.18` Run #8 (`temp/ryujinx_gles3_run8_logs/`)
- **Build**: `megabonk_nx.nro` (`7,289,697 B` / `6.95 MB`), `base.apk` (`19,082,453 B`, pure `ZIP_STORED`), `0` lỗi / `0` warning mới.
- **MT GLES3**: `[wd] pinned UnityGfxDeviceWorker -> ideal_core=1 mask=0x7 rc=0x0` (TID `244`).
- **Hiệu năng vs Run #7**:
  - Run #7 (ST GLES3): `10.80 ms/frame` (`cpu=10.57 ms`, `swap=0.23 ms`).
  - **Run #8 (MT GLES3)**: **`5.59–5.74 ms/frame`** (`cpu=5.39–5.55 ms`, `swap=0.19–0.20 ms`) — **giảm ~48% thời gian frame main-thread (~1.9× nhanh hơn!)**, `59.66–59.72 FPS`.
- **Kiểm tra khác**: `eglSwapInterval req=1 -> applied=0`, `gpua` `480 MB` (`live=393 MB`, `peak=478 MB` — hết spill!), `oc` `672 MB` (`peak=455 MB`), `ETC2` `3,120/3,120` fast (`0` mismatch), `GC` `30/24` ack OK, `AAudio` `48 kHz` OK, `FastLoad OFF at frame 100`, `dt=0.01666–0.01675s`, **`0` `crash.log`**, **`0` Ryujinx `|E|`**.
- **Screenshot**: `temp/ryujinx_gles3_run8_60s.png` — sáng rõ, `59 FPS` xanh lá không nền nét góc trái.

---

## 13. Phân tích HW Test #8, Real 2-Pass GCC 16.1.0 PGO, `1152×648` & Hot-Path Fixes (Build HW Test #9)

### 13.1. Số liệu thực tế HW Test #8 (`temp/hw_test8_gles3_logs/`, `HANDHELD`, `1280×720`, `vsync=0`, `oc_mode=stock`, `0` crash)
- **Đã xóa sạch cú tụt `9.5 FPS`** khi vào `GeneratedMap` (bỏ `FastLoad` re-boost hiệu quả 100%!).
- `MainMenu`: `59.4 FPS` (`FastLoad` ON) → **`29.3–37.9 FPS`** (`FastLoad` OFF).
- `GeneratedMap` (`MapForest`): **`16.7–23.5 FPS`** (`42.2–59.2 ms/frame`, `swap=0.23–0.34 ms`).
- **Lưu ý quan trọng**: log ghi `[clocks] oc_mode=stock` (`oc=0`), nên wrapper **không** tự nâng xung; nếu người dùng bật `sys-clk` bên ngoài, build trước chưa có readout MHz thực. Ngoài ra `perf.log` vẫn còn 3–4 cửa sổ khóa `49.83–49.87 ms` (`19.93–19.94 FPS`) vì `switch-mesa` `nwindow` / Unity VSync nội bộ ở `1280×720`.
- `gpua`: peak `476/480 MB` (đã hấp thụ đủ buffer trước đây bị spill sang newlib); `OC`: peak `492/672 MB`.
- **Giới hạn của PGO cần ghi rõ**: GCC PGO tối ưu code wrapper (`megabonk_nx.nro`: `jni_fake`, `libc_shim`, `imports`, `unity_jni`, `mb_etc2_fast`, `sd2_gpuarena`, `mb_overlay`, `opensles`, `wod_aaudio`), **không** biên dịch lại các binary dựng sẵn (`libunity.so`, `libil2cpp.so`, `switch-mesa` `libEGL.a`).

### 13.2. Các thay đổi đã áp dụng (Build HW Test #9 — `megabonk_nx.nro` `7,297,889 B`)
1. **Độ phân giải mặc định `1152×648` (-19% pixels / RT & SSAO bandwidth, đúng tỷ lệ 16:9)** — `source/config.h`, `source/sd2_config.c`, `megabonk_nx/config.txt`, `config.txt.example`, `source/mb_jni.c`:
   - Đổi `CP_FORCE_SCREEN_W/H` & `CP_DOCKED_SCREEN_W/H` sang `1152×648`.
   - Override `Screenmanager Resolution Width/Height` trong `mb_pref_get_int()` để `prefs.kv` cũ (`1280`/`720`) trên SD không ghi đè `1152×648`.
2. **1-Draw-Call Cached VAO FPS Overlay** — `source/mb_overlay.c`:
   - Chuyển sang `#include <GLES3/gl3.h>`, shader `#version 100`, 1 VAO/VBO (5 float/vert: `x, y, r, g, b`), chỉ upload lại khi đổi FPS/FB size, phát **duy nhất 1 `glDrawArrays(GL_TRIANGLES)`** mỗi frame (thay thế 80–100 `glScissor`+`glClear` gọi `u_blitter`). Có fallback scissor-clear nếu shader fail.
3. **64-Bit L1D-Resident GPU Arena Bitmap** — `source/sd2_gpuarena.c`:
   - Đổi `uint8_t *gpua_used` (`120 KB`) → `uint64_t *gpua_bits` (**`15 KB`, nằm gọn trong Tegra X1 32 KB L1D cache**), bỏ qua nguyên word đầy `~0ULL`, nhảy thẳng bit `0` bằng `__builtin_ctzll`, khóa `gpua_lock` quanh `gpua_runlen[i]` trong `__wrap_realloc`.
4. **Dành riêng Core 1 cho `UnityGfxDeviceWorker`** — `source/diag.c`:
   - Chỉ `UnityGfxDevice` được ghim `ideal_core=1`; `Job.worker 0` chuyển sang `ideal_core=2` cùng `Job.worker 1`/`Background Job`/`Loading.`/`FMOD` (`mask=0x7`).
5. **Read-Only Live Hardware Clocks Probe** — `source/nx_clocks.{h,c}`, `source/sd2_boot.c`:
   - `nx_clocks_log_live()` đọc `PcvModuleId_CpuBus`, `PcvModuleId_GPU`, `PcvModuleId_EMC` **chỉ đọc** (không gọi `clkrstSetClockRate`; ở `oc_mode=stock` tự `clkrstExit()` ngay nên không đụng `sys-clk`). Gọi lúc boot và ngay sau `FastLoad OFF`.
6. **Gỡ Flush Đồng Bộ & Branch Hints** — `source/util.c`, `source/libc_shim.c`, `source/imports.c`:
   - Bỏ `[loop]`, `[io]`, `[gfx]` khỏi danh sách `fflush()` đồng bộ trong `log_is_important()` (vẫn flush định kỳ 2s + khi save/crash).
   - Thêm `MB_LIKELY`/`MB_UNLIKELY` trên hot path của `futex_impl`, `pthread_mutex_lock_fake`, `pthread_mutex_unlock_fake`, `pthread_cond_wait_fake`.
7. **Real 2-Pass GCC 16.1.0 PGO + `-O3`** — `Makefile`, `source/sd2_boot.c`:
   - Đổi `-O2` → `-O3 -fno-omit-frame-pointer -ffunction-sections -fdata-sections` + `-Wl,--gc-sections` (giữ `-fno-omit-frame-pointer` để backtrace `x29` vẫn chuẩn).
   - **Fix lỗi đường dẫn `libgcov` trên Windows host**: `aarch64-none-elf-gcc` nhúng `pgo_data\E~\!port\Megabonk\temp\build\*.gcda` với `\`, trong khi `libgcov` trên Switch tìm `/`. Giải quyết gọn bằng `-fprofile-prefix-path='E:\!port\Megabonk\temp\build'` + `__wrap_fopen` (chỉ có trong `PGO=gen`) chuyển `\` → `/` cho file `.gcda`.
   - Pass 1 (Ryujinx, dump tại `frame 600`): thu đủ **`34/34` file `.gcda` (`112,680 B`)** trong `temp/pgo_data/`.
   - Pass 2 (`make PGO=use -j4` với `-Wno-error=coverage-mismatch` cho duy nhất `cp_boot_and_run` vì có `#ifdef MB_PGO_GEN`): **33/34 file khớp 100%**, bản production `7,297,889 B` chứa **`0` symbol `__gcov_init`/`__gcov_dump`/`__wrap_fopen`**.

### 13.3. Xác minh Ryujinx Canary `1.4.18` Run #9 (`temp/ryujinx_gles3_run9_logs/`)
- **`ETC2` decode tăng tốc 1.59×** nhờ `-O3` + PGO: `2,915.4 ms` (Run #8) → **`1,834.1 ms`** (`3,120/3,120` fast bit-exact, `0` mismatch).
- **Resolution `1152×648`**: xác nhận đồng nhất ở `cfg`, `nwindow`, `Screenmanager Resolution Width/Height`, và `perf.log`.
- **1-draw-call VAO overlay**: [ryujinx_gles3_run9_60s.png](file:///e:/!port/Megabonk/temp/ryujinx_gles3_run9_60s.png) — chữ **`60 FPS`** xanh lá sắc nét góc trái không nền, `Photosensitivity Warning` + `CONFIRM` sáng chuẩn, không crop/méo.
- **Hiệu năng & ổn định**: **`59.68–59.73 FPS`** (`5.61–5.90 ms/frame`, `cpu=5.40–5.70 ms`, `swap=0.19–0.20 ms`), `UnityGfxDeviceWorker` riêng Core 1 (`rc=0x0`), `gpua=391/476 MB` (`480 MB` cap), `GC 30/24` OK, `AAudio 48 kHz` OK, `dt=0.01669s`, `vsync=0`, **`0` `crash.log`**, **`0` Ryujinx `|E|`**.

---

## 14. Phân tích HW Test #9, `1072×603`, Sửa Khựng Save & Bản `PGO=gen` Thu Profile Cảnh 3D Nặng (Build HW Test #10)

### 14.1. Phát hiện chính từ HW Test #9 (`temp/hw_test9_gles3_logs/`, `HANDHELD`, `1152×648`, `vsync=0`, `0` crash)
- **Live clock probe phát hiện Switch đang chạy stock clock**:
  - `[clocks] live hw: CPU=1020 MHz GPU=307 MHz EMC=1331 MHz (oc_mode=0)` (cả lúc boot lẫn sau `FastLoad OFF`)!
- **Cải thiện đo được so với HW Test #8 (`1280×720`)**:
  - `ETC2` decode: `1,315.0 ms` → **`719.0 ms`** (**1.83× nhanh hơn!**)
  - `MainMenu`: `29.3–37.9 FPS` → **`51.1–59.6 FPS`** (**+50%!**)
  - `GeneratedMap`: `16.7–23.5 FPS` → **`19.4–27.1 FPS`** (`36.6–51.2 ms/frame`, `swap=0.23–0.39 ms`).
- **3 điểm nghẽn còn lại đã xác định từ log**:
  1. **Khựng `225–395 ms` mỗi khi lưu `stats.json`/`config.json`**: `commit_write_fd()` gọi `fsdevCommitDevice("sdmc")` đồng bộ ngay trên main thread mỗi lần đóng file ghi!
  2. **Spam 1 Hz `Unity: OpenBonk leaderboard queue could not be saved`**: vì mang prefix `Unity:`, mỗi giây lại kích hoạt `fflush(g_logf)` đồng bộ.
  3. **Boot `FastLoad` tắt ở `frame 100`**, trước khi xong màn load `frame 122` (`22.8s`).

### 14.2. Thay đổi đã áp dụng (Build HW Test #10 — `PGO=gen`, `7,711,585 B`)
1. **Độ phân giải mặc định `1072×603`** (-13.4% pixel vs `1152×648`, -29.9% vs `1280×720`) — `source/config.h`, `source/sd2_config.c`, `megabonk_nx/config.txt`, `config.txt.example` (`mb_jni.c` tự override `Screenmanager Resolution Width/Height`).
2. **Xóa khựng save `225–395 ms`** — `source/libc_shim.c`: gỡ `fsdevCommitDevice("sdmc")` khỏi `commit_write_fd()` (giữ `nx_sd_dirty=1`, commit định kỳ mỗi 600 frame và ngay khi HOME/exit qua `nx_applet_hook`).
3. **Lọc spam leaderboard 1 Hz** — `source/util.c`: thêm `"OpenBonk leaderboard queue could not be saved"` vào `debug_log_is_noisy()`.
4. **Kéo dài boot-only `FastLoad`** — `source/sd2_boot.c`: tắt ở `(frame_no >= 160 && fast_frames >= 20) || frame_no >= 240` (vẫn boot-only, không bao giờ re-boost trong gameplay).
5. **Telemetry xung nhịp live mỗi 5s** — `source/nx_clocks.{h,c}`, `source/sd2_boot.c`: thêm `nx_clocks_get_live()` (chỉ đọc, không đụng `sys-clk`), ghi thêm `clk=CPU/GPU/EMC` vào `[perf]` và cột `,clk_cpu,clk_gpu,clk_emc` vào `perf.log`.
6. **Hệ thống dump PGO tối ưu cho Switch thật (0 CFG mismatch ở Pass 2!)** — `source/sd2_boot.c`, `source/main.c`, `source/sd2_input.c`:
   - Tách `mb_pgo_dump_now(reason)` (`__gcov_dump` + `__gcov_reset` + `fsdevCommitDevice("sdmc")`, có `Mutex` chống đụng độ) và `mb_pgo_tick(frame_no)` dạng `noinline` gọi vô điều kiện ở cả `PGO=gen` và `PGO=use`.
   - Tự xuất mỗi **`900` frame**, khi bấm **`L + R + Plus`**, khi bấm **HOME / mất focus** (`nx_applet_hook`), và khi thoát sạch.

### 14.3. Xác minh Ryujinx Canary `1.4.18` Run #10 (`temp/ryujinx_gles3_run10_logs/`)
- `1072×603` (chiều cao lẻ): render nét 100%, không crop/méo/lệch stride ([ryujinx_gles3_run10_60s.png](file:///e:/!port/Megabonk/temp/ryujinx_gles3_run10_60s.png)), `60 FPS` xanh lá không nền chuẩn, `perf.log` ghi `1072x603,0,0,0`.
- **PGO export**: `[pgo] dumped & committed .gcda (periodic-900f)`, **`34/34` file `.gcda` (`113,016 B`)**.
- **`FastLoad`**: `OFF at frame 160`. Ổn định: `59.6 FPS` (`5.60–6.33 ms/frame` ngay cả khi đang chạy `PGO=gen`), `ETC2 3,120/3,120` fast (`0` mismatch), `GC 30/24` OK, `AAudio 48 kHz` OK, **`0` `crash.log`**, **`0` `|E|`**.
- Đã xóa `megabonk_nx/pgo_data/` sau Run #10 để không lẫn profile Ryujinx với profile cảnh 3D nặng thu trên Switch thật.

---

## 15. Kết quả HW Test #10 (Switch PGO Pass 1) & Final Release Build (`PGO=use` + Crash-Only Config)

### 15.1. Số liệu thực tế HW Test #10 (`temp/hw_test10_gles3_logs/`, `1072×603`, `HANDHELD`, `vsync=0`, `PGO=gen`, `0` crash)
- Thời lượng chạy: **`424.6s` (~7 phút), `10,585` frame**, **`0` crash**.
- Xung nhịp thực tế đo liên tục mỗi 5s:
  - Lúc boot (`FastLoad` ON): `CPU=1785 MHz / GPU=76 MHz / EMC=1331 MHz` (`FastLoad OFF at frame 160`).
  - Toàn bộ gameplay (`t=34.3..424.6s`): **`CPU=1020 MHz / GPU=307 MHz / EMC=1331 MHz`** (`oc_mode=0`).
- FPS thực tế **ngay cả khi còn mang overhead `PGO=gen` ở stock clock**:
  - `MainMenu`: **`46.0–54.1 FPS`** (`10.2–12.8 ms`).
  - Early/mid `GeneratedMap`: **`37.4–54.0 FPS`** (`15.1–26.5 ms`).
  - Steady heavy combat: **`23.1–34.0 FPS`** (late swarm `17.4–24.1 FPS`).
- Profile thu được (`temp/hw_test10_pgo_data/` & `temp/pgo_data/`): **`34/34` file `.gcda` (`113,800 B`, `0` file 0-byte)** qua `periodic-900f` (11 lần) + `hotkey-LR+Plus` + `applet_hook` + `shutdown`.
- `gpua`: peak `475/480 MB` (ổn định 100%); `ETC2`: `3,120/3,120` fast bit-exact (`1,507.6 ms` khi có instrumentation).

### 15.2. Final Release Build (`megabonk_nx.nro` `7,310,177 B`) & Crash-Only Config
- **Config Release (`log=0`, `debug=0`)**:
  - `source/sd2_config.c`, `megabonk_nx/config.txt`, `config.txt.example`: mặc định `log=0`, `debug=0` (giữ `width=1072`, `height=603`, `vsync=0`, `oc_mode=stock`, `show_fps=1`, `low_perf=0`, `lua_mods=1`).
  - `source/util.c`: `crashPrintf()` chỉ mirror sang `megabonk_nx.log` khi `sd2_config.log != 0`; ở Release mode, crash **chỉ ghi duy nhất `logs/crash.log`**.
  - `source/main.c` & `source/sd2_boot.c`: bỏ qua `diag_watchdog_start()`/`stop()` và telemetry 5s (`mallinfo`/`clkrst`) khi `log=0` để giải phóng hoàn toàn overhead nền.
- **Build**: `make PGO=use -j4` bằng profile Switch thật (`31/34` file khớp 100%, duy nhất 3 hàm có gate Release `main`/`cp_boot_and_run`/`crashPrintf` tự bỏ qua mismatch), **`0` error**, **`0` symbol `__gcov_init`/`__gcov_dump`/`__gcov_reset`/`__wrap_fopen`**.

### 15.3. Xác minh Ryujinx Canary `1.4.18` Run #11 (Release)
- `megabonk_nx/logs/`: **`0` file** (không tạo `megabonk_nx.log`, `perf.log`, `stall.log`, `crash.log`, `pgo_data/`).
- Screenshot [ryujinx_gles3_run11_60s.png](file:///e:/!port/Megabonk/temp/ryujinx_gles3_run11_60s.png): sáng rõ, `60 FPS` xanh lá nét góc trái không nền, `1072×603` chuẩn tỷ lệ.
- Log Ryujinx (`temp/ryujinx_gles3_run11_emu.log`): **`0` lỗi `|E|`**.

---

## 16. Release `v1.0.1` — Tự động tạo `base.apk` pure-`ZIP_STORED` & nâng cấp `boot.config` trên Switch

### 16.1. Lý do & thiết kế (`source/mb_baseapk.{h,c}`)
- Không phân phối `base.apk` (`19.08 MB`) trong GitHub Release vì chứa trực tiếp dữ liệu game/Unity bản quyền (`global-metadata.dat`, `globalgamemanagers*`, `unity default resources`).
- Thay vào đó, `megabonk_nx.nro` `v1.0.1` tích hợp **`mb_ensure_base_apk(DATA_ROOT)`** chạy ngay sau `check_data()` (lúc `FastLoad` CPU boost đang bật, trước `load_module`):
  1. **Tự nâng cấp `assets/bin/Data/boot.config`**: kiểm tra có đủ `background-job-worker-count=` và `gfx-threading-mode=1`; nếu thiếu hoặc chưa có file thì ghi bản chuẩn MT GLES3 `271 B` (`gfx-disable-mt-rendering=0`, `gfx-threading-mode=1`, `gfx-enable-gfx-jobs=1`, `gc-max-time-slice=3`, `background-job-worker-count=4`).
  2. **Fast-path validator (`is_valid_base_apk`)**: ở các lần mở sau (`!boot_cfg_updated`), chỉ đọc 22-byte EOCD + Central Directory để xác nhận pure `ZIP_STORED` (method `0`), `comp_size == uncomp_size`, có `global-metadata.dat` và `boot.config` đúng kích thước (< 1 ms, không rebuild lại).
  3. **Atomic pure `ZIP_STORED` builder**: duyệt đệ quy `assets/` (bỏ qua `._*`, `assets/dexopt`, `assets/openbonk-diagnostic`, `assets/openbonk-migrations`, `*.obb`), sắp xếp đường dẫn ổn định, dùng `zlib` `crc32` (buffer `128 KB`), ghi ra `base.apk.tmp`, kiểm tra `fflush`/`fclose`, đổi tên nguyên tử thành `base.apk` rồi `fsdevCommitDevice("sdmc")`.
- `source/main.c`: bỏ bắt buộc `assets/bin/Data/boot.config` khỏi `check_data()` và cập nhật hướng dẫn lỗi khi thiếu dữ liệu; `Makefile`: `APP_VERSION := 1.0.1`.

### 16.2. Build & Xác minh Ryujinx Run #12 (`v1.0.1`)
- **Build**: `make clean && make PGO=use -j4` bằng profile Switch thật (`temp/pgo_data/`, `34/34` `.gcda`) → `megabonk_nx.nro` (**`7,314,273 B` / `6.98 MB`**), NACP `Title='Megabonk'`, `Author='Bánh Mì'`, `Version='1.0.1'`, **`0` symbol `__gcov_init`/`__gcov_dump`/`__gcov_reset`/`__wrap_fopen`**.
- **Ryujinx Run #12** (`temp/ryujinx_v101_emu.log`, khởi chạy từ trạng thái **xóa `base.apk` + khôi phục `boot.config` gốc `199 B`** trích từ `OpenBonk 0.1.45.apk`):
  - Tự nâng cấp `assets/bin/Data/boot.config`: `199 B → 271 B` (`background-job-worker-count=4`, `gfx-threading-mode=1`).
  - Tự đóng gói `base.apk`: **`19,082,453 B`** (**khớp đúng từng byte** với bản Python `stage_sd.ps1`!), `19` entries, `0` non-stored (`ZIP_STORED` 100%), `zipfile.testzip() == None`, `boot.config` trong `base.apk` khớp 100% file rời, SHA-256 `600AA1C309332C14F498198EABCE19974E903246032D4D49087F1D638D86B913`.
  - Unity load `base.apk` & shader compile OK (`00:00:49.753`), `FastLoad OFF` (`00:00:53.484`), **`LOGS_COUNT=0`**, **`EMU_ERR_LINES=0`**.

---

## 17. Release `v1.0.2` — Phân tích 2 crash người dùng (`crash 1` & `crash 2`) & bật lại IL2CPP Boehm GC

### 17.1. Phân tích crash (`temp/hw_user_crashes_v101/crash {1,2}/crash.log`)
- Cả 2 crash đều **trùng khít 100% chữ ký**:
  - `type=0x101  esr=92000045  far=0000000000000000`
  - `pc=libil2cpp.so+0x17f6284` (`lr=libil2cpp.so+0x17f6284`) — `str x19, [x0]` với `x0=0`
  - `bt #00 libil2cpp.so+0x1818590` (`Runtime::Invoke`), `#01/#02` NRO trampoline
- Disassembly `libil2cpp.so`:
  - `0x17f61ac` (`il2cpp_array_new_specific`) gọi `0x182c680` (`GC_generic_malloc_inner(size, PTRFREE)`) → trả về **`NULL` (`x0=0`)** → `0x17f6284` ghi `str x19, [x0]` → NULL deref!
- **Nguyên nhân gốc**: `source/config.h` vẫn để `CP_DISABLE_IL2CPP_GC 1` từ Phase 3 bring-up. Đối chiếu `HW Test #10` (`temp/hw_test10_gles3_logs/`):
  - `perf.log`: `heap_used_mb` tăng đều một chiều từ **`1,846 MB → 2,080 MB`** trong ~7 phút (**`~33 MB/phút`** không bao giờ giảm).
  - `megabonk_nx.log`: `fb alloc 16.0 MB` lặp lại liên tục (`7→17→31→47→63→79→95→111→127→143→159→175 MB`), cứ ~40–45 giây xin thêm một block `16 MB` cho Boehm heap → cạn sạch RAM sau ~10–15 phút chơi.
- Trong khi đó, `pthread_kill_gc` bridge trong `source/libc_shim.c` đã có đủ **4 GC globals** (`0x3c34eb8/ebc/ec0`, `0x3e56e98`) và **8 instruction guard words** đã khớp 100% với `libil2cpp.so` `0.1.45` (cùng cấu hình `CP_DISABLE_IL2CPP_GC 0` như `miside-nx` và `heros-adventure-nx`).

### 17.2. Thay đổi & xác minh Ryujinx Runs #13A / #13B (`v1.0.2`)
- **Code**:
  - `source/config.h`: đổi `CP_DISABLE_IL2CPP_GC` từ `1` → `0`.
  - `source/sd2_boot.c`: log trạng thái `il2cpp_gc_is_disabled`/`il2cpp_gc_is_incremental` lúc boot và thêm telemetry `gc=%u/%uMB` (`il2cpp_gc_get_used_size` / `il2cpp_gc_get_heap_size`) mỗi 5s khi `log=1` (0 overhead ở Release `log=0`, giữ nguyên schema CSV `perf.log`).
  - `Makefile` / `source/main.c` / `tools/build.ps1`: nâng phiên bản lên `1.0.2`.
- **Build**: `make clean && make PGO=use -j4` → `megabonk_nx.nro` (**`7,314,273 B` / `6.98 MB`**), NACP `Title='Megabonk'`, `Author='Bánh Mì'`, `Version='1.0.2'`, `0` symbol `__gcov_*`/`__wrap_fopen`.
- **Ryujinx Run #13A (`log=1`, 120s — `temp/ryujinx_v102_gc120_logs/`)**:
  - `[boot] il2cpp GC left enabled (disabled=0 incremental=0) -- STW handled by pthread_kill_gc bridge`
  - `[gc] bridge guards OK (8 instruction words matched)`, `suspend_sig=30 restart_sig=24`, `stop-world`/`start-world` OK.
  - `heap=1817MB` **phẳng tuyệt đối** suốt `frame=330..3611`, `gc` dao động **`21..26 / 26 MB`** (thu hồi `2–3 MB` đều mỗi chu kỳ).
  - **`59.4–59.7 FPS` (`5.0–5.5 ms/frame`)**, `render_max=37.7–42.1 ms` ở khung có STW GC (lưu ý: `incremental=0`, cần theo dõi cảm giác khựng nhẹ khi test lâu trên Switch thật).
  - `EMU_ERR_LINES=0`.
- **Ryujinx Run #13B (Release `log=0, debug=0`, 55s — `temp/ryujinx_v102_rel_emu.log`)**:
  - `Megabonk v1.0.2`, shader compile OK, `RUN13B_LOGS_COUNT=0`, `RUN13B_EMU_ERR_LINES=0`.

---

## 18. Migration sang Native `deko3d` (`dkgles3` + DKPK v3) & Sửa lỗi cắt 1/2 nút UI

### 18.1. Kiến trúc Dual-Backend & Offline Shader Pack
- Port **`source/dkgles3/`** (9 file từ `BanhMi93P/9dragons-nx v1.0.9`, DKPK v3 hỗ trợ tối đa 15 `std140` UBO blocks, 4 MRTs, `1,024` FBOs, `12,288` textures, MSAA, instancing, native BC1-BC7 / ETC2 / ASTC).
- `Makefile` hỗ trợ song song `BACKEND ?= deko3d` (`-DMB_BACKEND_DEKO3D=1 -ldeko3d`, `temp/build-deko3d`) và `BACKEND=mesa` (giữ nguyên để rollback).
- Tích hợp `#ifdef MB_BACKEND_DEKO3D` trên 9 file (`imports.c`, `unity_imports.c`, `libc_shim.c`, `nx_pointer.c`, `sd2_gpuarena.c`, `mb_etc2_fast.c`, `mb_overlay.c`, `main.c`, `sd2_boot.c`).
- Đóng gói offline **`megabonk_nx/shaders.dkpack`** bằng [tools/build_mb_dksh_pack.py](file:///e:/!port/Megabonk/tools/build_mb_dksh_pack.py) + patched `uam.exe` (`UAM_BANJO_FLAGS=0`):
  - `base.apk` + OBB + 3 shader runtime (`runtime_shaders/sh_813d05e47e66eba7_vs.glsl`, `sh_8921503549179fa4_fs.glsl`, `sh_34a0c600fbc4e424_vs.glsl`).
  - **`OK=2400 FAIL=9 (99.6%)`**, `4,798` entries (gồm 2 fallback), **`16,147,896 B` (`15.40 MB`)**.
- Pool GPU (`dk_internal.h`): `DK_IMAGE_POOL_SIZE = 256 MB`, `DK_DATA_POOL_SIZE = 96 MB`, `DK_CODE_POOL_SIZE = 24 MB`.

### 18.2. Chẩn đoán & Sửa lỗi mọi nút UI bị cắt dọc mất 50% chiều rộng
- **Hiện tượng**: Trên `deko3d` Runs #1–#2, tất cả các nút (`CONFIRM`, `PLAY`, `SETTINGS`, `ENEMIES`, `DISCORD`, `CREDITS`, `EXIT`) bị cắt dọc phẳng ở đúng 50% chiều rộng của chính nó (`CONFIRM`: `x=597..647`, `50/103 px`; chữ bên trong dùng `st=EQUAL ref=1` từ stencil mask của nút nên bị cắt theo đúng đường đó).
- **Quá trình khoanh vùng**:
  1. `[ui_diag]` frame 250 xác nhận nút 9-slice `#8` (`prog=35`, `vs=4a8da6a3aa6bc329`, `fs=8e6adf1f11c48c3e` = `1e75f2cea081c7d4_fs.glsl`, `tex0=412`) có đủ 36 đỉnh đối xứng `x=[-108.01..108.01]`, `uv=[0..1]`, `cull=0`, `sc=0`, `dp=GL_ALWAYS`, `_ClipRect=(-inf,-inf,inf,inf)`, `_MainTex_ST=(1,1,0,0)`.
  2. Dump và giải mã `tex412.bin` (`32×32`, `GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC = 0x9279`, `DkImageFormat_RGBA_ETC2_sRGB = 129`, `1,024 B`): alpha đầy đủ 100% đối xứng toàn bộ phần ruột (`b(1..6,4) = ff00000000000000`).
  3. Binary-search test (`RG_TEST`) ghi đè riêng `tex0=412` thành `32×32 DkImageFormat_RGBA8_Unorm_sRGB` (trái đỏ, phải xanh lá): **tất cả 6 nút hiển thị ngay đủ 100% chiều rộng và chữ nguyên vẹn** ([ryujinx_deko3d_rg_test.png](file:///e:/!port/Megabonk/temp/ryujinx_deko3d_rg_test.png)).
- **Nguyên nhân gốc**: Texture ETC2/EAC kích thước nhỏ (`<64px`, ví dụ `32×32` = `8×8` block / `128 B` mỗi hàng block) bị mất nửa phải (`u >= 0.5`) trên `deko3d` + Ryujinx (AMD Vulkan software ETC2 decoder), trong khi texture `>=64×64` (`tex0=740`, cây, rương, tượng, lò vi sóng) render bình thường.
- **Giải pháp sạch**:
  - `source/mb_etc2_fast.c`: tách & export `mb_etc2_decode_gl(gl_fmt, w, h, src, src_size, dst_rgba)` dùng chung cả `deko3d` & `mesa`, đồng thời sửa trường hợp `mult == 0` của EAC 8-bit (`alpha[p] = (uint8_t)base` theo ES 3.0 §C.1.4).
  - `source/dkgles3/dk_internal.h`: thêm `uint8_t sw_etc2` vào `DkGlesTexture`.
  - `source/dkgles3/dk_resources.c`: tự động chuyển texture ETC1/ETC2/EAC có `w < 64 || h < 64` sang `DkImageFormat_RGBA8_Unorm` / `DkImageFormat_RGBA8_Unorm_sRGB` và giải mã CPU qua `mb_etc2_decode_gl` trong `upload_comp_tex()`. Giữ nguyên native compressed ETC2 cho mọi texture `>=64×64`.
  - Đã gỡ toàn bộ log debug tạm (`[ui_diag]`, `[tex412]`, `RG_TEST`, `tex%u.bin`).

### 18.3. So sánh Benchmark Ryujinx (`switch-mesa` `v1.0.2` vs `deko3d` Run #3)

| Chỉ số | `switch-mesa` (`v1.0.2` Run #13A) | `deko3d` (`dkgles3` Run #3) | Thay đổi |
|---|---|---|---|
| **Kích thước `megabonk_nx.nro`** | `7,314,273 B` (`6.98 MB`) | **`2,009,953 B` (`1.92 MB`)** | **-72.5%** |
| **Shader pack rời** | Không (GLSL compile runtime) | `shaders.dkpack` (`15.40 MB`) | Offline |
| **VRAM / Image pool** | `gpua` peak `475/480 MB` (HW) | **`img=193/256 MB`**, `data=2/96 MB` | **-282 MB (~-59%)** |
| **Heap RAM (Ryujinx)** | `1,817 MB` | **`1,232 MB`** | **-585 MB (-32%)** |
| **Texture split** | Tất cả unpack CPU (`3,120`) | `comp=521`, `raw=588` (gồm `295` ETC2 `<64px`) | `+1 MB` vs `192 MB` |
| **MainMenu FPS / frame ms** | `59.4–59.7 FPS` (`5.0–5.5 ms`) | **`57.0 FPS` (`59.90 FPS` steady, `6.3 ms`)** | Ngang trần 60 FPS |
| **Thiếu shader / Lỗi** | `0` `\|E\|` | `miss_sh=0`, `0` `[dkgles3/ERR]`, `0` `\|E\|` | Sạch 100% |
| **Kiểm tra UI nút** | Đủ chiều rộng | **Đủ 100% chiều rộng, màu chuẩn** | Đã sửa ([ryujinx_deko3d_run3.png](file:///e:/!port/Megabonk/temp/ryujinx_deko3d_run3.png)) |

- Đang giữ `megabonk_nx/config.txt` ở **`log=1`** để người dùng test thực tế trên Nintendo Switch (chưa commit/push/release).

---

## 19. Switch HW Test #11 (`deko3d`) & Sửa lỗi Double-Gamma Darkness (`GL_EXT_texture_sRGB_decode`)

### 19.1. Kết quả thực tế Switch HW Test #11 (`temp/hw_test11_deko3d_logs/`, `1072×603`, `vsync=0`, `log=1`)
- **`3,956` frames (`122.1s`), `0` crash, `miss_sh=0` kể cả trong `GeneratedMap` (`MapForest`)!**
- **`MainMenu`** (`mild OC 1224/460/1331 MHz`): **`56.7–59.6 FPS`** (`5.47–7.55 ms`, `233–281` draws / `110k–117k` tris, `img=193/256 MB`, `heap=1241–1242 MB`).
- **`GeneratedMap`** (`MapForest`, `1,158–1,420` draws / `265k–299k` tris, `fbo=18/1024`):
  - `mild OC 1224/460/1331`: **`49.45 FPS`** (`19.65 ms`, `draw=2.15 ms`, `prep=1.85 ms`, `gpuWait=0.29 ms`).
  - `stock 1020/307/1331`: **`25.89–38.84 FPS`** (`25.13–38.31 ms`, chủ yếu `30–34 FPS`; `gpuWait=18–22 ms` → **GPU-bound ở stock**).
- **Bộ nhớ**: `img=240/256 MB` (peak `245 MB`), `data=3/96 MB`, `heap=1264 MB`, `gc=32..45/46 MB`, `comp=567 raw=645`.
- **UI nút trên Switch thật**: Đầy đủ 100% chiều rộng (`PLAY`, `UNLOCKS!`, `QUESTS!`, `SHOP`, `SETTINGS`, `English`, `DISCORD`, `CREDITS`, `EXIT`, `CONFIRM`, `MAP SELECTION`).
- **Vấn đề phát hiện**: Hình ảnh hơi tối (bầu trời xanh đen đậm, cỏ và nền panel gần đen) + log spam `Unity: Instancing: CB 'UnityInstancing_PerDraw0' has non-struct arrays. Ignoring.` 60×/giây trong `GeneratedMap`.

### 19.2. Nguyên nhân gốc Double-Gamma & Bản vá (`2,014,049 B` / `1.92 MB`)
- Unity render scene 3D + UI trong không gian tuyến tính vào offscreen RT `fbo=1` (`tex0=1`, `GL_SRGB8_ALPHA8 = 0x8C43`), sau đó blit thẳng qua shader copy (`fs=8921503549179fa4`: `FRAG_COLOR = texture(tex, texCoord);`) ra swapchain `fbo=0` (`RGBA8_Unorm`, tuyến tính).
- `dkgles3` quảng bá `"GL_EXT_texture_sRGB_decode"` nhưng bỏ qua `GL_TEXTURE_SRGB_DECODE_EXT` (`0x8A48`), khiến `samp=1` bị GPU giải mã sRGB (`pow(c, 2.2)`) lần 2 khi blit vào swapchain tuyến tính.
- **Sửa sạch**:
  - `source/dkgles3/dk_internal.h`: thêm `srgb_decode`, `desc_skip_srgb` (`DkGlesTexture`), `srgb_decode` (`DkGlesSamplerObj`), khai báo `dkgles_strip_srgb_fmt` / `dkgles_is_srgb_fmt`.
  - `source/dkgles3/dk_resources.c`: xử lý `0x8A48` (`GL_DECODE_EXT = 0x8A49`, `GL_SKIP_DECODE_EXT = 0x8A4A`) trong `glTexParameteri`/`glGetTexParameteriv`/`glSamplerParameteri`; chỉ đổi `sv.format` trên bản copy `DkImageView` khi tạo image descriptor (giữ nguyên `t->dk_view.format` là sRGB cho render target!); trả về `GL_LINEAR`/`GL_SRGB` cho `GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING` (`0x8210`).
  - `source/dkgles3/dk_draw.c`: đồng bộ `t->desc_skip_srgb` theo sampler object đang bind trước khi flush barrier `DK_XFER_DESC`.
  - `source/dkgles3/dk_egl.c`: trả `EGL_GL_COLORSPACE_LINEAR` (`0x308A`) cho `EGL_GL_COLORSPACE` (`0x309D`).
  - `source/util.c`: thêm `"Instancing: CB 'UnityInstancing_PerDraw0' has non-struct arrays"` vào `debug_log_is_noisy()`.

### 19.3. Xác minh Ryujinx `deko3d` Run #4 (`temp/ryujinx_deko3d_run4_logs/`)
- Log xác nhận: `eglQuerySurface EGL_GL_COLORSPACE: ok=1 val=0x308a`, **`glSamplerParameteri SRGB_DECODE samp=1 val=0x8a4a`**.
- So sánh độ sáng trung bình ([ryujinx_deko3d_run4.png](file:///e:/!port/Megabonk/temp/ryujinx_deko3d_run4.png) vs `run3.png`):
  - **Sky**: `(0, 53, 91)` → **`(4, 126, 161)`**
  - **Grass**: `(4, 9, 3)` → **`(35, 52, 28)`**
  - **Overall**: `(15, 42, 54)` → **`(45, 97, 100)`**
- **`59.97 FPS` (`16.67 ms`)**, `miss_sh=0`, `0` `[dkgles3/ERR]`, `0` `|E|`, `img=193/256 MB`, `heap=1232 MB`.

---

## 20. `v1.0.3` `deko3d` `PGO=gen` (Pass 1) & Sửa đường dẫn PGO Dual-Backend

- **Lỗi đường dẫn PGO sau khi tách dual-backend**: `Makefile` cũ hardcode `-fprofile-prefix-path='E:\!port\Megabonk\temp\build'` và `-fprofile-dir=../pgo_data`, không khớp thư mục build mới `temp/build-$(BACKEND)`. Đã sửa thành:
  - `PGO=gen`: `-fprofile-dir=pgo_data -fprofile-prefix-path='E:\!port\Megabonk\temp\build-$(BACKEND)' -DMB_PGO_GEN=1` + `-Wl,--wrap,fopen`.
  - `PGO=use`: `-fprofile-dir=../pgo_data-$(BACKEND) -fprofile-prefix-path='E:\!port\Megabonk\temp\build-$(BACKEND)'` (tách biệt hẳn profile `deko3d` với profile Mesa cũ trong `temp/pgo_data/`).
- **Nâng version lên `1.0.3`**: cập nhật `APP_VERSION := 1.0.3` trong `Makefile` và banner log `megabonk_nx v1.0.3 start` trong `source/main.c`.
- **Build & xác minh**:
  - `make BACKEND=deko3d PGO=gen all -j4` → `megabonk_nx.nro` (**`2,476,897 B` / `2.36 MB`**), NACP **`1.0.3`**; backup bản non-PGO tại `temp/megabonk_nx_deko3d_nopgo.nro` (`2,014,049 B`).
  - Xác nhận ELF chứa `__gcov_dump`, `__gcov_init`, `__wrap_fopen` và `dk_draw.o` nhúng đúng đường dẫn phẳng `pgo_data\dk_draw.gcda`.
  - **Ryujinx Run #5 (smoke test, log tại `temp/ryujinx_deko3d_pgo_gen_logs/`)**: dump `periodic-900f` tạo đủ **`40/40` file `.gcda` tên phẳng sạch** (gồm đủ 5 file `dk_core.gcda`, `dk_draw.gcda`, `dk_egl.gcda`, `dk_resources.gcda`, `dk_shaders.gcda` và `mb_etc2_fast.gcda`, `sd2_boot.gcda`, `main.gcda`, ...), **`58.8–59.6 FPS`**, `miss_sh=0`, `0` `[dkgles3/ERR]`, `0` `|E|`.
  - Đã xóa `megabonk_nx/pgo_data/` sau smoke test để đảm bảo profile thu trên Switch thật (combat nặng) không bị trộn dữ liệu Ryujinx.

---

## 21. HW Test #12 (`deko3d` `PGO=gen` Combat Nặng), Sửa Crash `GC_unmap` `MAP_FIXED` & Final Release `v1.0.3` (`PGO=use`)

### 21.1. Số liệu thực tế HW Test #12 (`temp/hw_test12_deko3d_pgo_logs/`, `1072×603`, `stock`, `vsync=0`, `PGO=gen`)
- Thời lượng: **`15,473` frames (`505.3s` / 8.4 phút)** @ **`CPU=1020 MHz / GPU=307 MHz / EMC=1331 MHz`**.
- Hiệu năng ngay cả khi đang mang overhead `PGO=gen`:
  - `MainMenu`: **`53.6–59.0 FPS`** (`6.8–10.0 ms`).
  - `GeneratedMap` combat: **`20.0–52.5 FPS`** (chủ yếu **`27–44 FPS`**; cảnh nặng nhất `frame 15320` có `2,315` draws / `527,569` tris @ `24.4 FPS`, `frame 15197` có `1,923` draws / `446,076` tris @ `29.7 FPS`, `swap=0.30–0.44 ms`).
- `miss_sh=0`, `0` `[dkgles3/ERR]`, `0` `ERROR`/`WARN`/`FAIL`/`svcMapMemory FAIL`/`EXHAUSTED`.
- Bộ nhớ ổn định tuyệt đối: `img=240/256 MB` (peak `245 MB`), `data=4/96 MB`, **`heap=1263–1270 MB` phẳng suốt 8.4 phút**, `gc=35..42/46 MB`.
- Profile thu được (`temp/pgo_data-deko3d/`): **`40/40` file `.gcda` (`158,208 B`, `0` file 0-byte)**, gồm 17 lần dump `periodic-900f`.

### 21.2. Nguyên nhân gốc lỗi tự thoát (`libil2cpp.so+0x1828dc0`) & Bản vá `MAP_FIXED`
- `crash.log`: `[fatal] abort() called from 0x54ca24ddc0 (sdmc:/switch/megabonk_nx/libil2cpp.so+0x1828dc0)`.
- Disassembly `libil2cpp.so+0x1828d2c..0x1828dc0` xác nhận đây là **Boehm GC `GC_unmap()`** (được gọi khi block heap trống sống sót qua 6 chu kỳ GC): hàm gọi `mmap(addr, len, PROT_NONE, MAP_PRIVATE|MAP_FIXED|MAP_ANONYMOUS [0x32], -1, 0)` rồi so sánh `ret == addr`; nếu khác sẽ in `"mmap(PROT_NONE) failed"` (`0x9777ad`) và gọi `abort()`.
- `mmap_fake()` trong `source/libc_shim.c` trước đây `(void)addr;` và bỏ qua `MAP_FIXED` (`0x10`) nên luôn cấp địa chỉ mới `!= addr` → crash.
- **Bản vá (`source/libc_shim.c`)**:
  - Thêm `#define BIONIC_MAP_FIXED 0x10` và `#define BIONIC_PROT_READ 0x1`.
  - Thêm helper `mmap_fallback_contains()` và xử lý nhánh `BIONIC_MAP_FIXED` đầu `mmap_fake()`:
    - Vùng `oc_contains(addr)` → gọi `mprotect_fake(addr, length, prot)` (zero-fill khi `prot != PROT_NONE`).
    - Vùng `g_mmap_arena_base` → `arena_decommit_range` (+ `arena_commit_range` nếu không `PROT_NONE`) hoặc `memset(addr, 0, length)`.
    - Vùng `mmap_fallback_contains(addr, length)` hoặc vùng RW hợp lệ qua `svcQueryMemory` → `memset(addr, 0, length)` tại chỗ và trả về đúng `addr` (đảm bảo `GC_remap()` dùng lại vùng zero-filled đúng chuẩn Linux ABI).
    - Hỗ trợ luôn `MAP_FIXED` file-backed qua `pread_fake`.

### 21.3. Final Release Build `v1.0.3` (`deko3d` `PGO=use`, `log=0`) & Ryujinx Run #6
- Chuyển `megabonk_nx/config.txt` sang Release (`log=0`, `debug=0`, giữ nguyên `1072×603`, `vsync=0`, `oc_mode=stock`, `show_fps=1`).
- Build sạch `make BACKEND=deko3d clean && make BACKEND=deko3d PGO=use all -j4`:
  - `megabonk_nx.nro`: **`1,932,129 B` (`1.84 MB`)** (nhỏ hơn bản non-PGO `2,014,049 B` nhờ PGO tối ưu cold code).
  - NACP: **`1.0.3`**.
  - **`38/40` file khớp 100%** profile Switch thật (gồm cả 5 file `dk_*.c`), chỉ có `libc_shim.c` (do thêm `MAP_FIXED`) và `sd2_boot.c` (do `#ifdef MB_PGO_GEN`) có `-Wcoverage-mismatch` dự kiến.
  - **`0` symbol `__gcov_init`/`__gcov_dump`/`__gcov_reset`/`__wrap_fopen`**.
- **Ryujinx Run #6** (`temp/ryujinx_deko3d_v103_rel_emu.log`, 58.2s): `exitedEarly=False`, `megabonk_nx/logs/` trống **`0` file**, `pgo_data` không tồn tại, **`0` lỗi `|E|`**.

---

## 22. Chốt 3 Bugfix PR #3, Sửa Âm Thanh `24→48 kHz` & Đánh Giá `Lossless.dll`

### 22.1. PR #3 (`Vasin228`) — Giữ 3 sửa lỗi cốt lõi, loại bỏ FrameGen thử nghiệm
- **Giữ lại trên `main` local (`cbe96a7`)**:
  1. `7300512`: Giữ `NATIVE_WINDOW_TRANSFORM_FLIP_V` (`transform=2`) và không ghi đè `nwindowSetCrop` khi `slots_configured != 0` (`source/android_native_unity.c`, `source/dkgles3/dk_core.c`) — khớp `dkSwapchainCreate` trong `libdeko3d.a`.
  2. `7ad6eb3`: Đọc `"fps_limit"` từ `files/Saves/LocalDir/config.json` mỗi 1s, trần `sd2_config.fps` (`source/sd2_boot.c`).
  3. `cbe96a7`: Sửa metadata `UnityInstancing_PerDraw0` cho 2 shader VS icon Moai/Shrine `0x2838fe0ea2ddadee` và `0xf90318b66ff8fb60` (`16 B / 1 member` → `2048 B / 32 members`) khi load DKPK v3 + sửa `uniform_base_name_length()` (`source/dkgles3/dk_shaders.c`).
- **Loại bỏ `f365dfc` (FrameGen `deko3d` 30→60)**: người dùng xác nhận game chạy native `>4x FPS`, bật tùy chọn này ép khóa xuống `<=30 FPS` nên không có ích.

### 22.2. Sửa lỗi âm thanh/nhạc chạy nhanh `2.0×` (`source/wod_aaudio.c`)
- Log Switch thật (`temp/hw_test12_deko3d_pgo_logs/megabonk_nx.log`): `[aaudio] openStream: asked 24000 Hz 2 ch fmt=2 -> granted 48000 Hz burst=1024 audout=1`.
- FMOD mix `24,000 Hz` và không gọi `AAudioStream_getSampleRate()`; đẩy thẳng `1024` sample `24 kHz` vào `audout` cố định `48 kHz` làm nhạc/SFX nhanh đúng **`2.0×`** (+1 quãng tám) và tốn 2× CPU FMOD.
- Giải pháp: giữ đúng `st->sample_rate = b->sample_rate` (`8000..96000`), thêm **4-point Catmull-Rom cubic resampler** (`hist[3][2]` + Q32 fixed-point phase, `1024 → 2048` frame chính xác cho `24→48 kHz`, hỗ trợ `PCM_FLOAT`/`PCM_I16` mono/stereo, fast path 1:1 khi `48 kHz`, reset `hist`/`phase` khi pause/resume).
- Build `BACKEND=deko3d PGO=use` → `megabonk_nx.nro` (**`1,944,417 B` / `1.85 MB`**), **`0`** symbol `__gcov_*`/`__wrap_fopen`/`mb_framegen`.
- **Ryujinx Clean Test (`temp/ryujinx_clean_nofg_logs/`)**: `transform=2`, `stream 24000 Hz (audout 48000 Hz 2ch resample=1) burst=1024 audout=1`, `max_out=2052`, `miss_sh=0`, `0` `[dkgles3/ERR]`, `0` `[framegen]`, `0` `crash.log`, `0` `|E|`.

### 22.3. Đánh giá khả thi `E:\!port\Megabonk\framegen\Lossless.dll` (KHÔNG khả thi trên Switch)
- **Kết quả phân tích PE/DXBC trực tiếp**:
  - `Lossless Scaling v3.3.0.0`, **`6,267,904 B`**, Windows x86_64 PE (`.rsrc` chứa **`234` shader compute DirectX 11 `CS_5_0` DXBC**, tổng **`5,900,308 B` / `149,204` lệnh**, **`167/234` dùng FP16/min-precision**).
  - 2 nhóm resource ID: `101..302` (`202` shader, `129,127` lệnh, max `3,073` lệnh/shader) và `401..432` (**`32` shader**, `20,077` lệnh, `27/32` FP16, max `1,526` lệnh/shader); ràng buộc tối đa **`CBV=2`, `SRV=17`, `UAV=8`, `SAMP=2`**.
- **4 rào cản khiến LSFG không khả thi trên Nintendo Switch (Tegra X1 GM20B)**:
  1. **Năng lực GPU & thiếu FP16 2×**: Steam Deck (`3,200 GFLOPS FP16`, `88 GB/s`) vẫn tốn `4–6 ms/frame` cho LSFG 3.1 @ 720p; Tegra X1 chỉ có `157 GFLOPS` (stock) – `393 GFLOPS` (high OC), `25.6 GB/s`, không có FP16 2× → ước tính **`~25–60 ms/frame`** riêng cho compute LSFG, kéo tụt game xuống ~10–15 FPS.
  2. **Màn hình cố định 60 Hz (không VRR/120 Hz)**: Mọi FrameGen 2× đều buộc khóa FPS thật xuống `30 FPS` (`30 thật + 30 giả`), tệ hơn hẳn native `4x+ FPS`.
  3. **Thiếu toolchain biên dịch runtime trên Switch**: Muốn người dùng chỉ chép `Lossless.dll` vào `lsfg/` (không vi phạm bản quyền đóng gói shader) phải nhúng đồng thời `DXBC→SPIR-V` (`dxvk`) + `SPIR-V→GLSL` + compiler sang Maxwell chạy trên ARM64 Switch.
  4. **VRAM**: Pipeline LSFG cần thêm `~60–100 MB` texture `RGBA16F`, trong khi `megabonk_nx` đang dùng `240/256 MB` `img_pool`.

---

## 23. Lossless Scaling Frame Generation (`lsfg-deko3d` + On-Switch `Lossless.dll` Compiler)

- **Kiến trúc (theo `StevensND/nfsmw-nx` & `celosia-nx`, GPL-3.0-or-later)**:
  - **Vendored static libs (`thirdparty/lsfg_libs.mk` → `temp/libs-deko3d/`)**:
    - `libuam.a` (`6,081,012 B`, C99 / C++11 `-fno-exceptions -fno-rtti -DNDEBUG`, devkitPro `uam 1.1.0` patched cho Switch ARM64)
    - `libspirv_cross.a` (`3,612,424 B`, C++17 `-fexceptions -fno-rtti`, `CompilerGLSL` backend)
    - `liblsfg_deko3d.a` (`157,688 B`, C++20 `-fno-exceptions -fno-rtti`, 13 file runtime)
  - **On-Switch Preparation (`source/lsfg/`)**:
    - `lsfg_dxbc.{hpp,cpp}`: port C++20 từ `lsfg_dxbc.js` — truyền thẳng DLL `<=3.2.2` đã có SPIR-V, dịch 48 shader DXBC `CS_5_0` của `Lossless.dll 3.3.0+` thành synthetic PE chứa 98 module SPIR-V (`303..400`) với binding `b#=#, s#=16+#, t#=32+#, u#=48+#`. Host-test: `0` lỗi cấu trúc, loại bỏ luôn 1 `OpPhi` hằng dư thừa trong JS ở ID `356`/`379`.
    - `lsfg_translate.cpp` (`-std=gnu++20 -fexceptions`): vá format storage image chưa khai báo (`rgba8`), chạy `SPIRV-Cross` GLSL 450 + `build_dummy_sampler_for_combined_images()` + gán slot dày đặc `0..N-1`.
    - `lsfg_prepare.cpp`: gọi `uam::init(true)` → `uam::compile(Stage::Compute)` → `lsfg::dksh::validate()` → `lsfg::cache::validate()` → ghi `manifest.bin` + `00.dksh`..`24.dksh` + `fsdevCommitDevice("sdmc")`. Bắt buộc chạy trên **1 thread riêng stack `8 MB`** (`priority 0x3B`).
  - **Runtime Deko3D (`mb_lsfg.{h,cpp}` + `lsfg_order.h`)**:
    - `dk_core.c`: thêm `DkQueueFlags_Compute` và **`perWarpScratchMemorySize = 65536`**.
    - Zero-copy input (`history[2]` làm FBO 0 trực tiếp qua `g_dk.lsfg_rt_view`) & zero-copy output (`disp_gen[2]` gắn vào descriptor `image_descs_ + 0..1`).
    - Wave scheduler (`lsfg_order.h`): gom 100 dispatch/frame từ **`84` barrier còn `41`**.
    - Async `PresentWorker` (`64 KB` stack, `priority 0x2C`, 4 slice `present_cmd_mem` `256 KB` chống ghi đè) gọi `mb_overlay_record_dk()` trên **cả frame generated lẫn real** để FPS counter sắc nét, không bị LSFG méo, và đếm đúng FPS hiển thị.
    - Guard `mb_lsfg_menu_tick()` tại `frame_no >= 30 && (frame_no % 15) == 0` để tránh gọi IL2CPP trước khi Unity khởi tạo domain.
  - **Menu (`mb_lsfg_menu.c`)**:
    - Hook `EnumSetting::UpdateValue` (prologue `0xf81e0ffe, 0xa9014ff4, 0x2a0103f4, 0xaa0003f3`), chèn hàng **`Lossless Scaling`** dưới `Low performance mode`, lưu `lsfg.mode`.
    - Trạng thái: `Not installed (put Lossless.dll in lsfg/)`, `Compiling... (i/25)`, `Compile error (check logs)`, `Off` / `30 -> 60` / `25 -> 50` / `20 -> 40`.
- **Kết quả kiểm thử Ryujinx (trên `Lossless.dll` v3.3.0.0)**:
  - **Test 1 (`lsfg/` trống, `lsfg=0`)**: `status=not_installed`, `miss_sh=0`, `resample=1`, `ERR_COUNT=0`.
  - **Test 2 (`Lossless.dll` v3.3.0.0, `lsfg=1`, biên dịch lần đầu)**: `25/25` `.dksh` + `manifest.bin` (`10,744 B`) biên dịch xong trong **`23.43 s`**, `ready 1072x603 performance flow 1/4 x2: 25 passes, 100 dispatches, cycle 6, warmup 2, 1.2 MiB own, scratch 2048, waits 84->41`, `swap=0.2ms`, paced `29.6–29.7 FPS` real (`30 -> 60`), `ERR_COUNT=0`.
  - **Test 3 (cache sẵn, `lsfg=1`)**: `status=ready`, bỏ qua biên dịch, `ERR_COUNT=0`.
- **Vấn đề pháp lý**: `.gitignore` chặn `framegen/`, `lsfg/`, `megabonk_nx/lsfg/`, `megabonk_nx/lsfg.mode`, `*.dll`, `*.dksh`. Không bao giờ commit/phát hành `Lossless.dll` hay cache `.dksh`.
