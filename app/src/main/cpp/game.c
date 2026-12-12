// Rendering, camera, input. Everything static is pre-lit on the CPU (world.c),
// so the shaders here mostly do: baked colour -> view-dependent sky-coloured fog.
//
// Draw order (front-to-back opaque, then sky, then sorted transparents):
//   character, stones, ground, grass (instanced chunks), distant islands,
//   water (blended, depth-writing), sky (z = far, only fills uncovered pixels),
//   blob shadow, cloud puffs, light shafts, motes, sun glow, joystick.
#include <stdlib.h>
#include <string.h>
#include <GLES3/gl3.h>
#include "internal.h"
#include "game.h"

// ======================================================================= shaders
#define VS_HDR "#version 300 es\nprecision highp float;\n"
#define FS_HDR "#version 300 es\nprecision mediump float;\n"

// Sky colour + fog shared by every shader so objects melt into the exact sky behind them.
#define SKY_GLSL \
"uniform highp vec3 uSunDir;\n" \
"uniform highp vec3 uCamPos;\n" \
"uniform highp float uTime;\n" \
"vec3 skyColor(vec3 d){\n" \
"  float s = max(dot(d, uSunDir), 0.0);\n" \
"  vec3 zen = vec3(0.30, 0.50, 0.80);\n" \
"  vec3 hor = mix(vec3(0.84, 0.82, 0.90), vec3(1.00, 0.82, 0.64), s*s);\n" \
"  vec3 c = mix(hor, zen, pow(clamp(d.y, 0.0, 1.0), 0.5));\n" \
"  c = mix(c, vec3(0.86, 0.76, 0.84), clamp(-d.y*2.5, 0.0, 1.0));\n" \
"  c += vec3(1.0, 0.74, 0.46) * (pow(s, 6.0)*0.30 + pow(s, 40.0)*0.55);\n" \
"  return c;\n" \
"}\n" \
"float fogAmt(vec3 wp, float dist){\n" \
"  float f = 1.0 - exp(-dist*0.0030);\n" \
"  float h = clamp((-wp.y - 6.0)*0.014, 0.0, 1.0);\n" \
"  return clamp(max(f, h*0.8), 0.0, 1.0);\n" \
"}\n"

#define DITHER_GLSL "float dither(){ highp float r = fract(52.9829189*fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))); return (r-0.5)/255.0; }\n"

static const char *GROUND_VS = VS_HDR SKY_GLSL
"layout(location=0) in vec3 aPos; layout(location=1) in vec4 aCol; layout(location=2) in vec4 aExt;\n"
"uniform mat4 uVP; uniform mat4 uModel; uniform float uFogBoost;\n"
"out vec4 vCol; out vec4 vExt; out vec3 vFogCol; out float vFog; out vec2 vShUV; out vec3 vWP; out vec3 vLP;\n"
"void main(){ vec4 wp = uModel*vec4(aPos,1.0); gl_Position = uVP*wp; vec3 v = wp.xyz-uCamPos; float d = length(v);\n"
"  vFogCol = skyColor(v/d); vFog = clamp(fogAmt(wp.xyz,d)+uFogBoost,0.0,1.0); vShUV = aPos.xz*(1.0/104.0)+0.5; vCol=aCol; vExt=aExt; vWP=wp.xyz; vLP=aPos; }\n";
static const char *GROUND_FS = FS_HDR DITHER_GLSL
"uniform highp vec3 uCamPos; uniform sampler2D uShadow; uniform sampler2D uNoise; uniform vec3 uSunCol; uniform vec3 uAmb;\n"
"in vec4 vCol; in vec4 vExt; in vec3 vFogCol; in float vFog; in vec2 vShUV; in highp vec3 vWP; in highp vec3 vLP; out vec4 o;\n"
"void main(){ vec2 sa = texture(uShadow, vShUV).rg;\n"
"  highp vec2 nuv = vLP.xz*0.045; vec3 alb = vCol.rgb*(0.88+0.24*texture(uNoise, nuv).r);\n"
"  highp vec2 suv = vLP.xz*0.55; float sk = texture(uNoise, suv).g;\n"
"  alb *= 1.0 + smoothstep(0.80, 0.97, sk)*0.22 - smoothstep(0.22, 0.04, sk)*0.10;\n"
"  vec3 c = alb*(uAmb*vExt.g*sa.g + uSunCol*vExt.r*sa.r);\n"
"  vec3 vd = normalize(vWP-uCamPos);\n"
"  highp vec2 guv = vLP.xz*0.23 + vd.xz*0.04; float g = texture(uNoise, guv).g;\n"
"  float sp = smoothstep(0.90, 0.97, g)*vCol.a*sa.r*vExt.r;\n"
"  c += vec3(1.0,0.95,0.85)*sp*1.6;\n"
"  o = vec4(mix(c, vFogCol, vFog)+dither(), 1.0); }\n";

static const char *BAKED_VS = VS_HDR SKY_GLSL
"layout(location=0) in vec3 aPos; layout(location=1) in vec4 aCol;\n"
"uniform mat4 uVP; uniform mat4 uModel; uniform float uFogBoost;\n"
"out vec3 vCol; out vec3 vFogCol; out float vFog;\n"
"void main(){ vec4 wp = uModel*vec4(aPos,1.0); gl_Position = uVP*wp; vec3 v = wp.xyz-uCamPos; float d = length(v);\n"
"  vFogCol = skyColor(v/d); vFog = clamp(fogAmt(wp.xyz,d)+uFogBoost,0.0,1.0); vCol = aCol.rgb; }\n";
static const char *BAKED_FS = FS_HDR DITHER_GLSL
"in vec3 vCol; in vec3 vFogCol; in float vFog; out vec4 o;\n"
"void main(){ o = vec4(mix(vCol, vFogCol, vFog)+dither(), 1.0); }\n";

