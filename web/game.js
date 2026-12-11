// faraway: an endless meadow, rendered in 3D as pixel art.
//
// How it stays cheap:
//  * The whole scene is drawn into a tiny canvas (~180 px wide) and upscaled by the
//    browser compositor with nearest-neighbour filtering. Fill cost is ~70k pixels.
//  * Orthographic camera snapped to the pixel grid, so the world never shimmers;
//    the sub-pixel remainder is applied as a CSS translate, so motion stays smooth.
//  * The ground is a single quad. Its pixel art (grass tufts, flowers) comes from a
//    texture whose texels map 1:1 to screen pixels; light, hills, patches and cloud
//    shadows come from a small noise texture and pick colours from an 9-step palette.
//  * Rock lighting is baked into vertex colours when a chunk of world is generated.
//  * Shadows are flat projections written to the stencil buffer; ground and grass
//    are then drawn with a darker palette where the stencil is set (no shadow maps).
//  * Around 20 draw calls per frame, raw WebGL 1, no libraries.
'use strict';
(function () {

// ---------------------------------------------------------------- constants
const PITCH = 55 * Math.PI / 180;
const ST = Math.sin(PITCH), CT = Math.cos(PITCH);
const QS = new URLSearchParams(location.search);
const PIX = +(QS.get('pix') || 0.042);                       // world units per game pixel (horizontal)
const TEXZ = PIX / ST;                  // world units per game pixel along z on the ground
const LIGHT = norm3([-0.5, 0.85, 0.22]); // direction towards the sun
const NOISE_SPAN = 64;                  // world units covered by the noise texture
const CLOUD_SPAN = 128;
const DET = 256;                        // detail texture size (texels == screen pixels)
const CHUNK = 8;
const SPEED = 2.5;
const LEAN = -0.38;                     // girl leans towards the camera so we see her face, as in a sprite

// grass palette, dark (teal) to bright (lime)
const GRASS = ['#1f6b55', '#2a8a65', '#33a463', '#3db85d', '#59c462', '#74d25a', '#91db68', '#a6e276', '#c4ec8e'];

// ---------------------------------------------------------------- small helpers
function norm3(v) { const l = Math.hypot(v[0], v[1], v[2]) || 1; return [v[0] / l, v[1] / l, v[2] / l]; }
function sub3(a, b) { return [a[0] - b[0], a[1] - b[1], a[2] - b[2]]; }
function cross3(a, b) { return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]; }
function dot3(a, b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
function hex(h) { const n = parseInt(h.slice(1), 16); return [(n >> 16 & 255) / 255, (n >> 8 & 255) / 255, (n & 255) / 255]; }
function fmod(a, m) { return a - m * Math.floor(a / m); }
function clamp(x, a, b) { return x < a ? a : x > b ? b : x; }
function rng(seed) {
  let s = seed >>> 0;
  return function () {
    s = (s + 0x6D2B79F5) >>> 0;
    let t = s;
    t = Math.imul(t ^ t >>> 15, t | 1);
    t ^= t + Math.imul(t ^ t >>> 7, t | 61);
    return ((t ^ t >>> 14) >>> 0) / 4294967296;
  };
}
function hash2(i, j) {
  let h = Math.imul(i | 0, 374761393) + Math.imul(j | 0, 668265263);
  h = Math.imul(h ^ (h >>> 13), 1274126177);
  return (h ^ (h >>> 16)) >>> 0;
}

// ---------------------------------------------------------------- WebGL setup
const canvas = document.getElementById('game');
const gl = canvas.getContext('webgl', {
  antialias: false, alpha: false, depth: true, stencil: true,
  premultipliedAlpha: false, preserveDrawingBuffer: false, powerPreference: 'default'
}) || canvas.getContext('experimental-webgl', { antialias: false, alpha: false, stencil: true });
if (!gl) { document.body.innerHTML = '<p style="font:16px sans-serif;padding:20px">WebGL is not available.</p>'; return; }
const HAS_STENCIL = !!(gl.getContextAttributes() || {}).stencil;

const PREC = '#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\nprecision mediump float;\n#endif\n';

function program(vs, fs) {
  function sh(type, src) {
    const s = gl.createShader(type);
    gl.shaderSource(s, src); gl.compileShader(s);
    if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(s) + '\n' + src);
    return s;
  }
  const p = gl.createProgram();
  gl.attachShader(p, sh(gl.VERTEX_SHADER, 'precision highp float;\n' + vs));
  gl.attachShader(p, sh(gl.FRAGMENT_SHADER, PREC + fs));
  gl.linkProgram(p);
  if (!gl.getProgramParameter(p, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(p));
  const u = {}, a = {};
  const nu = gl.getProgramParameter(p, gl.ACTIVE_UNIFORMS);
  for (let i = 0; i < nu; i++) { const n = gl.getActiveUniform(p, i).name.replace('[0]', ''); u[n] = gl.getUniformLocation(p, n); }
  const na = gl.getProgramParameter(p, gl.ACTIVE_ATTRIBUTES);
  for (let i = 0; i < na; i++) { const n = gl.getActiveAttrib(p, i).name; a[n] = gl.getAttribLocation(p, n); }
  return { p, u, a };
}

let enabledAttribs = 0;
function useAttribs(prog, layout, stride) {
  // layout: [[name, size, offsetFloats], ...]; disables attributes not used
  let mask = 0;
  for (const [name, size, off] of layout) {
    const loc = prog.a[name];
    if (loc === undefined) continue;
    gl.vertexAttribPointer(loc, size, gl.FLOAT, false, stride * 4, off * 4);
    mask |= 1 << loc;
  }
  for (let i = 0; i < 8; i++) {
    const bit = 1 << i;
    if ((mask & bit) && !(enabledAttribs & bit)) gl.enableVertexAttribArray(i);
    if (!(mask & bit) && (enabledAttribs & bit)) gl.disableVertexAttribArray(i);
  }
  enabledAttribs = mask;
}

function texture(w, h, data, filter) {
  const t = gl.createTexture();
  gl.bindTexture(gl.TEXTURE_2D, t);
  gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, w, h, 0, gl.RGBA, gl.UNSIGNED_BYTE, data);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, filter);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, filter);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.REPEAT);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.REPEAT);
  return t;
}

function buffer(data, target) {
  const b = gl.createBuffer();
  gl.bindBuffer(target || gl.ARRAY_BUFFER, b);
  gl.bufferData(target || gl.ARRAY_BUFFER, data, gl.STATIC_DRAW);
  return b;
}

// ---------------------------------------------------------------- noise texture
// 128x128 tileable value noise; R: meadow patches, G: hills, B: clouds, A: flowers
const NS = 128;
function valueNoise(lattice, seed, octaves) {
  const out = new Float32Array(NS * NS);
  let amp = 1, total = 0;
  for (let o = 0; o < octaves; o++) {
    const L = lattice << o, r = rng(seed + o * 977), g = new Float32Array(L * L);
    for (let i = 0; i < g.length; i++) g[i] = r();
    for (let y = 0; y < NS; y++) for (let x = 0; x < NS; x++) {
      const fx = x / NS * L, fy = y / NS * L;
      const x0 = Math.floor(fx), y0 = Math.floor(fy);
      let tx = fx - x0, ty = fy - y0;
      tx = tx * tx * (3 - 2 * tx); ty = ty * ty * (3 - 2 * ty);
      const x1 = (x0 + 1) % L, y1 = (y0 + 1) % L;
      const a = g[y0 * L + x0], b = g[y0 * L + x1], c = g[y1 * L + x0], d = g[y1 * L + x1];
      out[y * NS + x] += amp * ((a + (b - a) * tx) * (1 - ty) + (c + (d - c) * tx) * ty);
    }
    total += amp; amp *= 0.5;
  }
  let mn = 1e9, mx = -1e9;
  for (let i = 0; i < out.length; i++) { out[i] /= total; mn = Math.min(mn, out[i]); mx = Math.max(mx, out[i]); }
  for (let i = 0; i < out.length; i++) out[i] = (out[i] - mn) / (mx - mn);
  return out;
}
const nPatch = valueNoise(10, 11, 3), nHill = valueNoise(6, 23, 2), nCloud = valueNoise(4, 37, 3), nFlower = valueNoise(12, 51, 2);
const noiseData = new Uint8Array(NS * NS * 4);
for (let i = 0; i < NS * NS; i++) {
  noiseData[i * 4] = nPatch[i] * 255; noiseData[i * 4 + 1] = nHill[i] * 255;
  noiseData[i * 4 + 2] = nCloud[i] * 255; noiseData[i * 4 + 3] = nFlower[i] * 255;
}
function sampleNoise(arr, u, v) { // bilinear, wrapping, u/v in texture space (0..1 per tile)
  const fx = fmod(u, 1) * NS - 0.5, fy = fmod(v, 1) * NS - 0.5;
  const x0 = Math.floor(fx), y0 = Math.floor(fy), tx = fx - x0, ty = fy - y0;
  const X0 = fmod(x0, NS), X1 = fmod(x0 + 1, NS), Y0 = fmod(y0, NS), Y1 = fmod(y0 + 1, NS);
  const a = arr[Y0 * NS + X0], b = arr[Y0 * NS + X1], c = arr[Y1 * NS + X0], d = arr[Y1 * NS + X1];
  return (a + (b - a) * tx) * (1 - ty) + (c + (d - c) * tx) * ty;
}

