// Faraway — a tiny floating island above a sea of clouds.
// Art direction: faceted "paper-sculpture" low poly, lit by one low golden sun,
// luminous lavender shadows, glowing rim light and thick aerial perspective.
// Everything is drawn with a handful of custom shaders, no real-time shadows,
// no post-processing, and very few draw calls so it runs on modest phones.

import * as THREE from 'three';

THREE.ColorManagement.enabled = false; // colours are authored directly in display space

// ---------------------------------------------------------------- palette ---
const P = {
  skyTop: '#4f63bd', skyMid: '#b892d4', horizon: '#ffc7a6', glow: '#ffdf9e', sun: '#fff0d6',
  shade: '#b9a7d9', skyBounce: '#7f8fe0',
  cloudLit: '#fff3e6', cloudShade: '#c4a3d8',
  grassA: '#8fdcae', grassB: '#d7eaa0', grassC: '#6fc2a6',
  earth: '#f2c6a0', clayA: '#e4a58f', clayB: '#c98a9c', clayC: '#9a7cb4', clayD: '#6c63a6',
  stone: '#f5e6d0', stoneDark: '#dccbd2', rune: '#ffd98a', crystal: '#a9f1ff',
  blossomA: '#f7b2c8', blossomB: '#ffd2dc', blossomC: '#f49ab8', bark: '#8c6a8f',
  robe: '#f6eee1', trim: '#f2c46c', cape: '#2f9f9a', capeIn: '#1f6f78', face: '#2a2346', eye: '#ffe3a0', leg: '#3a3354',
};
const C = (h) => new THREE.Color(h);
const col = Object.fromEntries(Object.entries(P).map(([k, v]) => [k, C(v)]));

const SUN_DIR = new THREE.Vector3(-0.12, 0.17, -1).normalize();

// ------------------------------------------------------------------ noise ---
function hash(x, z) { const s = Math.sin(x * 127.1 + z * 311.7) * 43758.5453; return s - Math.floor(s); }
function vnoise(x, z) {
  const ix = Math.floor(x), iz = Math.floor(z), fx = x - ix, fz = z - iz;
  const ux = fx * fx * (3 - 2 * fx), uz = fz * fz * (3 - 2 * fz);
  const a = hash(ix, iz), b = hash(ix + 1, iz), c = hash(ix, iz + 1), d = hash(ix + 1, iz + 1);
  return a + (b - a) * ux + (c - a) * uz + (a - b - c + d) * ux * uz;
}
const smooth = (a, b, x) => { const t = Math.min(1, Math.max(0, (x - a) / (b - a))); return t * t * (3 - 2 * t); };
let seed = 7;
const rnd = () => { seed = (seed * 16807) % 2147483647; return (seed - 1) / 2147483646; };
const rr = (a, b) => a + (b - a) * rnd();

// ------------------------------------------------------------ main island ---
const R = 13;
const rimR = (a) => R * (1 + 0.07 * Math.sin(3 * a + 1) + 0.045 * Math.sin(7 * a + 2) + 0.03 * Math.sin(11 * a));
const ARCH = new THREE.Vector3(0, 0, -6.5);
function groundH(x, z) {
  let h = (vnoise(x * 0.16 + 3, z * 0.16 + 7) - 0.5) * 1.1 + (vnoise(x * 0.42, z * 0.42) - 0.5) * 0.22;
  h += 2.3 * Math.exp(-((x - 6.5) ** 2 + (z + 0.5) ** 2) / 12);   // east hill with standing stones
  h += 0.8 * Math.exp(-((x + 5) ** 2 + (z - 4) ** 2) / 18);
  const da = Math.hypot(x - ARCH.x, z - ARCH.z);                     // gentle terrace under the arch
  h = h + (0.25 - h) * (1 - smooth(2.5, 5, da));
  const r = Math.hypot(x, z), e = smooth(R - 4, R + 1, r / (rimR(Math.atan2(z, x)) / R));
  return h - e * e * 0.9;
}

// ---------------------------------------------------------------- shaders ---
const common = /* glsl */`
uniform vec3 uSunDir, uSunCol, uShadeCol, uSkyCol, uHorizon, uGlow, uSkyMid;
uniform float uFogNear, uFogFar;
vec3 fogColor(vec3 dir){
  float s = max(dot(dir, uSunDir), 0.0);
  vec3 c = mix(uHorizon, uSkyMid, smoothstep(0.05, 0.5, dir.y) * 0.6);
  return mix(c, uGlow, pow(s, 8.0) * 0.6);
}
vec3 applyFog(vec3 c, vec3 w){
  vec3 d = w - cameraPosition; float dist = length(d); vec3 dir = d / dist;
  float f = smoothstep(uFogNear, uFogFar, dist);
  f = max(f, smoothstep(-4.0, -24.0, w.y) * 0.8);   // things sinking toward the cloud sea dissolve
  return mix(c, fogColor(dir), f);
}`;

const sharedUniforms = {
  uSunDir: { value: SUN_DIR }, uSunCol: { value: col.sun }, uShadeCol: { value: col.shade },
  uSkyCol: { value: col.skyBounce }, uHorizon: { value: col.horizon }, uGlow: { value: col.glow },
  uSkyMid: { value: col.skyMid }, uFogNear: { value: 32 }, uFogFar: { value: 210 },
  uTime: { value: 0 }, uPulse: { value: 0 },
};

function worldMaterial({ sway = false, side = THREE.FrontSide } = {}) {
  return new THREE.ShaderMaterial({
    uniforms: sharedUniforms, side,
    defines: sway ? { SWAY: 1, NOFLIP: 1 } : {},
    vertexShader: /* glsl */`
      attribute vec4 acolor;
      uniform float uTime;
      varying vec4 vCol; varying vec3 vN; varying vec3 vW;
      void main(){
        mat4 m = modelMatrix;
        #ifdef USE_INSTANCING
          m = m * instanceMatrix;
        #endif
        vec4 w = m * vec4(position, 1.0);
        #ifdef SWAY
          float h = max(position.y, 0.0);
          w.x += sin(uTime * 1.6 + w.z * 0.55 + w.x * 0.3) * 0.22 * h;
          w.z += cos(uTime * 1.2 + w.x * 0.45) * 0.14 * h;
        #endif
        vW = w.xyz;
        vN = normalize(mat3(m) * normal);
        vCol = acolor;
        #ifdef USE_INSTANCING_COLOR
          vCol.rgb *= instanceColor;
        #endif
        gl_Position = projectionMatrix * viewMatrix * w;
      }`,
    fragmentShader: /* glsl */`
      ${common}
      uniform float uPulse;
      varying vec4 vCol; varying vec3 vN; varying vec3 vW;
      void main(){
        vec3 n = normalize(vN);
        #ifndef NOFLIP
        if (!gl_FrontFacing) n = -n;
        #endif
        vec3 v = normalize(cameraPosition - vW);
        float ndl = dot(n, uSunDir);
        float lit = smoothstep(-0.12, 0.5, ndl);
        vec3 base = vCol.rgb;
        vec3 light = mix(uShadeCol, uSunCol, lit) + uSkyCol * (0.5 + 0.5 * n.y) * 0.32;
        vec3 c = base * light;
        float rim = pow(1.0 - max(dot(n, v), 0.0), 3.0);
        float toward = pow(max(dot(-v, uSunDir), 0.0), 2.0);
        rim *= 1.0 - 0.8 * max(n.y, 0.0);
        c += uGlow * rim * (0.15 + 0.6 * toward);
        c = mix(c, base * (1.35 + uPulse * 0.6) + uGlow * 0.15, vCol.a);
        gl_FragColor = vec4(applyFog(c, vW), 1.0);
      }`,
  });
}

