// World generation: floating island terrain, ruins, grass, clouds, motes —
// with all static lighting (sun, soft shadows, ambient occlusion, cloud bounce)
// baked on the CPU at start-up so the GPU shaders stay trivial.
#include <stdlib.h>
#include <string.h>
#include "internal.h"

v3 g_sun;
const v3 SUN_COL = {1.30f, 1.06f, 0.80f};
const v3 SKY_AMB = {0.50f, 0.56f, 0.78f};
const v3 BOUNCE  = {0.74f, 0.60f, 0.66f};
World g_world;
Prim g_prims[64];
int g_nprims;

// ================================================================ noise
static uint32_t hash_u(int x, int y, int z) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + (uint32_t)z * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}
float hashf(int x, int y, int z) { return (float)(hash_u(x, y, z) & 0xffffff) / 16777215.0f; }
static float sm(float t) { return t * t * (3.0f - 2.0f * t); }

float vnoise2(float x, float y) {
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float fx = sm(x - ix), fy = sm(y - iy);
    float a = hashf(ix, iy, 0), b = hashf(ix + 1, iy, 0), c = hashf(ix, iy + 1, 0), d = hashf(ix + 1, iy + 1, 0);
    return lerpf(lerpf(a, b, fx), lerpf(c, d, fx), fy);
}
float vnoise3(float x, float y, float z) {
    int ix = (int)floorf(x), iy = (int)floorf(y), iz = (int)floorf(z);
    float fx = sm(x - ix), fy = sm(y - iy), fz = sm(z - iz);
    float r[2];
    for (int k = 0; k < 2; k++) {
        float a = hashf(ix, iy, iz + k), b = hashf(ix + 1, iy, iz + k);
        float c = hashf(ix, iy + 1, iz + k), d = hashf(ix + 1, iy + 1, iz + k);
        r[k] = lerpf(lerpf(a, b, fx), lerpf(c, d, fx), fy);
    }
    return lerpf(r[0], r[1], fz);
}
float fbm2(float x, float y, int oct) {
    float s = 0, a = 0.5f, n = 0;
    for (int i = 0; i < oct; i++) { s += a * vnoise2(x, y); n += a; x *= 2.03f; y *= 2.03f; a *= 0.5f; }
    return s / n;
}
static float pnoise2(float x, float y, int period) {   // tileable value noise
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float fx = sm(x - ix), fy = sm(y - iy);
    int x0 = ((ix % period) + period) % period, y0 = ((iy % period) + period) % period;
    int x1 = (x0 + 1) % period, y1 = (y0 + 1) % period;
    float a = hashf(x0, y0, 7), b = hashf(x1, y0, 7), c = hashf(x0, y1, 7), d = hashf(x1, y1, 7);
    return lerpf(lerpf(a, b, fx), lerpf(c, d, fx), fy);
}
static uint32_t g_rng = 1234567u;
void rng_seed(uint32_t s) { g_rng = s ? s : 1; }
float frand(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5; return (g_rng & 0xffffff) / 16777216.0f; }
float frand2(float a, float b) { return a + (b - a) * frand(); }

// ================================================================ terrain
// An island at sea level: rolling meadow hills inland, a sand beach ring,
// then the sea bed dropping away (visible through the clear shallows).
float edge_radius(float th) {
    return 30.0f * (1.0f + 0.10f * sinf(3 * th + 0.5f) + 0.06f * sinf(5 * th + 2.0f) + 0.03f * sinf(11 * th + 1.0f));
}
static float coast_t(float x, float z) { return sqrtf(x * x + z * z) / edge_radius(atan2f(z, x)); }
static float bump(float x, float z, float cx, float cz, float h, float r2) {
    return h * expf(-((x - cx) * (x - cx) + (z - cz) * (z - cz)) / r2);
}
float terrain_h(float x, float z) {
    float land = 1.0f + 0.45f * sinf(x * 0.13f + 1.3f) * cosf(z * 0.11f - 0.4f) + (fbm2(x * 0.06f + 11.0f, z * 0.06f + 3.0f, 3) - 0.5f) * 1.6f;
    land += bump(x, z, 13, 9, 3.6f, 80) + bump(x, z, -15, -5, 2.8f, 60) + bump(x, z, 3, -17, 2.2f, 45) + bump(x, z, -6, 16, 1.6f, 40);
    land -= 0.9f * expf(-(x * x + (z - 5) * (z - 5)) / 60.0f);      // a gentle hollow where you start
    float t = coast_t(x, z);
    float beach;
    if (t < 1.0f) beach = lerpf(0.75f, -0.05f, smoothstepf(0.72f, 1.0f, t));
    else { float u = t - 1.0f; beach = -0.05f - u * 8.0f - u * u * 22.0f; }
    if (beach < HEIGHT_MIN + 0.5f) beach = HEIGHT_MIN + 0.5f;
    return lerpf(land, beach, smoothstepf(0.62f, 0.86f, t));
}
#define HC_N 256
static float g_hcache[HC_N * HC_N];
static float hc_lookup(float x, float z) {
    float fx = (x / ISLAND_EXTENT * 0.5f + 0.5f) * (HC_N - 1), fz = (z / ISLAND_EXTENT * 0.5f + 0.5f) * (HC_N - 1);
    if (fx < 0 || fz < 0 || fx >= HC_N - 1 || fz >= HC_N - 1) return -100.0f;
    int ix = (int)fx, iz = (int)fz; float tx = fx - ix, tz = fz - iz;
    const float *p = g_hcache + iz * HC_N + ix;
    return lerpf(lerpf(p[0], p[1], tx), lerpf(p[HC_N], p[HC_N + 1], tx), tz);
}
float ground_h(float x, float z) {
    float h = hc_lookup(x, z);
    return h > -50.0f ? h : terrain_h(x, z);
}
int inside_island(float x, float z, float margin) {
    return sqrtf(x * x + z * z) < edge_radius(atan2f(z, x)) - margin;
}