// ---------------------------------------------------------------- ground detail texture
// R: palette step offset (128 = 0, 32 per step), G: tuft visibility threshold,
// B: flower (0 none, 1..127 yellow, 128..255 deep yellow; low bits = threshold), A: edge jitter
const detail = new Uint8Array(DET * DET * 4);
(function buildDetail() {
  const r = rng(7);
  const idx = (x, y) => ((fmod(y, DET) * DET) + fmod(x, DET)) * 4;
  for (let i = 0; i < DET * DET; i++) detail[i * 4] = 128;
  // jitter: vertical streaks, so region borders look like grass blades
  const cell = new Float32Array(86 * 86);
  for (let i = 0; i < cell.length; i++) cell[i] = r();
  for (let y = 0; y < DET; y++) for (let x = 0; x < DET; x++) {
    const v = cell[(Math.floor(y / 3) % 86) * 86 + (Math.floor((x + (y % 6 < 3 ? 0 : 1)) / 3) % 86)] * 0.75 + r() * 0.25;
    detail[idx(x, y) + 3] = v * 255;
  }
  // grass tufts, drawn with the tip up (towards smaller rows)
  function tuft(cx, cy, light) {
    const th = 1 + Math.floor(r() * 254);
    const blades = 3 + Math.floor(r() * 4);
    for (let b = 0; b < blades; b++) {
      const bx = cx + Math.round((b - (blades - 1) / 2) * (1 + r() * 0.6));
      const h = 3 + Math.floor(r() * (light ? 3 : 4)) - (b === 0 || b === blades - 1 ? 1 : 0);
      const lean = bx < cx ? -1 : bx > cx ? 1 : 0;
      for (let k = 0; k < h; k++) {
        const x = bx + (k >= 2 && lean ? lean : 0) * (k > 3 ? 2 : 1) * (r() < 0.8 ? 1 : 0);
        const y = cy - k;
        const step = light ? (k >= h - 2 ? 2 : 1) : (k <= 1 ? -2 : -1);
        const o = idx(x, y);
        detail[o] = (step + 4) * 32; detail[o + 1] = th;
      }
    }
  }
  for (let i = 0; i < 800; i++) tuft(Math.floor(r() * DET), Math.floor(r() * DET), r() < 0.38);
  // flowers: little 2-4 pixel blobs
  for (let i = 0; i < 170; i++) {
    const cx = Math.floor(r() * DET), cy = Math.floor(r() * DET), th = 1 + Math.floor(r() * 126);
    const shape = r() < 0.5 ? [[0, 0, 0], [1, 0, 0], [0, 1, 1], [1, 1, 1]] : [[0, 0, 0], [1, 0, 0], [0, 1, 1]];
    for (const [dx, dy, dark] of shape) {
      const o = idx(cx + dx, cy + dy);
      detail[o + 2] = th + (dark ? 128 : 0);
    }
  }
})();

// ---------------------------------------------------------------- grass billboard sprites
// 4 sprites of 16x16 in a 64x16 atlas; R: palette step offset, A: coverage
const SPR_W = 16, SPR_H = 16, SPR_N = 4;
const sprites = new Uint8Array(SPR_W * SPR_N * SPR_H * 4);
(function buildSprites() {
  const r = rng(99);
  function put(s, x, y, step) {
    if (x < 0 || x >= SPR_W || y < 0 || y >= SPR_H) return;
    const o = (y * SPR_W * SPR_N + s * SPR_W + x) * 4;
    if (sprites[o + 3] && (sprites[o] / 32 - 4) > step) return; // keep brighter blade on top
    sprites[o] = (step + 4) * 32; sprites[o + 3] = 255;
  }
  for (let s = 0; s < SPR_N; s++) {
    const light = s >= 3;
    const blades = 5 + Math.floor(r() * 4);
    for (let b = 0; b < blades; b++) {
      const t = blades === 1 ? 0 : b / (blades - 1) - 0.5; // -0.5..0.5
      const baseX = 8 + Math.round(t * 7 + (r() - 0.5) * 2);
      const h = Math.round((light ? 6 : 8) + (1 - Math.abs(t) * 1.6) * (light ? 4 : 6) * (0.6 + r() * 0.5));
      const lean = t * 1.3 + (r() - 0.5) * 0.5;
      for (let k = 0; k < h; k++) {
        const f = k / h;
        const x = Math.round(baseX + lean * f * f * 6);
        const y = SPR_H - 1 - k;
        let step = light ? (f > 0.75 ? 2 : f > 0.3 ? 1 : 0) : (f < 0.25 ? -2 : f < 0.7 ? -1 : 0);
        put(s, x, y, step);
      }
    }
  }
})();

// ---------------------------------------------------------------- palette texture
const palData = new Uint8Array(16 * 4);
GRASS.forEach((h, i) => { const c = hex(h); palData.set([c[0] * 255, c[1] * 255, c[2] * 255, 255], i * 4); });

const texNoise = texture(NS, NS, noiseData, gl.LINEAR);
const texDetail = texture(DET, DET, detail, gl.NEAREST);
const texSprites = texture(SPR_W * SPR_N, SPR_H, sprites, gl.NEAREST);
const texPal = texture(16, 1, palData, gl.NEAREST);

// ---------------------------------------------------------------- shaders
const FIELD = `
uniform sampler2D uNoise;
uniform sampler2D uPal;
uniform vec3 uL;
float field(vec2 n) {
  vec4 a = texture2D(uNoise, n);
  float hx = texture2D(uNoise, n + vec2(0.012, 0.0)).g;
  float hz = texture2D(uNoise, n + vec2(0.0, 0.012)).g;
  vec2 g = vec2(hx - a.g, hz - a.g) * 9.0;
  vec3 nrm = normalize(vec3(-g.x, 1.0, -g.y));
  float lv = 6.0 + (dot(nrm, uL) - uL.y) * 6.5;
  lv -= smoothstep(0.3, 0.12, a.g) * 1.6;            // shady hollows
  lv -= smoothstep(0.5, 0.75, a.r) * 1.6;          // lush, darker meadow
  lv += smoothstep(0.30, 0.16, a.r) * 0.9;          // sunny clearings
  return lv;
}
float cloud(vec2 c) { return texture2D(uNoise, c).b; }
vec3 pal(float lv) { return texture2D(uPal, vec2((clamp(lv, 0.0, 8.0) + 0.5) / 16.0, 0.5)).rgb; }
`;

const groundProg = program(`
attribute vec2 aPos;
uniform mat4 uVP;
uniform vec2 uNoiseOff, uCloudOff, uDetOff, uDetSize;
varying vec2 vN, vC, vD;
void main() {
  gl_Position = uVP * vec4(aPos.x, 0.0, aPos.y, 1.0);
  vN = (aPos + uNoiseOff) / ${NOISE_SPAN}.0;
  vC = (aPos + uCloudOff) / ${CLOUD_SPAN}.0;
  vD = (aPos + uDetOff) / uDetSize;
}`, FIELD + `
uniform sampler2D uDet;
uniform float uShade;
varying vec2 vN, vC, vD;
void main() {
  vec4 d = texture2D(uDet, vD);
  vec4 a = texture2D(uNoise, vN);
  float jit = d.a - 0.5;
  float lv = floor(min(field(vN), 6.45) + jit * 0.55 + 0.5);
  // pixel-art tufts, only where the meadow is lush enough
  float dens = 0.28 + smoothstep(0.35, 0.75, a.r) * 0.6;
  float tstep = floor(d.r * 255.0 / 32.0 + 0.5) - 4.0;
  if (d.g < dens) lv += tstep;
  lv -= step(0.66, cloud(vC) + jit * 0.04) * 2.0;
  lv -= uShade * 3.0;
  vec3 col = pal(lv);
  // flowers
  float fb = d.b * 255.0;
  if (fb > 0.5 && uShade < 0.5) {
    float th = mod(fb, 128.0) / 127.0;
    float fd = smoothstep(0.5, 0.85, a.a) * 0.9;
    if (th < fd) col = fb > 127.5 ? vec3(0.87, 0.71, 0.2) : vec3(0.98, 0.91, 0.36);
  }
  gl_FragColor = vec4(col, 1.0);
}`);

