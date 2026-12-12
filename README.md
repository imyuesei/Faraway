# Faraway

A small island in a calm sea at golden hour — meadow hills, winding sand paths,
stone cairns, mossy sea stacks — an atmosphere study in the soft, hazy, glowing
style of *Sky: Children of the Light*. Walk the wanderer
around the ruins with the joystick; drag anywhere on the right to orbit the camera
(swing it round to see their face).

**Download:** https://github.com/imyuesei/Faraway/releases/latest/download/Faraway.apk

## How it is built

Pure C + OpenGL ES 3.0 on `NativeActivity` — no Java/Kotlin, no engine.

| File | What |
|---|---|
| `app/src/main/cpp/world.c` | island terrain, stones, grass placement, clouds, motes; all light baking |
| `app/src/main/cpp/character.c` | the wanderer (primitives, 15 rigid bones, procedural walk/idle) |
| `app/src/main/cpp/game.c` | shaders, camera, joystick, draw order |
| `app/src/main/cpp/android_main.c` | EGL, lifecycle, touch |
| `tools/shots.sh` | renders reference screenshots on desktop Mesa using the same code |

## Optimisation tricks

- **Everything static is pre-lit on the CPU at start-up** (~60 ms): sun, soft shadows
  (jittered rays vs. heightfield + ruin primitives), ambient occlusion, and pink cloud
  bounce light all go into vertex colours or a 256² shadow/AO texture. The shaders are nearly free.
- **No post-processing pass.** Bloom is faked with a sun-glow sprite; god rays are 6 additive ribbons;
  fog blends to the exact sky colour per vertex, so no depth texture or full-screen pass is needed.
- **Reduced render resolution + hardware scaler**: the surface is capped at 720 px tall and
  the display compositor upscales it for free; 4× MSAA (almost free on tile-based GPUs) keeps edges soft.
- **Sky drawn last** at the far plane, so only uncovered pixels run the sky shader; opaques draw front to back.
- **Depth buffer is discarded** each frame (`glInvalidateFramebuffer`), saving bandwidth on tilers.
- **Few draw calls**: one each for the character (bones in a uniform array), ground, stones and water; cloud puffs are instanced; motes are GL points animated entirely in the vertex shader.
- `mediump` fragment shaders, with `highp` only where fp16 visibly breaks.
- **Grass is one 5-vertex blade, instanced** (~27k blades, 16 bytes each) in 8 m chunks. Chunks are
  frustum-culled on the CPU, and blades are shuffled inside each chunk, so drawing only the first N
  thins the meadow evenly with distance (free LOD); blades near the cut-off shrink away, so nothing pops.
  Wind gusts and the push-away-from-the-player effect run in the vertex shader.
- **Water is one quad**: two scrolling normal-map samples, analytic sky reflection + Fresnel, sun glint,
  and water depth read from a baked height map (turquoise shallows, see-through shore, foam line) —
  no reflection render pass.
- Rendering stops completely when the app loses focus.
- Tiny APK: arm64 only, no dex, stripped `.so` with `--gc-sections`.