// ================================================================ ray occlusion (for baking)
static int ray_prim(const Prim *pr, v3 o, v3 d) {
    if (pr->type == PRIM_CYL) {
        float ox = o.x - pr->a.x, oz = o.z - pr->a.z;
        float a = d.x * d.x + d.z * d.z, b = 2 * (ox * d.x + oz * d.z), c = ox * ox + oz * oz - pr->r * pr->r;
        float disc = b * b - 4 * a * c;
        if (disc < 0 || a < 1e-8f) return 0;
        float s = sqrtf(disc), t0 = (-b - s) / (2 * a), t1 = (-b + s) / (2 * a);
        if (t1 < 0) return 0;
        if (t0 < 0) t0 = 0;
        float y0 = o.y + d.y * t0, y1 = o.y + d.y * t1;
        float lo = y0 < y1 ? y0 : y1, hi = y0 < y1 ? y1 : y0;
        return hi >= pr->a.y && lo <= pr->a.y + pr->h;
    } else if (pr->type == PRIM_SPH) {
        v3 oc = vsub(o, pr->a);
        float b = vdot(oc, d), c = vdot(oc, oc) - pr->r * pr->r;
        if (c < 0) return 0;   // origin inside (concave noise dip): ignore self
        float disc = b * b - c;
        return disc >= 0 && -b - sqrtf(disc) > 0;
    }
    return 0;
}
float occlusion_ray(v3 p, v3 d) {
    for (int i = 0; i < g_nprims; i++) if (ray_prim(&g_prims[i], p, d)) return 0.0f;
    float t = 0.3f;
    while (t < 80.0f) {
        v3 q = vadd(p, vmul(d, t));
        if (q.y > 8.0f) break;
        float h = hc_lookup(q.x, q.z);
        if (h < -50.0f) break;
        if (q.y < h - 0.03f) return 0.0f;
        t += 0.3f + t * 0.06f;
    }
    return 1.0f;
}
float sun_shadow(v3 p, int samples) {
    static const float off[4][2] = {{0.025f, 0.010f}, {-0.025f, -0.012f}, {0.008f, -0.028f}, {-0.010f, 0.026f}};
    v3 t1 = vnorm(vcross(g_sun, V3(0, 1, 0))), t2 = vcross(t1, g_sun);
    if (samples <= 1) return occlusion_ray(p, g_sun);
    float s = 0;
    for (int i = 0; i < samples; i++)
        s += occlusion_ray(p, vnorm(vadd(g_sun, vadd(vmul(t1, off[i][0]), vmul(t2, off[i][1])))));
    return s / samples;
}
float shadow_sample(float x, float z) {
    float fx = (x / ISLAND_EXTENT * 0.5f + 0.5f) * SHADOW_N - 0.5f, fz = (z / ISLAND_EXTENT * 0.5f + 0.5f) * SHADOW_N - 0.5f;
    int ix = (int)floorf(fx), iz = (int)floorf(fz);
    if (ix < 0 || iz < 0 || ix >= SHADOW_N - 1 || iz >= SHADOW_N - 1) return 1.0f;
    float tx = fx - ix, tz = fz - iz;
    const uint8_t *s = g_world.shadow;
    float a = s[(iz * SHADOW_N + ix) * 4], b = s[(iz * SHADOW_N + ix + 1) * 4];
    float c = s[((iz + 1) * SHADOW_N + ix) * 4], d = s[((iz + 1) * SHADOW_N + ix + 1) * 4];
    return lerpf(lerpf(a, b, tx), lerpf(c, d, tx), tz) / 255.0f;
}
void collide_props(float *x, float *z, float radius) {
    for (int i = 0; i < g_nprims; i++) {
        const Prim *p = &g_prims[i];
        if (p->type != PRIM_SPH) continue;
        float dx = *x - p->a.x, dz = *z - p->a.z, d = sqrtf(dx * dx + dz * dz), rr = p->r + radius;
        if (d < rr && d > 1e-4f) { *x = p->a.x + dx / d * rr; *z = p->a.z + dz / d * rr; }
    }
}