const tuftProg = program(`
attribute vec2 aAnchor;
attribute vec4 aInfo; // corner x (-1|1), top (0|1), sprite index, random
uniform mat4 uVP;
uniform vec2 uTileOff, uTile, uNoiseOff, uCloudOff, uPlayer;
uniform float uTime, uPix, uCT;
varying vec2 vUV, vN, vC;
varying float vRnd;
void main() {
  vec2 a = mod(aAnchor - uTileOff + uTile * 0.5, uTile) - uTile * 0.5;
  float top = aInfo.y;
  float sway = floor(sin(uTime * 1.7 + a.x * 0.6 + a.y * 0.35) * 1.25 + 0.5);
  vec2 dp = a - uPlayer;
  float near = max(0.0, 0.75 - length(dp)) / 0.75;
  float push = floor(sign(dp.x + 0.001) * near * 4.0 + 0.5);
  float x = a.x + aInfo.x * 8.0 * uPix + top * (sway + push) * uPix;
  gl_Position = uVP * vec4(x, top * 16.0 * uPix / uCT, a.y, 1.0);
  vUV = vec2((aInfo.z * 16.0 + (aInfo.x + 1.0) * 8.0) / 64.0, 1.0 - top);
  vN = (a + uNoiseOff) / ${NOISE_SPAN}.0;
  vC = (a + uCloudOff) / ${CLOUD_SPAN}.0;
  vRnd = aInfo.w;
}`, FIELD + `
uniform sampler2D uSpr;
uniform float uShade;
varying vec2 vUV, vN, vC;
varying float vRnd;
void main() {
  vec4 a = texture2D(uNoise, vN);
  float dens = 0.22 + smoothstep(0.4, 0.75, a.r) * 0.7 - smoothstep(0.55, 0.8, a.a) * 0.2;
  if (vRnd > dens) discard;
  vec4 s = texture2D(uSpr, vUV);
  if (s.a < 0.5) discard;
  float lv = floor(min(field(vN), 6.6) + 0.5) + floor(s.r * 255.0 / 32.0 + 0.5) - 4.0;
  lv -= step(0.66, cloud(vC)) * 2.0;
  lv -= uShade * 3.0;
  gl_FragColor = vec4(pal(lv), 1.0);
}`);

const flatProg = program(`
attribute vec3 aPos;
uniform mat4 uVP;
uniform vec3 uOff;
void main() { gl_Position = uVP * vec4(aPos + uOff, 1.0); }`,
`uniform vec4 uColor; void main() { gl_FragColor = uColor; }`);

const rockProg = program(`
attribute vec3 aPos;
attribute vec4 aCol;
uniform mat4 uVP;
uniform vec3 uOff;
uniform vec2 uCloudOff;
varying vec4 vCol;
varying vec2 vC;
void main() {
  vec3 p = aPos + uOff;
  gl_Position = uVP * vec4(p, 1.0);
  vCol = aCol;
  vC = (p.xz + uCloudOff) / ${CLOUD_SPAN}.0;
}`, `
uniform sampler2D uNoise;
uniform float uTime;
varying vec4 vCol;
varying vec2 vC;
void main() {
  vec3 c = vCol.rgb;
  if (vCol.a > 0.5) {
    c = mix(c, vec3(0.85, 1.0, 0.97), 0.35 + 0.35 * sin(uTime * 2.0));
  } else if (texture2D(uNoise, vC).b > 0.66) {
    c *= vec3(0.74, 0.8, 0.92);
  }
  gl_FragColor = vec4(c, 1.0);
}`);

const girlProg = program(`
attribute vec3 aPos, aNrm, aCol, aOut;
attribute float aBone;
uniform mat4 uVP;
uniform mat4 uBone[6];
uniform vec3 uL;
uniform float uMode;     // 0 lit, 1 outline, 2 shadow
uniform float uOutline;
varying vec3 vCol;
varying float vNL;
void main() {
  mat4 B = uBone[int(aBone + 0.5)];
  vec3 lp = aPos + (uMode > 0.5 && uMode < 1.5 ? aOut * uOutline : vec3(0.0));
  vec4 wp = B * vec4(lp, 1.0);
  if (uMode > 1.5) { wp.xz -= uL.xz * (max(wp.y, 0.0) / uL.y); wp.y = 0.0; }
  gl_Position = uVP * wp;
  vec3 n = normalize(mat3(B[0].xyz, B[1].xyz, B[2].xyz) * aNrm);
  vNL = dot(n, uL);
  vCol = aCol;
}`, `
uniform float uMode, uCloud;
uniform vec3 uOutlineCol;
varying vec3 vCol;
varying float vNL;
void main() {
  if (uMode > 0.5) { gl_FragColor = vec4(uOutlineCol, 1.0); return; }
  vec3 c = vCol;
  if (vNL < 0.05) c *= vec3(0.58, 0.6, 0.8);
  else if (vNL < 0.5) c *= vec3(0.82, 0.84, 0.94);
  c *= mix(vec3(1.0), vec3(0.74, 0.8, 0.92), uCloud);
  gl_FragColor = vec4(c, 1.0);
}`);

const pointProg = program(`
attribute vec3 aPos, aCol;
uniform mat4 uVP;
varying vec3 vCol;
void main() { gl_Position = uVP * vec4(aPos, 1.0); gl_PointSize = 1.0; vCol = aCol; }`,
`varying vec3 vCol; void main() { gl_FragColor = vec4(vCol, 1.0); }`);

// ---------------------------------------------------------------- mesh building
// Triangles are wound outward relative to a reference point, so back-face culling and
// the inverted-hull outline work.
function Mesh() { this.v = []; }
Mesh.prototype.tri = function (a, b, c, ref, col, extra) {
  let n = norm3(cross3(sub3(b, a), sub3(c, a)));
  const cen = [(a[0] + b[0] + c[0]) / 3, (a[1] + b[1] + c[1]) / 3, (a[2] + b[2] + c[2]) / 3];
  if (dot3(n, sub3(cen, ref)) < 0) { const t = b; b = c; c = t; n = [-n[0], -n[1], -n[2]]; }
  const c3 = typeof col === 'function' ? col(n, cen) : col;
  for (const p of [a, b, c]) extra(this.v, p, n, c3);
  return n;
};