// Meadow grass: one 5-vertex blade, instanced per chunk. Blades are randomly ordered
// inside each chunk, so drawing only the first N thins the field evenly with distance;
// blades near the cut-off shrink to nothing so the LOD change never pops.
static const char *GRASS_VS = VS_HDR SKY_GLSL
"layout(location=0) in vec2 aV; layout(location=1) in vec3 aRoot; layout(location=2) in vec4 aD;\n"
"uniform mat4 uVP; uniform vec3 uPlayer; uniform sampler2D uShadow; uniform vec3 uSunCol; uniform vec3 uAmb; uniform vec3 uRight; uniform float uDrawn;\n"
"out vec3 vCol; out vec3 vFogCol; out float vFog;\n"
"void main(){ float fl = aD.w; float t = aV.y;\n"
"  float lod = smoothstep(1.0, 0.7, float(gl_InstanceID)/uDrawn);\n"
"  float h = mix(0.14, 0.40, aD.x)*mix(1.0, 0.6, fl)*lod;\n"
"  float ang = aD.y*6.2831;\n"
"  vec3 side = normalize(mix(uRight, vec3(cos(ang),0.0,sin(ang)), 0.35))*0.040*mix(1.0, 1.4, fl);\n"
"  vec3 p = aRoot + side*aV.x + vec3(0.0, h*t, 0.0);\n"
"  float gust = sin(uTime*1.2 - aRoot.x*0.16 - aRoot.z*0.10)*0.5 + 0.5;\n"
"  float ph = uTime*2.1 + aRoot.x*0.6 + aRoot.z*0.45 + aD.y*3.0;\n"
"  vec2 wind = vec2(0.8, 0.45)*(gust*gust*0.16 + sin(ph)*0.03) + vec2(cos(ph*0.7), sin(ph*0.9))*0.02;\n"
"  p.xz += wind*t*t*h*2.2 + vec2(cos(ang*3.0), sin(ang*3.0))*t*t*h*0.18;\n"
"  vec2 dv = aRoot.xz - uPlayer.xz; float dl = length(dv) + 1e-3;\n"
"  float push = max(0.0, 1.0 - dl/0.9)*step(abs(aRoot.y - uPlayer.y), 1.5);\n"
"  p.xz += dv/dl*push*0.35*t; p.y -= push*0.5*h*t;\n"
"  vec4 sh = textureLod(uShadow, aRoot.xz*(1.0/104.0)+0.5, 0.0);\n"
"  vec3 base = vec3(0.46, 0.66, 0.36)*mix(0.92, 1.06, aD.z);\n"
"  vec3 tip = mix(vec3(0.54, 0.76, 0.46), vec3(0.64, 0.84, 0.52), aD.z);\n"
"  tip = mix(tip, vec3(1.0, 0.98, 0.93), fl);\n"
"  vec3 alb = mix(base, tip, smoothstep(0.0, 1.0, t));\n"
"  vec3 c = alb*(uAmb*sh.g + uSunCol*mix(0.44, 0.62, t)*sh.r) + vec3(0.9,1.0,0.7)*gust*t*0.04;\n"
"  vec3 v = p - uCamPos; float d = length(v); vec3 vd = v/d;\n"
"  c += vec3(1.0, 0.85, 0.5)*pow(max(dot(vd, uSunDir), 0.0), 3.0)*t*sh.r*0.16;\n"
"  gl_Position = uVP*vec4(p, 1.0); vCol = c; vFogCol = skyColor(vd); vFog = fogAmt(p, d); }\n";

static const char *CHAR_VS = VS_HDR SKY_GLSL
"layout(location=0) in vec3 aPos; layout(location=1) in vec4 aNrm; layout(location=2) in vec4 aCol; layout(location=3) in float aBone;\n"
"uniform mat4 uVP; uniform mat4 uModel; uniform mat4 uBones[15]; uniform float uShade; uniform vec3 uSunCol;\n"
"out vec3 vCol; out vec3 vFogCol; out float vFog;\n"
"void main(){ mat4 M = uModel*uBones[int(aBone+0.5)];\n"
"  vec4 wp = M*vec4(aPos,1.0); vec3 n = normalize(mat3(M)*aNrm.xyz);\n"
"  vec3 v = wp.xyz - uCamPos; float d = length(v); vec3 vd = v/d;\n"
"  float wrap = clamp((dot(n,uSunDir)+0.4)/1.4, 0.0, 1.0);\n"
"  vec3 amb = mix(vec3(0.62,0.50,0.58), vec3(0.55,0.62,0.85), n.y*0.5+0.5);\n"
"  float rim = pow(1.0 - clamp(dot(n,-vd),0.0,1.0), 3.0);\n"
"  float back = 0.35 + 1.1*pow(max(dot(vd,uSunDir),0.0), 2.0);\n"
"  vec3 c = aCol.rgb*(amb*0.85 + uSunCol*wrap*uShade) + vec3(1.0,0.80,0.58)*rim*back*mix(0.4,1.0,uShade);\n"
"  gl_Position = uVP*wp; vCol = c; vFogCol = skyColor(vd); vFog = fogAmt(wp.xyz,d); }\n";

static const char *SKY_VS = VS_HDR
"uniform vec3 uFwd; uniform vec3 uRight; uniform vec3 uUp; uniform vec2 uTan;\n"
"out vec3 vDir;\n"
"void main(){ vec2 p = vec2(float((gl_VertexID<<1)&2), float(gl_VertexID&2))*2.0-1.0;\n"
"  vDir = uFwd + uRight*p.x*uTan.x + uUp*p.y*uTan.y; gl_Position = vec4(p, 0.99999, 1.0); }\n";
static const char *SKY_FS = FS_HDR SKY_GLSL DITHER_GLSL
"uniform sampler2D uNoise; in vec3 vDir; out vec4 o;\n"
"void main(){ highp vec3 d = normalize(vDir); vec3 c = skyColor(d); highp float s = max(dot(d,uSunDir),0.0);\n"
"  highp vec2 uv = d.xz/max(d.y+0.12, 0.02)*0.22 + vec2(uTime*0.0015, uTime*0.0006);\n"
"  float n = texture(uNoise, uv).r*0.7 + texture(uNoise, uv*2.7+0.3).r*0.3;\n"
"  float wisp = smoothstep(0.52, 0.85, n)*smoothstep(0.0, 0.18, d.y)*0.5;\n"
"  c = mix(c, vec3(1.0,0.94,0.92) + vec3(0.3,0.2,0.1)*pow(s,8.0), wisp);\n"
"  c += vec3(1.0,0.95,0.85)*smoothstep(0.9993, 0.9997, s)*1.2;\n"
"  o = vec4(c + dither(), 1.0); }\n";