// ================================================================ mesh builder
void mb_free(MB *m) { free(m->v); free(m->ix); memset(m, 0, sizeof(*m)); }
int mb_add(MB *m, v3 p, v3 n, v3 c) {
    if (m->nv == m->cv) { m->cv = m->cv ? m->cv * 2 : 1024; m->v = realloc(m->v, sizeof(FV) * m->cv); }
    FV *f = &m->v[m->nv];
    f->p[0] = p.x; f->p[1] = p.y; f->p[2] = p.z;
    f->n[0] = n.x; f->n[1] = n.y; f->n[2] = n.z;
    f->c[0] = c.x; f->c[1] = c.y; f->c[2] = c.z;
    f->bone = m->bone; f->extra = 0;
    return m->nv++;
}
void mb_tri(MB *m, int a, int b, int c) {
    FV *A = &m->v[a], *B = &m->v[b], *C = &m->v[c];
    v3 pa = V3(A->p[0], A->p[1], A->p[2]), pb = V3(B->p[0], B->p[1], B->p[2]), pc = V3(C->p[0], C->p[1], C->p[2]);
    v3 fn = vcross(vsub(pb, pa), vsub(pc, pa));
    v3 vn = V3(A->n[0] + B->n[0] + C->n[0], A->n[1] + B->n[1] + C->n[1], A->n[2] + B->n[2] + C->n[2]);
    if (vlen(fn) < 1e-12f) return;               // degenerate: skip
    if (vdot(fn, vn) < 0) { int t = b; b = c; c = t; }
    if (m->ni + 3 > m->ci) { m->ci = m->ci ? m->ci * 2 : 3072; m->ix = realloc(m->ix, sizeof(uint16_t) * m->ci); }
    m->ix[m->ni++] = (uint16_t)a; m->ix[m->ni++] = (uint16_t)b; m->ix[m->ni++] = (uint16_t)c;
}
static void mb_quad(MB *m, int a, int b, int c, int d) { mb_tri(m, a, b, c); mb_tri(m, a, c, d); }