// ---------------------------------------------------------- mesh builder ---
// Builds flat-shaded, per-face coloured geometry: each facet gets one hand-picked colour.
class Builder {
  constructor() { this.p = []; this.n = []; this.c = []; }
  tri(a, b, c, color, emit = 0, jitter = 0.06) {
    const e1 = new THREE.Vector3().subVectors(b, a), e2 = new THREE.Vector3().subVectors(c, a);
    const n = e1.cross(e2).normalize();
    const k = 1 + (rnd() - 0.5) * jitter * 2;
    for (const v of [a, b, c]) {
      this.p.push(v.x, v.y, v.z); this.n.push(n.x, n.y, n.z);
      this.c.push(color.r * k, color.g * k, color.b * k, emit);
    }
  }
  quad(a, b, c, d, color, emit, jitter) { this.tri(a, b, c, color, emit, jitter); this.tri(a, c, d, color, emit, jitter); }
  geo(g, matrix, colorFn, emit = 0, jitter = 0.06) {
    const src = (g.index ? g.toNonIndexed() : g).applyMatrix4(matrix);
    const pa = src.attributes.position;
    for (let i = 0; i < pa.count; i += 3) {
      const a = new THREE.Vector3().fromBufferAttribute(pa, i);
      const b = new THREE.Vector3().fromBufferAttribute(pa, i + 1);
      const c = new THREE.Vector3().fromBufferAttribute(pa, i + 2);
      const cen = a.clone().add(b).add(c).divideScalar(3);
      const res = typeof colorFn === 'function' ? colorFn(cen, i / 3) : colorFn;
      if (Array.isArray(res)) this.tri(a, b, c, res[0], res[1], jitter); else this.tri(a, b, c, res, emit, jitter);
    }
    return this;
  }
  build() {
    const g = new THREE.BufferGeometry();
    g.setAttribute('position', new THREE.Float32BufferAttribute(this.p, 3));
    g.setAttribute('normal', new THREE.Float32BufferAttribute(this.n, 3));
    g.setAttribute('acolor', new THREE.Float32BufferAttribute(this.c, 4));
    g.computeBoundingSphere();
    return g;
  }
}
const M = (x = 0, y = 0, z = 0, rx = 0, ry = 0, rz = 0, sx = 1, sy = sx, sz = sx) =>
  new THREE.Matrix4().compose(new THREE.Vector3(x, y, z), new THREE.Quaternion().setFromEuler(new THREE.Euler(rx, ry, rz)), new THREE.Vector3(sx, sy, sz));

// ---------------------------------------------------------------- renderer ---
const renderer = new THREE.WebGLRenderer({ antialias: true, powerPreference: 'high-performance' });
renderer.outputColorSpace = THREE.LinearSRGBColorSpace;
document.body.prepend(renderer.domElement);
const maxRatio = Math.min(window.devicePixelRatio || 1, 1.6);
let pixelRatio = maxRatio;
renderer.setPixelRatio(pixelRatio);

const scene = new THREE.Scene();
const camera = new THREE.PerspectiveCamera(62, 1, 0.1, 1200);
function resize() {
  renderer.setSize(innerWidth, innerHeight, false);
  camera.aspect = innerWidth / innerHeight; camera.updateProjectionMatrix();
}
addEventListener('resize', resize); resize();

const mat = worldMaterial();
const swayMat = worldMaterial({ sway: true, side: THREE.DoubleSide });
const dsMat = worldMaterial({ side: THREE.DoubleSide });

// soft round sprite used for every glow
const glowTex = (() => {
  const cv = document.createElement('canvas'); cv.width = cv.height = 64;
  const g = cv.getContext('2d'); const gr = g.createRadialGradient(32, 32, 0, 32, 32, 32);
  gr.addColorStop(0, 'rgba(255,255,255,1)'); gr.addColorStop(0.35, 'rgba(255,255,255,.45)'); gr.addColorStop(1, 'rgba(255,255,255,0)');
  g.fillStyle = gr; g.fillRect(0, 0, 64, 64);
  const t = new THREE.CanvasTexture(cv); return t;
})();
const additive = (color, opacity = 1) => new THREE.MeshBasicMaterial({ map: glowTex, color, transparent: true, opacity, blending: THREE.AdditiveBlending, depthWrite: false });

// --------------------------------------------------------------------- sky ---
const sky = new THREE.Mesh(new THREE.SphereGeometry(900, 32, 16), new THREE.ShaderMaterial({
  side: THREE.BackSide, depthWrite: false,
  uniforms: { ...sharedUniforms, uTop: { value: col.skyTop } },
  vertexShader: `varying vec3 vW; void main(){ vec4 w = modelMatrix*vec4(position,1.); vW=w.xyz; gl_Position=projectionMatrix*viewMatrix*w; gl_Position.z=gl_Position.w; }`,
  fragmentShader: /* glsl */`
    ${common}
    uniform vec3 uTop;
    varying vec3 vW;
    void main(){
      vec3 d = normalize(vW - cameraPosition);
      float y = d.y;
      vec3 c = mix(uHorizon, uSkyMid, smoothstep(0.0, 0.28, y));
      c = mix(c, uTop, smoothstep(0.22, 0.95, y));
      c = mix(c, uHorizon * 0.96, smoothstep(0.0, -0.2, y));
      float s = max(dot(d, uSunDir), 0.0);
      c = mix(c, uGlow, pow(s, 8.0) * 0.55);
      c += uSunCol * (smoothstep(0.9990, 0.9994, s) * 0.8 + pow(s, 120.0) * 0.4 + pow(s, 24.0) * 0.1);
      // faint painted bands across the sky
      c += (sin(y * 60.0 + d.x * 4.0) * 0.5 + 0.5) * 0.012;
      gl_FragColor = vec4(c, 1.0);
    }`,
}));
sky.frustumCulled = false; sky.renderOrder = -10;
scene.add(sky);

// --------------------------------------------------------------- cloud sea ---
const seaGeo = new THREE.PlaneGeometry(1400, 1400, 70, 70); seaGeo.rotateX(-Math.PI / 2);
const sea = new THREE.Mesh(seaGeo, new THREE.ShaderMaterial({
  uniforms: { ...sharedUniforms, uLit: { value: col.cloudLit }, uDark: { value: col.cloudShade } },
  vertexShader: /* glsl */`
    uniform float uTime; varying vec3 vW;
    void main(){
      vec4 w = modelMatrix * vec4(position, 1.0);
      vec2 p = w.xz;
      w.y += sin(p.x*0.045 + uTime*0.12)*2.6 + sin(p.y*0.06 - uTime*0.1 + p.x*0.02)*2.0
           + sin((p.x+p.y)*0.11 + uTime*0.18)*1.0 + sin(p.x*0.21 - p.y*0.17 + uTime*0.25)*0.5;
      vW = w.xyz; gl_Position = projectionMatrix * viewMatrix * w;
    }`,
  fragmentShader: /* glsl */`
    ${common}
    uniform vec3 uLit, uDark; varying vec3 vW;
    void main(){
      vec3 n = normalize(cross(dFdx(vW), dFdy(vW))); if (n.y < 0.0) n = -n;
      vec3 v = normalize(cameraPosition - vW);
      float lit = smoothstep(-0.05, 0.45, dot(n, uSunDir) + 0.1);
      vec3 c = mix(uDark, uLit, lit);
      c += uGlow * pow(max(dot(reflect(-v, n), uSunDir), 0.0), 6.0) * 0.35;
      c += uGlow * pow(1.0 - max(dot(n, v), 0.0), 4.0) * 0.25;
      vec3 d = vW - cameraPosition; float dist = length(d);
      float f = smoothstep(30.0, 520.0, dist);
      gl_FragColor = vec4(mix(c, fogColor(d / dist), f), 1.0);
    }`,
}));
sea.position.y = -26; sea.frustumCulled = false;
scene.add(sea);