// ---- girl
const girlMesh = (function () {
  const m = new Mesh();
  const C = {
    skin: hex('#c46c3e'), leg: hex('#94503a'), hair: hex('#3b2a40'), white: hex('#f3f5ee'),
    blue: hex('#4f80d4'), red: hex('#e2394c'), pack: hex('#8e6457'), packDark: hex('#6c4a4c'),
    roll: hex('#b08468'), staff: hex('#4d3d42'), eye: hex('#22182a'), shoe: hex('#4a3438'), blush: hex('#e27a64')
  };
  function vert(bone, out) {
    return (arr, p, n, c) => {
      const o = typeof out === 'function' ? out(p) : out;
      arr.push(p[0], p[1], p[2], n[0], n[1], n[2], c[0], c[1], c[2], o[0], o[1], o[2], bone);
    };
  }
  // box with optional taper of the top face, rotated around z by rz and around x by rx
  function box(bone, c, s, col, opt) {
    opt = opt || {};
    const tx = opt.taper ? opt.taper[0] : 1, tz = opt.taper ? opt.taper[1] : 1;
    const rz = opt.rz || 0, cz = Math.cos(rz), sz = Math.sin(rz);
    const P = [];
    for (let i = 0; i < 8; i++) {
      const sx = i & 1 ? 1 : -1, sy = i & 2 ? 1 : -1, szz = i & 4 ? 1 : -1;
      let x = sx * s[0] / 2 * (sy > 0 ? tx : 1), y = sy * s[1] / 2, z = szz * s[2] / 2 * (sy > 0 ? tz : 1);
      const x2 = x * cz - y * sz, y2 = x * sz + y * cz;
      P.push({ p: [c[0] + x2, c[1] + y2, c[2] + z], o: [sx, sy, szz] });
    }
    const faces = [[0, 1, 3, 2], [4, 5, 7, 6], [0, 1, 5, 4], [2, 3, 7, 6], [0, 2, 6, 4], [1, 3, 7, 5]];
    for (const f of faces) {
      const q = f.map(i => P[i]);
      const ov = p => { for (const k of P) if (k.p === p) return k.o; return [0, 0, 0]; };
      const vf = vert(bone, ov);
      m.tri(q[0].p, q[1].p, q[2].p, c, col, vf);
      m.tri(q[0].p, q[2].p, q[3].p, c, col, vf);
    }
  }
  // low poly ellipsoid (subdivided icosahedron) with a little lumpiness
  function blob(bone, c, r, col, lumpy, seed) {
    const rr = rng(seed || 1);
    const t = (1 + Math.sqrt(5)) / 2;
    let V = [[-1, t, 0], [1, t, 0], [-1, -t, 0], [1, -t, 0], [0, -1, t], [0, 1, t], [0, -1, -t], [0, 1, -t], [t, 0, -1], [t, 0, 1], [-t, 0, -1], [-t, 0, 1]].map(norm3);
    let F = [[0, 11, 5], [0, 5, 1], [0, 1, 7], [0, 7, 10], [0, 10, 11], [1, 5, 9], [5, 11, 4], [11, 10, 2], [10, 7, 6], [7, 1, 8], [3, 9, 4], [3, 4, 2], [3, 2, 6], [3, 6, 8], [3, 8, 9], [4, 9, 5], [2, 4, 11], [6, 2, 10], [8, 6, 7], [9, 8, 1]];
    const cache = {};
    const mid = (a, b) => {
      const k = a < b ? a + '_' + b : b + '_' + a;
      if (cache[k] === undefined) { V.push(norm3([(V[a][0] + V[b][0]) / 2, (V[a][1] + V[b][1]) / 2, (V[a][2] + V[b][2]) / 2])); cache[k] = V.length - 1; }
      return cache[k];
    };
    const F2 = [];
    for (const [a, b, d] of F) { const ab = mid(a, b), bd = mid(b, d), da = mid(d, a); F2.push([a, ab, da], [b, bd, ab], [d, da, bd], [ab, bd, da]); }
    const scale = V.map(() => 1 + (rr() - 0.5) * lumpy);
    const P = V.map((v, i) => [c[0] + v[0] * r[0] * scale[i], c[1] + v[1] * r[1] * scale[i], c[2] + v[2] * r[2] * scale[i]]);
    const vf = vert(bone, p => norm3(sub3(p, c)));
    for (const [a, b, d] of F2) m.tri(P[a], P[b], P[d], c, col, vf);
  }
  // bones: 0 body, 1 head, 2 left leg, 3 right leg, 4 left arm, 5 right arm (+staff)
  for (const [b, sx] of [[2, -1], [3, 1]]) {
    box(b, [sx * 0.08, 0.17, 0], [0.11, 0.3, 0.12], C.leg);
    box(b, [sx * 0.08, 0.035, 0.025], [0.13, 0.07, 0.17], C.shoe);
  }
  box(0, [0, 0.43, 0], [0.44, 0.38, 0.3], C.white, { taper: [0.7, 0.75] });
  box(0, [0, 0.39, 0.15], [0.13, 0.28, 0.02], C.blue);
  box(0, [0, 0.655, 0], [0.34, 0.08, 0.26], C.red);
  box(0, [-0.06, 0.57, 0.14], [0.07, 0.13, 0.03], C.red);
  // backpack + bedroll + straps
  box(0, [0, 0.5, -0.25], [0.36, 0.38, 0.2], C.pack);
  box(0, [0, 0.66, -0.26], [0.39, 0.1, 0.23], C.packDark);
  box(0, [0, 0.78, -0.3], [0.46, 0.12, 0.12], C.roll);
  box(0, [-0.11, 0.52, 0.135], [0.045, 0.2, 0.02], C.packDark);
  box(0, [0.11, 0.52, 0.135], [0.045, 0.2, 0.02], C.packDark);
  // arms
  for (const [b, sx] of [[4, -1], [5, 1]]) {
    box(b, [sx * 0.22, 0.5, 0], [0.09, 0.17, 0.1], C.white);
    box(b, [sx * 0.22, 0.375, 0.01], [0.08, 0.09, 0.09], C.skin);
  }
  box(5, [0.27, 0.62, 0.06], [0.045, 1.2, 0.045], C.staff, { rz: -0.3 });
  // head
  blob(1, [0, 0.87, 0.03], [0.21, 0.2, 0.2], C.skin, 0.0, 3);
  box(1, [-0.075, 0.86, 0.225], [0.04, 0.075, 0.03], C.eye);
  box(1, [0.075, 0.86, 0.225], [0.04, 0.075, 0.03], C.eye);
  box(1, [-0.13, 0.8, 0.2], [0.05, 0.03, 0.02], C.blush);
  box(1, [0.13, 0.8, 0.2], [0.05, 0.03, 0.02], C.blush);
  const hair = [
    [0, 1.0, -0.11, 0.22], [0, 0.85, -0.2, 0.22], [-0.2, 0.96, -0.07, 0.15], [0.2, 0.96, -0.07, 0.15],
    [-0.25, 0.8, -0.1, 0.14], [0.25, 0.8, -0.1, 0.14], [-0.16, 0.66, -0.17, 0.13], [0.16, 0.66, -0.17, 0.13],
    [0, 0.67, -0.21, 0.14], [-0.1, 1.06, 0.06, 0.1], [0.08, 1.07, 0.05, 0.1], [-0.2, 1.0, 0.03, 0.085], [0.2, 0.99, 0.03, 0.085]
  ];
  hair.forEach((h, i) => blob(1, [h[0], h[1], h[2]], [h[3], h[3] * 0.92, h[3]], C.hair, 0.25, 10 + i));
  box(1, [-0.075, 1.24, -0.03], [0.1, 0.07, 0.05], C.white, { rz: 0.35 });
  box(1, [0.075, 1.24, -0.03], [0.1, 0.07, 0.05], C.white, { rz: -0.35 });
  box(1, [0, 1.225, -0.025], [0.05, 0.05, 0.06], hex('#d6ecff'));
  return new Float32Array(m.v);
})();
const GIRL_STRIDE = 13;
const girlBuf = buffer(girlMesh);
const girlCount = girlMesh.length / GIRL_STRIDE;

// ---- rocks (generated per chunk, lighting baked into vertex colours)
const ROCK = { lit: hex('#ecd8bc'), mid: hex('#c3ab9a'), dark: hex('#9b8686'), deep: hex('#7c6b72'),
  moss: hex('#92db69'), mossMid: hex('#74d25a'), mossDark: hex('#348965'), mossDeep: hex('#2a7a60'), rune: hex('#5ef0dc') };

function rockColor(r, h) {
  return (n, cen) => {
    const nl = dot3(n, LIGHT), q = r();
    if (n[1] > 0.55 && q < 0.6) return nl > 0.6 ? ROCK.moss : ROCK.mossMid;
    if (cen[1] < h * 0.28 && q < 0.55) return nl > 0.2 ? ROCK.mossDark : ROCK.mossDeep;
    if (nl > 0.55) return ROCK.lit;
    if (nl > 0.12) return ROCK.mid;
    if (nl > -0.25) return ROCK.dark;
    return ROCK.deep;
  };
}

function rockVert(arr, p, n, c) { arr.push(p[0], p[1], p[2], c[0], c[1], c[2], c.length > 3 ? c[3] : 0); }