void mb_ellipsoid(MB *m, v3 c, v3 r, int su, int sv, v3 col, float noise) {
    int base = m->nv;
    for (int j = 0; j <= sv; j++) {
        float ph = 3.14159265f * j / sv;
        for (int i = 0; i <= su; i++) {
            float th = 6.2831853f * (i % su) / su;
            v3 u = V3(sinf(ph) * cosf(th), cosf(ph), sinf(ph) * sinf(th));
            float k = 1.0f + noise * (vnoise3(u.x * 2.5f + c.x * 3, u.y * 2.5f + c.y * 3, u.z * 2.5f + c.z * 3) - 0.5f);
            v3 p = vadd(c, vmul(vmul3(u, r), k));
            v3 n = vnorm(V3(u.x / r.x, u.y / r.y, u.z / r.z));
            mb_add(m, p, n, col);
        }
    }
    for (int j = 0; j < sv; j++)
        for (int i = 0; i < su; i++) {
            int a = base + j * (su + 1) + i, b = a + 1, cc = a + su + 1, d = cc + 1;
            mb_quad(m, a, b, d, cc);
        }
}
static void basis(v3 ax, v3 *u, v3 *w) {
    v3 ref = fabsf(ax.y) < 0.9f ? V3(0, 1, 0) : V3(1, 0, 0);
    *u = vnorm(vcross(ax, ref)); *w = vcross(ax, *u);
}
void mb_tube(MB *m, v3 a, v3 b, float ra, float rb, int seg, v3 col, int caps) {
    v3 ax = vsub(b, a); float len = vlen(ax); ax = vmul(ax, 1.0f / len);
    v3 u, w; basis(ax, &u, &w);
    int base = m->nv, rings = 3;
    for (int k = 0; k <= rings; k++) {
        float t = (float)k / rings, r = lerpf(ra, rb, t);
        v3 c = vadd(a, vmul(ax, len * t));
        for (int i = 0; i < seg; i++) {
            float th = 6.2831853f * i / seg;
            v3 rad = vadd(vmul(u, cosf(th)), vmul(w, sinf(th)));
            mb_add(m, vadd(c, vmul(rad, r)), vnorm(vadd(rad, vmul(ax, (ra - rb) / len))), col);
        }
    }
    for (int k = 0; k < rings; k++)
        for (int i = 0; i < seg; i++) {
            int i2 = (i + 1) % seg;
            mb_quad(m, base + k * seg + i, base + k * seg + i2, base + (k + 1) * seg + i2, base + (k + 1) * seg + i);
        }
    if (caps) {
        mb_ellipsoid(m, a, V3(ra, ra, ra), seg, seg / 2 + 1, col, 0);
        mb_ellipsoid(m, b, V3(rb, rb, rb), seg, seg / 2 + 1, col, 0);
    }
}
void mb_cone(MB *m, v3 base, v3 tip, float r, int seg, v3 col) {
    v3 ax = vsub(tip, base); float len = vlen(ax); ax = vmul(ax, 1.0f / len);
    v3 u, w; basis(ax, &u, &w);
    int b0 = m->nv;
    for (int i = 0; i < seg; i++) {
        float th = 6.2831853f * i / seg;
        v3 rad = vadd(vmul(u, cosf(th)), vmul(w, sinf(th)));
        mb_add(m, vadd(base, vmul(rad, r)), vnorm(vadd(rad, vmul(ax, r / len))), col);
    }
    int t = mb_add(m, tip, ax, col), c = mb_add(m, base, vmul(ax, -1), col);
    for (int i = 0; i < seg; i++) { mb_tri(m, b0 + i, b0 + (i + 1) % seg, t); mb_tri(m, b0 + i, b0 + (i + 1) % seg, c); }
}
void mb_box(MB *m, v3 lo, v3 hi, v3 col) {
    static const int F[6][4][3] = {
        {{1,0,0},{1,1,0},{1,1,1},{1,0,1}}, {{0,0,0},{0,0,1},{0,1,1},{0,1,0}},
        {{0,1,0},{0,1,1},{1,1,1},{1,1,0}}, {{0,0,0},{1,0,0},{1,0,1},{0,0,1}},
        {{0,0,1},{1,0,1},{1,1,1},{0,1,1}}, {{0,0,0},{0,1,0},{1,1,0},{1,0,0}}};
    static const float N[6][3] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    for (int f = 0; f < 6; f++) {
        int id[4];
        for (int k = 0; k < 4; k++) {
            v3 p = V3(F[f][k][0] ? hi.x : lo.x, F[f][k][1] ? hi.y : lo.y, F[f][k][2] ? hi.z : lo.z);
            id[k] = mb_add(m, p, V3(N[f][0], N[f][1], N[f][2]), col);
        }
        mb_quad(m, id[0], id[1], id[2], id[3]);
    }
}
void mb_cylinder(MB *m, v3 base, float rx, float rz, float h, int seg, int rings, v3 col, float noise, int cap_top) {
    int b0 = m->nv;
    for (int k = 0; k <= rings; k++) {
        float y = h * k / rings;
        for (int i = 0; i <= seg; i++) {
            float th = 6.2831853f * (i % seg) / seg;
            float n = 1.0f + noise * (vnoise3(cosf(th) * 2 + base.x, (base.y + y) * 1.3f, sinf(th) * 2 + base.z) - 0.5f);
            v3 p = V3(base.x + cosf(th) * rx * n, base.y + y, base.z + sinf(th) * rz * n);
            mb_add(m, p, vnorm(V3(cosf(th) / rx, 0, sinf(th) / rz)), col);
        }
    }
    for (int k = 0; k < rings; k++)
        for (int i = 0; i < seg; i++) {
            int a = b0 + k * (seg + 1) + i;
            mb_quad(m, a, a + 1, a + seg + 2, a + seg + 1);
        }
    if (cap_top) {
        int top = b0 + rings * (seg + 1), c = mb_add(m, V3(base.x, base.y + h, base.z), V3(0, 1, 0), col);
        int ring[64];
        for (int i = 0; i < seg; i++) {
            FV *f = &m->v[top + i];
            ring[i] = mb_add(m, V3(f->p[0], f->p[1], f->p[2]), V3(0, 1, 0), col);
        }
        for (int i = 0; i < seg; i++) mb_tri(m, ring[i], ring[(i + 1) % seg], c);
    }
}