// --------------------------------------------------------- island builder ---
function buildIsland(b, { radiusFn, heightFn, cx = 0, cy = 0, cz = 0, scale = 1, segs = 36, rings = 9, depth = 18, grass = true }) {
  const top = [], under = [];
  for (let i = 0; i <= rings; i++) {
    const row = [];
    for (let s = 0; s < segs; s++) {
      const a = (s / segs) * Math.PI * 2 + (i % 2) * (Math.PI / segs);
      const rr0 = (i / rings) * radiusFn(a);
      const x = Math.cos(a) * rr0, z = Math.sin(a) * rr0;
      const y = heightFn(x, z) - (i === rings ? 0.3 : 0);
      row.push(new THREE.Vector3(cx + x * scale, cy + y * scale, cz + z * scale));
    }
    top.push(row);
  }
  const levels = [[-1.1, 1.035], [-2.8, 0.92], [-5.2, 0.76], [-8.2, 0.55], [-11.5, 0.34], [-14.8, 0.15]];
  for (const [ly, ls] of levels) {
    const row = [];
    for (let s = 0; s < segs; s++) {
      const a = (s / segs) * Math.PI * 2;
      const rad = radiusFn(a) * ls * (1 + (hash(s, ly) - 0.5) * 0.18);
      const y = (ly + (hash(ly, s) - 0.5) * 1.1) * (depth / 18);
      row.push(new THREE.Vector3(cx + Math.cos(a) * rad * scale, cy + y * scale, cz + Math.sin(a) * rad * scale));
    }
    under.push(row);
  }
  const tip = new THREE.Vector3(cx + 0.8 * scale, cy - depth * scale, cz - 0.5 * scale);
  // top surface
  const grassCol = (p) => {
    const t = vnoise(p.x * 0.25 + 9, p.z * 0.25);
    const c = col.grassA.clone().lerp(col.grassB, smooth(0.45, 0.85, t));
    return c.lerp(col.grassC, smooth(0.4, 0.1, t) * 0.7);
  };
  const centre = new THREE.Vector3(cx, cy + heightFn(0, 0) * scale, cz);
  for (let s = 0; s < segs; s++) {
    const a = top[1][s], b2 = top[1][(s + 1) % segs];
    b.tri(centre, b2, a, grass ? grassCol(a) : col.earth);
  }
  for (let i = 1; i < rings; i++) {
    for (let s = 0; s < segs; s++) {
      const a = top[i][s], b1 = top[i][(s + 1) % segs], c = top[i + 1][s], d = top[i + 1][(s + 1) % segs];
      const cen = a.clone().add(d).multiplyScalar(0.5);
      const gc = grass ? grassCol(cen) : col.earth;
      if (i % 2 === 0) { b.tri(a, b1, c, gc); b.tri(b1, d, c, gc); }
      else { b.tri(a, b1, d, gc); b.tri(a, d, c, gc); }
    }
  }
  // cliffs and strata
  const strata = (y) => {
    const ly = (y - cy) / scale * (18 / depth);
    if (ly > -1.6) return col.earth;
    if (ly > -4.2) return col.clayA;
    if (ly > -7.5) return col.clayB;
    if (ly > -11) return col.clayC;
    return col.clayD;
  };
  const rows = [top[rings], ...under];
  for (let k = 0; k < rows.length - 1; k++) {
    for (let s = 0; s < segs; s++) {
      const a = rows[k][s], b1 = rows[k][(s + 1) % segs], c = rows[k + 1][s], d = rows[k + 1][(s + 1) % segs];
      const cy1 = (a.y + b1.y + c.y) / 3, cy2 = (b1.y + d.y + c.y) / 3;
      b.tri(a, c, b1, strata(cy1), 0, 0.1); b.tri(b1, c, d, strata(cy2), 0, 0.1);
    }
  }
  const last = rows[rows.length - 1];
  for (let s = 0; s < segs; s++) b.tri(last[s], tip, last[(s + 1) % segs], col.clayD, 0, 0.1);
}

// ------------------------------------------------------------ the island ---
seed = 11;
const ib = new Builder();
buildIsland(ib, { radiusFn: rimR, heightFn: groundH, segs: 44, rings: 12 });

const colliders = []; // [x, z, radius]

// ancient arch framing the sun
function stoneStack(b, x, z, h, w) {
  let y = groundH(x, z) - 0.3;
  while (y < groundH(x, z) + h) {
    const bh = rr(0.55, 0.9), bw = w * rr(0.9, 1.08);
    b.geo(new THREE.BoxGeometry(bw, bh, bw), M(x + rr(-0.04, 0.04), y + bh / 2, z, 0, rr(-0.12, 0.12), rr(-0.03, 0.03)), (p) => col.stone.clone().lerp(col.stoneDark, rnd() * 0.5));
    y += bh;
  }
  return y;
}
{
  const ax = ARCH.x, az = ARCH.z, gap = 1.7;
  const yl = stoneStack(ib, ax - gap, az, 3.6, 0.85);
  const yr = stoneStack(ib, ax + gap, az, 3.6, 0.85);
  const top = Math.max(yl, yr);
  ib.geo(new THREE.BoxGeometry(gap * 2 + 1.6, 0.55, 1.0), M(ax, top + 0.27, az, 0, 0, 0.02), col.stone);
  ib.geo(new THREE.BoxGeometry(gap * 2 + 0.9, 0.35, 0.8), M(ax, top + 0.72, az), col.stoneDark);
  ib.geo(new THREE.OctahedronGeometry(0.42, 0), M(ax, top - 0.55, az + 0.05, 0, 0, 0, 0.8, 1.2, 0.3), col.rune, 0.9);
  ib.geo(new THREE.BoxGeometry(0.08, 1.6, 0.9), M(ax - gap + 0.43, top - 1.6, az), col.rune, 0.6);
  ib.geo(new THREE.BoxGeometry(0.08, 1.6, 0.9), M(ax + gap - 0.43, top - 1.6, az), col.rune, 0.6);
  colliders.push([ax - gap, az, 0.75], [ax + gap, az, 0.75]);
  // steps
  ib.geo(new THREE.CylinderGeometry(2.6, 2.9, 0.3, 10), M(ax, groundH(ax, az) - 0.05, az), col.stoneDark);
  ib.geo(new THREE.CylinderGeometry(2.0, 2.2, 0.3, 10), M(ax, groundH(ax, az) + 0.12, az), col.stone);
}

// standing stones on the hill
const stoneSpots = [[5.3, -2.4, 0.3], [7.8, -0.4, -0.2], [6.2, 2.2, 0.15]];
for (const [x, z, t] of stoneSpots) {
  const h = rr(1.9, 2.6), g = groundH(x, z);
  ib.geo(new THREE.BoxGeometry(0.7, h, 0.45), M(x, g + h / 2 - 0.3, z, rr(-0.08, 0.08), Math.atan2(x - 6.5, z + 0.5), t), () => col.stoneDark.clone().lerp(col.stone, rnd()));
  ib.geo(new THREE.BoxGeometry(0.16, 0.8, 0.5), M(x, g + h * 0.55, z, 0, Math.atan2(x - 6.5, z + 0.5), t), col.crystal, 0.75);
  colliders.push([x, z, 0.5]);
}

// blossom trees
function tree(b, x, z, s, palette) {
  const g = groundH(x, z) - 0.2;
  const lean = rr(-0.18, 0.18);
  b.geo(new THREE.CylinderGeometry(0.12 * s, 0.26 * s, 2.2 * s, 6), M(x, g + 1.1 * s, z, 0, 0, lean), col.bark);
  const tx = x - Math.sin(lean) * 2.2 * s, ty = g + 2.15 * s;
  b.geo(new THREE.CylinderGeometry(0.06 * s, 0.12 * s, 1.3 * s, 5), M(tx + 0.35 * s, ty + 0.5 * s, z, 0, 0, -0.7), col.bark);
  const blobs = [[0, 1.0, 0, 1.25], [0.9, 0.75, 0.3, 0.95], [-0.8, 0.85, -0.2, 0.9], [0.2, 1.65, -0.2, 0.85], [0.1, 0.6, 0.9, 0.8]];
  for (const [bx, by, bz, br] of blobs) {
    b.geo(new THREE.IcosahedronGeometry(br * s, 0), M(tx + bx * s, ty + by * s, z + bz * s, rnd(), rnd(), rnd(), 1, 0.85, 1),
      () => palette[Math.floor(rnd() * palette.length)]);
  }
  colliders.push([x, z, 0.45 * s]);
}
tree(ib, -6.5, -3.5, 1.15, [col.blossomA, col.blossomB, col.blossomC]);
tree(ib, -3.8, 6.8, 0.8, [col.blossomA, col.blossomB]);
tree(ib, 9.5, 5.5, 0.7, [C('#ffe3a3'), C('#ffd27e'), C('#fff0c4')]);