static const char *WATER_VS = VS_HDR
"layout(location=0) in vec2 aXZ; uniform mat4 uVP; uniform highp vec3 uCamPos; uniform float uY; out vec3 vWP;\n"
"void main(){ vec3 p = vec3(uCamPos.x + aXZ.x*2600.0, uY, uCamPos.z + aXZ.y*2600.0); vWP = p; gl_Position = uVP*vec4(p,1.0); }\n";
// Water: two scrolling normal-map samples, analytic sky reflection with Fresnel, sun glint + glitter,
// depth from the baked height map -> turquoise shallows, see-through shore and a breathing foam line.
static const char *WATER_FS = FS_HDR SKY_GLSL DITHER_GLSL
"uniform sampler2D uNoise; uniform sampler2D uShadow; uniform sampler2D uWaterN; in highp vec3 vWP; out vec4 o;\n"
"void main(){\n"
"  highp vec2 uv1 = vWP.xz*0.06 + uTime*vec2(0.016, 0.009);\n"
"  highp vec2 uv2 = vWP.xz*0.10 + uTime*vec2(-0.011, 0.014);\n"
"  vec2 w = texture(uWaterN, uv1).rg + texture(uWaterN, uv2).rg - 1.0;\n"
"  highp vec3 v = vWP - uCamPos; highp float dist = length(v); vec3 vd = v/dist;\n"
"  float calm = clamp(dist/160.0, 0.0, 0.85);\n"
"  vec3 n = normalize(vec3(w.x*(1.0-calm), 1.0, w.y*(1.0-calm)));\n"
"  vec3 r = reflect(vd, n); r.y = abs(r.y);\n"
"  vec4 hs = texture(uShadow, vWP.xz*(1.0/104.0)+0.5);\n"
"  float depth = max(-(hs.a*4.0 - 3.0), 0.0) + max(-(hs.b*16.0 - 8.0) - 3.0, 0.0);\n"
"  float fres = 0.05 + 0.95*pow(1.0 - max(dot(-vd, n), 0.0), 4.0);\n"
"  vec3 body = mix(vec3(0.34, 0.82, 0.80), vec3(0.10, 0.36, 0.60), smoothstep(0.2, 5.0, depth))*mix(0.78, 1.0, hs.r);\n"
"  vec3 c = mix(body, skyColor(r), fres*0.9);\n"
"  float sd = max(dot(r, uSunDir), 0.0);\n"
"  c += vec3(1.0, 0.88, 0.66)*(pow(sd, 300.0)*3.0 + pow(sd, 20.0)*0.22)*hs.r;\n"
"  highp vec2 guv = vWP.xz*0.45 + w*0.25; float g = texture(uNoise, guv).g;\n"
"  c += vec3(1.0, 0.92, 0.78)*smoothstep(0.93, 0.99, g)*pow(sd, 4.0)*1.6*(1.0-calm);\n"
"  highp vec2 fuv = vWP.xz*0.02; highp vec2 fuv2 = vWP.xz*0.3 + w*0.15;\n"
"  float wv = 0.20 + 0.12*sin(uTime*1.1 + texture(uNoise, fuv).r*12.0);\n"
"  float foam = smoothstep(0.14, 0.0, abs(depth - wv))*0.65;\n"
"  foam = clamp(foam*smoothstep(0.25, 0.75, texture(uNoise, fuv2).r + foam*0.3), 0.0, 1.0);\n"
"  c = mix(c, vec3(1.0, 0.98, 0.95)*(0.8 + 0.3*hs.r), foam);\n"
"  float alpha = clamp(smoothstep(0.0, 1.5, depth)*0.85 + fres*0.45 + foam, 0.0, 1.0)*smoothstep(0.0, 0.10, depth);\n"
"  float f = 1.0 - exp(-dist*0.0024);\n"
"  c = mix(c, skyColor(vd), f); alpha = mix(alpha, 1.0, f);\n"
"  o = vec4((c + dither())*alpha, alpha); }\n";

static const char *PUFF_VS = VS_HDR SKY_GLSL
"layout(location=0) in vec2 aCorner; layout(location=1) in vec4 aInst; layout(location=2) in vec4 aInst2;\n"
"uniform mat4 uVP; uniform vec3 uRight; uniform vec3 uUp;\n"
"out vec2 vUV; out vec3 vFogCol; out float vFog; out float vSeed;\n"
"void main(){ vec3 p = aInst.xyz + (uRight*aCorner.x + uUp*aCorner.y)*aInst.w;\n"
"  vec3 v = aInst.xyz - uCamPos; float d = length(v);\n"
"  vFogCol = skyColor(v/d); vFog = fogAmt(aInst.xyz, d)*0.95; vUV = aCorner; vSeed = aInst2.x; gl_Position = uVP*vec4(p,1.0); }\n";
static const char *PUFF_FS = FS_HDR
"uniform highp vec3 uSunDir; uniform highp vec3 uRight; uniform highp vec3 uUp; uniform vec3 uBack; uniform sampler2D uNoise;\n"
"in vec2 vUV; in vec3 vFogCol; in float vFog; in highp float vSeed; out vec4 o;\n"
"void main(){ float r2 = dot(vUV,vUV);\n"
"  highp vec2 euv = vUV*0.28 + vSeed*7.31; float e = texture(uNoise, euv).r*0.6 + texture(uNoise, euv*2.3 + 0.5).r*0.4;\n"
"  float alpha = smoothstep(1.0, 0.30, r2 + (e-0.5)*1.3);\n"
"  if (alpha < 0.004) discard;\n"
"  vec3 n = normalize(uRight*vUV.x + uUp*vUV.y + uBack*sqrt(max(1.0-r2, 0.02)));\n"
"  float nl = dot(n, uSunDir)*0.5+0.5;\n"
"  vec3 c = mix(vec3(0.80,0.76,0.90), vec3(1.0,0.97,0.94), smoothstep(0.05, 0.9, nl + (e-0.5)*0.5));\n"
"  float back = pow(max(dot(-uBack, uSunDir), 0.0), 4.0);\n"
"  c += vec3(1.0,0.84,0.62)*back*smoothstep(0.4, 1.0, r2)*(1.0-alpha)*0.9;\n"
"  c = mix(c, vFogCol, vFog);\n"
"  o = vec4(c*alpha, alpha); }\n";

static const char *MOTE_VS = VS_HDR SKY_GLSL
"layout(location=0) in vec4 aP; uniform mat4 uVP; uniform float uPx; out float vA;\n"
"void main(){ float s = aP.w; float cyc = fract(s*7.13 + uTime*(0.025+0.02*s));\n"
"  vec3 p = vec3(aP.x + sin(uTime*0.5+s*20.0)*0.7, aP.y + 0.3 + cyc*9.0, aP.z + cos(uTime*0.4+s*13.0)*0.7);\n"
"  float d = length(p - uCamPos);\n"
"  vA = smoothstep(0.0,0.15,cyc)*smoothstep(1.0,0.7,cyc)*(0.55+0.45*sin(uTime*2.7+s*50.0))*(1.0-fogAmt(p,d));\n"
"  gl_PointSize = clamp(uPx*0.09/d, 1.5, 22.0); gl_Position = uVP*vec4(p,1.0); }\n";
static const char *MOTE_FS = FS_HDR
"in float vA; out vec4 o;\n"
"void main(){ float r = length(gl_PointCoord-0.5)*2.0; float a = (1.0-r); a = a*a*vA; o = vec4(vec3(1.0,0.90,0.70)*a, 0.0); }\n";

