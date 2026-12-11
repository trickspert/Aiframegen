# Aero FrameGen for PC — plan and status

Goal: smoother motion on Windows PCs and laptops with **integrated graphics only**
(Intel UHD / Iris Xe / Arc iGPU, AMD Radeon Vega / 680M / 780M), for Roblox,
Minecraft (Java and Bedrock), Rocket League and other games, without getting
accounts banned.

## 1. Two ways in, chosen per game ("safe split")

| Game | Path | Why |
|---|---|---|
| Roblox | **Overlay .exe** | Hyperion anti-cheat bans injected code. The overlay only reads the screen through Windows' own capture API and never opens the game's memory. |
| Rocket League, Fortnite, CS2 and other online games with anti-cheat | **Overlay .exe** | Same reason (Easy Anti-Cheat, VAC). |
| Minecraft Bedrock (Windows) | **Overlay .exe** | It can't be modded at the renderer level. |
| Minecraft Java | **Overlay .exe now**; **Aero mod** (Fabric, planned) | A mod sees depth and camera matrices, so motion is exact (as in DLSS Frame Generation). Mods are allowed in Minecraft. |
| Offline games (Elden Ring, Terraria, Stardew, GTA V story...) | Overlay .exe | Works everywhere with no setup. |

## 2. Overlay .exe — built (`windows/`)

```
 game window ──(Desktop Duplication, QPC timestamps)──► crop + scale (prep CS)
   ▲                                                          │
   │ click-through                                            ▼
 overlay window ◄── present (scale + sharpen) ◄── synth CS ◄── ingest / pyramid / motion search / median (CS)
 (DirectComposition,          ▲                                 │
  excluded from capture)      └──── afg::Pacer + afg::FrameStore (same code as Android)
```

- **Capture.** DXGI Desktop Duplication on the adapter that drives the game's
  monitor. Each frame carries the compositor's present time (QPC), the timing
  signal the pacer needs. Pointer-only updates are skipped. Frames where only
  other windows changed are dropped by the duplicate detector (max block zcost
  is 0).
- **Engine.** A Direct3D 11 compute port of the Vulkan engine. The shaders stay
  written once in GLSL: GLSL → SPIR-V → HLSL (cs_5_0) via SPIRV-Cross
  (`cmake/gen_hlsl.py`), compiled on the PC by `d3dcompiler_47.dll` (it ships
  with Windows) and cached in `%LOCALAPPDATA%\AeroFrameGen\shaders`. It uses the
  same buffer layout and the same dispatch order, so the CPU reference stays the
  ground truth.
- **Overlay.** A topmost, click-through window (`WS_EX_LAYERED|TRANSPARENT|NOACTIVATE`)
  with a DirectComposition flip-model swap chain using premultiplied alpha:
  - A transparent frame shows the real game: this is used for pass-through, pause
    and minimized games.
  - `WDA_EXCLUDEFROMCAPTURE` (Windows 10 2004+) keeps it out of the capture.
  - At start the app flashes magenta and checks that the capture does *not* see
    it. If it does, the app refuses to run instead of feeding back its own output.
- **Pacing.** A frame-latency waitable swap chain (one frame per refresh) feeds
  `afg::Pacer`: interpolation, phase lock, and pass-through when the game already
  runs at the refresh rate. This is the logic the 16 core tests cover.
- **Quality on integrated GPUs.** The engine runs at 50 / 67 / 100 % of the game
  resolution (Fast / Balanced / Sharp). The presenter upscales with a
  contrast-limited sharpen. The HUD shows GPU milliseconds per pass, so the
  setting can be chosen from numbers.
- **No-GPU fallback.** The self-test runs everything on WARP (Windows' CPU
  rasterizer) as well, to show what a CPU can do. Measured CPU cost of the
  scalar reference on a 4-vCPU 2.3 GHz Xeon: 7 ms estimate + 71 ms synth at
  640×360. A CPU alone cannot generate 60→120 fps, so the live overlay uses the
  integrated GPU, which every Windows laptop has.
- **UI.** A dark window (GDI+) with:
  - an animated power button;
  - a game picker (known games first);
  - live "GAME fps → YOU SEE fps" with a bar for generated frames;
  - Quality and Anti-ghosting selectors, and stats / tint toggles;
  - a self-test button.
  
  Hotkeys: **Ctrl+Alt+F** starts on the game in front or stops, **Ctrl+Alt+G**
  pauses, **Ctrl+Alt+H** shows or hides the stats.

### Verified here vs on the PC

| Check | Where | Result |
|---|---|---|
| The exact HLSL the .exe ships, compiled back to SPIR-V by glslang's HLSL front end and run through all 6 GPU parity tests | lavapipe (Linux) | 6/6 pass, vectors 100 % equal, 99 dB vs CPU |
| Cross-compile `AeroFrameGen.exe` (MinGW-w64 GCC 13, static) | Linux | builds with 0 warnings; imports only system DLLs (d3d11, dxgi, dcomp, gdiplus, user32, gdi32, kernel32, ole32, shell32, msvcrt) |
| fxc (d3dcompiler_47) accepts the HLSL; D3D11 results match the CPU | **your PC**: `AeroFrameGen.exe --selftest` | not run yet |
| Capture, overlay, pacing, input pass-through in real games | **your PC** | not verified |

Wine 9.0 aborts at startup in this container (`free(): invalid pointer` before
any DLL loads), so the .exe could not be smoke-tested here.

