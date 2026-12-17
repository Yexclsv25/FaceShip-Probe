# FaceShip Probe — Android Vulkan 1.3 + real frame generation + custom driver PoC

A self-contained Android proof-of-concept for the FaceShip-style rendering stack.
No game data, ROM, or `Lossless.dll` is included in this repository or APK.

## What it does

- Native NDK C++ Vulkan renderer (dynamic volk dispatch, Vulkan 1.1–1.3 instance,
  device API version reported as-is, e.g. Turnip 1.4).
- Renders a real 3D test scene each real frame (depth, fog, specular, 36 cubes +
  icosahedron core) with motion vectors for the built-in fallback.
- **Real frame generation through Bloodframe** (`libbloodframe.so`, built from
  `ducvd89/bloodframe`, pinned commit `f4ac713`):
  - **MAKO-FG** (default, works out of the box): bundled MAKO-FG V1.24 model in
    assets, extracted to internal storage; Bloodframe's independent motion
    estimator + released MAKO blend; SDR RGBA8, 2x/3x/4x.
  - **Lossless.dll** (optional): import your own `Lossless.dll` with the file
    picker; Bloodframe extracts and runs LSFG 3.1 shaders from it. The DLL is
    never bundled or uploaded.
  - **Built-in fallback**: the probe's own GPU motion-vector reprojection, used
    automatically when Bloodframe cannot initialise or fails at runtime.
- Frame sharing uses `AHardwareBuffer` (two input buffers, 1–3 output buffers).
  The current transport is CPU-fenced (host copy wait → Bloodframe batch wait →
  host blit/present), with frame pacing at the display refresh rate. Sync-fd
  chaining is reported by Bloodframe diagnostics where available.
- **Custom Vulkan driver loading** through vendored `adrenotools` +
  `linkernsbypass`:
  - Bundled `Turnip_Gen8_V39_Patched.zip` by StevenMXZ (Turnip Gen8 V39-patched,
    `libvulkan_freedreno.so`), extracted to `files/drivers/bundled/`.
  - Import additional adrenotools-style driver ZIPs (validated `meta.json` +
    `libraryName` + `minApi`, zip-slip safe).
  - Driver picker: System / bundled Turnip / imported drivers. If the custom
    driver fails to open, the app logs the reason and falls back to the system
    Vulkan loader. Chromium/Turnip libraries are loaded from internal storage;
    hook libraries are packaged as JNI libs (`useLegacyPackaging=true`) and
    passed as `nativeLibraryDir`.
- Overlay controls: backend (MAKO-FG / Lossless.dll / built-in), multiplier
  Off/2x/3x/4x, flow scale, performance search, FP16 analysis toggle, driver
  picker, DLL import, driver ZIP import, hide UI.
- Live telemetry: real FPS, presented FPS, generated %, rolling graph, driver
  label/fallback reason, Vulkan version, active FG backend diagnostics.

## Install / use

1. Download `FaceShip-Probe-v0.2.0.apk` from the GitHub Releases page.
2. Install on arm64 Android (tested target: Honor 400, Android 15, Adreno 720).
3. Launch `FaceShip Probe`. MAKO-FG starts automatically with the bundled model
   and the stock Vulkan driver.
4. Tap `DRIVER` to select the bundled Turnip driver (a restart is triggered
   automatically) or import another driver ZIP. If Turnip fails, the overlay
   shows the fallback reason and continues on the system driver.
5. Optional: tap `IMPORT LOSSLESS.DLL` and pick your own `Lossless.dll`; the
   backend switches to LSFG (2x–4x). If it fails, the built-in fallback runs.
6. Multiplier buttons select Off, 2x, 3x or 4x generated frame cadence.

## Build

GitHub Actions (`.github/workflows/build-apk.yml`) checks out Bloodframe and its
`pe-parse`/`volk` submodules, builds `libbloodframe.so` with
`bloodframe/build-android.sh`, builds `libhook_impl.so`/`libmain_hook.so` with
clang++, then runs `:app:assembleDebug` with NDK 27.2 and CMake 3.22. All native
libraries are built with 16 KB page alignment. Release: `v0.2.0`.

## Honest limitations

- Only the arm64-v8a APK is built here; no PC is needed.
- This has not been runtime-verified on the Honor 400 in this environment. The
  Turnip/adrenotools path in particular depends on the device's Android 15
  linker namespace behaviour and GPU; the system-driver fallback is deliberate.
- MAKO-FG is an experimental Bloodframe backend and is CC BY-NC 4.0
  (non-commercial). It is not the official MAKO runtime.
- LSFG output requires a user-supplied `Lossless.dll`; no DLL is distributed.
- Host/Bloodframe synchronization currently waits on the CPU between frames;
  this favours correctness over maximum throughput. Generated frame quality and
  latency depend on the model/DLL and GPU.

## Licenses / notices

- App code: GPL-3.0 (root `LICENSE`).
- Bloodframe: MIT (lsfg-vk by PancakeTAS via GameNative fork); notice in
  `assets/licenses/bloodframe-LICENSE.md`.
- MAKO-FG V1.24 model: CC BY-NC 4.0, "MAKO FG by Eugenio Segala"; see
  `assets/licenses/mako-fg-LICENSE` and `mako-fg-NOTICE.txt`.
- Turnip Gen8 V39-patched driver: see `assets/licenses/turnip-NOTICE.txt`.
- adrenotools (BSD-2-Clause), linkernsbypass (MIT), volk (MIT), pe-parse (MIT),
  dxbc (MIT): copies in `assets/licenses/`.