static const char *SHAFT_VS = VS_HDR
"layout(location=0) in vec3 aPos; layout(location=1) in vec3 aUV; uniform mat4 uVP; out vec3 vUV;\n"
"void main(){ vUV = aUV; gl_Position = uVP*vec4(aPos,1.0); }\n";
static const char *SHAFT_FS = FS_HDR
"in vec3 vUV; out vec4 o;\n"
"void main(){ float across = 1.0 - abs(vUV.x); float along = smoothstep(0.0,0.25,vUV.y)*smoothstep(1.0,0.4,vUV.y);\n"
"  float a = across*across*along*vUV.z; o = vec4(vec3(1.0,0.88,0.66)*a, 0.0); }\n";

static const char *QUAD_VS = VS_HDR
"layout(location=0) in vec2 aCorner; uniform vec4 uRect; out vec2 vUV;\n"
"void main(){ vUV = aCorner; gl_Position = vec4(uRect.xy + aCorner*uRect.zw, 0.0, 1.0); }\n";
static const char *GLOW_FS = FS_HDR
"uniform float uI; in vec2 vUV; out vec4 o;\n"
"void main(){ float d2 = dot(vUV,vUV); float g = exp(-d2*5.0)*0.30 + exp(-d2*40.0)*0.30; o = vec4(vec3(1.0,0.80,0.58)*g*uI, 0.0); }\n";
static const char *UI_FS = FS_HDR
"uniform vec4 uCol; uniform float uRing; in vec2 vUV; out vec4 o;\n"
"void main(){ float d = length(vUV);\n"
"  float a = uRing > 0.5 ? smoothstep(0.10,0.02,abs(d-0.88)) + 0.12*smoothstep(0.9,0.8,d) : smoothstep(1.0,0.85,d);\n"
"  a *= uCol.a; o = vec4(uCol.rgb*a, a); }\n";

static const char *BLOB_VS = VS_HDR
"layout(location=0) in vec2 aCorner; uniform mat4 uVP; uniform vec3 uC; uniform vec3 uA1; uniform vec3 uA2; out vec2 vUV;\n"
"void main(){ vUV = aCorner; gl_Position = uVP*vec4(uC + uA1*aCorner.x + uA2*aCorner.y, 1.0); }\n";
static const char *BLOB_FS = FS_HDR
"uniform float uS; in vec2 vUV; out vec4 o;\n"
"void main(){ float d = length(vUV); float s = smoothstep(1.0, 0.1, d)*uS; o = vec4(mix(vec3(1.0), vec3(0.62,0.60,0.78), s), 1.0); }\n";

// ======================================================================= GL state
typedef struct { GLuint vao, vbo, ibo; int count; int indexed; } Mesh;
typedef struct { GLuint p; GLint vp, model, cam, sun, time, fogb, shadow, noise, suncol, amb, player, bones, shade,
                 fwd, right, up, back, tan, y, px, rect, intensity, col, ring, c, a1, a2, s, drawn, waternrm; } Prog;

static struct {
    Prog ground, baked, grass, chr, sky, water, puff, mote, shaft, glow, ui, blob;
    Mesh m_ground, m_baked, m_char;
    GLuint grass_vao, grass_vbo, blade_vbo;
    GLuint quad_vbo, quad_vao, empty_vao, sea_vao;
    GLuint puff_vao, puff_inst;
    GLuint mote_vao, mote_vbo;
    GLuint shaft_vao, shaft_vbo;
    GLuint tex_noise, tex_shadow, tex_water;
    int w, h, default_fb;
} G;

static struct {
    float t;
    v3 pos; float yaw, vy;            // player
    float cam_yaw, cam_pitch, cam_dist, cam_idle;
    v3 cam_pos;
    AnimState anim;
    float shade;
    // input
    int joy_id; float joy_cx, joy_cy, joy_x, joy_y;   // normalised screen coords
    int cam_id; float cam_lx, cam_ly;
    int dbg_joy;
    float puff_sort[320]; int puff_order[320];
} S;

static GLuint compile(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[2048]; glGetShaderInfoLog(s, sizeof log, NULL, log); LOGI("shader error: %s\n%s", log, src); }
    return s;
}
static Prog program(const char *vs, const char *fs) {
    Prog P; memset(&P, 0, sizeof P);
    GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
    P.p = glCreateProgram(); glAttachShader(P.p, v); glAttachShader(P.p, f); glLinkProgram(P.p);
    GLint ok; glGetProgramiv(P.p, GL_LINK_STATUS, &ok);
    if (!ok) { char log[2048]; glGetProgramInfoLog(P.p, sizeof log, NULL, log); LOGI("link error: %s", log); }
    glDeleteShader(v); glDeleteShader(f);
#define U(field, name) P.field = glGetUniformLocation(P.p, name)
    U(vp, "uVP"); U(model, "uModel"); U(cam, "uCamPos"); U(sun, "uSunDir"); U(time, "uTime"); U(fogb, "uFogBoost");
    U(shadow, "uShadow"); U(noise, "uNoise"); U(suncol, "uSunCol"); U(amb, "uAmb"); U(player, "uPlayer");
    U(bones, "uBones"); U(shade, "uShade"); U(fwd, "uFwd"); U(right, "uRight"); U(up, "uUp"); U(back, "uBack");
    U(tan, "uTan"); U(y, "uY"); U(px, "uPx"); U(rect, "uRect"); U(intensity, "uI"); U(col, "uCol"); U(ring, "uRing");
    U(c, "uC"); U(a1, "uA1"); U(a2, "uA2"); U(s, "uS"); U(drawn, "uDrawn"); U(waternrm, "uWaterN");
#undef U
    glUseProgram(P.p);
    if (P.shadow >= 0) glUniform1i(P.shadow, 1);
    if (P.noise >= 0) glUniform1i(P.noise, 0);
    if (P.waternrm >= 0) glUniform1i(P.waternrm, 2);
    return P;
}

