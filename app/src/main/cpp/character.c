// The wanderer: a lanky coral-pink creature with teal lips, pointed ears, black
// hair tuft, black shorts, teal belt + patterned pouch, a cloth strap with a knot,
// a round brown pack on the back and a long tail. Built from primitives, rigidly
// skinned to 15 bones (one draw call), animated procedurally.
#include <stdlib.h>
#include <string.h>
#include "internal.h"

CpuMesh g_char_mesh;

enum { B_HIP, B_TORSO, B_HEAD, B_LTHIGH, B_LSHIN, B_RTHIGH, B_RSHIN, B_LARM, B_LFORE, B_RARM, B_RFORE, B_T0, B_T1, B_T2, B_T3 };
static const int PARENT[NBONES] = {-1, B_HIP, B_TORSO, B_HIP, B_LTHIGH, B_HIP, B_RTHIGH, B_TORSO, B_LARM, B_TORSO, B_RARM, B_HIP, B_T0, B_T1, B_T2};
static v3 PIVOT[NBONES];

static const v3 SKIN = {0.93f, 0.41f, 0.43f};
static const v3 SKIN_LT = {0.97f, 0.62f, 0.62f};
static const v3 SHORTS = {0.12f, 0.11f, 0.13f};
static const v3 BELT = {0.20f, 0.55f, 0.55f};
static const v3 STRAP = {0.88f, 0.77f, 0.60f};
static const v3 PACK = {0.45f, 0.34f, 0.28f};
static const v3 HAIR = {0.07f, 0.06f, 0.08f};
static const v3 TEAL = {0.22f, 0.60f, 0.56f};
static const v3 TAILTIP = {0.88f, 0.48f, 0.78f};
static const v3 NAIL = {0.18f, 0.12f, 0.20f};

static v3 sx(v3 p, float s) { return V3(p.x * s, p.y, p.z); }   // mirror helper (s = +1 left, -1 right)

