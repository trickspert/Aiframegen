# Aero FrameGen

Open-source frame generation (in-between frames) for games on Android and Windows.
It captures the game from outside, generates the frames on the GPU (Vulkan compute on the
phone, Direct3D 11 compute on PC), and draws them in an overlay that clicks and touches
pass through. It works with Roblox, Minecraft (Java/Bedrock/PojavLauncher), Rocket League,
Brawl Stars and any other game, and never injects into the game.

* **APK:** [`dist/AeroFrameGen-0.8.0-arm64.apk`](dist/AeroFrameGen-0.8.0-arm64.apk) (Android 10+, arm64, Vulkan 1.1)
* **Windows .exe:** [`dist/AeroFrameGen-0.2.0-win64.exe`](dist/AeroFrameGen-0.2.0-win64.exe) (Windows 10 2004+ / 11, any DX11 GPU incl. integrated)
* **Design, research and roadmap:** [`docs/PLAN.md`](docs/PLAN.md) (phone), [`docs/PC_PLAN.md`](docs/PC_PLAN.md) (PC)

## Use on the PC

1. Run `AeroFrameGen-0.2.0-win64.exe` (no install; Windows SmartScreen may ask: *More info → Run anyway*).
2. First time: click **Run self-test**. It checks the GPU engine against the reference and
   benchmarks your graphics; the report is saved to `%LOCALAPPDATA%\AeroFrameGen\selftest.txt`.
3. Set the game to **Borderless** or **Windowed** (not exclusive fullscreen) and your monitor to its
   highest refresh rate. Frame generation helps when the monitor is faster than the game
   (e.g. 60 fps game on a 120/144 Hz screen).
4. Focus the game and press **Ctrl+Alt+F** (or pick it in the app and press the power button).
   **Ctrl+Alt+G** pauses, **Ctrl+Alt+H** toggles the stats, Ctrl+Alt+F again stops.
   A short magenta flash at start is the capture check.
5. If it is too heavy for your GPU (stats show GPU ms close to the frame time), choose
   Quality **Fast**.

## Use on the phone

0.8.0 look: a minimal "deep space" design (slow parallax starfield, frosted-glass panels,
orbiting power button, foldable sections). While a game runs, a small **HUD pill** floats over
it: tap to open the panel (fps, generated %, lag, active mode, quick Pause / Hyper / AI realism
buttons), drag to move it, long-press or "Hide" to shrink it to a faint dot, tap the dot to bring
it back. Turn it off entirely under Advanced → In-game HUD.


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

## Hyper Realistic mode (0.5.0, phone)

One switch in the app turns on three groups of extra passes, and each group can also be set on its own:

| Passes | What runs | Measured on test scenes (PSNR vs the true middle frame, higher is better) |
|---|---|---|
| **Fast** | classic pipeline, bilinear final samples | cheapest |
| **Balanced** | classic pipeline (0.4.0 behaviour) | default 34.2 dB · fast object 24.7 · object on still background 26.5 · sub-pixel 46.8 |
| **Quality** | + quarter-pixel motion refinement, 25 instead of 9 candidate vectors per pixel | 34.3 · 25.1 · 26.7 · **49.7** |
| **Hyper** | + temporal predictors: the previous pair's motion, projected forward one frame, seeds every search level | 34.2 · **27.5** · **36.8** · **49.7** |
| **AI** (0.6.0) | Hyper + a learned blend at uncertain pixels (see below) | **34.4** · **28.1** · **37.9** · 49.7 |

**AI mode.** A 26-32-32-7 neural network (2.3k weights) runs per pixel where the classic
result is uncertain (occlusions, mismatches; ~0.6 dB of gain is kept when it runs only there).
It does not paint pixels: it outputs weights that mix 7 colours that already exist in the two
real frames (motion-compensated samples, the other layer's samples, the co-located pixels and
the classic result), so it cannot invent colours. It was trained here on 1.9 million pixels from
600 random procedural scenes (`tools/afg_aidata.cpp` + `tools/train_ai.py`, numpy, 13 s), and
tested on scenes it never saw: +0.2 to +1.1 dB on every one, +0.6 dB on average. It has not been
trained on real game footage, so judge it in your games and switch back to Hyper if you see
anything odd. The Hyper Realistic switch uses AI + Aero SR + Photoreal.

