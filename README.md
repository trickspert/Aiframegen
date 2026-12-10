# Aero FrameGen

Open-source frame generation (in-between frames) for games on Android, with Windows planned.
It captures the game from outside, generates the frames on the GPU with Vulkan compute,
and draws them in an overlay that touches pass through. It works with Roblox, Minecraft
(PojavLauncher/Bedrock), Brawl Stars and any other game, and never injects into the game.

* **APK:** [`dist/AeroFrameGen-0.3.0-arm64.apk`](dist/AeroFrameGen-0.3.0-arm64.apk) (Android 10+, arm64, Vulkan 1.1)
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

## Less ghosting / haze

* **Anti-ghosting: Strong** (main screen, applies instantly): where the two real frames disagree
  (fast or overlapping objects), one clean frame is shown instead of a blend of both.
* **Quality (100% capture)**: everything the overlay shows is captured and then scaled up;
  at 67% the whole picture is a bit soft. Use 100% if `ingest` stays under ~8 ms.
* 0.3.0 engine changes, measured against the true middle frame (PSNR, higher is better):

  | scene | 0.2.1 | 0.3.0 |
  |---|---|---|
  | default (object + HUD) | 32.65 dB | 34.21 dB |
  | camera zoom (driving forward) | 34.82 dB | 38.50 dB |
  | 640x360 demo | 36.82 dB | 37.14 dB |
  | phase t=0.25 (x3/x4 modes) | 37.08 dB | 42.61 dB |
  | fast object against the background | 24.59 dB | 24.73 dB (known limit, see docs/PLAN.md) |

## Reading the stats line

```
game 60 fps | out 120 fps (panel 120 Hz) | x2
shown: gen 50% real 50% pass 0% paused 0% none 0%
real because: early 0% late 0% miss 0% | ingest 3.1 ms | lag 28 ms | dup 0/s | screen 120 Hz
```

* The game's own FPS counter (Roblox, Minecraft F3, Game Booster) only counts frames **the game** renders,
  so it keeps saying ~60. Generated frames are drawn by this app on top; **out** is the real output rate.
* **gen / real**: share of refreshes showing a generated / an original frame (about 50/50 at 60 fps -> 120 Hz).
* **pass**: transparent because the panel is not faster than the game (60 Hz panel + 60 fps game: nothing to gain).
  If **screen** says 60 Hz: Settings -> Display -> Motion smoothness -> *High*, remove the game's frame-rate
  limit in Game Booster, keep "Force high refresh with root" on.
* **paused**: generation is paused (notification -> Resume). Every Start begins un-paused.
* **early / late / miss**: why an original frame was shown instead of a generated one.
* **ingest**: GPU time per captured frame. **lag**: added delay behind the game. **dup**: repeated captures/s.
* To see generated frames with your own eyes, turn on "Tint generated frames magenta".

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
