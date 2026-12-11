# faraway

An endless sunny meadow. A girl with a staff and a backpack. Walk wherever you like.

A 3D game drawn as pixel art, in portrait, viewed from above.

**Download:** https://github.com/imyuesei/Faraway/releases/download/latest/Faraway.apk
(every push rebuilds it with GitHub Actions)

Controls: touch anywhere and drag (floating joystick). On desktop: WASD / arrows or click-drag.

## Layout

- `web/` the whole game: `index.html` + `game.js` (raw WebGL 1, no libraries, no build step).
  Open `web/index.html` in a browser to play.
- `android/` a minimal full-screen WebView app that ships `web/` as its assets.

## How it looks good and stays cheap

- The 3D scene is rendered into a tiny canvas (~180 px wide) and upscaled with nearest-neighbour
  filtering, so the GPU fills about 70k pixels a frame and the result reads as hand-made pixel art.
- Orthographic camera at 55°, snapped to the pixel grid so nothing shimmers; the sub-pixel
  remainder is applied as a CSS translate so scrolling stays smooth.
- The ground is one quad. Grass tufts and flowers come from a texture whose texels map 1:1 to
  screen pixels; hills, lush patches, sunny clearings and drifting cloud shadows come from a small
  noise texture and pick colours from a 9-step green palette (with teal-shifted shadows, like the
  reference art).
- Tall grass is ~900 tiny billboards in one draw call that wrap around the camera, sway in the
  wind and part around the girl.
- Standing stones, rune stones and boulders are generated per 8x8 chunk from a seed (endless and
  deterministic) with lighting baked into vertex colours.
- Shadows are flat projections written into the stencil buffer; the ground and grass are then
  redrawn with a darker palette there. No shadow maps, no post-processing.
- Around 20 draw calls per frame.
