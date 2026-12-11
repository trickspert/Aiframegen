# Aero FrameGen — design and roadmap

Frame generation in the spirit of DLSS 3 / FSR 3 / Lossless Scaling, built to run on a
phone first (Samsung Galaxy S25 Ultra, Snapdragon 8 Elite / Adreno 830, Android 17)
and on Windows later. Targets: Minecraft (PojavLauncher and Bedrock), Roblox, Brawl Stars and
any other game.

## 1. Research summary (December 2026)

| Project | What it is | License | What we took |
|---|---|---|---|
| Lossless Scaling (LSFG) | Paid, closed Windows app: captures any window, interpolates, presents in an overlay | proprietary | The universal "capture + overlay" architecture |
| lsfg-vk / LSFG-Android | Vulkan layer / Android port of LSFG; needs the paid `Lossless.dll` | mixed, needs proprietary DLL | Confirms MediaProjection + overlay works on Android 12+ (~50–80 ms extra latency reported) |
| AMD FidelityFX FSR 3 frame interpolation | Optical flow + interpolation, game-integrated | MIT | Phase warp, disocclusion handling, UI kept out of interpolation |
| OptiScaler | Injects FSR3 FG into DLSS/FSR games on PC | GPL-3.0 | Not for anti-cheat games (Roblox), PC only |
| Magpie | Open-source window scaler with Windows Graphics Capture | GPL-3.0 | WGC capture approach for the future Windows build |
| Practical-RIFE | Neural frame interpolation | MIT | Candidate for the optional AI "quality" refiner |
| GFFE (TOG 2024) | G-buffer-free neural frame *extrapolation* (no added latency) | paper | Future low-latency mode |
| GGTU 5.2.4 (user-provided jar) | Fabric mod for MC 1.20.1: temporal upscaler + in-game FG x2–x36 from depth + camera reprojection, UI/hand masks, disagreement rejection | GPL-3.0 | Ideas only for our own Minecraft mod (written from scratch, no GGTU code) |

## 2. Why "capture + overlay" first

* **Works for every game** with no per-game code. Roblox (Hyperion anti-tamper),
  Brawl Stars and similar games can't be modified, and Android 12+ blocks injecting
  into other apps anyway. Capturing the screen and drawing over it never touches the
  game process.
* **Cost:** no depth or motion vectors, so motion is estimated from pixels. Quality
  is below DLSS 3 at object edges, but the approach is fully universal.
* An in-game Minecraft mod (Phase 4) adds real depth/camera motion for top quality there.

## 3. Pipeline (implemented)

```
Game ──(Android composes)──▶ MediaProjection VirtualDisplay (single-app, Android 14+)
     ──▶ AImageReader (RGBA8 AHardwareBuffer, GPU-sampled)
     ──▶ Vulkan import (cached per buffer)
     ──▶ ingest.comp   copy to ring slot + half-res luma
     ──▶ down.comp     luma pyramid (L0..L4)
     ──▶ search.comp   bilateral block motion search, coarse-to-fine, half-pel refine
     ──▶ median.comp   cost-verified vector median + scene/duplicate stats
render thread @120 Hz (FIFO swapchain on accessibility overlay, touches pass through):
     ──▶ pacer         which pair, which phase t (phase-locked x2/x3/x4)
     ──▶ synth.comp    per-pixel candidate selection, occlusion side test, blend
     ──▶ blit to screen
```

Key algorithm choices and the measured reason:

* **Bilateral (symmetric) motion on the in-between frame.** Vectors live where the
  output pixel is, so warping is a gather with no holes and no forward splatting.
* **Cost-verified median after every level** removes wrong coarse vectors without
  erasing small real objects (HUD, thin geometry). Plain median dropped HUD PSNR from 99 to 21 dB.
* **Zero-motion candidate at every level and per pixel:** static HUD/touch controls stay pixel-exact.
* **Per-pixel candidates from the 3x3 block neighbourhood:** fixes mixed blocks at
  object borders (cut the error under the HUD strip several-fold).