// standing stone / pebble: a jittered, tapered prism with a slanted, bevelled top
function stone(m, sh, r, x, z, o) {
  const k = o.sides, h = o.h, rot = r() * Math.PI * 2;
  const rings = [-0.12, h * 0.5, h];
  const rad = [1.0, 0.93, 0.72];
  const slope = (r() - 0.5) * o.slope;
  const lean = [(r() - 0.5) * o.lean, (r() - 0.5) * o.lean];
  const jit = []; for (let s = 0; s < k; s++) jit.push((r() - 0.5) * 0.5 / k);
  const R = [];
  for (let i = 0; i < 3; i++) {
    R.push([]);
    for (let s = 0; s < k; s++) {
      const a = (s / k + jit[s]) * Math.PI * 2;
      const lx = Math.cos(a) * o.rx * rad[i] * (1 + (r() - 0.5) * 0.12), lz = Math.sin(a) * o.rz * rad[i] * (1 + (r() - 0.5) * 0.12);
      const px = lx * Math.cos(rot) - lz * Math.sin(rot), pz = lx * Math.sin(rot) + lz * Math.cos(rot);
      const y = rings[i] + (i === 2 ? slope * lx / o.rx * h * 0.35 : 0);
      R[i].push([x + px + lean[0] * Math.max(y, 0), y, z + pz + lean[1] * Math.max(y, 0)]);
    }
  }
  const top = [x + lean[0] * h, h + o.rx * 0.25, z + lean[1] * h];
  const ref = [x + lean[0] * h * 0.5, h * 0.5, z + lean[1] * h * 0.5];
  const col = rockColor(r, h);
  const add = (a, b, c) => {
    m.tri(a, b, c, ref, col, rockVert);
    const pr = p => [p[0] - LIGHT[0] * Math.max(p[1], 0) / LIGHT[1], 0, p[2] - LIGHT[2] * Math.max(p[1], 0) / LIGHT[1]];
    sh.push(...pr(a), ...pr(b), ...pr(c));
  };
  for (let i = 0; i < 2; i++) for (let s = 0; s < k; s++) {
    const s2 = (s + 1) % k;
    add(R[i][s], R[i][s2], R[i + 1][s2]); add(R[i][s], R[i + 1][s2], R[i + 1][s]);
  }
  for (let s = 0; s < k; s++) add(R[2][s], R[2][(s + 1) % k], top);
  // glowing runes on the face that looks most towards the viewer
  if (o.rune) {
    let best = 0, bd = -9;
    for (let s = 0; s < k; s++) {
      const s2 = (s + 1) % k;
      const n = norm3(cross3(sub3(R[1][s2], R[0][s]), sub3(R[0][s2], R[0][s])));
      const d = Math.abs(n[2] * 0.8 - n[0] * 0.5);
      if (d > bd) { bd = d; best = s; }
    }
    const s2 = (best + 1) % k;
    const at = (u, t) => { // u across the face 0..1, t up 0..1
      const yi = t < 0.5 ? 0 : 1, tt = t < 0.5 ? t * 2 : t * 2 - 1;
      const a = R[yi][best], b = R[yi][s2], c = R[yi + 1][best], d = R[yi + 1][s2];
      const l0 = [a[0] + (b[0] - a[0]) * u, a[1] + (b[1] - a[1]) * u, a[2] + (b[2] - a[2]) * u];
      const l1 = [c[0] + (d[0] - c[0]) * u, c[1] + (d[1] - c[1]) * u, c[2] + (d[2] - c[2]) * u];
      return [l0[0] + (l1[0] - l0[0]) * tt, l0[1] + (l1[1] - l0[1]) * tt, l0[2] + (l1[2] - l0[2]) * tt];
    };
    const fn = (() => { const n = norm3(cross3(sub3(R[1][s2], R[0][best]), sub3(R[0][s2], R[0][best]))); return dot3(n, sub3(R[0][best], ref)) < 0 ? [-n[0], -n[1], -n[2]] : n; })();
    const pts = [];
    let u = 0.35 + r() * 0.3, t = 0.12;
    pts.push([u, t]);
    while (t < 0.8) {
      if (r() < 0.45) { u = clamp(u + (r() < 0.5 ? -1 : 1) * (0.12 + r() * 0.12), 0.2, 0.8); }
      else t += 0.08 + r() * 0.12;
      pts.push([u, Math.min(t, 0.85)]);
    }
    const glow = [...ROCK.rune, 1];
    for (let i = 0; i + 1 < pts.length; i++) {
      const A = at(pts[i][0], pts[i][1]), B = at(pts[i + 1][0], pts[i + 1][1]);
      const dir = norm3(sub3(B, A)), side = norm3(cross3(dir, fn));
      const w = 0.03, off = 0.02;
      const P = (p, s) => [p[0] + fn[0] * off + side[0] * w * s - dir[0] * w * 0.9, p[1] + fn[1] * off + side[1] * w * s, p[2] + fn[2] * off + side[2] * w * s - dir[2] * w * 0.9];
      const Q = (p, s) => [p[0] + fn[0] * off + side[0] * w * s + dir[0] * w * 0.9, p[1] + fn[1] * off + side[1] * w * s + dir[1] * w * 0.9, p[2] + fn[2] * off + side[2] * w * s + dir[2] * w * 0.9];
      const a0 = P(A, -1), a1 = P(A, 1), b0 = Q(B, -1), b1 = Q(B, 1);
      const rf = sub3(A, fn);
      m.tri(a0, a1, b1, rf, glow, rockVert); m.tri(a0, b1, b0, rf, glow, rockVert);
    }
  }
  return Math.max(o.rx, o.rz) * 0.9;
}

// rounded mossy boulder
function boulder(m, sh, r, x, z, size) {
  const t = (1 + Math.sqrt(5)) / 2;
  const V = [[-1, t, 0], [1, t, 0], [-1, -t, 0], [1, -t, 0], [0, -1, t], [0, 1, t], [0, -1, -t], [0, 1, -t], [t, 0, -1], [t, 0, 1], [-t, 0, -1], [-t, 0, 1]].map(norm3);
  const F = [[0, 11, 5], [0, 5, 1], [0, 1, 7], [0, 7, 10], [0, 10, 11], [1, 5, 9], [5, 11, 4], [11, 10, 2], [10, 7, 6], [7, 1, 8], [3, 9, 4], [3, 4, 2], [3, 2, 6], [3, 6, 8], [3, 8, 9], [4, 9, 5], [2, 4, 11], [6, 2, 10], [8, 6, 7], [9, 8, 1]];
  const sx = size * (0.9 + r() * 0.5), sy = size * (0.55 + r() * 0.3), sz = size * (0.8 + r() * 0.4);
  const P = V.map(v => { const k = 0.85 + r() * 0.3; return [x + v[0] * sx * k, v[1] * sy * k + sy * 0.45, z + v[2] * sz * k]; });
  const ref = [x, sy * 0.45, z], col = rockColor(r, sy * 1.6);
  for (const [a, b, c] of F) {
    m.tri(P[a], P[b], P[c], ref, col, rockVert);
    const pr = p => [p[0] - LIGHT[0] * Math.max(p[1], 0) / LIGHT[1], 0, p[2] - LIGHT[2] * Math.max(p[1], 0) / LIGHT[1]];
    sh.push(...pr(P[a]), ...pr(P[b]), ...pr(P[c]));
  }
  return Math.max(sx, sz) * 0.85;
}

const chunks = new Map();
function buildChunk(ci, cj) {
  const r = rng(hash2(ci, cj) ^ 0x5eed);
  const m = new Mesh(), sh = [], col = [];
  const ox = ci * CHUNK, oz = cj * CHUNK;
  const standing = (x, z, big, rune) => {
    const s = big ? 1 : 0.35 + r() * 0.3;
    const rad = stone(m, sh, r, x, z, {
      sides: 4 + Math.floor(r() * 3), h: (big ? 1.3 + r() * 1.0 : 0.45 + r() * 0.5) * (big ? 1 : s * 1.6),
      rx: (0.32 + r() * 0.18) * s, rz: (0.17 + r() * 0.1) * s, slope: 1.6, lean: big ? 0.25 : 0.4, rune
    });
    col.push([x + ox, z + oz, rad]);
  };
  const circle = (cx, cz) => {
    const n = 2 + Math.floor(r() * 3), a0 = r() * 6.28, rad = 0.9 + r() * 0.6;
    for (let i = 0; i < n; i++) {
      const a = a0 + i / n * 6.28 * (0.6 + r() * 0.2);
      standing(cx + Math.cos(a) * rad, cz + Math.sin(a) * rad * 0.7, true, r() < 0.7);
    }
    for (let i = 0; i < 2; i++) standing(cx + (r() - 0.5) * 4, cz + (r() - 0.5) * 3, false, false);
  };
  if (ci === 0 && cj === 0) {
    // the opening view: a rune circle up and to the right, a couple of lone stones
    standing(2.0, -3.4, true, true); standing(3.0, -3.7, true, true); standing(1.3, -3.1, true, false);
    standing(-3.6, -0.4, false, false); standing(3.4, 2.6, false, false); standing(3.0, 3.4, false, false);
  } else if (ci !== 0 || cj !== 0) {
    const q = r();
    const x = 1 + r() * (CHUNK - 2), z = 1 + r() * (CHUNK - 2);
    if (q < 0.1) circle(x, z);
    else if (q < 0.34) { standing(x, z, false, false); if (r() < 0.4) standing(x + 0.5 + r(), z + r() - 0.5, false, false); }
    else if (q < 0.44) { const s = 0.4 + r() * 0.4; col.push([x + ox, z + oz, boulder(m, sh, r, x, z, s)]); }
    else if (q < 0.5) standing(x, z, true, r() < 0.5);
  }
  const c = { ox, oz, n: m.v.length / 7, sn: sh.length / 3, col, vbo: null, sbo: null, used: 0 };
  if (c.n) { c.vbo = buffer(new Float32Array(m.v)); c.sbo = buffer(new Float32Array(sh)); }
  return c;
}
function getChunk(i, j) {
  const k = i + ',' + j;
  let c = chunks.get(k);
  if (!c) { c = buildChunk(i, j); chunks.set(k, c); }
  return c;
}
function pruneChunks(ci, cj) {
  if (chunks.size < 160) return;
  for (const [k, c] of chunks) {
    const [i, j] = k.split(',').map(Number);
    if (Math.abs(i - ci) > 5 || Math.abs(j - cj) > 6) {
      if (c.vbo) { gl.deleteBuffer(c.vbo); gl.deleteBuffer(c.sbo); }
      chunks.delete(k);
    }
  }
}