// ================================================================ baking helpers
static uint8_t u8(float x) { return (uint8_t)clampf(x * 255.0f + 0.5f, 0, 255); }
static v3 bake_light(v3 p, v3 n, v3 alb, float ao, int samples) {
    float ndl = vdot(n, g_sun);
    float direct = clampf((ndl + 0.15f) / 1.15f, 0, 1);
    float sh = direct > 0.001f ? sun_shadow(vadd(p, vmul(n, 0.06f)), samples) : 0.0f;
    v3 hemi = vlerp(BOUNCE, SKY_AMB, n.y * 0.5f + 0.5f);
    v3 l = vadd(vmul(hemi, ao), vmul(SUN_COL, direct * sh));
    return vmul3(alb, l);
}
static void to_baked(MB *m, CpuMesh *out, float (*ao_fn)(v3 p, v3 n), int samples) {
    BVert *v = malloc(sizeof(BVert) * m->nv);
    for (int i = 0; i < m->nv; i++) {
        FV *f = &m->v[i];
        v3 p = V3(f->p[0], f->p[1], f->p[2]), n = V3(f->n[0], f->n[1], f->n[2]);
        float ao = ao_fn ? ao_fn(p, n) : 1.0f;
        v3 c = bake_light(p, n, V3(f->c[0], f->c[1], f->c[2]), ao, samples);
        v[i].p[0] = p.x; v[i].p[1] = p.y; v[i].p[2] = p.z;
        v[i].c[0] = u8(c.x); v[i].c[1] = u8(c.y); v[i].c[2] = u8(c.z); v[i].c[3] = 255;
    }
    out->v = v; out->nv = m->nv; out->ix = m->ix; out->ni = m->ni;
    free(m->v); m->v = NULL; m->ix = NULL;
}
static float prop_ao(v3 p, v3 n) {          // darken near the ground, a classic cheap contact AO
    float gh = ground_h(p.x, p.z);
    float a = lerpf(0.55f, 1.0f, smoothstepf(0.0f, 1.4f, p.y - gh));
    return a * (n.y < -0.5f ? 0.8f : 1.0f);
}
static float under_water_ao(v3 p, v3 n) {
    float a = prop_ao(p, n);
    return p.y < WATER_Y ? a * lerpf(0.6f, 1.0f, smoothstepf(-4.0f, 0.0f, p.y)) : a;
}

// ================================================================ island surface
// Winding sand paths: a narrow iso-band of low-frequency noise meanders like a trail.
static float path_mask(float x, float z) {
    float n = fbm2(x * 0.032f + 3.1f, z * 0.032f - 7.7f, 3);
    return smoothstepf(0.030f, 0.012f, fabsf(n - 0.5f));
}
static float coast(float x, float z) { return coast_t(x, z); }
float grass_amount(float x, float z) {
    float t = coast(x, z);
    float g = 1.0f - smoothstepf(0.66f, 0.76f, t);
    g *= 1.0f - path_mask(x, z);
    g *= lerpf(0.35f, 1.0f, smoothstepf(0.30f, 0.42f, fbm2(x * 0.07f + 5.0f, z * 0.07f + 1.0f, 2)));
    return g;
}
static v3 ground_albedo(float x, float z, float h, float *sparkle) {
    v3 meadow = V3(0.46f, 0.66f, 0.36f), path = V3(0.74f, 0.74f, 0.71f), beach = V3(0.93f, 0.85f, 0.70f);
    v3 wet = V3(0.68f, 0.62f, 0.54f), seabed = V3(0.82f, 0.78f, 0.64f);
    float t = coast(x, z);
    float field = 1.0f - smoothstepf(0.64f, 0.74f, t);
    float pm = path_mask(x, z) * field;
    v3 c = vlerp(beach, meadow, field);
    c = vmul(c, 0.94f + 0.12f * vnoise2(x * 0.3f, z * 0.3f));
    c = vlerp(c, path, pm);
    c = vlerp(c, wet, smoothstepf(0.45f, 0.08f, h) * smoothstepf(-0.9f, -0.2f, h));
    c = vlerp(c, seabed, smoothstepf(-0.3f, -1.2f, h));
    *sparkle = clampf((1.0f - field) + pm, 0, 1) * (h > -0.1f ? 1.0f : 0.0f);
    return c;
}
static v3 terrain_normal(float x, float z) {
    float e = 0.25f;
    float hx = terrain_h(x + e, z) - terrain_h(x - e, z), hz = terrain_h(x, z + e) - terrain_h(x, z - e);
    return vnorm(V3(-hx, 2 * e, -hz));
}
static void finish_ground(MB *m, CpuMesh *out) {
    GVert *v = malloc(sizeof(GVert) * m->nv);
    for (int i = 0; i < m->nv; i++) {
        FV *f = &m->v[i];
        v3 n = V3(f->n[0], f->n[1], f->n[2]);
        float ndl = clampf((vdot(n, g_sun) + 0.15f) / 1.15f, 0, 1);
        memcpy(v[i].p, f->p, 12);
        v[i].c[0] = u8(f->c[0]); v[i].c[1] = u8(f->c[1]); v[i].c[2] = u8(f->c[2]); v[i].c[3] = u8(f->extra);
        v[i].e[0] = u8(ndl); v[i].e[1] = u8(lerpf(0.75f, 1.0f, n.y)); v[i].e[2] = 0; v[i].e[3] = 0;
    }
    out->v = v; out->nv = m->nv; out->ix = m->ix; out->ni = m->ni;
    free(m->v); m->v = NULL; m->ix = NULL;
}
#define NR 64
#define NS 168
#define T_MAX 1.45f
static void build_ground(void) {
    MB m = {0};
    for (int i = 0; i <= NR; i++) {
        float t = T_MAX * powf((float)i / NR, 0.9f);
        for (int j = 0; j <= NS; j++) {
            float th = 6.2831853f * (j % NS) / NS;
            float r = t * edge_radius(th);
            float x = cosf(th) * r, z = sinf(th) * r, sp;
            if (i == 0) { x = 0; z = 0; }
            float h = terrain_h(x, z);
            v3 alb = ground_albedo(x, z, h, &sp);
            int k = mb_add(&m, V3(x, h, z), terrain_normal(x, z), alb);
            m.v[k].extra = sp;
        }
    }
    for (int i = 0; i < NR; i++)
        for (int j = 0; j < NS; j++) {
            int a = i * (NS + 1) + j;
            mb_quad(&m, a, a + 1, a + NS + 2, a + NS + 1);
        }
    LOGI("ground: %d verts", m.nv);
    finish_ground(&m, &g_world.ground);
}

