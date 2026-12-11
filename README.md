# Faraway

A tiny low poly floating island above a sea of clouds: an art style study.

- `web/`: the game (Three.js with custom stylized shaders). `npm i && npm run build` bundles it into the Android assets.
- `android/`: a minimal WebView wrapper (portrait, fullscreen).
- Every push builds an APK with GitHub Actions and publishes it to the `latest` release:
  https://github.com/imyuesei/Faraway/releases/download/latest/Faraway.apk

Controls: D-pad to move, **A** to jump (hold A in the air to glide), **B** to call, drag the sky to look around.
Keyboard: WASD / arrows, Space, E.