// ---- grass billboards: one static buffer, wrapped around the camera in the shader
const TILE_X = DET * PIX, TILE_Z = 2 * DET * TEXZ;
const tuftData = (function () {
  const r = rng(1234), v = [], idx = [];
  const n = 900;
  for (let i = 0; i < n; i++) {
    const ax = Math.floor(r() * DET) * PIX, az = Math.floor(r() * DET * 2) * TEXZ;
    const spr = Math.floor(r() * SPR_N), rnd = r();
    const base = v.length / 6;
    for (const [cx, top] of [[-1, 0], [1, 0], [1, 1], [-1, 1]]) v.push(ax, az, cx, top, spr, rnd);
    idx.push(base, base + 1, base + 2, base, base + 2, base + 3);
  }
  return { v: new Float32Array(v), i: new Uint16Array(idx), n: idx.length };
})();
const tuftBuf = buffer(tuftData.v), tuftIdx = buffer(tuftData.i, gl.ELEMENT_ARRAY_BUFFER);

const groundBuf = gl.createBuffer();
const pointBuf = gl.createBuffer();

// ---------------------------------------------------------------- view / resize
let W = 0, H = 0, scale = 1, dpr = 1, baseLeft = 0, baseTop = 0;
function resize() {
  dpr = window.devicePixelRatio || 1;
  const cw = window.innerWidth, ch = window.innerHeight;
  const devW = cw * dpr, devH = ch * dpr;
  const target = 184;
  scale = Math.max(1, Math.round(Math.min(devW, devH) / target));
  W = Math.ceil(devW / scale) + 2; H = Math.ceil(devH / scale) + 2;
  W += W & 1; H += H & 1;
  canvas.width = W; canvas.height = H;
  canvas.style.width = (W * scale / dpr) + 'px';
  canvas.style.height = (H * scale / dpr) + 'px';
  baseLeft = Math.round((devW - W * scale) / 2); baseTop = Math.round((devH - H * scale) / 2);
  const hw = W / 2 * PIX, hh = H / 2 * PIX;
  const gx = hw + 2 * PIX, gz = (hh + 2 * PIX) / ST + 1;
  gl.bindBuffer(gl.ARRAY_BUFFER, groundBuf);
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-gx, -gz, gx, -gz, gx, gz, -gx, -gz, gx, gz, -gx, gz]), gl.STATIC_DRAW);
  drawTitle();
}

// view-projection for an orthographic camera looking down at PITCH, centred on the
// (snapped) camera point, which is the origin of all "relative" coordinates
function viewProj() {
  const hw = W / 2 * PIX, hh = H / 2 * PIX, near = -40, far = 40;
  const R = [1, 0, 0], U = [0, CT, -ST], F = [0, -ST, -CT];
  const zs = 2 / (far - near), zo = -near * zs - 1;
  return new Float32Array([
    R[0] / hw, U[0] / hh, F[0] * zs, 0,
    R[1] / hw, U[1] / hh, F[1] * zs, 0,
    R[2] / hw, U[2] / hh, F[2] * zs, 0,
    0, 0, zo, 1
  ]);
}

// ---------------------------------------------------------------- title
const titleCanvas = document.getElementById('title');
const GLYPHS = {
  f: [' ##', '#  ', '###', '#  ', '#  ', '#  ', '#  '],
  a: ['    ', '    ', ' ## ', '   #', ' ###', '#  #', ' ###'],
  r: ['   ', '   ', '# #', '## ', '#  ', '#  ', '#  '],
  w: ['     ', '     ', '#   #', '#   #', '# # #', '# # #', ' # # '],
  y: ['    ', '    ', '#  #', '#  #', '#  #', ' ###', '   #', '#  #', ' ## ']
};
function drawTitle() {
  const word = 'faraway';
  let w = 0;
  for (const ch of word) w += GLYPHS[ch][0].length + 1;
  const h = 10;
  titleCanvas.width = w + 1; titleCanvas.height = h + 1;
  const c = titleCanvas.getContext('2d');
  c.clearRect(0, 0, w + 1, h + 1);
  for (const [color, ox, oy] of [['#2a8a65', 0, 1], ['#fffdf2', 0, 0]]) {
    c.fillStyle = color;
    let x = 0;
    for (const ch of word) {
      const g = GLYPHS[ch];
      g.forEach((row, y) => { for (let i = 0; i < row.length; i++) if (row[i] === '#') c.fillRect(x + i + ox, y + oy, 1, 1); });
      x += g[0].length + 1;
    }
  }
  const s = scale * 2 / dpr;
  titleCanvas.style.width = (w + 1) * s + 'px';
  titleCanvas.style.height = (h + 1) * s + 'px';
  titleCanvas.style.left = Math.round((window.innerWidth - (w + 1) * s) / 2) + 'px';
  titleCanvas.style.top = Math.round(window.innerHeight * 0.16) + 'px';
}

// ---------------------------------------------------------------- input
const input = { x: 0, y: 0 };
const joyBase = document.getElementById('joyBase'), joyKnob = document.getElementById('joyKnob');
let joyId = null, joyX = 0, joyY = 0;
const JOY_R = 46;
function joyStart(id, x, y) {
  joyId = id; joyX = x; joyY = y;
  joyBase.style.left = joyKnob.style.left = x + 'px';
  joyBase.style.top = joyKnob.style.top = y + 'px';
  joyBase.style.display = joyKnob.style.display = 'block';
  input.x = input.y = 0;
}
function joyMove(x, y) {
  let dx = x - joyX, dy = y - joyY;
  const d = Math.hypot(dx, dy);
  if (d > JOY_R) { dx *= JOY_R / d; dy *= JOY_R / d; }
  joyKnob.style.left = (joyX + dx) + 'px'; joyKnob.style.top = (joyY + dy) + 'px';
  const m = Math.min(1, d / JOY_R);
  const k = m < 0.12 ? 0 : (m - 0.12) / 0.88 / (Math.hypot(dx, dy) || 1);
  input.x = dx * k; input.y = dy * k;
}
function joyEnd() { joyId = null; input.x = input.y = 0; joyBase.style.display = joyKnob.style.display = 'none'; }
window.addEventListener('touchstart', e => {
  e.preventDefault();
  if (joyId === null) { const t = e.changedTouches[0]; joyStart(t.identifier, t.clientX, t.clientY); }
}, { passive: false });
window.addEventListener('touchmove', e => {
  e.preventDefault();
  for (const t of e.changedTouches) if (t.identifier === joyId) joyMove(t.clientX, t.clientY);
}, { passive: false });
const touchEnd = e => { for (const t of e.changedTouches) if (t.identifier === joyId) joyEnd(); };
window.addEventListener('touchend', touchEnd); window.addEventListener('touchcancel', touchEnd);
window.addEventListener('mousedown', e => { joyStart('m', e.clientX, e.clientY); });
window.addEventListener('mousemove', e => { if (joyId === 'm') joyMove(e.clientX, e.clientY); });
window.addEventListener('mouseup', () => { if (joyId === 'm') joyEnd(); });
const keys = {};
window.addEventListener('keydown', e => { keys[e.key.toLowerCase()] = true; });
window.addEventListener('keyup', e => { keys[e.key.toLowerCase()] = false; });

// ---------------------------------------------------------------- game state
const girl = { x: 0, z: 0, face: +(QS.get('face') || 0.6), phase: 0, move: 0 };
const cam = { x: 0, z: 0.4 };
let time = 0, last = performance.now(), titleGone = false, walked = 0;

