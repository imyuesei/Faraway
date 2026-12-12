// Tiny vector / matrix helpers (column-major matrices, OpenGL convention).
#pragma once
#include <math.h>

typedef struct { float x, y, z; } v3;
typedef struct { float m[16]; } m4;

static inline v3 V3(float x, float y, float z) { v3 r = {x, y, z}; return r; }
static inline v3 vadd(v3 a, v3 b) { return V3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline v3 vsub(v3 a, v3 b) { return V3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline v3 vmul(v3 a, float s) { return V3(a.x * s, a.y * s, a.z * s); }
static inline v3 vmul3(v3 a, v3 b) { return V3(a.x * b.x, a.y * b.y, a.z * b.z); }
static inline float vdot(v3 a, v3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline v3 vcross(v3 a, v3 b) { return V3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static inline float vlen(v3 a) { return sqrtf(vdot(a, a)); }
static inline v3 vnorm(v3 a) { float l = vlen(a); return l > 1e-8f ? vmul(a, 1.0f / l) : V3(0, 1, 0); }
static inline v3 vlerp(v3 a, v3 b, float t) { return V3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t); }
static inline float clampf(float x, float a, float b) { return x < a ? a : (x > b ? b : x); }
static inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static inline float smoothstepf(float e0, float e1, float x) {
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static inline m4 m4_identity(void) {
    m4 r = {{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}};
    return r;
}
static inline m4 m4_mul(m4 a, m4 b) {
    m4 r;
    for (int c = 0; c < 4; c++)
        for (int rr = 0; rr < 4; rr++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a.m[k * 4 + rr] * b.m[c * 4 + k];
            r.m[c * 4 + rr] = s;
        }
    return r;
}
static inline m4 m4_translate(float x, float y, float z) {
    m4 r = m4_identity(); r.m[12] = x; r.m[13] = y; r.m[14] = z; return r;
}
static inline m4 m4_scale(float x, float y, float z) {
    m4 r = m4_identity(); r.m[0] = x; r.m[5] = y; r.m[10] = z; return r;
}
static inline m4 m4_rotx(float a) {
    float c = cosf(a), s = sinf(a); m4 r = m4_identity();
    r.m[5] = c; r.m[6] = s; r.m[9] = -s; r.m[10] = c; return r;
}
static inline m4 m4_roty(float a) {
    float c = cosf(a), s = sinf(a); m4 r = m4_identity();
    r.m[0] = c; r.m[2] = -s; r.m[8] = s; r.m[10] = c; return r;
}
static inline m4 m4_rotz(float a) {
    float c = cosf(a), s = sinf(a); m4 r = m4_identity();
    r.m[0] = c; r.m[1] = s; r.m[4] = -s; r.m[5] = c; return r;
}
static inline m4 m4_perspective(float fovy, float aspect, float n, float f) {
    float t = 1.0f / tanf(fovy * 0.5f); m4 r = {{0}};
    r.m[0] = t / aspect; r.m[5] = t; r.m[10] = (f + n) / (n - f); r.m[11] = -1.0f;
    r.m[14] = 2.0f * f * n / (n - f); return r;
}
static inline m4 m4_lookat(v3 eye, v3 at, v3 up) {
    v3 f = vnorm(vsub(at, eye)), s = vnorm(vcross(f, up)), u = vcross(s, f);
    m4 r = m4_identity();
    r.m[0] = s.x; r.m[4] = s.y; r.m[8] = s.z;
    r.m[1] = u.x; r.m[5] = u.y; r.m[9] = u.z;
    r.m[2] = -f.x; r.m[6] = -f.y; r.m[10] = -f.z;
    r.m[12] = -vdot(s, eye); r.m[13] = -vdot(u, eye); r.m[14] = vdot(f, eye);
    return r;
}
static inline void m4_xform4(const m4 *a, const float in[4], float out[4]) {
    for (int r = 0; r < 4; r++)
        out[r] = a->m[r] * in[0] + a->m[4 + r] * in[1] + a->m[8 + r] * in[2] + a->m[12 + r] * in[3];
}
// rotate about a pivot: T(p) * R * T(-p)
static inline m4 m4_pivot(v3 p, m4 rot) {
    return m4_mul(m4_translate(p.x, p.y, p.z), m4_mul(rot, m4_translate(-p.x, -p.y, -p.z)));
}