## 3. Minecraft Java "Aero mod": DLSS-style passes (next)

The mod gets what the overlay has to guess:

1. **G-buffer snapshot.** After the world renders and *before* the HUD, copy
   colour + depth and record view-projection, camera position and partial tick.
2. **Camera motion vectors.** For every pixel, unproject depth with
   inverse(VP_now) and reproject with VP_prev, which gives exact motion for all
   blocks (the vast majority of pixels in Minecraft).
3. **Object motion.** Entities and particles move independently. Mark them with
   a stencil bit while they render, and use the existing block-matching flow
   (ported to GL fragment passes) only inside that mask.
4. **Disocclusion mask.** Where reprojected depth disagrees with the previous
   frame's depth, the background is newly revealed. Take it from the frame that
   can see it (the same rule as the synth pass's occlusion test, but exact).
5. **Interpolate without the HUD.** Synthesize the world at t = 0.5, then draw
   the *current* HUD and hotbar on top, so text and crosshair never ghost.
6. **Pacing.** Present generated → real for each game frame. With VSync at
   120/144 Hz the second swap waits for the vblank by itself; with VSync off, a
   high-resolution sleep splits the interval.

Targets:
- Fabric, MC 1.20.1, OpenGL 3.3 core fragment passes (no compute), so the same
  mod also runs on PojavLauncher (GL ES 3 through its GL4ES/ANGLE layer) on
  the phone.
- Compatibility work with Sodium/Iris (shaderpacks replace the main pipeline)
  comes after the vanilla path works.

## 4. Roadmap

1. **Now:** the overlay .exe (built), `--selftest` on the user's PC, then
   tune Quality defaults from its benchmark numbers.
2. Windows.Graphics.Capture backend (per-window capture, works when the game is
   partly off-screen), selectable next to Desktop Duplication.
3. The Minecraft Java Aero mod (section 3).
4. An AI quality mode (a RIFE-class model via DirectML) for PCs with a capable
   iGPU (Radeon 780M / Arc), off by default.

## 5. Risks and unknowns

- **Exclusive fullscreen** can't be overlaid. Games must run borderless or windowed;
  the UI says so.
- **Latency.** Interpolation waits for the next real frame, adding about one game frame
  (16.7 ms at 60 fps) plus GPU time. The HUD shows it. Not for competitive play.
- **Hybrid laptops** (iGPU + dGPU). The device is created on the adapter that drives the
  game's monitor, as Desktop Duplication requires. Not yet tested on such a
  machine.
- **HDR desktops.** Handled by keeping the crop in the desktop's format (FP16).
  Unverified.
- **Unmeasured values.** iGPU timings are unmeasured. The self-test prints
  estimate/synth ms at 640×360 up to 1080p on the actual machine.

## 6. PC version, phase 2 (planned Dec 2026): everything the phone has now

What exists: `AeroFrameGen-0.1.0-win64.exe` (D3D11 overlay, Desktop Duplication, DComp
click-through window, classic passes, GDI+ UI, `--selftest`). Since then the phone gained the
Hyper / AI passes, Aero SR, looks, AI realism (Neural Look), the capture-loop guard, the space
UI and the in-game HUD. The engine code is shared, so the plan is mostly wiring and UI.

| Step | What | Notes / risks |
|---|---|---|
| 1 | **Passes presets** (Fast … Hyper) in the exe (**done, 0.2.0**) | D3D engine already mirrors tproj / quarter-pel / 5x5 synth; needs prevPair tracking in `session.cpp` + UI. |
| 2 | **Post passes on D3D11**: Aero SR, looks, AI realism (**done, 0.2.0**: neural buffer remapped u9 -> u0) | post / nl shaders use UAV slots u6, u7, u9: D3D11.0 allows 8 CS UAVs (u0-u7), so remap to u0/u5/u6 for post passes, or require feature level 11_1 (64 UAVs; Intel Gen9+, AMD GCN+ iGPUs have it). Present pass then blits `final` instead of `out`. |
| 3 | **AI blend** on D3D | fxc unrolls the MLP loops at first compile (slow). Use `[loop]` hints in the generated HLSL or ship precompiled DXBC built on Windows CI. |
| 4 | **Space UI + HUD** for Windows | Same starfield / glass look in the GDI+ window; HUD = small layered window with the same pill / panel / dot modes; hotkeys stay (Ctrl+Alt+F/G/H). |
| 5 | **Windows.Graphics.Capture** backend | Per-window capture (works when the game is partly off-screen, no capture-loop risk at all). |
| 6 | **Minecraft Java mod** (section 3) | Exact motion from depth + camera; also usable on PojavLauncher. |
| 7 | **AI realism trained on your games** | Same trainer; a few minutes of your own Roblox / Minecraft recordings improve it most. |
| 8 | **AI realism XL** (trained; embedded in the exe since 0.2.0, user-selectable) | 746k-weight model for PCs, `dist/AeroNeuralLook-XL.nlk`; the exe picks phone or XL size from the self-test benchmark once step 2 lands. ~315 M MACs per frame: fine on Intel Iris Xe / Radeon 680M class iGPUs at 60 Hz (estimate, unmeasured). |

Verification as before: `--selftest` on the target PC (GPU and WARP vs CPU reference, now
including post / neural parity and a benchmark of each pass at 720p / 1080p), then real games.
Needed from the user: CPU / GPU model, monitor refresh rate, and whether the 0.1.0 self-test passed.