// ================================================================ stones: cairns, beach rocks, sea stacks
static void add_rock(MB *m, float x, float z, float r, float hscale, float sink, float noise) {
    v3 c = V3(x, terrain_h(x, z) + r * hscale * (1.0f - sink), z);
    int s = m->nv;
    mb_ellipsoid(m, c, V3(r * frand2(0.9f, 1.2f), r * hscale, r * frand2(0.8f, 1.1f)), 16, 11, V3(0.62f, 0.66f, 0.70f), noise);
    for (int k = s; k < m->nv; k++) {   // moss on top, darker wet band near the water line
        FV *f = &m->v[k];
        float moss = smoothstepf(0.45f, 0.75f, f->n[1] + 0.25f * (vnoise3(f->p[0], f->p[1], f->p[2]) - 0.5f)) * (f->p[1] > 0.3f);
        v3 col = vlerp(V3(f->c[0], f->c[1], f->c[2]), V3(0.42f, 0.62f, 0.34f), moss);
        if (f->p[1] < 0.25f && f->p[1] > -1.0f) col = vmul(col, 0.75f);
        f->c[0] = col.x; f->c[1] = col.y; f->c[2] = col.z;
    }
    g_prims[g_nprims++] = (Prim){PRIM_SPH, V3(c.x, c.y, c.z), V3(0, 0, 0), r * 0.9f, 0};
}
static void add_cairn(MB *m, float x, float z, int n) {
    float y = terrain_h(x, z) - 0.05f, r = 0.55f;
    v3 stone = V3(0.50f, 0.60f, 0.66f);
    for (int i = 0; i < n; i++) {
        float hr = r * (i == n - 1 ? 0.75f : 0.38f);
        v3 c = V3(x + frand2(-0.04f, 0.04f), y + hr * 0.9f, z + frand2(-0.04f, 0.04f));
        mb_ellipsoid(m, c, V3(r * 1.05f, hr, r), 18, 8, vmul(stone, frand2(0.92f, 1.06f)), 0.08f);
        y += hr * 1.75f;
        r *= i == 0 ? 0.92f : 0.8f;
    }
    g_prims[g_nprims++] = (Prim){PRIM_SPH, V3(x, terrain_h(x, z) + 0.6f, z), V3(0, 0, 0), 0.55f, 0};
}
static void build_baked(void) {
    MB m = {0};
    g_nprims = 0;
    rng_seed(77);
    add_cairn(&m, 4.0f, -3.0f, 4);
    add_cairn(&m, -9.0f, 11.0f, 3);
    add_cairn(&m, 16.0f, -9.0f, 5);
    add_cairn(&m, -17.0f, -14.0f, 3);
    // beach rocks along the coast
    for (int i = 0; i < 14; i++) {
        float th = i * 0.4488f + frand2(-0.15f, 0.15f), t = frand2(0.86f, 1.06f);
        float r = edge_radius(th) * t;
        add_rock(&m, cosf(th) * r, sinf(th) * r, frand2(0.5f, 1.4f), frand2(0.5f, 0.8f), 0.45f, 0.4f);
    }
    // tall sea stacks out in the shallows
    float stacks[][4] = {{-34, -24, 2.6f, 2.8f}, {38, -14, 2.0f, 3.4f}, {-12, -41, 3.0f, 2.2f}, {30, 30, 2.4f, 2.6f}, {-40, 14, 1.8f, 3.0f}};
    for (int i = 0; i < 5; i++) add_rock(&m, stacks[i][0], stacks[i][1], stacks[i][2], stacks[i][3], 0.35f, 0.5f);
    // a few boulders in the meadow
    float bould[][3] = {{10, -4, 0.9f}, {-6, -10, 0.7f}, {19, 5, 1.1f}, {-13, 3, 0.8f}};
    for (int i = 0; i < 4; i++) add_rock(&m, bould[i][0], bould[i][1], bould[i][2], 0.7f, 0.4f, 0.35f);
    LOGI("baked mesh: %d verts, %d tris, %d prims", m.nv, m.ni / 3, g_nprims);
    to_baked(&m, &g_world.baked, under_water_ao, 2);
}