// scattered rocks
for (let i = 0; i < 14; i++) {
  const a = rr(0, Math.PI * 2), r = rr(3, R - 1.5), x = Math.cos(a) * r, z = Math.sin(a) * r;
  if (Math.hypot(x - ARCH.x, z - ARCH.z) < 3.5) continue;
  const s = rr(0.2, 0.6);
  ib.geo(new THREE.DodecahedronGeometry(s, 0), M(x, groundH(x, z) + s * 0.2, z, rnd(), rnd(), rnd(), 1, 0.6, 1), () => col.stoneDark.clone().lerp(col.stone, rnd() * 0.6));
  if (s > 0.45) colliders.push([x, z, s]);
}

// candles at the foot of the arch
const flameSpots = [];
for (let i = 0; i < 9; i++) {
  const a = -Math.PI / 2 + (i - 4) * 0.33 + rr(-0.08, 0.08), r = rr(2.3, 3.1);
  const x = ARCH.x + Math.cos(a) * r * 1.1, z = ARCH.z + 1.4 + Math.sin(-a) * 0.9 * r * 0.5;
  const h = rr(0.25, 0.6), g = groundH(x, z);
  ib.geo(new THREE.CylinderGeometry(0.08, 0.09, h, 6), M(x, g + h / 2, z), C('#fff3e0'), 0.25);
  flameSpots.push(new THREE.Vector3(x, g + h + 0.1, z));
}

// glowing crystals hanging under the island
for (let i = 0; i < 9; i++) {
  const a = rr(0, Math.PI * 2), y = rr(-12, -4), r = R * (0.6 + y / 30) * rr(0.6, 0.9);
  const len = rr(0.8, 2.2);
  ib.geo(new THREE.OctahedronGeometry(0.4, 0), M(Math.cos(a) * r, y - len * 0.5, Math.sin(a) * r, rr(-0.2, 0.2), rnd(), rr(-0.2, 0.2), 0.5, len, 0.5),
    () => col.crystal.clone().lerp(C('#d5c2ff'), rnd() * 0.6), 0.55);
}

const island = new THREE.Mesh(ib.build(), mat);
scene.add(island);

// ------------------------------------------------------------- grass etc ---
{
  const bl = new Builder();
  const v = (x, y, z) => new THREE.Vector3(x, y, z);
  bl.tri(v(-0.07, 0, 0), v(0.07, 0, 0), v(0.01, 0.55, 0), C('#ffffff'), 0, 0);
  bl.tri(v(0, 0, -0.07), v(0, 0, 0.07), v(-0.02, 0.45, 0.01), C('#ffffff'), 0, 0);
  const g = bl.build();
  // grass catches soft light from above, tips are brighter
  const n = g.attributes.normal, c = g.attributes.acolor, pp = g.attributes.position;
  for (let i = 0; i < n.count; i++) {
    n.setXYZ(i, 0, 1, 0.25);
    const k = pp.getY(i) > 0.1 ? 1.15 : 0.7; c.setXYZ(i, k, k, k);
  }
  const N = 900;
  const grass = new THREE.InstancedMesh(g, swayMat, N);
  const tmp = new THREE.Object3D(); let k = 0;
  for (let i = 0; i < N * 3 && k < N; i++) {
    const a = rr(0, Math.PI * 2), r = Math.sqrt(rnd()) * (R - 1.2);
    const x = Math.cos(a) * r, z = Math.sin(a) * r;
    if (Math.hypot(x - ARCH.x, z - ARCH.z) < 3.2) continue;
    if (vnoise(x * 0.3, z * 0.3) < 0.32) continue; // clumps, not carpet
    tmp.position.set(x, groundH(x, z) - 0.05, z);
    tmp.rotation.set(0, rnd() * 6.28, rr(-0.2, 0.2));
    tmp.scale.setScalar(rr(0.6, 1.4));
    tmp.updateMatrix(); grass.setMatrixAt(k, tmp.matrix);
    const t = vnoise(x * 0.25 + 9, z * 0.25);
    grass.setColorAt(k, col.grassA.clone().lerp(col.grassB, smooth(0.45, 0.85, t)).multiplyScalar(rr(0.9, 1.1)));
    k++;
  }
  grass.count = k;
  scene.add(grass);

  // tiny glowing flowers
  const fb = new Builder();
  fb.geo(new THREE.OctahedronGeometry(0.09, 0), M(0, 0.32, 0), C('#ffffff'), 0.45, 0);
  fb.geo(new THREE.CylinderGeometry(0.01, 0.015, 0.32, 3), M(0, 0.16, 0), col.grassC, 0, 0);
  const flowers = new THREE.InstancedMesh(fb.build(), swayMat, 120);
  const fcols = [C('#ffffff'), C('#ffd6e6'), C('#fff0a8'), C('#c9e6ff')];
  k = 0;
  for (let i = 0; i < 600 && k < 120; i++) {
    const a = rr(0, Math.PI * 2), r = Math.sqrt(rnd()) * (R - 1.5);
    const x = Math.cos(a) * r, z = Math.sin(a) * r;
    if (vnoise(x * 0.2 + 4, z * 0.2) < 0.55 || Math.hypot(x - ARCH.x, z - ARCH.z) < 3.2) continue;
    tmp.position.set(x, groundH(x, z) - 0.03, z); tmp.rotation.set(0, rnd() * 6, 0); tmp.scale.setScalar(rr(0.8, 1.3));
    tmp.updateMatrix(); flowers.setMatrixAt(k, tmp.matrix); flowers.setColorAt(k, fcols[k % 4]); k++;
  }
  flowers.count = k;
  scene.add(flowers);
}

// ------------------------------------------------- distant islands & clouds ---
const drifters = [];
{
  const spots = [
    [-48, 6, -70, 0.38, true], [38, -6, -95, 0.5, false], [70, 12, -30, 0.3, true],
    [-85, -10, 10, 0.45, false], [10, 22, -150, 0.6, true], [-30, -14, 60, 0.35, false], [55, 2, 55, 0.3, false],
  ];
  spots.forEach(([x, y, z, s, tower], i) => {
    seed = 100 + i * 7;
    const b = new Builder();
    const rf = (a) => 10 * (1 + 0.1 * Math.sin(3 * a + i) + 0.06 * Math.sin(5 * a + i * 2));
    const hf = (px, pz) => (vnoise(px * 0.2 + i * 5, pz * 0.2) - 0.5) * 1.6 + 1.2 * Math.exp(-(px * px + pz * pz) / 30);
    buildIsland(b, { radiusFn: rf, heightFn: hf, segs: 16, rings: 3, depth: 16 + i, cx: 0, cy: 0, cz: 0 });
    if (tower) {
      let yy = 0;
      for (let k = 0; k < 6; k++) {
        const w = 2.2 - k * 0.25, h = 2.4;
        b.geo(new THREE.CylinderGeometry(w * 0.9, w, h, 6), M(0, yy + h / 2, 0, 0, k * 0.3, rr(-0.04, 0.04)), col.stone);
        yy += h;
      }
      b.geo(new THREE.ConeGeometry(1.4, 3.5, 6), M(0, yy + 1.7, 0), col.rune, 0.7);
    } else {
      b.geo(new THREE.IcosahedronGeometry(3, 0), M(2, 3, 1, 0, 0, 0, 1, 0.9, 1), col.blossomA);
      b.geo(new THREE.CylinderGeometry(0.4, 0.7, 3, 5), M(2, 1, 1), col.bark);
    }
    const m = new THREE.Mesh(b.build(), mat);
    m.position.set(x, y, z); m.scale.setScalar(s * 1.6);
    m.rotation.y = rnd() * 6;
    scene.add(m);
    drifters.push({ m, y, ph: rnd() * 6, amp: rr(0.6, 1.5) });
  });

  // puffy clouds, one draw call
  seed = 300;
  const cb = new Builder();
  for (let i = 0; i < 22; i++) {
    const a = rr(0, Math.PI * 2), r = rr(32, 160);
    const cx = Math.cos(a) * r, cz = Math.sin(a) * r, cy = rr(-22, 8) + (r > 100 ? -6 : 0);
    const n = 3 + Math.floor(rnd() * 5), big = rr(2.5, 7);
    for (let k = 0; k < n; k++) {
      const s = big * rr(0.55, 1.1);
      cb.geo(new THREE.IcosahedronGeometry(s, 1), M(cx + rr(-1, 1) * big * 1.3, cy + rr(-0.2, 0.5) * big, cz + rr(-1, 1) * big * 0.8, rnd(), rnd(), 0, 1.25, 0.72, 1),
        () => col.cloudLit, 0, 0.03);
    }
  }
  const clouds = new THREE.Mesh(cb.build(), mat);
  scene.add(clouds);
  drifters.push({ m: clouds, spin: 0.004 });
}