void character_build(void) {
    MB m = {0};
    v3 tail[5] = {{0, 0.90f, -0.11f}, {0, 0.66f, -0.22f}, {0, 0.42f, -0.36f}, {0, 0.22f, -0.55f}, {0, 0.15f, -0.80f}};
    PIVOT[B_HIP] = V3(0, 0.95f, 0);
    PIVOT[B_TORSO] = V3(0, 1.0f, 0);
    PIVOT[B_HEAD] = V3(0, 1.45f, 0);
    PIVOT[B_LTHIGH] = V3(0.10f, 0.93f, 0); PIVOT[B_LSHIN] = V3(0.10f, 0.50f, 0);
    PIVOT[B_RTHIGH] = V3(-0.10f, 0.93f, 0); PIVOT[B_RSHIN] = V3(-0.10f, 0.50f, 0);
    PIVOT[B_LARM] = V3(0.19f, 1.36f, 0); PIVOT[B_LFORE] = V3(0.21f, 1.06f, 0);
    PIVOT[B_RARM] = V3(-0.19f, 1.36f, 0); PIVOT[B_RFORE] = V3(-0.21f, 1.06f, 0);
    for (int i = 0; i < 4; i++) PIVOT[B_T0 + i] = tail[i];

    // ---- hips: pelvis in shorts, belt, knot, pouch
    m.bone = B_HIP;
    mb_ellipsoid(&m, V3(0, 0.93f, 0), V3(0.165f, 0.12f, 0.115f), 14, 8, SHORTS, 0);
    mb_cylinder(&m, V3(0, 0.975f, 0), 0.158f, 0.118f, 0.065f, 16, 1, BELT, 0, 0);
    mb_ellipsoid(&m, V3(-0.06f, 1.0f, 0.118f), V3(0.035f, 0.03f, 0.025f), 8, 5, BELT, 0);
    mb_tube(&m, V3(-0.065f, 0.99f, 0.12f), V3(-0.08f, 0.88f, 0.125f), 0.016f, 0.012f, 5, BELT, 0);
    mb_tube(&m, V3(-0.05f, 0.99f, 0.12f), V3(-0.035f, 0.90f, 0.125f), 0.016f, 0.012f, 5, BELT, 0);
    {
        int s = m.nv;
        mb_ellipsoid(&m, V3(0.135f, 0.90f, 0.085f), V3(0.055f, 0.065f, 0.045f), 12, 8, V3(0.86f, 0.26f, 0.15f), 0);
        for (int i = s; i < m.nv; i++) {   // yellow zig-zag band on the pouch
            FV *f = &m.v[i];
            float ang = atan2f(f->p[2] - 0.085f, f->p[0] - 0.135f);
            float zig = 0.885f + 0.018f * fabsf(fmodf(ang * 3.0f + 10.0f, 2.0f) - 1.0f);
            if (f->p[1] < zig && f->p[1] > zig - 0.03f) { f->c[0] = 0.96f; f->c[1] = 0.76f; f->c[2] = 0.22f; }
        }
        mb_tube(&m, V3(0.12f, 0.96f, 0.10f), V3(0.135f, 0.99f, 0.11f), 0.012f, 0.012f, 5, V3(0.86f, 0.26f, 0.15f), 0);
    }

    // ---- legs
    for (int s = 1; s >= -1; s -= 2) {
        m.bone = s > 0 ? B_LTHIGH : B_RTHIGH;
        mb_tube(&m, V3(0.095f * s, 0.92f, 0), V3(0.10f * s, 0.60f, 0.01f), 0.088f, 0.082f, 10, SHORTS, 0);
        mb_ellipsoid(&m, V3(0.10f * s, 0.60f, 0.01f), V3(0.082f, 0.02f, 0.082f), 10, 4, SHORTS, 0);
        mb_tube(&m, V3(0.10f * s, 0.88f, 0), V3(0.10f * s, 0.50f, 0), 0.05f, 0.046f, 8, SKIN, 0);
        m.bone = s > 0 ? B_LSHIN : B_RSHIN;
        mb_ellipsoid(&m, V3(0.10f * s, 0.50f, 0), V3(0.048f, 0.05f, 0.048f), 8, 5, SKIN, 0);
        mb_tube(&m, V3(0.10f * s, 0.50f, 0), V3(0.10f * s, 0.08f, -0.01f), 0.046f, 0.036f, 8, SKIN, 0);
        mb_ellipsoid(&m, V3(0.10f * s, 0.045f, 0.05f), V3(0.058f, 0.045f, 0.13f), 10, 6, SKIN, 0);
        for (int t = 0; t < 3; t++)
            mb_ellipsoid(&m, V3((0.10f + (t - 1) * 0.025f) * s, 0.03f, 0.172f), V3(0.011f, 0.009f, 0.008f), 5, 3, NAIL, 0);
    }

    // ---- torso: chest, shoulders, neck, strap + knot, backpack
    m.bone = B_TORSO;
    mb_ellipsoid(&m, V3(0, 1.04f, 0), V3(0.13f, 0.08f, 0.09f), 12, 7, SKIN, 0);
    mb_ellipsoid(&m, V3(0, 1.19f, 0), V3(0.145f, 0.20f, 0.10f), 14, 9, SKIN, 0.05f);
    mb_ellipsoid(&m, V3(0, 1.31f, 0), V3(0.17f, 0.085f, 0.095f), 14, 7, SKIN, 0);
    for (int s = 1; s >= -1; s -= 2) mb_ellipsoid(&m, V3(0.175f * s, 1.335f, 0), V3(0.055f, 0.05f, 0.055f), 8, 5, SKIN, 0);
    mb_tube(&m, V3(0, 1.36f, 0), V3(0, 1.50f, 0.01f), 0.045f, 0.042f, 8, SKIN, 0);
    mb_tube(&m, V3(-0.13f, 1.37f, 0.06f), V3(0.0f, 1.22f, 0.112f), 0.022f, 0.022f, 6, STRAP, 0);
    mb_tube(&m, V3(0.0f, 1.22f, 0.112f), V3(0.14f, 1.05f, 0.085f), 0.022f, 0.022f, 6, STRAP, 0);
    mb_tube(&m, V3(-0.13f, 1.37f, -0.06f), V3(0.14f, 1.06f, -0.08f), 0.02f, 0.02f, 6, STRAP, 0);
    mb_ellipsoid(&m, V3(0.0f, 1.225f, 0.125f), V3(0.035f, 0.045f, 0.03f), 8, 6, STRAP, 0);
    mb_tube(&m, V3(0.0f, 1.21f, 0.13f), V3(0.02f, 1.13f, 0.145f), 0.016f, 0.012f, 5, STRAP, 0);
    mb_tube(&m, V3(-0.01f, 1.21f, 0.13f), V3(-0.04f, 1.14f, 0.14f), 0.016f, 0.012f, 5, STRAP, 0);
    {
        int s = m.nv;
        mb_ellipsoid(&m, V3(0, 1.17f, -0.21f), V3(0.27f, 0.25f, 0.14f), 16, 10, PACK, 0.12f);
        for (int i = s; i < m.nv; i++) {   // darker underside, lighter rim like the painting
            FV *f = &m.v[i];
            float k = 0.8f + 0.35f * smoothstepf(0.95f, 1.35f, f->p[1]);
            f->c[0] *= k; f->c[1] *= k; f->c[2] *= k;
        }
    }

    // ---- head: skull, lips, eyes, ears, hair, scar
    m.bone = B_HEAD;
    mb_ellipsoid(&m, V3(0, 1.62f, 0.0f), V3(0.15f, 0.185f, 0.16f), 16, 11, SKIN, 0.04f);
    mb_ellipsoid(&m, V3(0, 1.565f, 0.13f), V3(0.085f, 0.032f, 0.065f), 12, 6, TEAL, 0);
    mb_ellipsoid(&m, V3(0, 1.537f, 0.115f), V3(0.06f, 0.02f, 0.045f), 10, 5, vmul(TEAL, 0.8f), 0);
    for (int s = 1; s >= -1; s -= 2) {
        v3 e = vnorm(V3(0.62f * s, 0.12f, 0.78f));
        v3 ec = vadd(V3(0, 1.64f, 0.0f), vmul3(e, V3(0.125f, 0.16f, 0.13f)));
        mb_ellipsoid(&m, ec, V3(0.042f, 0.046f, 0.042f), 10, 7, V3(0.96f, 0.94f, 0.90f), 0);
        mb_ellipsoid(&m, vadd(ec, vmul(e, 0.03f)), V3(0.024f, 0.026f, 0.024f), 8, 5, V3(0.80f, 0.14f, 0.18f), 0);
        mb_ellipsoid(&m, vadd(ec, vmul(e, 0.046f)), V3(0.011f, 0.012f, 0.011f), 6, 4, V3(0.05f, 0.03f, 0.05f), 0);
        mb_cone(&m, V3(0.13f * s, 1.64f, -0.02f), V3(0.29f * s, 1.71f, -0.07f), 0.055f, 8, SKIN);
        mb_cone(&m, V3(0.15f * s, 1.645f, -0.005f), V3(0.265f * s, 1.70f, -0.055f), 0.03f, 6, SKIN_LT);
    }
    mb_tube(&m, V3(-0.12f, 1.64f, 0.10f), V3(-0.095f, 1.57f, 0.13f), 0.008f, 0.008f, 4, V3(0.55f, 0.12f, 0.18f), 0);
    mb_tube(&m, V3(-0.135f, 1.61f, 0.08f), V3(-0.08f, 1.60f, 0.135f), 0.007f, 0.007f, 4, V3(0.55f, 0.12f, 0.18f), 0);
    mb_ellipsoid(&m, V3(0, 1.77f, -0.02f), V3(0.125f, 0.055f, 0.125f), 12, 6, HAIR, 0.2f);
    rng_seed(31);
    for (int i = 0; i < 9; i++) {
        float a = frand2(-2.6f, 2.6f), r = frand2(0.02f, 0.09f);
        v3 b = V3(sinf(a) * r, 1.78f, cosf(a) * r - 0.03f);
        v3 t = vadd(b, V3(frand2(-0.07f, 0.07f), frand2(0.05f, 0.1f), frand2(-0.09f, 0.03f)));
        mb_cone(&m, b, t, 0.035f, 5, HAIR);
    }

    // ---- arms
    for (int s = 1; s >= -1; s -= 2) {
        m.bone = s > 0 ? B_LARM : B_RARM;
        mb_tube(&m, sx(V3(0.19f, 1.36f, 0), s), sx(V3(0.21f, 1.06f, 0), s), 0.042f, 0.036f, 8, SKIN, 0);
        m.bone = s > 0 ? B_LFORE : B_RFORE;
        mb_ellipsoid(&m, sx(V3(0.21f, 1.06f, 0), s), V3(0.037f, 0.04f, 0.037f), 8, 5, SKIN, 0);
        mb_tube(&m, sx(V3(0.21f, 1.06f, 0), s), sx(V3(0.22f, 0.78f, 0.01f), s), 0.036f, 0.031f, 8, SKIN, 0);
        mb_ellipsoid(&m, sx(V3(0.225f, 0.725f, 0.015f), s), V3(0.038f, 0.07f, 0.05f), 8, 6, SKIN, 0);
    }

    // ---- tail with a leaf-shaped tuft
    for (int i = 0; i < 4; i++) {
        m.bone = B_T0 + i;
        v3 c = vlerp(SKIN, TAILTIP, i / 3.0f);
        mb_tube(&m, tail[i], tail[i + 1], lerpf(0.03f, 0.018f, i / 4.0f), lerpf(0.03f, 0.018f, (i + 1) / 4.0f), 6, c, 0);
        mb_ellipsoid(&m, tail[i + 1], V3(0.02f, 0.02f, 0.02f), 6, 4, c, 0);
    }
    mb_ellipsoid(&m, V3(0, 0.17f, -0.89f), V3(0.035f, 0.075f, 0.09f), 8, 6, TAILTIP, 0.2f);

    // ---- pack into GPU format (with painterly per-vertex colour jitter)
    CVert *v = malloc(sizeof(CVert) * m.nv);
    for (int i = 0; i < m.nv; i++) {
        FV *f = &m.v[i];
        float j = 0.93f + 0.14f * vnoise3(f->p[0] * 14.0f, f->p[1] * 14.0f, f->p[2] * 14.0f);
        memcpy(v[i].p, f->p, 12);
        for (int k = 0; k < 3; k++) {
            v[i].n[k] = (int8_t)clampf(f->n[k] * 127.0f, -127, 127);
            v[i].c[k] = (uint8_t)clampf(f->c[k] * j * 255.0f, 0, 255);
        }
        v[i].n[3] = 0; v[i].c[3] = 255;
        v[i].b[0] = (uint8_t)f->bone; v[i].b[1] = v[i].b[2] = v[i].b[3] = 0;
    }
    g_char_mesh.v = v; g_char_mesh.nv = m.nv; g_char_mesh.ix = m.ix; g_char_mesh.ni = m.ni;
    free(m.v);
    LOGI("character: %d verts, %d tris", m.nv, m.ni / 3);
}