// ================================================================ meadow grass (instanced, chunked)
#define CHUNK 8.0f
#define GRID 12
static void build_grass(void) {
    rng_seed(99);
    int cap = 90000;
    GrassInst *g = malloc(sizeof(GrassInst) * cap);
    int n = 0;
    g_world.nchunks = 0;
    for (int cz = 0; cz < GRID; cz++)
        for (int cx = 0; cx < GRID; cx++) {
            float x0 = -GRID * CHUNK * 0.5f + cx * CHUNK, z0 = -GRID * CHUNK * 0.5f + cz * CHUNK;
            int start = n;
            for (int k = 0; k < (int)(CHUNK * CHUNK * 34) && n < cap; k++) {
                float x = x0 + frand() * CHUNK, z = z0 + frand() * CHUNK;
                float ga = grass_amount(x, z);
                if (frand() > ga) continue;
                float h = terrain_h(x, z);
                if (h < 0.3f) continue;
                int blocked = 0;
                for (int i = 0; i < g_nprims; i++) {
                    float dx = x - g_prims[i].a.x, dz = z - g_prims[i].a.z;
                    if (dx * dx + dz * dz < g_prims[i].r * g_prims[i].r) { blocked = 1; break; }
                }
                if (blocked) continue;
                GrassInst *b = &g[n++];
                b->p[0] = x; b->p[1] = h - 0.03f; b->p[2] = z;
                float flower = fbm2(x * 0.18f + 40.0f, z * 0.18f, 2) > 0.66f && frand() < 0.35f;
                b->d[0] = (uint8_t)(clampf(ga * frand2(0.55f, 1.0f) + frand2(-0.1f, 0.1f), 0.15f, 1.0f) * 255);
                b->d[1] = (uint8_t)(frand() * 255);
                b->d[2] = (uint8_t)(frand() * 255);
                b->d[3] = flower ? 255 : 0;
            }
            int count = n - start;
            if (!count) continue;
            for (int i = count - 1; i > 0; i--) {   // shuffle: drawing the first N gives an even, thinner field (free LOD)
                int j = (int)(frand() * (i + 1));
                GrassInst t = g[start + i]; g[start + i] = g[start + j]; g[start + j] = t;
            }
            GrassChunk *c = &g_world.chunks[g_world.nchunks++];
            c->start = start; c->count = count; c->cx = x0 + CHUNK * 0.5f; c->cz = z0 + CHUNK * 0.5f;
        }
    g_world.grass = g; g_world.ngrass = n;
    LOGI("grass: %d blades in %d chunks", n, g_world.nchunks);
}

static void build_shadow_map(void) {
    // R = soft sun visibility, G = ambient occlusion from stones, B = terrain height (water depth/shore foam).
    static float sh[SHADOW_N * SHADOW_N], ao[SHADOW_N * SHADOW_N];
    for (int iz = 0; iz < SHADOW_N; iz++)
        for (int ix = 0; ix < SHADOW_N; ix++) {
            float x = ((ix + 0.5f) / SHADOW_N * 2 - 1) * ISLAND_EXTENT, z = ((iz + 0.5f) / SHADOW_N * 2 - 1) * ISLAND_EXTENT;
            v3 p = V3(x, ground_h(x, z) + 0.05f, z);
            float a = 1.0f;
            for (int i = 0; i < g_nprims; i++) {
                float d = vlen(vsub(p, g_prims[i].a)) - g_prims[i].r * 1.1f;
                a *= lerpf(0.5f, 1.0f, smoothstepf(-0.1f, 1.4f, d));
            }
            sh[iz * SHADOW_N + ix] = sun_shadow(p, 2); ao[iz * SHADOW_N + ix] = a;
            g_world.shadow[(iz * SHADOW_N + ix) * 4 + 2] = u8((p.y - 0.05f - HEIGHT_MIN) / HEIGHT_RANGE);
            g_world.shadow[(iz * SHADOW_N + ix) * 4 + 3] = u8((p.y - 0.05f + 3.0f) / 4.0f);   // fine shore height [-3,1]
        }
    for (int iz = 0; iz < SHADOW_N; iz++)
        for (int ix = 0; ix < SHADOW_N; ix++) {
            float s = 0, w = 0;
            for (int dz = -1; dz <= 1; dz++)
                for (int dx = -1; dx <= 1; dx++) {
                    int xx = ix + dx, zz = iz + dz;
                    if (xx < 0 || zz < 0 || xx >= SHADOW_N || zz >= SHADOW_N) continue;
                    float k = (dx == 0 && dz == 0) ? 2.0f : 1.0f;
                    s += sh[zz * SHADOW_N + xx] * k; w += k;
                }
            g_world.shadow[(iz * SHADOW_N + ix) * 4] = u8(s / w);
            g_world.shadow[(iz * SHADOW_N + ix) * 4 + 1] = u8(ao[iz * SHADOW_N + ix]);
        }
}