* **Occlusion side test:** where neither frame matches, show the side that is
  not covered by the other layer.
* **Scene cut = cost / zero-motion-cost ratio** (contrast independent): duplicate the
  nearest real frame instead of morphing between unrelated images.
* **Duplicate captures** (game slower than the capture) are detected exactly
  (max block difference ≈ 0) so the cadence estimate stays correct, while a single
  changed cursor still counts as a new frame.
* **Phase lock:** at display ≈ k × game fps, real frames are shown untouched and
  generated frames sit exactly at 1/k steps.

## 4. Verified so far (this repository, Linux container)

* CPU reference: 11 tests pass (motion recovery, quality vs blend, large motion,
  multi-phase, HUD, scene cut, pacer incl. a 60→120 Hz real-time simulation).
* Vulkan engine on lavapipe: 5 tests pass. GPU output is **bit-identical** to the CPU
  reference (100% vector agreement), including odd frame sizes.
* Quality on synthetic scenes (PSNR vs true middle frame): 640×360 demo 36.8 dB vs
  22.6 dB for naive blending; large 48 px motion 99 dB (exact).
* APK builds (AGP 8.13, NDK r28c, arm64-v8a), signed, 16 KB page aligned.

**Not verified yet (needs the phone):** touch pass-through of the accessibility
overlay on One UI, AHB import layout on Adreno 830, real GPU timings, latency.

## 4b. Ghosting work (0.3.0)

* Per-pixel vector choice: the penalty for leaving the smooth (bilinear) vector is capped
  (`kappa_cap`), so pixels at object edges take their object's vector instead of being dragged
  to the background's. Largest single gain (+1.6 dB default scene, +3.7 dB zoom).