// ------------------------------------------------------------ light shafts ---
{
  const shaftMat = new THREE.ShaderMaterial({
    transparent: true, depthWrite: false, blending: THREE.AdditiveBlending, side: THREE.DoubleSide,
    uniforms: { uGlow: sharedUniforms.uGlow, uTime: sharedUniforms.uTime },
    vertexShader: `varying vec2 vUv; varying float vF; uniform float uTime;
      void main(){ vUv=uv; vec4 w=modelMatrix*vec4(position,1.); vec3 n=normalize(mat3(modelMatrix)*normal);
      vF = abs(dot(n, normalize(cameraPosition-w.xyz))); gl_Position=projectionMatrix*viewMatrix*w; }`,
    fragmentShader: `uniform vec3 uGlow; uniform float uTime; varying vec2 vUv; varying float vF;
      void main(){ float a = smoothstep(0.0,0.35,vUv.y)*smoothstep(1.0,0.55,vUv.y)*pow(vF,2.5);
      a *= 0.075 + 0.03*sin(uTime*0.5 + vUv.x*6.28);
      gl_FragColor = vec4(uGlow*a, 1.0); }`,
  });
  const g = new THREE.CylinderGeometry(4, 1.5, 70, 10, 1, true);
  const q = new THREE.Quaternion().setFromUnitVectors(new THREE.Vector3(0, 1, 0), SUN_DIR);
  for (const [x, z, s] of [[-4, -4, 1], [6, 2, 0.7], [-2, 8, 0.55]]) {
    const m = new THREE.Mesh(g, shaftMat);
    m.quaternion.copy(q);
    m.position.set(x, 2, z).addScaledVector(SUN_DIR, 33);
    m.scale.set(s, 1, s);
    scene.add(m);
  }
}

// ---------------------------------------------------------------- particles ---
function points(count, spread, { size, color, fall = 0, bright = 1, centerY = 3, h = 10 }) {
  const g = new THREE.BufferGeometry();
  const pos = new Float32Array(count * 3), sd = new Float32Array(count);
  for (let i = 0; i < count; i++) {
    const a = rr(0, 6.28), r = Math.sqrt(rnd()) * spread;
    pos[i * 3] = Math.cos(a) * r; pos[i * 3 + 1] = centerY + rr(-h / 2, h / 2); pos[i * 3 + 2] = Math.sin(a) * r; sd[i] = rnd();
  }
  g.setAttribute('position', new THREE.BufferAttribute(pos, 3)); g.setAttribute('aSeed', new THREE.BufferAttribute(sd, 1));
  const m = new THREE.Points(g, new THREE.ShaderMaterial({
    transparent: true, depthWrite: false, blending: THREE.AdditiveBlending,
    uniforms: { uTime: sharedUniforms.uTime, uPulse: sharedUniforms.uPulse, uScale: { value: 300 }, uColor: { value: C(color) }, uSize: { value: size } },
    defines: { FALL: fall, BRIGHT: bright.toFixed(2), H: h.toFixed(1), CY: centerY.toFixed(1) },
    vertexShader: `attribute float aSeed; uniform float uTime, uScale, uSize; varying float vA;
      void main(){ vec3 p = position; float t = uTime*0.35 + aSeed*6.283;
        p.x += sin(t*1.3)*0.9 + sin(t*0.37)*1.4*float(FALL);
        p.z += cos(t*0.9)*0.9;
        #if FALL == 1
          p.y = CY - H*0.5 + mod(p.y - uTime*(0.5+aSeed*0.4) - CY + H*0.5, H);
          vA = smoothstep(0.0, 1.5, p.y - (CY - H*0.5)) * smoothstep(H, H-1.5, p.y-(CY-H*0.5));
        #else
          p.y += sin(t)*0.7;
          vA = 0.55 + 0.45*sin(t*2.3 + aSeed*20.0);
        #endif
        vec4 mv = modelViewMatrix*vec4(p,1.); gl_Position = projectionMatrix*mv;
        gl_PointSize = uSize*uScale*(0.75+0.25*sin(t*3.0)) / -mv.z; }`,
    fragmentShader: `uniform vec3 uColor; uniform float uPulse; varying float vA;
      void main(){ float d = length(gl_PointCoord-0.5); float a = smoothstep(0.5,0.0,d); a*=a;
        gl_FragColor = vec4(uColor * a * vA * BRIGHT * (1.0+uPulse*1.5), 1.0); }`,
  }));
  m.frustumCulled = false; scene.add(m); return m;
}
const motes = points(140, 18, { size: 0.22, color: '#ffe2a6', centerY: 4, h: 12 });
const petals = points(90, 12, { size: 0.12, color: '#ffb3cc', fall: 1, bright: 0.9, centerY: 4, h: 12 });
const pointMats = [motes.material, petals.material];

// candle flames & warm pools of light
const flames = [];
for (const p of flameSpots) {
  const s = new THREE.Sprite(new THREE.SpriteMaterial({ map: glowTex, color: C('#ffc970'), blending: THREE.AdditiveBlending, depthWrite: false, transparent: true }));
  s.position.copy(p); s.scale.setScalar(0.45); scene.add(s); flames.push(s);
}
const pool = new THREE.Mesh(new THREE.PlaneGeometry(7, 4), additive(C('#ffb867'), 0.22));
pool.rotation.x = -Math.PI / 2; pool.position.set(ARCH.x, groundH(ARCH.x, ARCH.z + 1.4) + 0.32, ARCH.z + 1.4);
scene.add(pool);
const sigilGlow = new THREE.Sprite(new THREE.SpriteMaterial({ map: glowTex, color: C('#ffd98a'), blending: THREE.AdditiveBlending, depthWrite: false, transparent: true, opacity: 0.8 }));
sigilGlow.position.set(ARCH.x, 4.0, ARCH.z + 0.3); sigilGlow.scale.setScalar(2.2); scene.add(sigilGlow);