* **Aero SR** upscales from the capture resolution to the screen with a clamped bicubic
  kernel + contrast-limited sharpening (2x test: 39.4 dB vs 35.8 dB for plain stretching).
  It is spatial (closer to FSR 1 than to DLSS SR): an overlay has no jittered render history.
  Pair it with 50 % or 67 % capture to save GPU and keep the picture sharp.
* **Look**: Natural / Vivid / Cinematic / Photoreal. Photoreal is inspired by what NVIDIA describes
  for DLSS 5 (deeper contact shadows, lit highlights, temporally stable result, intensity control),
  done from the picture alone: local tone mapping, contact-shadow depth (pixels darker than their
  surroundings get deeper), highlight shine, a gentle grade, and a look grid blended over time so it
  does not flicker. DLSS 5 itself is a neural renderer that uses the game engine's data; an overlay
  cannot relight geometry it cannot see. Local tone mapping ("HDR look") with an
  edge-aware local mean (no halos around dark objects on bright sky), clarity, filmic contrast,
  vibrance, warmth, bloom and vignette, plus Strength and Sharpness sliders and a drag-to-compare
  preview in the app. It changes contrast and colour; it cannot add detail the game did not draw.
* With Aero SR or a look on, the overlay also shows (processed) real frames when the game
  already runs at your refresh rate, so the look stays on all the time.
* **Pick "A single app" when Android asks what to share.** With "Entire screen" the capture
  records Aero's own overlay and every frame is rebuilt from the previous output (0.5.0 turned
  that into black/white noise). Since 0.5.1 Aero checks this for ~1.5 s after Start (a small dark
  square flickers in the centre); if it sees its own square in the capture it turns the overlay
  transparent and shows "CAPTURE LOOP" with what to do.

![Looks and Aero SR on a procedural test scene](docs/looks.png)

**AI realism (0.7.0): a neural network that re-lights the frame toward real photos.** Built after
Google's HDRNet (real-time on phones): a small CNN looks at a 256x128 copy of each frame and
predicts a 16x8x8 grid of colour transforms that every pixel then applies (187k weights, about
40 million multiply-adds per frame, run on the GPU). It was trained here (PyTorch, CPU, 3000 steps)
adversarially on ~3,000 3D game screenshots and GTA V frames against 848 sunny real street
photos, with the game's hues anchored so it changes light, contrast and depth but not the art
style. Because every pixel gets a smooth colour transform, it cannot invent or smear detail and it
stays steady between frames. It is not DLSS 5: that is a far larger model that also reads the game
engine's data; this is what fits in an overlay on a phone. Set the strength with the "AI realism"
slider (Hyper Realistic uses 80 %).

![AI realism on held-out game frames](docs/neural_look.jpg)

**PC: AI realism XL.** A 4x larger version (746k weights, 2x the input resolution, 4x finer grid,
trained 1.5 h on ~3x the data) for PCs: [`dist/AeroNeuralLook-XL.nlk`](dist/AeroNeuralLook-XL.nlk).
Built into the Windows exe since 0.2.0 (right column: Hyper Realistic, passes, Aero SR,
look, AI realism, "XL network" toggle); the self-test checks it against the CPU reference and
times it at 1080p.

![Phone vs XL model](docs/neural_look_xl.jpg)

The GPU shaders for every pass are checked against the C++ reference: identical motion
vectors and 99 dB output for the passes, max 1/255 difference for the look and upscaler.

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

# Windows .exe, cross-compiled from Linux (MinGW-w64, glslang, spirv-cross, python3)
cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DAFG_BUILD_VULKAN=OFF -DAFG_BUILD_TESTS=OFF
cmake --build build-win --target AeroFrameGen
# The desktop build also runs the GPU tests on the HLSL the .exe ships: ./build/test_vk_hlsl
```

## Layout

```
core/      CPU reference algorithm + frame pacer (pure C++20, unit tested)
shaders/   Vulkan compute shaders (bit-exact with core/)
vk/        Vulkan engine shared by desktop tools and Android
android/   APK: capture service, accessibility overlay, native presenter
windows/   .exe: D3D11 engine, Desktop Duplication capture, DirectComposition overlay, UI, self-test
tests/     CPU and GPU tests on analytic moving scenes
tools/     afg_cli (offline interpolation of two images)
docs/      design and roadmap
```