* Final colours use clamped Catmull-Rom instead of bilinear (no half-pixel blur in generated frames).
* Known limit: a small object moving *against* the background (e.g. 56 px at 33 px/frame) is lost by
  the coarse levels (8x8 blocks there are larger than the object) and the smoothness prior. Capping
  that prior (`lambda_cap = 0.015`) tracks it exactly (object 41 dB), but admits spurious matches
  at occlusion edges in other content (-1.2 dB), so it is off. Next step: temporal predictors (the
  previous pair's vectors) so a moving object keeps its motion from frame to frame.

## 5. Roadmap

| Phase | Deliverable | Status |
|---|---|---|
| 1 | Core algorithm + tests, Vulkan engine, Android APK (overlay) | **done, needs on-device check** |
| 2 | On-device tuning: timings on Adreno 830, shared-memory search, half-res synthesis option, x3/x4 | next |
| 3 | Windows `.exe`: Windows Graphics Capture → same Vulkan engine (D3D11 interop) → borderless overlay window, hotkey | planned |
| 4 | Minecraft (Fabric 1.20.1+, works in PojavLauncher): in-game FG from depth + camera reprojection, HUD/hand masks; our own code | planned |
| 5 | AI quality mode: small refinement CNN (fixes occlusion edges) trained on 120 fps game captures; Vulkan compute inference | planned |
| 6 | Low-latency extrapolation mode (GFFE-style) | research |

## 6. Risks and how we check them

| Risk | Check | Fallback |
|---|---|---|
| One UI blocks touches through the overlay | Start FG, tap in game; `adb logcat | grep "Untrusted touch"` | Touch-safe mode (overlay alpha 0.8) |
| AHB import fails / wrong colours | `adb logcat -s AeroFG` shows "imported capture buffer … format 37" | Report log line |
| Entire-screen capture picks up our own overlay | Always choose "A single app" in the share dialog | — |
| Game fps not ~half the display rate | Stats line shows src/out fps | Cap game fps (Roblox/Brawl Stars settings) |
| Added latency (~1 source frame + capture) | Feel/test | Lower capture scale; future extrapolation mode |

## 4c. Hyper Realistic passes (0.5.0)

Measured with `CpuFrameGen` on the analytic scenes (t = 0.5, PSNR vs ground truth), then
ported to GLSL and verified for exact parity (`test_vk`, `test_vk_hlsl`).

| Pass | default | fast obj | faster | sub-pixel | 640x360 | still bg | kept? |
|---|---|---|---|---|---|---|---|
| classic | 34.21 | 24.73 | 27.40 | 46.79 | 36.19 | 26.45 | |
| + quarter-pel | 34.20 | 24.70 | 27.29 | **49.68** | 36.20 | 26.50 | Quality |
| + 5x5 synth candidates | **34.39** | 25.09 | 27.63 | 47.13 | **36.91** | 26.68 | Quality |
| + temporal predictors | 34.11 | **27.30** | 27.38 | 46.79 | 36.61 | **36.52** | Hyper |
| + wide "rescue" search | 32.46 | 27.89 | 26.96 | 46.79 | 34.66 | 31.47 | no: -1.5 to -1.8 dB on ordinary scenes, also with temporal (sweep of 12 settings) |
| Hyper (all kept) | 34.19 | 27.53 | 27.59 | 49.68 | 36.80 | 36.82 | |

Temporal predictors: the previous pair's final field is splatted one interval forward
(`tproj.comp`, atomicMin on cost<<20|index so GPU == CPU), then both the projected and the
co-located previous vectors join the parent predictors on every level, with their
smoothness penalty capped at 0.01 so an object moving unlike its surroundings can keep its
own motion. Unlike the global `lambda_cap`, only vectors that existed in the previous frame
get the cap, so occlusion edges are not flooded with spurious matches.

Post passes (`post_reduce.comp`, `post.comp`, `core/src/post.cpp`): 16x16-cell grid of
mean luma + bloom, 5x5 binomial blur, joint-bilateral upsampling of the mean (sigma 0.1)
to avoid halos, then clarity / local tone map / S-curve / vibrance / warmth / bloom /
vignette. Aero SR = clamped Catmull-Rom + contrast-limited 5-tap sharpen.

## 4d. AI blend (0.6.0)

Formulation: per pixel, a softmax mixture over 7 candidates that exist in the real frames
(A at -tV, B at +(1-t)V, A and B at the pixel, A/B along the most different neighbour vector O,
and the classic result). Inputs: the 21 candidate colours + t, occlusion weight, best mismatch,
side-test errors eA/eB. MLP 26-32-32-7, ReLU, Charbonnier loss on 0..1 colours, Adam, 6 epochs.

Data: `afg_aidata gen` renders random layered scenes (moving background + 1-3 rectangles or
discs; band-limited, blocky voxel-like, striped or smooth textures; optional static HUD; 4x4
supersampled, exact ground truth at t = 0.25/0.5/0.75), runs the Hyper pipeline and keeps 50 %
of uncertain and 3 % of easy pixels: 1.89 M samples from 600 scenes.

Held-out evaluation (`afg_aidata eval`): unit-test scenes (different renderer, texture seeds
0/3) default +0.24, fast object +0.54, still background +1.11, faster object +0.30, 640x360
+0.80, 40 random scenes from an unseen seed range +0.53 dB; mean +0.59. 16 epochs: +0.48
(slightly overfit), so 6 are used. Gating to uncertain pixels (w > 0 or mismatch > 0.03): +0.58.

GPU: `synth.comp` carries the weights as const arrays (`shaders/ai_weights.glsl`, generated
with `core/src/ai_weights.inc` from the same model.bin); parity 99 dB. The Windows HLSL is built
with -DAFG_NO_AI for now (fxc would unroll the MLP loops at first-run compile).

Not yet measured: cost on Adreno (2.1k MACs per uncertain pixel), and quality on real game
footage. The model never saw real games; it can only re-weight real samples, which bounds the
damage, but it is labelled as experimental in the docs.

## 4e. Aero Neural Look (0.7.0): learned photoreal enhancement

Research (Dec 2026):
* NVIDIA describes DLSS 5 as a neural final pass that uses the frame's colour and the
  engine's motion vectors to add photoreal lighting and materials (subsurface scattering,
  light through foliage and hair, deeper contact shadows), deterministic and temporally
  stable, with intensity / colour grading / masking controls. It needs engine data and an
  RTX 50 GPU; an overlay sees only the final picture.