// ---------------------------------------------------------------- character ---
// A small hooded wanderer: ivory robe, long teal cape, a shadowed face with two warm eyes,
// and a curling hood-tail. Accompanied by a little floating lantern-star.
seed = 999;
const hero = new THREE.Group(); scene.add(hero);
const body = new THREE.Group(); hero.add(body);
function part(build, parent = body) {
  const b = new Builder(); build(b);
  const m = new THREE.Mesh(b.build(), mat); parent.add(m); return m;
}
part((b) => {
  b.geo(new THREE.CylinderGeometry(0.16, 0.4, 0.66, 8), M(0, 0.56, 0), col.robe, 0, 0.04);
  b.geo(new THREE.CylinderGeometry(0.405, 0.41, 0.07, 8), M(0, 0.26, 0), col.trim, 0.35, 0);
  b.geo(new THREE.OctahedronGeometry(0.06, 0), M(0, 0.78, 0.14, 0, 0, 0, 1, 1, 0.5), col.trim, 0.9, 0);
});
const head = new THREE.Group(); head.position.set(0, 1.04, 0); body.add(head);
part((b) => {
  b.geo(new THREE.IcosahedronGeometry(0.27, 1), M(0, 0, -0.02, 0, 0, 0, 1, 1.02, 1), col.robe, 0, 0.04);
  b.geo(new THREE.IcosahedronGeometry(0.2, 1), M(0, -0.02, 0.12, 0, 0, 0, 0.92, 0.85, 0.7), col.face, 0, 0);
  b.geo(new THREE.OctahedronGeometry(0.045, 0), M(-0.075, 0.0, 0.25, 0, 0, 0.25, 1.4, 0.7, 0.5), col.eye, 1, 0);
  b.geo(new THREE.OctahedronGeometry(0.045, 0), M(0.075, 0.0, 0.25, 0, 0, -0.25, 1.4, 0.7, 0.5), col.eye, 1, 0);
}, head);
const tail = new THREE.Group(); tail.position.set(0, 0.16, -0.16); head.add(tail);
part((b) => {
  b.geo(new THREE.ConeGeometry(0.11, 0.42, 6), M(0, 0.18, 0), col.robe, 0, 0.04);
  b.geo(new THREE.ConeGeometry(0.06, 0.24, 5), M(0, 0.42, -0.06, -0.6, 0, 0), col.robe, 0, 0.04);
  b.geo(new THREE.OctahedronGeometry(0.05, 0), M(0, 0.5, -0.13), col.trim, 0.9, 0);
}, tail);
tail.rotation.x = -1.9;
const legs = [-0.11, 0.11].map((x) => {
  const g = new THREE.Group(); g.position.set(x, 0.32, 0); body.add(g);
  part((b) => b.geo(new THREE.CylinderGeometry(0.06, 0.07, 0.32, 5), M(0, -0.16, 0), col.leg, 0, 0), g);
  return g;
});
const arms = [-1, 1].map((sx) => {
  const g = new THREE.Group(); g.position.set(sx * 0.2, 0.82, 0); body.add(g);
  part((b) => b.geo(new THREE.ConeGeometry(0.08, 0.38, 5), M(sx * 0.05, -0.17, 0, 0, 0, Math.PI - sx * 0.25), col.robe, 0, 0.04), g);
  return g;
});

// cape: tiny cloth strip whose shape is solved procedurally every frame
const CAPE_COLS = 3, CAPE_ROWS = 7;
const capeGeo = new THREE.BufferGeometry();
const capeTris = (CAPE_COLS - 1) * (CAPE_ROWS - 1) * 2;
capeGeo.setAttribute('position', new THREE.Float32BufferAttribute(new Float32Array(capeTris * 9), 3));
capeGeo.setAttribute('normal', new THREE.Float32BufferAttribute(new Float32Array(capeTris * 9), 3));
{
  const c = new Float32Array(capeTris * 12);
  let t = 0;
  for (let j = 0; j < CAPE_ROWS - 1; j++) for (let i = 0; i < CAPE_COLS - 1; i++) for (let k = 0; k < 2; k++) {
    const trim = j === CAPE_ROWS - 2;
    const cc = trim ? col.trim : (k ? col.cape : col.cape.clone().multiplyScalar(0.93));
    for (let v = 0; v < 3; v++) c.set([cc.r, cc.g, cc.b, trim ? 0.35 : 0], (t * 3 + v) * 4);
    t++;
  }
  capeGeo.setAttribute('acolor', new THREE.Float32BufferAttribute(c, 4));
}
const cape = new THREE.Mesh(capeGeo, dsMat); cape.frustumCulled = false; body.add(cape);
const capePts = Array.from({ length: CAPE_ROWS }, () => Array.from({ length: CAPE_COLS }, () => new THREE.Vector3()));
function solveCape(t, lift, sway) {
  const seg = 0.17;
  for (let j = 0; j < CAPE_ROWS; j++) {
    const f = j / (CAPE_ROWS - 1);
    let y = 0.93, z = -0.16;
    for (let k = 1; k <= j; k++) {
      const fk = k / (CAPE_ROWS - 1);
      const phi = 0.42 + lift * 1.05 * Math.pow(fk, 0.7) + Math.sin(t * (5 + lift * 5) - fk * 5) * (0.06 + lift * 0.16) * fk;
      y -= Math.cos(phi) * seg; z -= Math.sin(phi) * seg;
    }
    for (let i = 0; i < CAPE_COLS; i++) {
      const u = i / (CAPE_COLS - 1) - 0.5;
      const half = 0.2 + f * 0.14;
      const wob = Math.sin(t * 3 + f * 4 + i) * 0.04 * f + sway * f * 0.25;
      capePts[j][i].set(u * 2 * half + wob, y - Math.abs(u) * f * 0.12, z + Math.cos(u * 3) * 0.04);
    }
  }
  const pa = capeGeo.attributes.position.array, na = capeGeo.attributes.normal.array;
  const e1 = new THREE.Vector3(), e2 = new THREE.Vector3();
  let o = 0;
  const put = (a, b, c) => {
    e1.subVectors(b, a); e2.subVectors(c, a); e1.cross(e2).normalize();
    for (const v of [a, b, c]) { pa[o] = v.x; pa[o + 1] = v.y; pa[o + 2] = v.z; na[o] = e1.x; na[o + 1] = e1.y; na[o + 2] = e1.z; o += 3; }
  };
  for (let j = 0; j < CAPE_ROWS - 1; j++) for (let i = 0; i < CAPE_COLS - 1; i++) {
    const a = capePts[j][i], b = capePts[j][i + 1], c = capePts[j + 1][i], d = capePts[j + 1][i + 1];
    put(a, c, b); put(b, c, d);
  }
  capeGeo.attributes.position.needsUpdate = true; capeGeo.attributes.normal.needsUpdate = true;
}

// soft blob shadow + companion light
const shadow = new THREE.Mesh(new THREE.PlaneGeometry(1.3, 1.3), new THREE.MeshBasicMaterial({ map: glowTex, color: C('#3c2c66'), transparent: true, opacity: 0.38, depthWrite: false }));
shadow.rotation.x = -Math.PI / 2; scene.add(shadow);
const lumen = new THREE.Group(); scene.add(lumen);
{
  const b = new Builder();
  b.geo(new THREE.OctahedronGeometry(0.09, 0), M(), C('#fff4d0'), 1, 0);
  lumen.add(new THREE.Mesh(b.build(), mat));
  const halo = new THREE.Sprite(new THREE.SpriteMaterial({ map: glowTex, color: C('#ffdc9a'), blending: THREE.AdditiveBlending, depthWrite: false, transparent: true }));
  halo.scale.setScalar(1.1); lumen.add(halo);
}
const lumenPool = new THREE.Mesh(new THREE.PlaneGeometry(2.4, 2.4), additive(C('#ffcf8a'), 0.22));
lumenPool.rotation.x = -Math.PI / 2; scene.add(lumenPool);

// call ring
const ring = new THREE.Mesh(new THREE.RingGeometry(0.85, 1, 40), new THREE.MeshBasicMaterial({ color: C('#ffe2a6'), transparent: true, opacity: 0, blending: THREE.AdditiveBlending, depthWrite: false, side: THREE.DoubleSide }));
ring.rotation.x = -Math.PI / 2; scene.add(ring);
let ringT = 99;

// ------------------------------------------------------------------- input ---
const input = { x: 0, y: 0, jump: false, jumpHeld: false };
const keys = {};
addEventListener('keydown', (e) => { keys[e.code] = true; if (e.code === 'Space') { input.jump = true; input.jumpHeld = true; } if (e.code === 'KeyE') call(); start(); });
addEventListener('keyup', (e) => { keys[e.code] = false; if (e.code === 'Space') input.jumpHeld = false; });