function collide() {
  const ci = Math.floor(girl.x / CHUNK), cj = Math.floor(girl.z / CHUNK);
  for (let i = ci - 1; i <= ci + 1; i++) for (let j = cj - 1; j <= cj + 1; j++) {
    for (const [x, z, r] of getChunk(i, j).col) {
      const dx = girl.x - x, dz = girl.z - z, d = Math.hypot(dx, dz), m = r + 0.22;
      if (d < m && d > 1e-4) { girl.x = x + dx / d * m; girl.z = z + dz / d * m; }
    }
  }
}

function update(dt) {
  let mx = input.x, mz = input.y;
  if (keys.a || keys.arrowleft) mx -= 1;
  if (keys.d || keys.arrowright) mx += 1;
  if (keys.w || keys.arrowup) mz -= 1;
  if (keys.s || keys.arrowdown) mz += 1;
  let m = Math.hypot(mx, mz);
  if (m > 1) { mx /= m; mz /= m; m = 1; }
  const px = girl.x, pz = girl.z;
  if (m > 0.01) {
    girl.x += mx * SPEED * dt; girl.z += mz * SPEED * dt;
    const target = Math.atan2(mx, mz);
    let d = target - girl.face;
    d = Math.atan2(Math.sin(d), Math.cos(d));
    girl.face += d * Math.min(1, dt * 12);
  }
  collide();
  const moved = Math.hypot(girl.x - px, girl.z - pz);
  girl.phase += moved * 4.2;
  girl.move += ((m > 0.01 ? 1 : 0) - girl.move) * Math.min(1, dt * 10);
  walked += moved;
  if (!titleGone && walked > 2.5) { titleGone = true; titleCanvas.style.opacity = '0'; }
  const k = 1 - Math.exp(-dt * 4);
  cam.x += (girl.x - cam.x) * k; cam.z += (girl.z + 0.4 - cam.z) * k;
}