* REGEN (arXiv 2508.17061) and HyPER-GAN (arXiv 2603.10604): real-time photorealism
  enhancement for games by unpaired image-to-image translation, distilled into small
  generators; desktop GPUs.
* Mobile neural graphics today (Arm Neural Super Sampling, Samsung Neural Frame Fusion /
  ENSS) are upscaling and frame generation, not relighting.
* HDRNet (Gharbi et al. 2017): a CNN on a low-res copy predicts a bilateral grid of local
  affine colour transforms, sliced at full resolution; 1080p in 14 ms on a 2017 phone.

Design: HDRNet-style generator trained adversarially (unpaired) against real photos.
Low-res 256x128 input, 4 strided convs to 16x8x64, local path (2 convs) + global path
(2 strided convs, mean, 2 FC), fused to a 16x8x8 grid of 3x4 affine transforms; per-pixel
guide = 3-8-1 MLP with sigmoid; trilinear slice; affine apply. 186,841 weights. Because the
output is a locally affine function of the input, the game's geometry and detail are kept
by construction (it re-lights and re-grades; it cannot invent detail). Grid blended over
time on device (history 0.8).

Training (tools/neural_look/train.py, PyTorch CPU): generator vs spectrally normalised
PatchGAN, LSGAN, + luma-gradient structure loss, low-pass colour anchor and grid total
variation. Data: 3,069 3D-world game screenshots (badigadiii/game_screenshots_11k, caption
filtered) + GTA V frames (roujin/GTA5subset, MIT; label maps filtered out) vs 848 sunny,
contrasty Google Street View photos (charlottev/google-streetview-images-by-country, MIT tag),
selected by saturation/contrast after a first run on all 2,499 photos learned an overcast,
grey look.

Parity: C++ reference vs PyTorch 100.5 dB (max 1/255); GPU (nl_input/nl_conv/nl_fc +
slice in post.comp) vs C++ max 1/255 (test_vk gpu_post_matches_cpu, looks 5).

Runs: (1) all 2,499 street photos: learned a grey, overcast, desaturated look; stopped at 700.
(2) 848 sunny/contrasty photos, colour anchor 0.8: natural look mid-run, yellow-green cast in
the last steps (GAN drift). (3) + generator EMA, cosine LR decay, checkpoints: steadier, still a
green bias (street photos are full of vegetation). (4) + low-pass chroma anchor 3.0, colour
anchor 0.3: no cast; changes light, contrast, shadow depth and saturation toward camera
statistics while keeping hues. Shipped: run 4, step 3000 (EMA). Visual check on held-out
frames in docs/neural_look.jpg; no numeric photorealism score was computed.

### XL model for PCs (Dec 2026)

`--size xl`: 16-32-64-128 encoder, 128-wide local/global paths, 16 luma bins, 512x256 input,
32x16x16 grid: 745,609 weights (4x), ~315 M multiply-adds per frame (phone: ~40 M). Trained
7000 steps (bs 8, 512x256 crops, EMA, cosine LR, chroma anchor 3.0, colour 0.3; 1.5 h on 4 CPU
cores) on 11,069 game crops (3D game screenshots + 2,000 GTA V frames, label maps removed) vs
11,628 crops of 2,907 sunny/contrasty street photos. File: tools/neural_look/neural_look_xl.nlk
(NLK2 header + float32), loaded with nl::Model::load_file / FrameGenEngine::load_neural.
Visual comparison on held-out frames: docs/neural_look_xl.jpg. Compared with the phone model it
keeps colours more vivid while adding the same camera-like contrast and shadow depth; on flat,
untextured synthetic images (segmentation maps) it shows soft halos at strong edges, which real
game frames did not show. GPU == CPU for the XL size (test_vk gpu_neural_xl_matches_cpu).
