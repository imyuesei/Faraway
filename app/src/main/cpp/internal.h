// Shared declarations between world.c (generation/baking), character.c and game.c (GL).
#pragma once
#include <stdint.h>
#include "mathx.h"

#ifdef __ANDROID__
#include <android/log.h>
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "faraway", __VA_ARGS__)
#else
#include <stdio.h>
#define LOGI(...) (printf(__VA_ARGS__), printf("\n"))
#endif

// ---------------------------------------------------------------- lighting setup
// Golden-hour sun, Sky-style: warm key light, lavender/blue ambient, pink cloud bounce.
#define SUN_DIR_X 0.38f
#define SUN_DIR_Y 0.36f
#define SUN_DIR_Z -0.85f
extern v3 g_sun;          // normalised direction *towards* the sun
extern const v3 SUN_COL;  // direct light colour
extern const v3 SKY_AMB;  // ambient from above
extern const v3 BOUNCE;   // ambient from below (light bounced off the cloud sea)

// ---------------------------------------------------------------- noise / random
float hashf(int x, int y, int z);
float vnoise2(float x, float y);
float vnoise3(float x, float y, float z);
float fbm2(float x, float y, int oct);
void rng_seed(uint32_t s);
float frand(void);                 // 0..1
float frand2(float a, float b);    // a..b

// ---------------------------------------------------------------- world queries
#define ISLAND_EXTENT 52.0f        // shadow / height maps cover [-52,52]^2
#define SHADOW_N 256
#define WATER_Y 0.0f
float edge_radius(float theta);
float terrain_h(float x, float z);         // analytic terrain (no props)
float ground_h(float x, float z);          // walkable height (same as terrain now)
float occlusion_ray(v3 p, v3 d);           // 1 = lit, 0 = blocked
float sun_shadow(v3 p, int samples);       // soft sun visibility
float shadow_sample(float x, float z);     // baked shadow map lookup (CPU copy)
int inside_island(float x, float z, float margin);
void collide_props(float *x, float *z, float radius);

enum { PRIM_CYL, PRIM_SPH, PRIM_BOX };
typedef struct { int type; v3 a; v3 b; float r, h; } Prim;  // cyl: base a, radius r, height h; sph: a,r; box: a..b
extern Prim g_prims[64];
extern int g_nprims;

// ---------------------------------------------------------------- mesh building
typedef struct { float p[3], n[3], c[3]; int bone; float extra; } FV;
typedef struct {
    FV *v; int nv, cv;
    uint16_t *ix; int ni, ci;
    int bone;
} MB;
void mb_free(MB *m);
int mb_add(MB *m, v3 p, v3 n, v3 c);
void mb_tri(MB *m, int a, int b, int c);   // winding is fixed automatically from vertex normals
void mb_ellipsoid(MB *m, v3 c, v3 r, int su, int sv, v3 col, float noise);
void mb_tube(MB *m, v3 a, v3 b, float ra, float rb, int seg, v3 col, int caps);
void mb_cone(MB *m, v3 base, v3 tip, float r, int seg, v3 col);
void mb_box(MB *m, v3 lo, v3 hi, v3 col);
void mb_cylinder(MB *m, v3 base, float rx, float rz, float h, int seg, int rings, v3 col, float noise, int cap_top);

// GPU vertex formats
typedef struct { float p[3]; uint8_t c[4]; uint8_t e[4]; } GVert;  // ground & grass
typedef struct { float p[3]; uint8_t c[4]; } BVert;                // pre-lit (baked)
typedef struct { float p[3]; int8_t n[4]; uint8_t c[4]; uint8_t b[4]; } CVert; // skinned character

typedef struct { void *v; int nv; uint16_t *ix; int ni; } CpuMesh;

// world.c output
typedef struct { float p[3]; uint8_t d[4]; } GrassInst;   // d: height, random, colour variation, flower
typedef struct { int start, count; float cx, cz; } GrassChunk;
#define MAX_CHUNKS 196
typedef struct {
    CpuMesh ground;     // GVert, indexed: terrain incl. beach and sea bed
    CpuMesh baked;      // BVert, indexed: cairns, rocks, sea stacks
    GrassInst *grass; int ngrass;
    GrassChunk chunks[MAX_CHUNKS]; int nchunks;
    float motes[4 * 160]; int nmotes;   // x, groundY, z, seed
    float puffs[8 * 320]; int npuffs;   // x,y,z,size, seed,drift,0,0
    uint8_t shadow[SHADOW_N * SHADOW_N * 4];   // R sun visibility, G AO, B terrain height, A unused
    uint8_t noise[256 * 256 * 2];
    uint8_t waternrm[256 * 256 * 2];
    v3 shafts[8]; int nshafts;
} World;
extern World g_world;
void world_generate(void);
#define HEIGHT_MIN -8.0f
#define HEIGHT_RANGE 16.0f

// character.c
#define NBONES 15
extern CpuMesh g_char_mesh;  // CVert
void character_build(void);
typedef struct {
    float phase, walk, t, idle_look;
} AnimState;
void character_pose(const AnimState *s, m4 bones[NBONES]);