const dpad = document.getElementById('dpad');
const arrows = { up: dpad.querySelector('.up'), down: dpad.querySelector('.down'), left: dpad.querySelector('.left'), right: dpad.querySelector('.right') };
let dpadId = null;
function dpadSet(t) {
  let dx = 0, dy = 0;
  if (t) {
    const r = dpad.getBoundingClientRect();
    const x = (t.clientX - r.left) / r.width - 0.5, y = (t.clientY - r.top) / r.height - 0.5;
    if (Math.hypot(x, y) > 0.08) {
      const a = Math.round(Math.atan2(-y, x) / (Math.PI / 4)) * (Math.PI / 4); // 8-way, like a real d-pad
      dx = Math.round(Math.cos(a) * 100) / 100; dy = Math.round(Math.sin(a) * 100) / 100;
    }
  }
  const l = Math.hypot(dx, dy) || 1;
  input.x = dx / l; input.y = dy / l;
  arrows.right.classList.toggle('on', dx > 0.1); arrows.left.classList.toggle('on', dx < -0.1);
  arrows.up.classList.toggle('on', dy > 0.1); arrows.down.classList.toggle('on', dy < -0.1);
}
const findTouch = (e, id) => [...e.changedTouches].find((t) => t.identifier === id);
dpad.addEventListener('touchstart', (e) => { e.preventDefault(); const t = e.changedTouches[0]; dpadId = t.identifier; dpadSet(t); }, { passive: false });
dpad.addEventListener('touchmove', (e) => { e.preventDefault(); const t = findTouch(e, dpadId); if (t) dpadSet(t); }, { passive: false });
const dpadEnd = (e) => { if (findTouch(e, dpadId)) { dpadId = null; dpadSet(null); } };
dpad.addEventListener('touchend', dpadEnd); dpad.addEventListener('touchcancel', dpadEnd);

function bindBtn(id, down, up) {
  const el = document.getElementById(id);
  const on = (e) => { e.preventDefault(); el.classList.add('on'); down(); };
  const off = (e) => { e.preventDefault(); el.classList.remove('on'); up && up(); };
  el.addEventListener('touchstart', on, { passive: false }); el.addEventListener('touchend', off); el.addEventListener('touchcancel', off);
  el.addEventListener('mousedown', on); el.addEventListener('mouseup', off);
}
bindBtn('btnA', () => { input.jump = true; input.jumpHeld = true; }, () => { input.jumpHeld = false; });
bindBtn('btnB', () => call());

// camera orbit by dragging anywhere else
const cam = { yaw: 0, pitch: 0.3, dist: 7.2, yawT: 0, pitchT: 0.3 };
let lookId = null, lx = 0, ly = 0;
const canvas = renderer.domElement;
canvas.addEventListener('touchstart', (e) => { start(); if (lookId === null) { const t = e.changedTouches[0]; lookId = t.identifier; lx = t.clientX; ly = t.clientY; } e.preventDefault(); }, { passive: false });
canvas.addEventListener('touchmove', (e) => {
  const t = findTouch(e, lookId); if (!t) return;
  cam.yawT -= (t.clientX - lx) * 0.0065; cam.pitchT = Math.min(1.1, Math.max(-0.05, cam.pitchT + (t.clientY - ly) * 0.004));
  lx = t.clientX; ly = t.clientY; e.preventDefault();
}, { passive: false });
const lookEnd = (e) => { if (findTouch(e, lookId)) lookId = null; };
canvas.addEventListener('touchend', lookEnd); canvas.addEventListener('touchcancel', lookEnd);
let mdown = false;
canvas.addEventListener('mousedown', (e) => { start(); mdown = true; lx = e.clientX; ly = e.clientY; });
addEventListener('mouseup', () => (mdown = false));
addEventListener('mousemove', (e) => {
  if (!mdown) return;
  cam.yawT -= (e.clientX - lx) * 0.006; cam.pitchT = Math.min(1.1, Math.max(-0.05, cam.pitchT + (e.clientY - ly) * 0.004));
  lx = e.clientX; ly = e.clientY;
});
document.getElementById('title').addEventListener('touchstart', (e) => { e.preventDefault(); start(); }, { passive: false });
document.getElementById('title').addEventListener('mousedown', start);

// ------------------------------------------------------------------- audio ---
let actx = null;
const PENTA = [0, 2, 4, 7, 9, 12, 14];
function tone(freq, t0, dur, gain, type = 'sine') {
  const o = actx.createOscillator(), g = actx.createGain();
  o.type = type; o.frequency.value = freq;
  g.gain.setValueAtTime(0, t0); g.gain.linearRampToValueAtTime(gain, t0 + 0.02); g.gain.exponentialRampToValueAtTime(0.0001, t0 + dur);
  o.connect(g).connect(actx.destination); o.start(t0); o.stop(t0 + dur + 0.05);
}
function initAudio() {
  try {
    actx = new (window.AudioContext || window.webkitAudioContext)();
    // a very quiet, slowly breathing pad
    const master = actx.createGain(); master.gain.value = 0.0; master.connect(actx.destination);
    master.gain.linearRampToValueAtTime(0.05, actx.currentTime + 6);
    const lp = actx.createBiquadFilter(); lp.type = 'lowpass'; lp.frequency.value = 900; lp.connect(master);
    for (const [f, d] of [[146.83, 0], [220, 3], [293.66, -4], [369.99, 2]]) {
      const o = actx.createOscillator(); o.type = 'triangle'; o.frequency.value = f; o.detune.value = d;
      const g = actx.createGain(); g.gain.value = 0.25;
      const lfo = actx.createOscillator(); lfo.frequency.value = 0.05 + Math.random() * 0.08;
      const lg = actx.createGain(); lg.gain.value = 0.2; lfo.connect(lg).connect(g.gain);
      o.connect(g).connect(lp); o.start(); lfo.start();
    }
  } catch (e) { actx = null; }
}
function call() {
  ringT = 0; pulse = 1;
  if (!actx) return;
  const t = actx.currentTime, base = 587.33;
  const n = PENTA[Math.floor(Math.random() * PENTA.length)];
  tone(base * Math.pow(2, n / 12), t, 1.6, 0.12);
  tone(base * Math.pow(2, (n + 7) / 12), t + 0.09, 1.8, 0.07);
  tone(base * 2 * Math.pow(2, n / 12), t + 0.18, 1.2, 0.035);
}

let started = false;
function start() {
  if (started) return; started = true;
  document.getElementById('title').classList.add('hidden');
  document.getElementById('controls').classList.remove('hidden');
  initAudio();
  setTimeout(() => (document.getElementById('hint').style.opacity = 0), 7000);
}

// ------------------------------------------------------------------ player ---
const SPAWN = new THREE.Vector3(0, 0, 5.5);
const player = { pos: SPAWN.clone(), vel: new THREE.Vector3(), face: Math.PI, grounded: true, glide: false, walk: 0, speed: 0 };
player.pos.y = groundH(SPAWN.x, SPAWN.z);
let pulse = 0, respawning = false;

function walkable(x, z) { return Math.hypot(x, z) < rimR(Math.atan2(z, x)) - 0.35; }