void character_pose(const AnimState *s, m4 out[NBONES]) {
    float ph = s->phase, w = s->walk, t = s->t, idle = 1.0f - w;
    m4 local[NBONES];
    for (int i = 0; i < NBONES; i++) local[i] = m4_identity();

    float breathe = sinf(t * 1.6f);
    float bob = w * (0.03f * cosf(2 * ph) - 0.02f) + idle * 0.004f * breathe;
    local[B_HIP] = m4_mul(m4_translate(0, bob, 0), m4_pivot(PIVOT[B_HIP], m4_rotz(0.04f * sinf(ph) * w)));
    float lean = 0.10f * w;
    local[B_TORSO] = m4_pivot(PIVOT[B_TORSO], m4_mul(m4_roty(0.12f * sinf(ph) * w), m4_rotx(lean + 0.02f * breathe * idle)));
    float look = s->idle_look * idle;
    local[B_HEAD] = m4_pivot(PIVOT[B_HEAD], m4_mul(m4_roty(-0.09f * sinf(ph) * w + look), m4_rotx(-lean * 0.6f + 0.05f * idle * sinf(t * 0.37f))));

    for (int side = 0; side < 2; side++) {
        float p = ph + side * 3.14159265f, sg = side ? -1.0f : 1.0f;
        float thigh = -sinf(p) * 0.55f * w;
        float knee = w * (0.12f + 0.85f * powf(fmaxf(0.0f, cosf(p)), 1.5f));
        local[side ? B_RTHIGH : B_LTHIGH] = m4_pivot(PIVOT[side ? B_RTHIGH : B_LTHIGH], m4_rotx(thigh));
        local[side ? B_RSHIN : B_LSHIN] = m4_pivot(PIVOT[side ? B_RSHIN : B_LSHIN], m4_rotx(knee));
        float arm = sinf(p) * 0.45f * w + idle * 0.03f * breathe;
        local[side ? B_RARM : B_LARM] = m4_pivot(PIVOT[side ? B_RARM : B_LARM], m4_mul(m4_rotz(0.07f * sg), m4_rotx(arm)));
        local[side ? B_RFORE : B_LFORE] = m4_pivot(PIVOT[side ? B_RFORE : B_LFORE], m4_rotx(-0.15f - 0.35f * w - 0.2f * w * fmaxf(0.0f, -sinf(p))));
    }
    for (int i = 0; i < 4; i++) {
        float sway = sinf(t * 2.2f - i * 0.8f) * (0.12f + 0.08f * i) * (0.6f + 0.8f * w);
        float lift = -0.18f * w + 0.04f * sinf(t * 1.3f - i);
        local[B_T0 + i] = m4_pivot(PIVOT[B_T0 + i], m4_mul(m4_roty(sway), m4_rotx(lift)));
    }
    for (int i = 0; i < NBONES; i++)
        out[i] = PARENT[i] < 0 ? local[i] : m4_mul(out[PARENT[i]], local[i]);
}