static Mesh upload(const CpuMesh *cm, int kind) {   // kind: 0 GVert, 1 BVert, 2 CVert
    Mesh m; memset(&m, 0, sizeof m);
    int stride = kind == 0 ? sizeof(GVert) : kind == 1 ? sizeof(BVert) : sizeof(CVert);
    glGenVertexArrays(1, &m.vao); glBindVertexArray(m.vao);
    glGenBuffers(1, &m.vbo); glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)stride * cm->nv, cm->v, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void *)0);
    if (kind == 2) {
        glEnableVertexAttribArray(1); glVertexAttribPointer(1, 4, GL_BYTE, GL_TRUE, stride, (void *)12);
        glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, (void *)16);
        glEnableVertexAttribArray(3); glVertexAttribPointer(3, 1, GL_UNSIGNED_BYTE, GL_FALSE, stride, (void *)20);
    } else {
        glEnableVertexAttribArray(1); glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, (void *)12);
        if (kind == 0) { glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, (void *)16); }
    }
    if (cm->ix) {
        glGenBuffers(1, &m.ibo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(uint16_t) * cm->ni, cm->ix, GL_STATIC_DRAW);
        m.count = cm->ni; m.indexed = 1;
    } else m.count = cm->nv;
    glBindVertexArray(0);
    return m;
}
static void draw_mesh(const Mesh *m) {
    glBindVertexArray(m->vao);
    if (m->indexed) glDrawElements(GL_TRIANGLES, m->count, GL_UNSIGNED_SHORT, 0);
    else glDrawArrays(GL_TRIANGLES, 0, m->count);
}

// ======================================================================= API
void game_init(void) {
    world_generate();
    character_build();
    memset(&S, 0, sizeof S);
    S.pos = V3(0, ground_h(0, 6), 6);
    S.yaw = 3.14159265f;          // facing -Z: across the meadow towards the sun and the sea
    S.cam_yaw = S.yaw; S.cam_pitch = 0.16f; S.cam_dist = 5.2f;
    S.joy_id = -1; S.cam_id = -1; S.shade = 1;
    for (int i = 0; i < g_world.npuffs; i++) S.puff_order[i] = i;
}
void game_set_default_framebuffer(int is_default) { G.default_fb = is_default; }

void game_gl_init(void) {
    G.ground = program(GROUND_VS, GROUND_FS);
    G.baked = program(BAKED_VS, BAKED_FS);
    G.grass = program(GRASS_VS, BAKED_FS);
    G.chr = program(CHAR_VS, BAKED_FS);
    G.sky = program(SKY_VS, SKY_FS);
    G.water = program(WATER_VS, WATER_FS);
    G.puff = program(PUFF_VS, PUFF_FS);
    G.mote = program(MOTE_VS, MOTE_FS);
    G.shaft = program(SHAFT_VS, SHAFT_FS);
    G.glow = program(QUAD_VS, GLOW_FS);
    G.ui = program(QUAD_VS, UI_FS);
    G.blob = program(BLOB_VS, BLOB_FS);

    G.m_ground = upload(&g_world.ground, 0);
    G.m_baked = upload(&g_world.baked, 1);
    G.m_char = upload(&g_char_mesh, 2);

    // grass: one blade (5-vertex strip) + all instances in one static buffer
    static const float blade[] = {-1, 0, 1, 0, -0.92f, 0.86f, 0.92f, 0.86f, 0, 1};
    glGenBuffers(1, &G.blade_vbo); glBindBuffer(GL_ARRAY_BUFFER, G.blade_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof blade, blade, GL_STATIC_DRAW);
    glGenVertexArrays(1, &G.grass_vao); glBindVertexArray(G.grass_vao);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, 0);
    glGenBuffers(1, &G.grass_vbo); glBindBuffer(GL_ARRAY_BUFFER, G.grass_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(GrassInst) * g_world.ngrass, g_world.grass, GL_STATIC_DRAW);
    glEnableVertexAttribArray(1); glVertexAttribDivisor(1, 1);
    glEnableVertexAttribArray(2); glVertexAttribDivisor(2, 1);

    static const float quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
    glGenBuffers(1, &G.quad_vbo); glBindBuffer(GL_ARRAY_BUFFER, G.quad_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
    glGenVertexArrays(1, &G.quad_vao); glBindVertexArray(G.quad_vao);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, 0);
    glGenVertexArrays(1, &G.sea_vao); glBindVertexArray(G.sea_vao);
    glBindBuffer(GL_ARRAY_BUFFER, G.quad_vbo);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, 0);
    glGenVertexArrays(1, &G.empty_vao);

    // cloud puffs: shared quad + per-instance stream (re-sorted every frame)
    glGenVertexArrays(1, &G.puff_vao); glBindVertexArray(G.puff_vao);
    glBindBuffer(GL_ARRAY_BUFFER, G.quad_vbo);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, 0);
    glGenBuffers(1, &G.puff_inst); glBindBuffer(GL_ARRAY_BUFFER, G.puff_inst);
    glBufferData(GL_ARRAY_BUFFER, sizeof(float) * 8 * 320, NULL, GL_STREAM_DRAW);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 32, 0); glVertexAttribDivisor(1, 1);
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 32, (void *)16); glVertexAttribDivisor(2, 1);

    // motes: fully animated in the vertex shader from static data -> zero CPU cost per frame
    glGenVertexArrays(1, &G.mote_vao); glBindVertexArray(G.mote_vao);
    glGenBuffers(1, &G.mote_vbo); glBindBuffer(GL_ARRAY_BUFFER, G.mote_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(float) * 4 * g_world.nmotes, g_world.motes, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16, 0);

    glGenVertexArrays(1, &G.shaft_vao); glBindVertexArray(G.shaft_vao);
    glGenBuffers(1, &G.shaft_vbo); glBindBuffer(GL_ARRAY_BUFFER, G.shaft_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(float) * 6 * 6 * 8, NULL, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, 0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, (void *)12);
    glBindVertexArray(0);

    glGenTextures(1, &G.tex_noise); glBindTexture(GL_TEXTURE_2D, G.tex_noise);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG8, 256, 256, 0, GL_RG, GL_UNSIGNED_BYTE, g_world.noise);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glGenTextures(1, &G.tex_shadow); glBindTexture(GL_TEXTURE_2D, G.tex_shadow);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SHADOW_N, SHADOW_N, 0, GL_RGBA, GL_UNSIGNED_BYTE, g_world.shadow);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenTextures(1, &G.tex_water); glBindTexture(GL_TEXTURE_2D, G.tex_water);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG8, 256, 256, 0, GL_RG, GL_UNSIGNED_BYTE, g_world.waternrm);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
}