function updatePlayer(dt, t) {
  let ix = input.x, iy = input.y;
  if (keys.KeyA || keys.ArrowLeft) ix -= 1; if (keys.KeyD || keys.ArrowRight) ix += 1;
  if (keys.KeyW || keys.ArrowUp) iy += 1; if (keys.KeyS || keys.ArrowDown) iy -= 1;
  const il = Math.hypot(ix, iy); if (il > 1) { ix /= il; iy /= il; }
  const fx = -Math.sin(cam.yaw), fz = -Math.cos(cam.yaw), rx = Math.cos(cam.yaw), rz = -Math.sin(cam.yaw);
  const SPEED = 4.0;
  const tx = (fx * iy + rx * ix) * SPEED, tz = (fz * iy + rz * ix) * SPEED;
  const acc = player.grounded ? 10 : 3;
  player.vel.x += (tx - player.vel.x) * Math.min(1, acc * dt);
  player.vel.z += (tz - player.vel.z) * Math.min(1, acc * dt);
  if (il > 0.1) {
    const want = Math.atan2(tx, tz);
    let d = want - player.face; d = Math.atan2(Math.sin(d), Math.cos(d));
    player.face += d * Math.min(1, 10 * dt);
  }

  if (input.jump && player.grounded) { player.vel.y = 6.8; player.grounded = false; }
  input.jump = false;
  player.vel.y -= 16 * dt;
  player.glide = !player.grounded && input.jumpHeld && player.vel.y < 0;
  if (player.glide) player.vel.y = Math.max(player.vel.y, -1.3);

  const nx = player.pos.x + player.vel.x * dt, nz = player.pos.z + player.vel.z * dt;
  player.pos.x = nx; player.pos.z = nz;
  for (const [cx, cz, cr] of colliders) {
    const dx = player.pos.x - cx, dz = player.pos.z - cz, d = Math.hypot(dx, dz), m = cr + 0.32;
    if (d < m && d > 0.0001) { player.pos.x = cx + dx / d * m; player.pos.z = cz + dz / d * m; }
  }
  player.pos.y += player.vel.y * dt;
  const onIsland = walkable(player.pos.x, player.pos.z);
  const g = groundH(player.pos.x, player.pos.z);
  if (onIsland && player.pos.y <= g && player.pos.y > g - 1.2) { player.pos.y = g; player.vel.y = 0; player.grounded = true; }
  else if (onIsland && player.grounded && player.pos.y - g < 0.35) { player.pos.y = g; player.vel.y = 0; }
  else player.grounded = false;

  if (player.pos.y < -30 && !respawning) {
    respawning = true;
    const fade = document.getElementById('fade'); fade.style.opacity = 1;
    setTimeout(() => {
      player.pos.copy(SPAWN); player.pos.y = groundH(SPAWN.x, SPAWN.z) + 3; player.vel.set(0, 0, 0);
      fade.style.opacity = 0; respawning = false;
    }, 900);
  }

  // animation
  const hs = Math.hypot(player.vel.x, player.vel.z);
  player.speed += (hs / SPEED - player.speed) * Math.min(1, 8 * dt);
  player.walk += hs * dt * 2.6;
  const s = player.speed;
  hero.position.copy(player.pos); hero.rotation.y = player.face;
  const bob = player.grounded ? Math.abs(Math.sin(player.walk)) * 0.07 * s + Math.sin(t * 2) * 0.015 : 0;
  body.position.y = bob;
  body.rotation.x = s * 0.18 * (player.grounded ? 1 : 0.4) + (player.glide ? 0.25 : 0);
  legs[0].rotation.x = player.grounded ? Math.sin(player.walk) * 0.8 * s : 0.5;
  legs[1].rotation.x = player.grounded ? -Math.sin(player.walk) * 0.8 * s : -0.2;
  const armOpen = player.glide ? 1.2 : (!player.grounded ? 0.6 : 0.12);
  arms[0].rotation.set(-Math.sin(player.walk) * 0.6 * s, 0, -armOpen);
  arms[1].rotation.set(Math.sin(player.walk) * 0.6 * s, 0, armOpen);
  head.rotation.x = Math.sin(t * 2) * 0.03 - s * 0.1;
  tail.rotation.x = -1.9 - s * 0.4 + Math.sin(t * 3 + player.walk) * 0.12 - (player.grounded ? 0 : 0.3);
  const lift = Math.min(1, s * 0.8 + (player.grounded ? 0 : 0.4) + (player.glide ? 0.4 : 0));
  solveCape(t, lift, 0);

  // shadow & companion
  const sg = onIsland ? g : -999;
  shadow.position.set(player.pos.x, sg + 0.04, player.pos.z);
  const hgt = Math.max(0, player.pos.y - sg);
  shadow.material.opacity = 0.38 * Math.max(0, 1 - hgt / 6); shadow.scale.setScalar(1 + hgt * 0.12);
  const side = new THREE.Vector3(Math.cos(player.face) * 0.7, 0, -Math.sin(player.face) * 0.7);
  const target = player.pos.clone().add(side).add(new THREE.Vector3(-Math.sin(player.face) * 0.4, 1.55 + Math.sin(t * 1.7) * 0.15, -Math.cos(player.face) * 0.4));
  lumen.position.lerp(target, Math.min(1, 3 * dt));
  lumen.rotation.y = t * 1.5;
  lumenPool.position.set(lumen.position.x, (walkable(lumen.position.x, lumen.position.z) ? groundH(lumen.position.x, lumen.position.z) : -999) + 0.06, lumen.position.z);
}

// ------------------------------------------------------------------- frame ---
const camTarget = new THREE.Vector3().copy(player.pos);
const clock = new THREE.Clock();
let frames = 0, acc = 0, idleOrbit = 0;
function frame() {
  const dt = Math.min(clock.getDelta(), 1 / 20);
  const t = clock.elapsedTime;
  sharedUniforms.uTime.value = t;
  pulse = Math.max(0, pulse - dt * 0.9); sharedUniforms.uPulse.value = pulse * pulse;

  updatePlayer(dt, t);

  // camera
  if (!started) { idleOrbit += dt * 0.05; cam.yawT = Math.sin(idleOrbit) * 0.35; }
  cam.yaw += (cam.yawT - cam.yaw) * Math.min(1, 8 * dt);
  cam.pitch += (cam.pitchT - cam.pitch) * Math.min(1, 8 * dt);
  camTarget.lerp(new THREE.Vector3(player.pos.x, Math.max(player.pos.y, -12) + 1.3, player.pos.z), Math.min(1, 5 * dt));
  const cp = Math.cos(cam.pitch);
  camera.position.set(camTarget.x + Math.sin(cam.yaw) * cam.dist * cp, camTarget.y + Math.sin(cam.pitch) * cam.dist + 0.6, camTarget.z + Math.cos(cam.yaw) * cam.dist * cp);
  camera.lookAt(camTarget.x, camTarget.y + 0.5, camTarget.z);

  // world life
  for (const d of drifters) {
    if (d.spin) d.m.rotation.y += d.spin * dt;
    else d.m.position.y = d.y + Math.sin(t * 0.3 + d.ph) * d.amp;
  }
  for (let i = 0; i < flames.length; i++) {
    const f = 0.42 + Math.sin(t * 13 + i * 3.1) * 0.04 + Math.sin(t * 7.3 + i) * 0.05;
    flames[i].scale.set(f * 0.8, f, 1);
  }
  pool.material.opacity = 0.2 + Math.sin(t * 5) * 0.025;
  sigilGlow.material.opacity = 0.65 + Math.sin(t * 1.3) * 0.15 + pulse * 0.4;
  if (ringT < 2) {
    ringT += dt;
    const k = ringT / 1.6;
    ring.position.set(player.pos.x, player.pos.y + 0.15, player.pos.z);
    ring.scale.setScalar(0.5 + k * 9);
    ring.material.opacity = Math.max(0, 1 - k) * 0.85;
  }
  const scale = renderer.domElement.height / (2 * Math.tan((camera.fov * Math.PI) / 360));
  for (const m of pointMats) m.uniforms.uScale.value = scale;
  sky.position.copy(camera.position);

  renderer.render(scene, camera);

  // adaptive resolution: keep it smooth on weak phones
  frames++; acc += dt;
  if (acc > 2) {
    const fps = frames / acc; frames = 0; acc = 0;
    let r = pixelRatio;
    if (fps < 40 && r > 0.6) r *= 0.85; else if (fps > 57 && r < maxRatio) r = Math.min(maxRatio, r * 1.1);
    if (r !== pixelRatio) { pixelRatio = r; renderer.setPixelRatio(r); resize(); }
  }
  requestAnimationFrame(frame);
}
lumen.position.copy(player.pos).add(new THREE.Vector3(0.7, 1.5, 0));
requestAnimationFrame(frame);
window.__game = { player, cam, input, start, call };
