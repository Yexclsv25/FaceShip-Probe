# FaceShip Probe — Android Vulkan 1.3 + frame generation PoC

A small, self-contained Android proof-of-concept that checks whether the
FaceShip-style rendering stack can run on an Android phone, and demonstrates
GPU frame generation with a Lossless-Scaling-inspired overlay.

Nothing from Super Mario Galaxy 2 or FaceShip is included here, and no game
data is read. This is only the graphics/input-independent feasibility probe.

## What it does

- Creates a **Vulkan 1.3-capable surface** on an Android `SurfaceView` (NDK C++,
  no game engine, no emulator, no Android wrapper around a PC build).
- Renders a neon "crystal orbit" test scene natively with Vulkan:
  - procedural starfield / nebula background,
  - 36 lit 3D cubes and a faceted icosahedron core,
  - real depth buffer, orbit camera, fog and specular highlights.
- Writes **per-pixel object motion vectors** to a second render target during
  the real 3D render pass.
- Synthesises intermediate frames on the GPU by reprojecting between the two
  most recent real frames using those motion vectors.
  - `OFF` — real frames only (1x)
  - `2x` — 1 generated frame between each pair of real frames
  - `3x` — 2 generated frames between each pair
  - `4x` — 3 generated frames between each pair
- Targets the display refresh rate for presented frames and scales the real
  simulation cadence to `refresh / multiplier`.
- Shows live **Real**, **Presented** and **Generated %** telemetry plus a rolling
  FPS graph, with an overlay that can be hidden for a clean view.

The overlay layout (top brand bar, glass cards, segmented mode selector,
telemetry card, gradient graph) is visually inspired by the Lossless Scaling
style PC overlays. No Lossless Scaling code, DLL, or asset is used.

## Honest notes about `lossless.dll` and custom drivers

- **`lossless.dll` is a Windows x64 library and cannot be loaded by Android.**
  Android apps cannot load PE/DLL binaries, and the native FaceShip renderer
  runs on Vulkan rather than the Windows swapchain hook that Lossless Scaling
  uses. This app implements the same *category* of feature natively: motion
  vectors plus GPU reprojection frame interpolation.
- **A custom Vulkan driver is not applied.** On Qualcomm Adreno devices the
  alternative driver is Turnip (Mesa), which requires an unlocked bootloader
  and root (or a custom ROM) to replace the stock driver. That is not available
  on a stock Honor 400, so the probe uses the stock Adreno Vulkan driver.
- This is a **frame-generation probe**, not FaceShip itself. If this runs on the
  phone, the next step is porting FaceShip's runtime/Android shell; the
  recompilation pipeline for the user's own `SB4E01` disc remains a separate,
  much larger task.

## Install (from GitHub Actions)

1. Open the repository's **Releases** page and download
   `FaceShip-Probe-v0.1.0.apk` (debug-signed), or download the workflow artifact.
2. On the phone, allow installing unknown apps for the file manager/browser.
3. Open the APK and install **FaceShip Probe**.
4. Launch it in landscape. The chip at the top should read **VULKAN 1.3 ACTIVE**
   (or show a clear error if the driver rejects the setup).
5. Switch between `OFF`, `2x`, `3x`, `4x` on the bottom-left card and watch
   the telemetry card. Use **HIDE UI** for an unobstructed view.

If the chip says `VULKAN <1.3`, the surface still works but the device/driver
reports an older Vulkan version than FaceShip's Vulkan 1.3 requirement.

## Build

### GitHub Actions (no PC required)

Pushing to `main` runs `.github/workflows/build-apk.yml`, which installs JDK 21,
Android SDK 35, NDK `27.2.12479018`, CMake `3.22.1` and `glslang-tools`, builds
the APK and publishes it to the `v0.1.0` GitHub release.

### Locally

Requirements: JDK 17+, Android SDK platform 35, NDK `27.2.12479018`, CMake
`3.22.1`, `glslangValidator` (`glslang-tools`) and Python 3.

```bash
gradle :app:assembleDebug
# output: app/build/outputs/apk/debug/app-debug.apk
```

CMake compiles the GLSL shaders to SPIR-V with `glslangValidator` and embeds
them into `shaders_generated.h`; no shader compiler is needed at runtime.

## How the frame generation works

1. Each **real** frame renders to an offscreen color image, a depth image and a
   motion-vector image. The vertex shader projects every vertex with both the
   previous and current view-projection/model matrices; the fragment shader
   outputs `uvCurrent - uvPrevious` into the RG motion target.
2. A real frame is presented directly through the composite pass (`alpha = 1`).
3. For a generated frame at interpolation factor `a` between the previous real
   frame `P` and current real frame `C`, the composite shader reads the motion
   vectors, takes the nearer frame's vector at motion boundaries, and samples:
   - `P` at `uv - a * mv`
   - `C` at `uv + (1 - a) * mv`
   then blends the two samples by `a`.
4. Generated and real frames are paced one per display refresh slot. With a
   120 Hz display and `4x`, the real scene renders at 30 fps while 120 frames/s
   are presented (90 generated, 30 real).

Known limitations, typical of real-time frame generation without game-engine
depth history: fast motion can produce thin ghosting around object edges,
disoccluded areas fall back to the neighbouring real frame, and the UI overlay
is drawn by Android views rather than through the frame-generation pipeline
(so it never shows interpolation artifacts).

## Project layout

```
app/src/main/cpp/
  native.cpp          JNI bridge + render thread lifecycle
  renderer.cpp/.h     Vulkan setup, swapchain, render passes, pipelines, loop
  scene.cpp/.h        procedural scene, camera, matrices, motion-vector vertices
  math.h              minimal column-major vector/matrix helpers
  shaders/            GLSL scene, background and composite shaders + SPIR-V embed script
app/src/main/java/com/faceship/probe/
  MainActivity.java   SurfaceView host + overlay UI
  StatsGraphView.java FPS graph view
```

## Legal / privacy

- No copyrighted game code, game assets, or disc images are included.
- The app has no internet permission and collects no data.
- `lossless.dll` / Lossless Scaling are not bundled and not affiliated with this
  project. This probe is an independent native Vulkan implementation.