// ---------------------------------------------------------------- matrices for the girl
function mat4() { return new Float32Array([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]); }
function mul(a, b) {
  const o = new Float32Array(16);
  for (let c = 0; c < 4; c++) for (let r = 0; r < 4; r++) {
    o[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
  }
  return o;
}
function trans(x, y, z) { const m = mat4(); m[12] = x; m[13] = y; m[14] = z; return m; }
function rotX(a) { const m = mat4(), c = Math.cos(a), s = Math.sin(a); m[5] = c; m[6] = s; m[9] = -s; m[10] = c; return m; }
function rotY(a) { const m = mat4(), c = Math.cos(a), s = Math.sin(a); m[0] = c; m[2] = -s; m[8] = s; m[10] = c; return m; }
function rotZ(a) { const m = mat4(), c = Math.cos(a), s = Math.sin(a); m[0] = c; m[1] = s; m[4] = -s; m[5] = c; return m; }
function pivot(px, py, pz, r) { return mul(trans(px, py, pz), mul(r, trans(-px, -py, -pz))); }

const boneData = new Float32Array(16 * 6);
function girlBones(rx, rz) {
  const sw = Math.sin(girl.phase) * girl.move;
  const breathe = Math.sin(time * 2.2) * (1 - girl.move);
  const bob = Math.abs(Math.cos(girl.phase)) * 0.045 * girl.move + breathe * 0.008;
  const root = mul(mul(trans(rx, bob, rz), rotX(LEAN)), mul(rotY(girl.face), rotX(0.08 * girl.move)));
  const bones = [
    root,
    mul(root, pivot(0, 0.68, 0, mul(rotZ(Math.sin(girl.phase * 0.5) * 0.04 * girl.move), rotX(breathe * 0.03)))),
    mul(trans(0, -bob, 0), mul(root, pivot(0, 0.32, 0, rotX(sw * 0.65)))),
    mul(trans(0, -bob, 0), mul(root, pivot(0, 0.32, 0, rotX(-sw * 0.65)))),
    mul(root, pivot(0, 0.58, 0, mul(rotX(-sw * 0.55), rotZ(-0.08)))),
    mul(root, pivot(0, 0.58, 0, mul(rotX(sw * 0.35), rotZ(0.06))))
  ];
  bones.forEach((b, i) => boneData.set(b, i * 16));
  return boneData;
}

// ---------------------------------------------------------------- particles
const MOTES = 36, BUTTERFLIES = 3;
const moteSeed = (function () { const r = rng(77), a = []; for (let i = 0; i < MOTES; i++) a.push([r() * 12, r() * 26, 0.2 + r() * 1.4, r() * 6.28, r()]); return a; })();
const pointArr = new Float32Array((MOTES + BUTTERFLIES * 4) * 6);
function buildPoints(sx, sz) {
  let n = 0;
  const put = (x, y, z, c) => { pointArr.set([x, y, z, c[0], c[1], c[2]], n * 6); n++; };
  const mc = [1, 0.98, 0.84];
  for (const [bx, bz, by, ph, k] of moteSeed) {
    if (Math.sin(time * (0.8 + k) + ph) < 0.2) continue;
    const x = fmod(bx + time * 0.25 + Math.sin(time * 0.7 + ph) * 0.3 - sx + 6, 12) - 6;
    const z = fmod(bz - time * 0.1 - sz + 13, 26) - 13;
    put(x, by + Math.sin(time + ph) * 0.15, z, mc);
  }
  const wing = [[1, 1, 1], [1, 0.93, 0.55], [0.75, 0.9, 1]];
  for (let i = 0; i < BUTTERFLIES; i++) {
    const t = time * 0.35 + i * 2.1;
    const x = girl.x + Math.sin(t * 1.3 + i) * 2.4 + Math.sin(t * 2.9) * 0.5 - sx;
    const z = girl.z + Math.cos(t * 0.9 + i * 1.7) * 2.6 - 0.5 - sz;
    const y = 0.7 + Math.sin(t * 5.0) * 0.18;
    const open = Math.sin(time * 16 + i * 3) > 0;
    const c = wing[i % 3];
    if (open) { put(x - PIX, y, z, c); put(x + PIX, y, z, c); } else put(x, y + PIX * 0.6, z, c);
    put(x, 0, z, hex('#59c462'));
  }
  return n;
}

// ---------------------------------------------------------------- render
const OUTLINE_COL = hex('#2a1d31');
function frame(now) {
  requestAnimationFrame(frame);
  const dt = Math.min(0.05, (now - last) / 1000);
  last = now; time += dt;
  update(dt);

  // snap the camera to the pixel grid (u along x, v up the screen)
  const u = cam.x, v = -cam.z * ST;
  const su = Math.round(u / PIX) * PIX, sv = Math.round(v / PIX) * PIX;
  const sx = su, sz = -sv / ST;
  const offX = Math.round(-(u - su) / PIX * scale), offY = Math.round((v - sv) / PIX * scale);
  canvas.style.transform = 'translate(' + ((baseLeft + offX) / dpr) + 'px,' + ((baseTop + offY) / dpr) + 'px)';

  const VP = viewProj();
  const noiseOff = [fmod(sx, NOISE_SPAN), fmod(sz, NOISE_SPAN)];
  const wind = [time * 0.9, time * 0.35];
  const cloudOff = [fmod(sx + wind[0], CLOUD_SPAN), fmod(sz + wind[1], CLOUD_SPAN)];
  const gx = girl.x - sx, gz = girl.z - sz;

  gl.viewport(0, 0, W, H);
  gl.clearColor(0.57, 0.86, 0.41, 1);
  gl.clearStencil(0);
  gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT | gl.STENCIL_BUFFER_BIT);
  gl.disable(gl.BLEND);
  gl.disable(gl.CULL_FACE);

  // visible chunks
  const hw = W / 2 * PIX + 3, hz = H / 2 * PIX / ST + 3;
  const ci0 = Math.floor((sx - hw) / CHUNK), ci1 = Math.floor((sx + hw) / CHUNK);
  const cj0 = Math.floor((sz - hz) / CHUNK), cj1 = Math.floor((sz + hz + 2) / CHUNK);
  const vis = [];
  for (let j = cj0; j <= cj1; j++) for (let i = ci0; i <= ci1; i++) { const c = getChunk(i, j); if (c.n) vis.push(c); }
  pruneChunks(Math.floor(sx / CHUNK), Math.floor(sz / CHUNK));

  // 1. shadows into the stencil buffer
  const cloudAtGirl = sampleNoise(nCloud, (girl.x + wind[0]) / CLOUD_SPAN, (girl.z + wind[1]) / CLOUD_SPAN) > 0.66 ? 1 : 0;
  const bones = girlBones(gx, gz);
  if (HAS_STENCIL) {
    gl.enable(gl.STENCIL_TEST);
    gl.stencilFunc(gl.ALWAYS, 1, 0xff);
    gl.stencilOp(gl.KEEP, gl.KEEP, gl.REPLACE);
    gl.colorMask(false, false, false, false);
    gl.depthMask(false);
    gl.disable(gl.DEPTH_TEST);
    drawShadows(VP, vis, sx, sz, bones);
    gl.colorMask(true, true, true, true);
    gl.depthMask(true);
  }
  gl.enable(gl.DEPTH_TEST);
  gl.depthFunc(gl.LEQUAL);

  // 2. ground + 3. grass, once for sunlit pixels and once for shadowed ones
  for (let pass = 0; pass < (HAS_STENCIL ? 2 : 1); pass++) {
    if (HAS_STENCIL) gl.stencilFunc(pass ? gl.EQUAL : gl.NOTEQUAL, 1, 0xff), gl.stencilOp(gl.KEEP, gl.KEEP, gl.KEEP);
    let p = groundProg;
    gl.useProgram(p.p);
    gl.uniformMatrix4fv(p.u.uVP, false, VP);
    gl.uniform2f(p.u.uNoiseOff, noiseOff[0], noiseOff[1]);
    gl.uniform2f(p.u.uCloudOff, cloudOff[0], cloudOff[1]);
    gl.uniform2f(p.u.uDetOff, fmod(sx, DET * PIX), fmod(sz, DET * TEXZ));
    gl.uniform2f(p.u.uDetSize, DET * PIX, DET * TEXZ);
    gl.uniform3fv(p.u.uL, LIGHT);
    gl.uniform1f(p.u.uShade, pass);
    bindTex(p, 'uNoise', texNoise, 0); bindTex(p, 'uPal', texPal, 1); bindTex(p, 'uDet', texDetail, 2);
    gl.bindBuffer(gl.ARRAY_BUFFER, groundBuf);
    useAttribs(p, [['aPos', 2, 0]], 2);
    gl.drawArrays(gl.TRIANGLES, 0, 6);

    p = tuftProg;
    gl.useProgram(p.p);
    gl.uniformMatrix4fv(p.u.uVP, false, VP);
    gl.uniform2f(p.u.uNoiseOff, noiseOff[0], noiseOff[1]);
    gl.uniform2f(p.u.uCloudOff, cloudOff[0], cloudOff[1]);
    gl.uniform2f(p.u.uTileOff, fmod(sx, TILE_X), fmod(sz, TILE_Z));
    gl.uniform2f(p.u.uTile, TILE_X, TILE_Z);
    gl.uniform2f(p.u.uPlayer, gx, gz);
    gl.uniform1f(p.u.uTime, time);
    gl.uniform1f(p.u.uPix, PIX);
    gl.uniform1f(p.u.uCT, CT);
    gl.uniform3fv(p.u.uL, LIGHT);
    gl.uniform1f(p.u.uShade, pass);
    bindTex(p, 'uNoise', texNoise, 0); bindTex(p, 'uPal', texPal, 1); bindTex(p, 'uSpr', texSprites, 3);
    gl.bindBuffer(gl.ARRAY_BUFFER, tuftBuf);
    gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, tuftIdx);
    useAttribs(p, [['aAnchor', 2, 0], ['aInfo', 4, 2]], 6);
    gl.drawElements(gl.TRIANGLES, tuftData.n, gl.UNSIGNED_SHORT, 0);
  }
  if (HAS_STENCIL) gl.disable(gl.STENCIL_TEST);
  else {
    gl.enable(gl.BLEND); gl.blendFunc(gl.DST_COLOR, gl.ZERO);
    gl.depthMask(false); gl.disable(gl.DEPTH_TEST);
    drawShadows(VP, vis, sx, sz, bones, [0.45, 0.72, 0.8, 1]);
    gl.disable(gl.BLEND); gl.depthMask(true); gl.enable(gl.DEPTH_TEST);
  }

  // 4. rocks
  gl.enable(gl.CULL_FACE); gl.cullFace(gl.BACK);
  let p = rockProg;
  gl.useProgram(p.p);
  gl.uniformMatrix4fv(p.u.uVP, false, VP);
  gl.uniform2f(p.u.uCloudOff, cloudOff[0], cloudOff[1]);
  gl.uniform1f(p.u.uTime, time);
  bindTex(p, 'uNoise', texNoise, 0);
  for (const c of vis) {
    gl.uniform3f(p.u.uOff, c.ox - sx, 0, c.oz - sz);
    gl.bindBuffer(gl.ARRAY_BUFFER, c.vbo);
    useAttribs(p, [['aPos', 3, 0], ['aCol', 4, 3]], 7);
    gl.drawArrays(gl.TRIANGLES, 0, c.n);
  }

  // 5. the girl: outline (inverted hull) then the toon-shaded body
  p = girlProg;
  gl.useProgram(p.p);
  gl.uniformMatrix4fv(p.u.uVP, false, VP);
  gl.uniformMatrix4fv(p.u.uBone, false, bones);
  gl.uniform3fv(p.u.uL, LIGHT);
  gl.uniform1f(p.u.uOutline, PIX * 0.85);
  gl.uniform3fv(p.u.uOutlineCol, OUTLINE_COL);
  gl.uniform1f(p.u.uCloud, cloudAtGirl);
  gl.bindBuffer(gl.ARRAY_BUFFER, girlBuf);
  useAttribs(p, [['aPos', 3, 0], ['aNrm', 3, 3], ['aCol', 3, 6], ['aOut', 3, 9], ['aBone', 1, 12]], GIRL_STRIDE);
  gl.cullFace(gl.FRONT);
  gl.uniform1f(p.u.uMode, 1);
  gl.drawArrays(gl.TRIANGLES, 0, girlCount);
  gl.cullFace(gl.BACK);
  gl.uniform1f(p.u.uMode, 0);
  gl.drawArrays(gl.TRIANGLES, 0, girlCount);
  gl.disable(gl.CULL_FACE);

  // 6. pollen and butterflies
  const np = buildPoints(sx, sz);
  p = pointProg;
  gl.useProgram(p.p);
  gl.uniformMatrix4fv(p.u.uVP, false, VP);
  gl.bindBuffer(gl.ARRAY_BUFFER, pointBuf);
  gl.bufferData(gl.ARRAY_BUFFER, pointArr, gl.DYNAMIC_DRAW);
  useAttribs(p, [['aPos', 3, 0], ['aCol', 3, 3]], 6);
  gl.drawArrays(gl.POINTS, 0, np);
}

function drawShadows(VP, vis, sx, sz, bones, color) {
  let p = flatProg;
  gl.useProgram(p.p);
  gl.uniformMatrix4fv(p.u.uVP, false, VP);
  gl.uniform4fv(p.u.uColor, color || [0, 0, 0, 1]);
  for (const c of vis) {
    gl.uniform3f(p.u.uOff, c.ox - sx, 0.002, c.oz - sz);
    gl.bindBuffer(gl.ARRAY_BUFFER, c.sbo);
    useAttribs(p, [['aPos', 3, 0]], 3);
    gl.drawArrays(gl.TRIANGLES, 0, c.sn);
  }
  p = girlProg;
  gl.useProgram(p.p);
  gl.uniformMatrix4fv(p.u.uVP, false, VP);
  gl.uniformMatrix4fv(p.u.uBone, false, bones);
  gl.uniform3fv(p.u.uL, LIGHT);
  gl.uniform1f(p.u.uMode, 2);
  gl.uniform1f(p.u.uOutline, 0);
  gl.uniform3fv(p.u.uOutlineCol, color ? color.slice(0, 3) : [0, 0, 0]);
  gl.bindBuffer(gl.ARRAY_BUFFER, girlBuf);
  useAttribs(p, [['aPos', 3, 0], ['aNrm', 3, 3], ['aCol', 3, 6], ['aOut', 3, 9], ['aBone', 1, 12]], GIRL_STRIDE);
  gl.drawArrays(gl.TRIANGLES, 0, girlCount);
}

function bindTex(p, name, tex, unit) {
  gl.activeTexture(gl.TEXTURE0 + unit);
  gl.bindTexture(gl.TEXTURE_2D, tex);
  gl.uniform1i(p.u[name], unit);
}

window.addEventListener('resize', resize);
resize();
requestAnimationFrame(t => { last = t; frame(t); });
})();
