# Aero FrameGen

Open-source frame generation (in-between frames) for games on Android, with Windows planned.
It captures the game from outside, generates the frames on the GPU with Vulkan compute,
and draws them in an overlay that touches pass through. It works with Roblox, Minecraft
(PojavLauncher/Bedrock), Brawl Stars and any other game, and never injects into the game.

* **APK:** [`dist/AeroFrameGen-0.2.0-arm64.apk`](dist/AeroFrameGen-0.2.0-arm64.apk) (Android 10+, arm64, Vulkan 1.1)
* **Design, research and roadmap:** [`docs/PLAN.md`](docs/PLAN.md)

## Use on the phone

1. Install the APK. Allow installing from unknown sources if asked.
2. **Step 1:** tap *Open settings*, then Accessibility → Installed apps → Aero FrameGen → On.
   With root (KernelSU/Magisk), *Enable with root* does this for you. On Android 13+,
   sideloaded apps may first need App info → ⋮ → *Allow restricted settings*.
3. Pick quality and output refresh rate (120 Hz on the S25 Ultra).
4. Tap **Start**. In the capture dialog, choose **"A single app"** and pick your game.
5. Open the game. The overlay turns on by itself over known games. In-game, cap the game
   at **half** the output rate (60 FPS for 120 Hz) for perfect 2x pacing.
6. Use the notification to pause/resume (A/B compare) or stop. The stats line shows
   the source fps, output fps and the share of generated frames.

## Reading the stats line

```
game 60 fps | out 120 fps (panel 120 Hz) | gen 50% | x2 | screen 120 Hz
ingest 3.1 ms | lag 28 ms | pass 0% early 0% late 2% miss 0% dup 0/s
```

* **game**: new frames per second from the game. **out** / **panel**: our presents, and the refresh we
  measured. **screen**: what Android reports for the display. **x2**: locked to 2 generated phases.
* **gen**: share of refreshes that show a generated frame (about 50% at 60 fps -> 120 Hz).
* **pass**: refreshes left transparent because the panel is not faster than the game (e.g. a 60 Hz panel
  and a 60 fps game, where frame generation can't help). If **screen** says 60 Hz: set Settings ->
  Display -> Motion smoothness to *High*, turn off frame-rate limits for the game in Game Booster, and keep
  "Force high refresh with root" on.
* **early / late / miss**: why a real frame was shown instead: render point older than the frames held,
  next frame arrived late, or the needed motion field was gone.
* **ingest**: capture-to-ready GPU time per frame. **lag**: added delay behind the game.

## Build

```bash
# Desktop: core + Vulkan engine + tests (Linux/Windows/macOS)
cmake -S . -B build && cmake --build build -j
./build/test_core && ./build/test_vk          # test_vk needs any Vulkan driver
./build/afg_cli --demo out --gpu --bench 20   # writes PPM frames + timing

# Android APK (Android SDK 36, NDK 28.2.13676358)
cd android && ./gradlew assembleRelease
```

## Layout

```
core/      CPU reference algorithm + frame pacer (pure C++20, unit tested)
shaders/   Vulkan compute shaders (bit-exact with core/)
vk/        Vulkan engine shared by desktop tools and Android
android/   APK: capture service, accessibility overlay, native presenter
tests/     CPU and GPU tests on analytic moving scenes
tools/     afg_cli (offline interpolation of two images)
docs/      design and roadmap
```