static float tile_fbm(float x, float y, int base, int oct) {
    float s = 0, a = 0.5f, n = 0;
    for (int o = 0; o < oct; o++) { int p = base << o; s += a * pnoise2(x * p, y * p, p); n += a; a *= 0.5f; }
    return s / n;
}
static void build_noise(void) {
    // noise: R tileable fbm (painterly variation, cloud shapes); G per-texel white noise (speckle + glitter)
    // waternrm: RG = xz of a tileable wave normal map
    static float wh[256 * 256];
    for (int y = 0; y < 256; y++)
        for (int x = 0; x < 256; x++) {
            float s = tile_fbm(x / 256.0f, y / 256.0f, 8, 5);
            s = clampf((s - 0.5f) * 1.6f + 0.5f, 0, 1);
            g_world.noise[(y * 256 + x) * 2] = u8(s);
            g_world.noise[(y * 256 + x) * 2 + 1] = u8(hashf(x, y, 31));
            wh[y * 256 + x] = tile_fbm(x / 256.0f + 0.37f, y / 256.0f + 0.11f, 6, 4);
        }
    for (int y = 0; y < 256; y++)
        for (int x = 0; x < 256; x++) {
            float dx = wh[y * 256 + ((x + 1) & 255)] - wh[y * 256 + ((x + 255) & 255)];
            float dy = wh[((y + 1) & 255) * 256 + x] - wh[((y + 255) & 255) * 256 + x];
            v3 n = vnorm(V3(-dx * 18.0f, 1.0f, -dy * 18.0f));
            g_world.waternrm[(y * 256 + x) * 2] = u8(n.x * 0.5f + 0.5f);
            g_world.waternrm[(y * 256 + x) * 2 + 1] = u8(n.z * 0.5f + 0.5f);
        }
}

static void build_motes(void) {
    rng_seed(4242);
    int n = 0;
    while (n < 140) {
        float x = frand2(-30, 30), z = frand2(-30, 30);
        if (!inside_island(x, z, 3.0f)) continue;
        float *m = &g_world.motes[n * 4];
        m[0] = x; m[1] = ground_h(x, z); m[2] = z; m[3] = frand();
        n++;
    }
    g_world.nmotes = n;
}

static void build_puffs(void) {
    rng_seed(2024);
    int n = 0;
    struct { int count; float rmin, rmax, ymin, ymax, smin, smax; } layers[2] = {
        {38, 220, 760, 28, 110, 26, 70},     // towering cumulus around the horizon
        {10, 120, 260, 22, 50, 12, 24},      // nearer drifting clouds
    };
    for (int L = 0; L < 2; L++)
        for (int c = 0; c < layers[L].count; c++) {
            float a = frand2(0, 6.2831853f), r = frand2(layers[L].rmin, layers[L].rmax);
            float cx = cosf(a) * r, cz = sinf(a) * r, cy = frand2(layers[L].ymin, layers[L].ymax);
            float size = frand2(layers[L].smin, layers[L].smax);
            int np = 4 + (int)(frand() * 4);
            for (int k = 0; k < np && n < 320; k++) {
                float *p = &g_world.puffs[n * 8];
                p[0] = cx + frand2(-1.4f, 1.4f) * size;
                p[1] = cy + frand2(-0.1f, 0.5f) * size;
                p[2] = cz + frand2(-0.8f, 0.8f) * size;
                p[3] = size * frand2(0.55f, 1.0f); p[4] = frand(); p[5] = 1.0f; p[6] = 0; p[7] = 0;
                n++;
            }
        }
    g_world.npuffs = n;
}

static void build_shafts(void) {
    float s[][2] = {{2.0f, -10.0f}, {-6.0f, -2.0f}, {9.0f, 2.0f}, {-3.5f, 9.0f}, {12.0f, -15.0f}, {-11.0f, -14.0f}};
    g_world.nshafts = 6;
    for (int i = 0; i < 6; i++) g_world.shafts[i] = V3(s[i][0], ground_h(s[i][0], s[i][1]), s[i][1]);
}

void world_generate(void) {
    g_sun = vnorm(V3(SUN_DIR_X, SUN_DIR_Y, SUN_DIR_Z));
    for (int iz = 0; iz < HC_N; iz++)
        for (int ix = 0; ix < HC_N; ix++) {
            float x = ((float)ix / (HC_N - 1) * 2 - 1) * ISLAND_EXTENT, z = ((float)iz / (HC_N - 1) * 2 - 1) * ISLAND_EXTENT;
            g_hcache[iz * HC_N + ix] = terrain_h(x, z);
        }
    build_noise();
    build_ground();
    build_baked();          // also fills g_prims
    build_shadow_map();
    build_grass();
    build_motes();
    build_puffs();
    build_shafts();
}