void game_resize(int w, int h) { G.w = w; G.h = h; }

#define JOY_R 0.11f   // joystick radius, fraction of screen height
void game_touch(int id, int action, float x, float y) {
    float aspect = G.h > 0 ? (float)G.w / G.h : 1.0f;
    if (action == TOUCH_DOWN) {
        if (x < 0.45f && S.joy_id < 0) { S.joy_id = id; S.joy_cx = x; S.joy_cy = y; S.joy_x = S.joy_y = 0; }
        else if (S.cam_id < 0) { S.cam_id = id; S.cam_lx = x; S.cam_ly = y; }
    } else if (action == TOUCH_MOVE) {
        if (id == S.joy_id) {
            float dx = (x - S.joy_cx) * aspect / JOY_R, dy = -(y - S.joy_cy) / JOY_R;
            float l = sqrtf(dx * dx + dy * dy);
            if (l > 1) { dx /= l; dy /= l; }
            S.joy_x = dx; S.joy_y = dy;
        } else if (id == S.cam_id) {
            S.cam_yaw -= (x - S.cam_lx) * aspect * 3.2f;
            S.cam_pitch = clampf(S.cam_pitch + (y - S.cam_ly) * 2.4f, -0.45f, 1.25f);
            S.cam_lx = x; S.cam_ly = y; S.cam_idle = 0;
        }
    } else {
        if (id == S.joy_id) { S.joy_id = -1; S.joy_x = S.joy_y = 0; }
        if (id == S.cam_id) S.cam_id = -1;
    }
}

void game_debug_camera(float yaw, float pitch, float dist) { S.cam_yaw = yaw; S.cam_pitch = pitch; S.cam_dist = dist; S.cam_idle = 0; }
void game_debug_player(float x, float z, float yaw) { S.pos = V3(x, ground_h(x, z), z); S.yaw = yaw; }
void game_debug_joystick(float x, float y, int active) { S.dbg_joy = active; S.joy_x = x; S.joy_y = y; S.joy_cx = 0.16f; S.joy_cy = 0.72f; }

static float angle_diff(float a, float b) {
    float d = fmodf(a - b + 3.14159265f, 6.2831853f);
    if (d < 0) d += 6.2831853f;
    return d - 3.14159265f;
}

static void update(float dt) {
    S.t += dt;
    // ---- movement, relative to the camera
    float jx = S.joy_x, jy = S.joy_y, mag = sqrtf(jx * jx + jy * jy);
    v3 cf = V3(sinf(S.cam_yaw), 0, cosf(S.cam_yaw)), cr = V3(-cf.z, 0, cf.x);
    v3 move = vadd(vmul(cf, jy), vmul(cr, jx));   // cr is screen-right
    float speed = 3.6f * clampf(mag, 0, 1);
    if (mag > 0.08f) {
        float target = atan2f(move.x, move.z);
        S.yaw += angle_diff(target, S.yaw) * clampf(dt * 10.0f, 0, 1);
        v3 dir = vnorm(move);
        float wade = smoothstepf(0.1f, -0.6f, ground_h(S.pos.x, S.pos.z));
        float step = speed * lerpf(1.0f, 0.55f, wade) * dt;
        float nx = S.pos.x + dir.x * step, nz = S.pos.z + dir.z * step;
        collide_props(&nx, &nz, 0.3f);
        // wade into the shallows, but not deeper than the knees: slide along that depth line
        if (ground_h(nx, nz) < -0.7f) {
            if (ground_h(nx, S.pos.z) >= -0.7f) nz = S.pos.z;
            else if (ground_h(S.pos.x, nz) >= -0.7f) nx = S.pos.x;
            else { nx = S.pos.x; nz = S.pos.z; }
        }
        float moved = sqrtf((nx - S.pos.x) * (nx - S.pos.x) + (nz - S.pos.z) * (nz - S.pos.z));
        S.anim.phase += moved * 4.4f;
        S.pos.x = nx; S.pos.z = nz;
        // gentle auto-follow: camera drifts behind the walker unless the player is steering it
        S.cam_idle += dt;
        if (S.cam_id < 0 && S.cam_idle > 1.2f)
            S.cam_yaw += angle_diff(S.yaw, S.cam_yaw) * clampf(dt * 0.6f * mag, 0, 1);
    }
    float gy = ground_h(S.pos.x, S.pos.z);
    S.pos.y += (gy - S.pos.y) * clampf(dt * 14.0f, 0, 1);   // smooth step-ups
    float wtarget = clampf(speed / 3.6f, 0, 1);
    S.anim.walk += (wtarget - S.anim.walk) * clampf(dt * 8.0f, 0, 1);
    S.anim.t = S.t;
    S.anim.idle_look = 0.45f * sinf(S.t * 0.31f) * sinf(S.t * 0.13f + 1.0f);
    S.shade += (lerpf(0.25f, 1.0f, shadow_sample(S.pos.x, S.pos.z)) - S.shade) * clampf(dt * 6.0f, 0, 1);

    // ---- orbit camera
    v3 target = vadd(S.pos, V3(0, 1.25f, 0));
    v3 d = V3(sinf(S.cam_yaw) * cosf(S.cam_pitch), -sinf(S.cam_pitch), cosf(S.cam_yaw) * cosf(S.cam_pitch));
    v3 cp = vsub(target, vmul(d, S.cam_dist));
    float gh = ground_h(cp.x, cp.z), floor_y = (gh > WATER_Y ? gh : WATER_Y) + 0.35f;
    if (cp.y < floor_y) cp.y = floor_y;
    S.cam_pos = cp;
}

// ----------------------------------------------------------------------- render
static void set_common(const Prog *p, const m4 *vp) {
    glUseProgram(p->p);
    if (p->vp >= 0) glUniformMatrix4fv(p->vp, 1, GL_FALSE, vp->m);
    if (p->cam >= 0) glUniform3f(p->cam, S.cam_pos.x, S.cam_pos.y, S.cam_pos.z);
    if (p->sun >= 0) glUniform3f(p->sun, g_sun.x, g_sun.y, g_sun.z);
    if (p->time >= 0) glUniform1f(p->time, fmodf(S.t, 3000.0f));
    if (p->suncol >= 0) glUniform3f(p->suncol, SUN_COL.x, SUN_COL.y, SUN_COL.z);
    if (p->amb >= 0) glUniform3f(p->amb, SKY_AMB.x, SKY_AMB.y, SKY_AMB.z);
    if (p->fogb >= 0) glUniform1f(p->fogb, 0);
    if (p->model >= 0) { m4 id = m4_identity(); glUniformMatrix4fv(p->model, 1, GL_FALSE, id.m); }
}

