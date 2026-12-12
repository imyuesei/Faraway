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
float edge_radius(float th) {
    return 30.0f * (1.0f + 0.09f * sinf(3 * th + 0.5f) + 0.05f * sinf(5 * th + 2.0f) + 0.025f * sinf(11 * th + 1.0f));
}
float terrain_h(float x, float z) {
    float h = 0.8f * sinf(x * 0.12f + 1.3f) * cosf(z * 0.10f - 0.4f) + 0.35f * sinf(x * 0.21f - z * 0.19f + 0.7f);
    h += (fbm2(x * 0.07f + 11.0f, z * 0.07f + 3.0f, 3) - 0.5f) * 2.0f;
    h += 3.4f * expf(-((x - 14) * (x - 14) + (z - 9) * (z - 9)) / 70.0f);   // dune hills
    h += 2.4f * expf(-((x + 16) * (x + 16) + (z + 4) * (z + 4)) / 50.0f);
    float r = sqrtf(x * x + z * z);
    h = lerpf(h, 0.0f, smoothstepf(10.0f, 5.0f, r));                       // flat temple area
    float path = smoothstepf(3.5f, 1.5f, fabsf(x)) * smoothstepf(-21.0f, -17.0f, z) * smoothstepf(1.0f, -3.0f, z);
    h = lerpf(h, -0.05f, path * 0.8f);                                     // path to the gate
    float t = r / edge_radius(atan2f(z, x));
    float e = smoothstepf(0.80f, 1.0f, t);
    return h - e * e * 2.2f;                                               // rounded rim
}
#define HC_N 192
static float g_hcache[HC_N * HC_N];
static float hc_lookup(float x, float z) {
    float fx = (x / ISLAND_EXTENT * 0.5f + 0.5f) * (HC_N - 1), fz = (z / ISLAND_EXTENT * 0.5f + 0.5f) * (HC_N - 1);
    if (fx < 0 || fz < 0 || fx >= HC_N - 1 || fz >= HC_N - 1) return -100.0f;
    int ix = (int)fx, iz = (int)fz; float tx = fx - ix, tz = fz - iz;
    const float *p = g_hcache + iz * HC_N + ix;
    return lerpf(lerpf(p[0], p[1], tx), lerpf(p[HC_N], p[HC_N + 1], tx), tz);
}
#define PLATFORM_R 5.0f
#define PLATFORM_Y 0.40f
#define STEP_R 5.8f
#define STEP_Y 0.18f
float ground_h(float x, float z) {
    float r2 = x * x + z * z, h = terrain_h(x, z);
    if (r2 < PLATFORM_R * PLATFORM_R) return h > PLATFORM_Y ? h : PLATFORM_Y;
    if (r2 < STEP_R * STEP_R) return h > STEP_Y ? h : STEP_Y;
    return h;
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
    } else {
        float tmin = 0, tmax = 1e9f;
        float oo[3] = {o.x, o.y, o.z}, dd[3] = {d.x, d.y, d.z};
        float lo[3] = {pr->a.x, pr->a.y, pr->a.z}, hi[3] = {pr->b.x, pr->b.y, pr->b.z};
        for (int i = 0; i < 3; i++) {
            if (fabsf(dd[i]) < 1e-8f) { if (oo[i] < lo[i] || oo[i] > hi[i]) return 0; continue; }
            float t1 = (lo[i] - oo[i]) / dd[i], t2 = (hi[i] - oo[i]) / dd[i];
            if (t1 > t2) { float t = t1; t1 = t2; t2 = t; }
            if (t1 > tmin) tmin = t1;
            if (t2 < tmax) tmax = t2;
            if (tmin > tmax) return 0;
        }
        return 1;
    }
}
float occlusion_ray(v3 p, v3 d) {
    for (int i = 0; i < g_nprims; i++) if (ray_prim(&g_prims[i], p, d)) return 0.0f;
    float t = 0.3f;
    while (t < 70.0f) {
        v3 q = vadd(p, vmul(d, t));
        if (q.y > 7.5f) break;
        float h = hc_lookup(q.x, q.z);
        if (h > -50.0f && q.y < h - 0.03f && inside_island(q.x, q.z, 0.0f)) return 0.0f;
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
    float a = s[(iz * SHADOW_N + ix) * 2], b = s[(iz * SHADOW_N + ix + 1) * 2];
    float c = s[((iz + 1) * SHADOW_N + ix) * 2], d = s[((iz + 1) * SHADOW_N + ix + 1) * 2];
    return lerpf(lerpf(a, b, tx), lerpf(c, d, tx), tz) / 255.0f;
}
void collide_props(float *x, float *z, float radius) {
    for (int i = 0; i < g_nprims; i++) {
        const Prim *p = &g_prims[i];
        if (p->type == PRIM_BOX) continue;
        if (p->type == PRIM_CYL && p->a.y + p->h < ground_h(p->a.x, p->a.z) + 0.6f) continue;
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
static float under_ao(v3 p, v3 n) {
    (void)n;
    return lerpf(0.75f, 1.0f, smoothstepf(-32.0f, -2.0f, p.y));
}
static float baked_ao(v3 p, v3 n) {   // underside rock vs. ruins standing on the ground
    return p.y < terrain_h(p.x, p.z) - 0.5f ? under_ao(p, n) : prop_ao(p, n);
}

// ================================================================ island
#define NR 52
#define NS 168
static v3 ground_albedo(float x, float z, float *sparkle) {
    v3 grass = V3(0.50f, 0.60f, 0.29f), dry = V3(0.74f, 0.70f, 0.40f), sand = V3(0.88f, 0.74f, 0.60f);
    v3 earth = V3(0.80f, 0.60f, 0.46f);
    float g = smoothstepf(0.41f, 0.54f, fbm2(x * 0.05f + 7.0f, z * 0.05f - 2.0f, 3));
    float r = sqrtf(x * x + z * z);
    g *= smoothstepf(7.0f, 10.0f, r);
    g *= 1.0f - smoothstepf(3.5f, 2.0f, fabsf(x)) * smoothstepf(-21.0f, -17.0f, z) * smoothstepf(1.0f, -3.0f, z);
    v3 gc = vlerp(grass, dry, smoothstepf(0.4f, 0.7f, vnoise2(x * 0.15f, z * 0.15f)));
    v3 c = vlerp(sand, gc, g);
    float t = r / edge_radius(atan2f(z, x));
    c = vlerp(c, earth, smoothstepf(0.90f, 1.0f, t));
    *sparkle = (1.0f - g) * (1.0f - smoothstepf(0.9f, 1.0f, t));
    return c;
}
static float grass_mask(float x, float z) {
    float sp; (void)ground_albedo(x, z, &sp);
    return 1.0f - sp;
}
static v3 terrain_normal(float x, float z) {
    float e = 0.25f;
    float hx = terrain_h(x + e, z) - terrain_h(x - e, z), hz = terrain_h(x, z + e) - terrain_h(x, z - e);
    return vnorm(V3(-hx, 2 * e, -hz));
}
static void gvert(MB *m, v3 p, v3 n, v3 alb, float sparkle) {
    int i = mb_add(m, p, n, alb);
    m->v[i].extra = sparkle;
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

static void build_ground(void) {
    MB m = {0};
    // polar grid; ring radii grow quadratically-ish so the centre is not over-tessellated
    for (int i = 0; i <= NR; i++) {
        float t = (float)i / NR;
        for (int j = 0; j <= NS; j++) {
            float th = 6.2831853f * (j % NS) / NS;
            float r = t * edge_radius(th);
            float x = cosf(th) * r, z = sinf(th) * r, sp;
            v3 alb = ground_albedo(x, z, &sp);
            if (i == 0) { x = 0; z = 0; }
            gvert(&m, V3(x, terrain_h(x, z), z), terrain_normal(x, z), alb, sp);
        }
    }
    for (int i = 0; i < NR; i++)
        for (int j = 0; j < NS; j++) {
            int a = i * (NS + 1) + j;
            mb_quad(&m, a, a + 1, a + NS + 2, a + NS + 1);
        }
    // stone platform top + step ring (receives the same shadow map)
    v3 stone = V3(0.93f, 0.82f, 0.72f);
    int c0 = m.nv;
    for (int i = 0; i <= 8; i++)
        for (int j = 0; j <= 64; j++) {
            float r = PLATFORM_R * i / 8.0f, th = 6.2831853f * (j % 64) / 64;
            float tone = 0.94f + 0.08f * vnoise2(cosf(th) * r * 0.8f, sinf(th) * r * 0.8f);
            gvert(&m, V3(cosf(th) * r, PLATFORM_Y, sinf(th) * r), V3(0, 1, 0), vmul(stone, tone), 0.0f);
        }
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < 64; j++) { int a = c0 + i * 65 + j; mb_quad(&m, a, a + 1, a + 66, a + 65); }
    c0 = m.nv;
    for (int i = 0; i <= 1; i++)
        for (int j = 0; j <= 64; j++) {
            float r = i ? STEP_R : PLATFORM_R, th = 6.2831853f * (j % 64) / 64;
            gvert(&m, V3(cosf(th) * r, STEP_Y, sinf(th) * r), V3(0, 1, 0), vmul(stone, 0.92f), 0.0f);
        }
    for (int j = 0; j < 64; j++) mb_quad(&m, c0 + j, c0 + j + 1, c0 + 66 + j, c0 + 65 + j);
    finish_ground(&m, &g_world.ground);
}

static void build_baked(void) {
    MB m = {0};
    // ---- island underside: a rough inverted cone with rock strata
    const int K = 22;
    int base = m.nv;
    for (int k = 0; k <= K; k++) {
        float s = (float)k / K;
        for (int j = 0; j <= NS / 2; j++) {
            float th = 6.2831853f * (j % (NS / 2)) / (NS / 2);
            float er = edge_radius(th);
            float ex = cosf(th) * er, ez = sinf(th) * er, ey = terrain_h(ex, ez);
            float shrink = powf(1.0f - s, 0.85f);
            float jag = 1.0f + 0.16f * (vnoise2(th * 5.0f, s * 7.0f) - 0.5f) + 0.05f * sinf(th * 23.0f + s * 4.0f);
            float strata = 1.0f + 0.04f * sinf(s * 38.0f);
            float r = er * (k == 0 ? 1.0f : 1.02f) * shrink * jag * strata;
            float y = k == 0 ? ey : ey - 0.8f - powf(s, 1.15f) * 40.0f + (vnoise2(th * 3, s * 5) - 0.5f) * 2.0f;
            v3 p = V3(cosf(th) * r, y, sinf(th) * r);
            v3 rock = vlerp(V3(0.80f, 0.64f, 0.56f), V3(0.60f, 0.52f, 0.60f), smoothstepf(0.05f, 0.7f, s));
            rock = vmul(rock, 0.88f + 0.2f * vnoise2(s * 30.0f, th * 2.0f));
            if (k == 0) rock = V3(0.78f, 0.58f, 0.44f);
            mb_add(&m, p, V3(0, 0, 0), rock);
        }
    }
    const int W = NS / 2 + 1;
    // normals from the grid
    for (int k = 0; k <= K; k++)
        for (int j = 0; j < W; j++) {
            int jp = (j + 1) % (W - 1), jm = (j + W - 2) % (W - 1);
            int ku = k > 0 ? k - 1 : k, kd = k < K ? k + 1 : k;
            FV *a = &m.v[base + k * W + jp], *b = &m.v[base + k * W + jm];
            FV *c = &m.v[base + ku * W + j], *d = &m.v[base + kd * W + j];
            v3 t1 = V3(a->p[0] - b->p[0], a->p[1] - b->p[1], a->p[2] - b->p[2]);
            v3 t2 = V3(c->p[0] - d->p[0], c->p[1] - d->p[1], c->p[2] - d->p[2]);
            v3 n = vnorm(vcross(t2, t1));
            FV *v = &m.v[base + k * W + j];
            if (n.x * v->p[0] + n.z * v->p[2] < 0) n = vmul(n, -1);   // outward
            if (k == K) n = V3(0, -1, 0);
            v->n[0] = n.x; v->n[1] = n.y; v->n[2] = n.z;
        }
    for (int k = 0; k < K; k++)
        for (int j = 0; j < W - 1; j++) {
            int a = base + k * W + j;
            mb_quad(&m, a, a + 1, a + W + 1, a + W);
        }

    // ---- ruins: platform sides, pillars, lintels, boulders
    v3 stone = V3(0.93f, 0.82f, 0.72f);
    mb_cylinder(&m, V3(0, -0.4f, 0), PLATFORM_R, PLATFORM_R, PLATFORM_Y + 0.4f, 64, 1, stone, 0, 0);
    mb_cylinder(&m, V3(0, -0.4f, 0), STEP_R, STEP_R, STEP_Y + 0.4f, 64, 1, vmul(stone, 0.92f), 0, 0);
    g_nprims = 0;
    struct { float ang, h; int cap; } temple[6] = {{0, 5.6f, 1}, {60, 5.6f, 1}, {120, 5.6f, 1}, {180, 2.3f, 0}, {240, 4.1f, 0}, {300, 5.6f, 1}};
    for (int i = 0; i < 6; i++) {
        float a = temple[i].ang * 3.14159265f / 180.0f, x = cosf(a) * 4.3f, z = sinf(a) * 4.3f;
        mb_cylinder(&m, V3(x, PLATFORM_Y, z), 0.55f, 0.55f, temple[i].h, 14, (int)(temple[i].h * 2), vmul(stone, 0.97f), 0.10f, !temple[i].cap);
        mb_box(&m, V3(x - 0.75f, PLATFORM_Y, z - 0.75f), V3(x + 0.75f, PLATFORM_Y + 0.35f, z + 0.75f), stone);
        g_prims[g_nprims++] = (Prim){PRIM_CYL, V3(x, PLATFORM_Y, z), V3(0, 0, 0), 0.6f, temple[i].h};
        if (temple[i].cap) {
            float y = PLATFORM_Y + temple[i].h;
            mb_box(&m, V3(x - 0.75f, y, z - 0.75f), V3(x + 0.75f, y + 0.4f, z + 0.75f), stone);
        }
    }
    {   // lintel over the pillars at 60° and 120° (same z, so the box is axis-aligned)
        float z = sinf(60 * 3.14159265f / 180) * 4.3f, y = PLATFORM_Y + 5.6f + 0.4f;
        v3 lo = V3(-3.0f, y, z - 0.65f), hi = V3(3.0f, y + 0.6f, z + 0.65f);
        mb_box(&m, lo, hi, stone);
        g_prims[g_nprims++] = (Prim){PRIM_BOX, lo, hi, 0, 0};
    }
    {   // the great gate on the far side, framing the sun
        float gz = -18.0f;
        for (int s = -1; s <= 1; s += 2) {
            float x = s * 3.3f, gy = terrain_h(x, gz) - 0.6f;
            mb_cylinder(&m, V3(x, gy, gz), 0.72f, 0.72f, 9.0f, 16, 18, vmul(stone, 0.95f), 0.08f, 0);
            mb_box(&m, V3(x - 0.95f, gy, gz - 0.95f), V3(x + 0.95f, gy + 0.9f, gz + 0.95f), stone);
            g_prims[g_nprims++] = (Prim){PRIM_CYL, V3(x, gy, gz), V3(0, 0, 0), 0.75f, 9.0f};
        }
        float y = terrain_h(0, gz) - 0.6f + 9.0f;
        v3 lo = V3(-4.6f, y, gz - 0.8f), hi = V3(4.6f, y + 1.0f, gz + 0.8f);
        mb_box(&m, lo, hi, stone);
        mb_box(&m, V3(-3.8f, y + 1.0f, gz - 0.55f), V3(3.8f, y + 1.45f, gz + 0.55f), vmul(stone, 0.96f));
        g_prims[g_nprims++] = (Prim){PRIM_BOX, lo, V3(hi.x, hi.y + 0.45f, hi.z), 0, 0};
    }
    {   // a fallen pillar segment lying in the grass
        mb_tube(&m, V3(9.0f, terrain_h(9, 6) + 0.45f, 6.0f), V3(12.5f, terrain_h(12.5f, 4.5f) + 0.45f, 4.5f), 0.5f, 0.5f, 12, vmul(stone, 0.93f), 1);
    }
    float bould[][3] = {{10, -7, 1.3f}, {-9, 10, 0.9f}, {19, -3, 1.7f}, {-7, -21, 1.1f}, {5, 19, 1.4f}, {-20, 7, 1.5f}, {-14, -12, 0.8f}, {16, 15, 1.0f}};
    for (int i = 0; i < 8; i++) {
        float x = bould[i][0], z = bould[i][1], r = bould[i][2];
        v3 c = V3(x, terrain_h(x, z) + r * 0.35f, z);
        mb_ellipsoid(&m, c, V3(r * 1.15f, r * 0.8f, r), 14, 9, V3(0.78f, 0.70f, 0.66f), 0.35f);
        g_prims[g_nprims++] = (Prim){PRIM_SPH, c, V3(0, 0, 0), r * 0.85f, 0};
    }
    LOGI("baked mesh: %d verts, %d tris, %d prims", m.nv, m.ni / 3, g_nprims);
    to_baked(&m, &g_world.baked, baked_ao, 2);
}
// props are baked after the prim list exists; the underside uses the same pass, so AO differs per vertex group
// (handled inside bake by height): kept simple on purpose.

static void build_grass(void) {
    rng_seed(99);
    int cap = 3600 * 4 * 3, n = 0;
    GVert *v = malloc(sizeof(GVert) * cap);
    for (int tries = 0; tries < 60000 && n + 12 <= cap; tries++) {
        float x = frand2(-31, 31), z = frand2(-31, 31);
        if (!inside_island(x, z, 2.5f)) continue;
        if (x * x + z * z < STEP_R * STEP_R + 1.0f) continue;
        float gm = grass_mask(x, z);
        if (frand() > gm * gm) continue;
        int blocked = 0;
        for (int i = 0; i < g_nprims; i++) {
            const Prim *p = &g_prims[i];
            if (p->type == PRIM_BOX) continue;
            float dx = x - p->a.x, dz = z - p->a.z;
            if (dx * dx + dz * dz < (p->r + 0.3f) * (p->r + 0.3f)) blocked = 1;
        }
        if (blocked) continue;
        float gy = terrain_h(x, z);
        float hscale = frand2(0.6f, 1.15f) * (0.7f + 0.5f * gm);
        v3 tint = vlerp(V3(0.40f, 0.52f, 0.22f), V3(0.62f, 0.60f, 0.30f), frand());
        v3 tip = vlerp(V3(0.78f, 0.84f, 0.42f), V3(0.92f, 0.82f, 0.48f), frand());
        for (int b = 0; b < 4; b++) {
            float a = frand2(0, 6.2831853f), w = 0.045f;
            float bx = x + frand2(-0.25f, 0.25f), bz = z + frand2(-0.25f, 0.25f);
            float h = hscale * frand2(0.35f, 0.65f);
            float lx = frand2(-0.15f, 0.15f), lz = frand2(-0.15f, 0.15f);
            float px[3] = {bx - cosf(a) * w, bx + cosf(a) * w, bx + lx};
            float pz[3] = {bz - sinf(a) * w, bz + sinf(a) * w, bz + lz};
            float py[3] = {gy - 0.05f, gy - 0.05f, gy + h};
            for (int k = 0; k < 3; k++) {
                GVert *g = &v[n++];
                v3 c = k == 2 ? tip : tint;
                g->p[0] = px[k]; g->p[1] = py[k]; g->p[2] = pz[k];
                g->c[0] = u8(c.x); g->c[1] = u8(c.y); g->c[2] = u8(c.z); g->c[3] = 255;
                g->e[0] = k == 2 ? 255 : 0; g->e[1] = 0; g->e[2] = 0; g->e[3] = 0;
            }
        }
    }
    g_world.grass.v = v; g_world.grass.nv = n;
    LOGI("grass: %d blades", n / 3);
}

static void build_shadow_map(void) {
    // R = soft sun visibility, G = ambient occlusion from props. 2 rays + 3x3 blur = soft penumbra.
    static float sh[SHADOW_N * SHADOW_N], ao[SHADOW_N * SHADOW_N];
    for (int iz = 0; iz < SHADOW_N; iz++)
        for (int ix = 0; ix < SHADOW_N; ix++) {
            float x = ((ix + 0.5f) / SHADOW_N * 2 - 1) * ISLAND_EXTENT, z = ((iz + 0.5f) / SHADOW_N * 2 - 1) * ISLAND_EXTENT;
            float s = 1.0f, a = 1.0f;
            if (inside_island(x, z, -1.0f)) {
                v3 p = V3(x, ground_h(x, z) + 0.05f, z);
                s = sun_shadow(p, 2);
                for (int i = 0; i < g_nprims; i++) {
                    const Prim *pr = &g_prims[i];
                    float d;
                    if (pr->type == PRIM_BOX) continue;
                    if (pr->type == PRIM_CYL) {
                        if (p.y > pr->a.y + pr->h) continue;
                        d = sqrtf((x - pr->a.x) * (x - pr->a.x) + (z - pr->a.z) * (z - pr->a.z)) - pr->r;
                    } else d = vlen(vsub(p, pr->a)) - pr->r * 1.15f;
                    a *= lerpf(0.45f, 1.0f, smoothstepf(-0.1f, 1.6f, d));
                }
                float r = sqrtf(x * x + z * z);   // dark crease where platform meets ground
                if (r > PLATFORM_R && r < STEP_R + 0.6f) a *= lerpf(0.75f, 1.0f, smoothstepf(STEP_R, STEP_R + 0.6f, r) + smoothstepf(PLATFORM_R + 0.25f, PLATFORM_R, r));
            }
            sh[iz * SHADOW_N + ix] = s; ao[iz * SHADOW_N + ix] = a;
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
            g_world.shadow[(iz * SHADOW_N + ix) * 2] = u8(s / w);
            g_world.shadow[(iz * SHADOW_N + ix) * 2 + 1] = u8(ao[iz * SHADOW_N + ix]);
        }
}

static void build_noise(void) {
    // R: tileable fbm (painterly variation, cloud shapes). G: per-texel white noise (sand glitter).
    for (int y = 0; y < 256; y++)
        for (int x = 0; x < 256; x++) {
            float s = 0, a = 0.5f, n = 0;
            for (int o = 0; o < 5; o++) {
                int p = 8 << o;
                s += a * pnoise2(x * p / 256.0f, y * p / 256.0f, p); n += a; a *= 0.5f;
            }
            s /= n;
            s = clampf((s - 0.5f) * 1.6f + 0.5f, 0, 1);
            g_world.noise[(y * 256 + x) * 2] = u8(s);
            g_world.noise[(y * 256 + x) * 2 + 1] = u8(hashf(x, y, 31));
        }
}

static void build_rocks(void) {
    rng_seed(7);
    float spots[][4] = {{-38, 3, -8, 2.4f}, {35, -1, -16, 1.6f}, {-30, 7, 24, 3.2f}, {42, 5, 12, 2.0f}, {-12, -4, -40, 1.8f}, {14, 10, -44, 2.6f}, {28, -6, 34, 1.4f}};
    g_world.nrocks = 7;
    for (int i = 0; i < 7; i++) {
        MB m = {0};
        float r = spots[i][3];
        mb_ellipsoid(&m, V3(0, 0, 0), V3(r, r * 0.55f, r * 0.9f), 12, 8, V3(0.76f, 0.62f, 0.58f), 0.5f);
        mb_cone(&m, V3(0, -r * 0.2f, 0), V3(frand2(-0.3f, 0.3f) * r, -r * 2.4f, 0), r * 0.75f, 10, V3(0.62f, 0.54f, 0.60f));
        for (int k = 0; k < m.nv; k++)                         // grassy caps
            if (m.v[k].n[1] > 0.55f && m.v[k].p[1] > 0) { m.v[k].c[0] = 0.55f; m.v[k].c[1] = 0.63f; m.v[k].c[2] = 0.32f; }
        g_world.rock_pos[i] = V3(spots[i][0], spots[i][1], spots[i][2]);
        to_baked(&m, &g_world.rocks[i], NULL, 0);
    }
}

static void build_motes(void) {
    rng_seed(4242);
    int n = 0;
    while (n < 160) {
        float x = frand2(-28, 28), z = frand2(-28, 28);
        if (!inside_island(x, z, 1.0f)) continue;
        float *m = &g_world.motes[n * 4];
        m[0] = x; m[1] = ground_h(x, z); m[2] = z; m[3] = frand();
        n++;
    }
    g_world.nmotes = n;
}

static void build_puffs(void) {
    rng_seed(2024);
    int n = 0;
    struct { int count; float rmin, rmax, ymin, ymax, smin, smax; } layers[3] = {
        {34, 70, 750, -50, -40, 16, 48},     // tops of the cloud sea
        {9, 160, 650, -12, 30, 12, 28},      // distant floating clouds
        {8, 26, 50, -34, -16, 5, 11},        // wisps right under the island
    };
    for (int L = 0; L < 3; L++)
        for (int c = 0; c < layers[L].count; c++) {
            float a = frand2(0, 6.2831853f), r = frand2(layers[L].rmin, layers[L].rmax);
            float cx = cosf(a) * r, cz = sinf(a) * r, cy = frand2(layers[L].ymin, layers[L].ymax);
            float size = frand2(layers[L].smin, layers[L].smax);
            int np = 4 + (int)(frand() * 4);
            for (int k = 0; k < np && n < 320; k++) {
                float *p = &g_world.puffs[n * 8];
                float s = size * frand2(0.55f, 1.0f);
                p[0] = cx + frand2(-1.4f, 1.4f) * size;
                p[1] = cy + frand2(-0.15f, 0.35f) * size;
                p[2] = cz + frand2(-0.8f, 0.8f) * size;
                p[3] = s; p[4] = frand(); p[5] = L == 2 ? 0.4f : 1.2f; p[6] = 0; p[7] = 0;
                n++;
            }
        }
    g_world.npuffs = n;
}

static void build_shafts(void) {
    float s[][2] = {{2.0f, -10.0f}, {-6.0f, -2.0f}, {7.0f, 3.0f}, {-2.5f, 8.0f}, {12.0f, -14.0f}, {-11.0f, -15.0f}};
    g_world.nshafts = 6;
    for (int i = 0; i < 6; i++) g_world.shafts[i] = V3(s[i][0], ground_h(s[i][0], s[i][1]), s[i][1]);
}

void world_generate(void) {
    g_sun = vnorm(V3(SUN_DIR_X, SUN_DIR_Y, SUN_DIR_Z));
    for (int iz = 0; iz < HC_N; iz++)
        for (int ix = 0; ix < HC_N; ix++) {
            float x = ((float)ix / (HC_N - 1) * 2 - 1) * ISLAND_EXTENT, z = ((float)iz / (HC_N - 1) * 2 - 1) * ISLAND_EXTENT;
            g_hcache[iz * HC_N + ix] = ground_h(x, z);
        }
    build_noise();
    build_ground();
    build_baked();          // also fills g_prims
    build_shadow_map();
    build_grass();
    build_rocks();
    build_motes();
    build_puffs();
    build_shafts();
}