static const struct { float x, y, z, s; } DISTANT[] = {
    {-260, 0, -430, 2.6f}, {420, 0, -300, 2.0f}, {-460, 0, 220, 2.4f}, {280, 0, 420, 1.7f}};

void game_frame(float dt) {
    if (dt > 0.1f) dt = 0.1f;
    if (!S.dbg_joy && S.joy_id < 0) { S.joy_x = S.joy_y = 0; }
    update(dt);
    if (G.w <= 0 || G.h <= 0) return;

    float aspect = (float)G.w / G.h, fovy = 1.0f;
    v3 target = vadd(S.pos, V3(0, 1.25f, 0));
    m4 view = m4_lookat(S.cam_pos, target, V3(0, 1, 0));
    m4 proj = m4_perspective(fovy, aspect, 0.25f, 3200.0f);
    m4 vp = m4_mul(proj, view);
    v3 fwd = vnorm(vsub(target, S.cam_pos)), right = vnorm(vcross(fwd, V3(0, 1, 0))), up = vcross(right, fwd);

    glViewport(0, 0, G.w, G.h);
    glClearColor(0.8f, 0.8f, 0.9f, 1);
    glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LEQUAL);
    glEnable(GL_CULL_FACE); glCullFace(GL_BACK);
    glDisable(GL_BLEND);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, G.tex_shadow);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, G.tex_noise);

    // ---- character (nearest opaque first: best early-z rejection)
    {
        m4 bones[NBONES];
        character_pose(&S.anim, bones);
        set_common(&G.chr, &vp);
        m4 model = m4_mul(m4_translate(S.pos.x, S.pos.y, S.pos.z), m4_roty(S.yaw));
        glUniformMatrix4fv(G.chr.model, 1, GL_FALSE, model.m);
        glUniformMatrix4fv(G.chr.bones, NBONES, GL_FALSE, bones[0].m);
        glUniform1f(G.chr.shade, S.shade);
        draw_mesh(&G.m_char);
    }
    // ---- island: stones, ground, then meadow grass (chunk-culled, distance-thinned)
    set_common(&G.baked, &vp);
    draw_mesh(&G.m_baked);
    set_common(&G.ground, &vp);
    draw_mesh(&G.m_ground);
    {
        glDisable(GL_CULL_FACE);
        set_common(&G.grass, &vp);
        glUniform3f(G.grass.player, S.pos.x, S.pos.y, S.pos.z);
        glUniform3f(G.grass.right, right.x, right.y, right.z);
        glBindVertexArray(G.grass_vao);
        glBindBuffer(GL_ARRAY_BUFFER, G.grass_vbo);
        float tx = tanf(fovy * 0.5f) * aspect, ty = tanf(fovy * 0.5f);
        for (int i = 0; i < g_world.nchunks; i++) {
            const GrassChunk *c = &g_world.chunks[i];
            float gy = ground_h(c->cx, c->cz);
            float p4[4] = {c->cx, gy, c->cz, 1}, vc[4];
            m4_xform4(&view, p4, vc);
            float rad = 7.0f, depth = -vc[2];
            if (depth < -rad || depth > 80.0f + rad) continue;                     // behind / too far
            if (fabsf(vc[0]) > depth * tx + rad * 1.3f || fabsf(vc[1]) > depth * ty + rad * 1.3f) continue;
            float lod = lerpf(1.0f, 0.10f, smoothstepf(12.0f, 70.0f, depth));
            int n = (int)(c->count * lod);
            if (n < 1) continue;
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(GrassInst), (void *)(sizeof(GrassInst) * (size_t)c->start));
            glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(GrassInst), (void *)(sizeof(GrassInst) * (size_t)c->start + 12));
            glUniform1f(G.grass.drawn, (float)n);
            glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 5, n);
        }
        glEnable(GL_CULL_FACE);
    }
    // ---- distant islands on the horizon: same meshes, scaled, drowned in haze
    for (int i = 0; i < 4; i++) {
        m4 m = m4_mul(m4_translate(DISTANT[i].x, DISTANT[i].y, DISTANT[i].z),
                      m4_mul(m4_roty(i * 1.3f), m4_scale(DISTANT[i].s, DISTANT[i].s * 1.4f, DISTANT[i].s)));
        set_common(&G.baked, &vp);
        glUniformMatrix4fv(G.baked.model, 1, GL_FALSE, m.m);
        glUniform1f(G.baked.fogb, 0.10f);
        draw_mesh(&G.m_baked);
        set_common(&G.ground, &vp);
        glUniformMatrix4fv(G.ground.model, 1, GL_FALSE, m.m);
        glUniform1f(G.ground.fogb, 0.10f);
        draw_mesh(&G.m_ground);
    }
    // ---- water (blended over the sea bed, writes depth so the sky skips it), then sky
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    set_common(&G.water, &vp);
    glUniform1f(G.water.y, WATER_Y);
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, G.tex_water);
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(G.sea_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisable(GL_BLEND);
    glDepthMask(GL_FALSE);
    set_common(&G.sky, &vp);
    glUniform3f(G.sky.fwd, fwd.x, fwd.y, fwd.z);
    glUniform3f(G.sky.right, right.x, right.y, right.z);
    glUniform3f(G.sky.up, up.x, up.y, up.z);
    glUniform2f(G.sky.tan, tanf(fovy * 0.5f) * aspect, tanf(fovy * 0.5f));
    glBindVertexArray(G.empty_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    // ---- transparents
    glEnable(GL_BLEND);
    {   // soft blob shadow, stretched away from the sun (multiply blend)
        glBlendFunc(GL_DST_COLOR, GL_ZERO);
        glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(-2, -2);
        set_common(&G.blob, &vp);
        v3 away = vnorm(V3(-g_sun.x, 0, -g_sun.z));
        v3 c = V3(S.pos.x + away.x * 0.35f, ground_h(S.pos.x, S.pos.z) + 0.04f, S.pos.z + away.z * 0.35f);
        v3 side = V3(-away.z, 0, away.x);
        glUniform3f(G.blob.c, c.x, c.y, c.z);
        glUniform3f(G.blob.a1, away.x * 0.85f, 0, away.z * 0.85f);
        glUniform3f(G.blob.a2, side.x * 0.45f, 0, side.z * 0.45f);
        glUniform1f(G.blob.s, 0.75f * S.shade);
        glBindVertexArray(G.quad_vao);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glDisable(GL_POLYGON_OFFSET_FILL);
    }
    {   // cloud puffs: drift, sort back-to-front (insertion sort: nearly sorted frame to frame), upload
        static float inst[320 * 8];
        int n = g_world.npuffs;
        float drift = S.t;
        for (int i = 0; i < n; i++) {
            const float *p = &g_world.puffs[i * 8];
            float x = fmodf(p[0] + drift * p[5] + 900.0f, 1800.0f) - 900.0f;
            if (p[5] < 1.0f) x = p[0] + sinf(drift * 0.05f + p[4] * 6.0f) * 3.0f;
            float dx = x - S.cam_pos.x, dy = p[1] - S.cam_pos.y, dz = p[2] - S.cam_pos.z;
            S.puff_sort[i] = dx * dx + dy * dy + dz * dz;
            inst[i * 8 + 0] = x; inst[i * 8 + 1] = p[1]; inst[i * 8 + 2] = p[2]; inst[i * 8 + 3] = p[3];
            inst[i * 8 + 4] = p[4];
        }
        for (int i = 1; i < n; i++) {
            int k = S.puff_order[i], j = i - 1;
            while (j >= 0 && S.puff_sort[S.puff_order[j]] < S.puff_sort[k]) { S.puff_order[j + 1] = S.puff_order[j]; j--; }
            S.puff_order[j + 1] = k;
        }
        static float sorted[320 * 8];
        for (int i = 0; i < n; i++) memcpy(&sorted[i * 8], &inst[S.puff_order[i] * 8], 32);
        glBindBuffer(GL_ARRAY_BUFFER, G.puff_inst);
        glBufferData(GL_ARRAY_BUFFER, sizeof(float) * 8 * 320, NULL, GL_STREAM_DRAW);   // orphan
        glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(float) * 8 * n, sorted);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        set_common(&G.puff, &vp);
        glUniform3f(G.puff.right, right.x, right.y, right.z);
        glUniform3f(G.puff.up, up.x, up.y, up.z);
        glUniform3f(G.puff.back, -fwd.x, -fwd.y, -fwd.z);
        glBindVertexArray(G.puff_vao);
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, n);
    }
    glBlendFunc(GL_ONE, GL_ONE);   // additive from here
    {   // god rays: camera-facing ribbons along the sun direction
        float facing = clampf(vdot(fwd, g_sun) + 0.35f, 0, 1);
        static float sv[6 * 6 * 8];
        int nv = 0;
        for (int i = 0; i < g_world.nshafts; i++) {
            v3 b = g_world.shafts[i], tp = vadd(b, vmul(g_sun, 40.0f));
            v3 side = vnorm(vcross(g_sun, vsub(b, S.cam_pos)));
            float w = 1.2f + (i % 3) * 0.7f;
            float dist = vlen(vcross(vsub(S.cam_pos, b), g_sun));   // distance from camera to the shaft axis
            float k = 0.075f * facing * smoothstepf(2.0f, 8.0f, dist);
            v3 q[4] = {vadd(b, vmul(side, -w)), vadd(b, vmul(side, w)), vadd(tp, vmul(side, -w * 1.8f)), vadd(tp, vmul(side, w * 1.8f))};
            float uv[4][2] = {{-1, 0}, {1, 0}, {-1, 1}, {1, 1}};
            int idx[6] = {0, 1, 2, 2, 1, 3};
            for (int j = 0; j < 6; j++) {
                float *o = &sv[nv++ * 6];
                o[0] = q[idx[j]].x; o[1] = q[idx[j]].y; o[2] = q[idx[j]].z;
                o[3] = uv[idx[j]][0]; o[4] = uv[idx[j]][1]; o[5] = k;
            }
        }
        glBindBuffer(GL_ARRAY_BUFFER, G.shaft_vbo);
        glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(float) * 6 * nv, sv);
        set_common(&G.shaft, &vp);
        glBindVertexArray(G.shaft_vao);
        glDrawArrays(GL_TRIANGLES, 0, nv);
    }
    {   // light motes
        set_common(&G.mote, &vp);
        glUniform1f(G.mote.px, (float)G.h);
        glBindVertexArray(G.mote_vao);
        glDrawArrays(GL_POINTS, 0, g_world.nmotes);
    }
    glDisable(GL_DEPTH_TEST);
    {   // fake bloom: a glow sprite at the sun's screen position (no post-processing pass needed)
        float sp[4] = {S.cam_pos.x + g_sun.x * 1000, S.cam_pos.y + g_sun.y * 1000, S.cam_pos.z + g_sun.z * 1000, 1}, cl[4];
        m4_xform4(&vp, sp, cl);
        if (cl[3] > 0) {
            float sx = cl[0] / cl[3], sy = cl[1] / cl[3];
            float onscreen = 1.0f - smoothstepf(1.0f, 1.8f, fmaxf(fabsf(sx), fabsf(sy)));
            glUseProgram(G.glow.p);
            glUniform4f(G.glow.rect, sx, sy, 1.1f / aspect, 1.1f);
            glUniform1f(G.glow.intensity, onscreen);
            glBindVertexArray(G.quad_vao);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
    }
    {   // joystick
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        int active = S.joy_id >= 0 || S.dbg_joy;
        float cx = active ? S.joy_cx : 0.16f, cy = active ? S.joy_cy : 0.72f;
        float nx = cx * 2 - 1, ny = 1 - cy * 2, r = JOY_R * 2;
        glUseProgram(G.ui.p);
        glBindVertexArray(G.quad_vao);
        glUniform4f(G.ui.rect, nx, ny, r / aspect, r);
        glUniform4f(G.ui.col, 1, 1, 1, active ? 0.45f : 0.22f);
        glUniform1f(G.ui.ring, 1);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glUniform4f(G.ui.rect, nx + S.joy_x * r * 0.8f / aspect, ny + S.joy_y * r * 0.8f, r * 0.42f / aspect, r * 0.42f);
        glUniform4f(G.ui.col, 1, 0.97f, 0.92f, active ? 0.6f : 0.25f);
        glUniform1f(G.ui.ring, 0);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glBindVertexArray(0);
    if (G.default_fb) {   // tile-based GPUs: never write depth back to memory
        GLenum att[1] = {GL_DEPTH};
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, att);
    }
}
